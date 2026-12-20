/* lv-MPS v1.11: unit structure analysis service (M3.2, MPS-21).
 *
 * Implements include/lvmps/kernel/unit.h (lv_unit_ops, API version 1):
 * immutable content-addressed unit declarations, public/private faces, entry
 * bindings (ATOMIC/ROOT/AUX), ORCHESTRATES/REFERENCES direct edges,
 * root/atomic structure rules, cross-unit cycle detection, reference depth
 * (layer = 1 + max target layer, bounded by LVMPS_UNIT_MAX_LAYER), reachable
 * set hashing and per-unit/whole-graph analysis with limitation flags.
 *
 * Concurrency: every op serializes on the per-instance mutex. Registry slots
 * are fixed-size and never move; records/rows returned to callers point into
 * state-owned storage and stay valid until destroy(). Multiple instances in
 * one process share no state. State is heap-allocated by create() (never the
 * kernel plugin environment arena) and is not used after destroy().
 *
 * Contract resolutions for points the public header leaves implicit (also
 * recorded in audit/implementation/v111-m3-protocol-unit-subreport.md):
 *   - (unit_id, unit_version) is unique across the service instance because
 *     lv_unit_key/get_unit carries no realm. realm is part of the canonical
 *     content; the same key with a different realm is content mismatch
 *     (unit.duplicate). A unit declaration requires realm != 0 (zero required
 *     ids -> unit.args), matching the sibling M3 services.
 *   - realm == 0 in list_units / analyze_units selects all realms; non-zero
 *     selects exactly that realm. analyze filter keys must resolve inside the
 *     selected realm (any realm when 0). Cross-realm edges are rejected.
 *   - Records keep declaration order for faces/entries/edges; content_hash
 *     and duplicate-content comparison use the canonical sorted encoding from
 *     unit.h. failed_edge_index therefore indexes the record's edges array
 *     (declaration order).
 *   - Validation/analysis order is deterministic: args; face/entry/edge
 *     semantics (declaration order); root/atomic/entry roles; duplicate key
 *     and capacity; at analysis: units sorted by (unit_id, unit_version) and
 *     edges in declaration order, target resolution -> direct-step duplicate
 *     rule -> cycle -> expected_reachable_hash -> layer/depth. A cycle is
 *     always reported before depth. The first violation is returned.
 *   - lv_unit_config.faults is accepted for wrapper compatibility but no
 *     fault facts are emitted: unit.h defines none, structural rejection is
 *     an analysis outcome (diag + stats), not a gate effect, and a fault
 *     record requires a valid subject Cell id that this structural service
 *     does not own.
 *   - stats: registrations counts every successful register_unit call
 *     (including idempotent re-registration); analyses/analysis_units count
 *     completed analyze_units calls (LV_OK or rows-buffer E_ARENA_FULL) and
 *     the units in their analyzed graphs; reject counters count rejected
 *     operations by category; capacity_rejects counts E_POOL_FULL registry
 *     refusals (short list/rows buffers are E_ARENA_FULL capacity outcomes
 *     and are not counted as rejects).
 */
#include "internal/unit/unit_internal.h"

#include <lvmps/kernel/fault.h>

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define UNIT_MAGIC UINT32_C(0x554E4954)
#define UNIT_ID_BUF (LVMPS_UNIT_ID_MAX + 1u)
#define UNIT_NAME_BUF (LVMPS_UNIT_NAME_MAX + 1u)
#define UNIT_SIG_BUF (LVMPS_UNIT_SIGNATURE_MAX + 1u)
#define UNIT_NO_SLOT UINT32_C(0xFFFFFFFF)
#define UNIT_DETAIL_INTERNAL "unit.internal"
#define UNIT_COMPONENT "lvmps.unit"
#define UNIT_LOCATION "lvmps.unit_service"

/* ------------------------------------------------------------- reject kinds */

typedef enum unit_reject_kind {
    UNIT_REJECT_CYCLE = 0,
    UNIT_REJECT_DEPTH,
    UNIT_REJECT_ROOT,
    UNIT_REJECT_ATOMIC,
    UNIT_REJECT_FACE,
    UNIT_REJECT_RULE,
    UNIT_REJECT_REACHABLE,
    UNIT_REJECT_TARGET,
    UNIT_REJECT_DUPLICATE,
    UNIT_REJECT_CAPACITY,
    UNIT_REJECT_KIND_COUNT
} unit_reject_kind;

#define UNIT_REJECT_NONE (UNIT_REJECT_KIND_COUNT)

/* ------------------------------------------------------------------ storage */

typedef struct unit_slot {
    uint32_t used;
    uint64_t realm;
    uint64_t unit_version;
    uint64_t content_hash;
    uint64_t expected_reachable_hash;
    uint32_t face_count;
    uint32_t entry_count;
    uint32_t edge_count;
    uint32_t orchestrates_count;
    uint32_t reference_count;
    uint32_t atomic;
    uint32_t root_face_id;
    char unit_id[UNIT_ID_BUF];
    /* Declaration-order view returned in records. */
    lv_unit_face faces[LVMPS_UNIT_FACE_MAX];
    lv_unit_entry_binding entries[LVMPS_UNIT_ENTRY_MAX];
    lv_unit_edge edges[LVMPS_UNIT_EDGE_MAX];
    /* Canonical (sorted) view for hashing and content equality. */
    lv_unit_face cfaces[LVMPS_UNIT_FACE_MAX];
    lv_unit_entry_binding centries[LVMPS_UNIT_ENTRY_MAX];
    lv_unit_edge cedges[LVMPS_UNIT_EDGE_MAX];
    char face_names[LVMPS_UNIT_FACE_MAX][UNIT_NAME_BUF];
    char face_sigs[LVMPS_UNIT_FACE_MAX][UNIT_SIG_BUF];
    char edge_targets[LVMPS_UNIT_EDGE_MAX][UNIT_ID_BUF];
} unit_slot;

typedef struct unit_cand {
    unit_slot slot;
    uint8_t face_map[LVMPS_UNIT_FACE_MAX];
    uint8_t entry_map[LVMPS_UNIT_ENTRY_MAX];
    uint8_t edge_map[LVMPS_UNIT_EDGE_MAX];
} unit_cand;

typedef struct unit_service {
    lv_unit_ops ops; /* first member: ops.ctx == state */
    uint32_t magic;
    uint32_t configured;
    pthread_mutex_t lock;
    lv_arena *arena;
    lv_fault_log *faults;
    uint32_t max_units;
    uint32_t unit_count;
    uint32_t realm_count;
    uint32_t atomic_units;
    uint32_t flow_units;
    uint64_t registrations;
    uint64_t analyses;
    uint64_t analysis_units;
    uint64_t rejects[UNIT_REJECT_KIND_COUNT];
    char failed_id_buf[UNIT_ID_BUF];
    unit_slot slots[LVMPS_UNIT_MAX_UNITS];
} unit_service;

_Static_assert(offsetof(unit_service, ops) == 0u,
               "ops must be the first member of unit_service");

/* ------------------------------------------------------------ diagnostics */

static void unit_diag_set(lv_diag *diag, lv_err err, lv_reason reason,
                          const char *detail)
{
    if (diag == NULL) {
        return;
    }
    memset(diag, 0, sizeof(*diag));
    diag->status = err;
    diag->reason = reason;
    diag->component = UNIT_COMPONENT;
    diag->component_version = LVMPS_UNIT_API_VERSION;
    diag->detail = detail;
    diag->location = UNIT_LOCATION;
}

static lv_err unit_fail(unit_service *st, lv_diag *diag, int kind, lv_err err,
                        lv_reason reason, const char *detail)
{
    if (st != NULL && kind >= 0 && kind < (int)UNIT_REJECT_KIND_COUNT) {
        st->rejects[kind]++;
    }
    unit_diag_set(diag, err, reason, detail);
    return err;
}

static lv_err unit_args_fail(unit_service *st, lv_diag *diag, const char *detail)
{
    return unit_fail(st, diag, UNIT_REJECT_NONE, LV_E_INTERNAL,
                     LV_REASON_INTERNAL, detail);
}

static lv_err unit_not_ready_fail(unit_service *st, lv_diag *diag)
{
    return unit_fail(st, diag, UNIT_REJECT_NONE, LV_E_NOT_READY,
                     LV_REASON_NOT_READY, UNIT_DETAIL_INTERNAL);
}

/* ---------------------------------------------------------------- helpers */

static int unit_id_ok(const char *s)
{
    size_t n;
    if (s == NULL) {
        return 0;
    }
    n = strlen(s);
    return n >= 1u && n <= (size_t)LVMPS_UNIT_ID_MAX;
}

static int unit_name_ok(const char *s, size_t max_len)
{
    size_t n;
    size_t i;
    if (s == NULL) {
        return 0;
    }
    n = strlen(s);
    if (n < 1u || n > max_len) {
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c > 0x7eu) {
            return 0;
        }
    }
    return 1;
}

static void unit_str_copy(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* Output struct_size tolerance (M2 convention): writers accept 0 or the
 * current size; any other non-zero value is rejected as bad args. Inputs
 * (config/declaration/key/request and nested records) require the exact size. */
static int unit_out_size_ok(const void *out, size_t want)
{
    uint32_t sz;
    if (out == NULL) {
        return 0;
    }
    memcpy(&sz, out, sizeof(sz));
    return sz == 0u || sz == (uint32_t)want;
}

/* M10 WP-13: the analysis report accepts the current size, 0 (current), or the
 * legacy prefix size. Legacy callers get only the old prefix written (zero
 * filled for that prefix); appended cycle fields are never touched so an old
 * caller allocation is not overrun. */
static int unit_report_size_ok(const lv_unit_analysis_report *report,
                               size_t *out_size)
{
    uint32_t sz;
    if (report == NULL || out_size == NULL) {
        return 0;
    }
    memcpy(&sz, report, sizeof(sz));
    if (sz == 0u || sz == (uint32_t)sizeof(*report)) {
        *out_size = sizeof(*report);
        return 1;
    }
    if (sz == (uint32_t)LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE) {
        *out_size = (size_t)LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE;
        return 1;
    }
    return 0;
}

static int unit_face_valid_kind(uint32_t kind)
{
    return kind == (uint32_t)LV_UNIT_FACE_DOMAIN ||
           kind == (uint32_t)LV_UNIT_FACE_ORCHESTRATION ||
           kind == (uint32_t)LV_UNIT_FACE_CONTROL;
}

static int unit_face_valid_visibility(uint32_t visibility)
{
    return visibility == (uint32_t)LV_UNIT_FACE_PUBLIC ||
           visibility == (uint32_t)LV_UNIT_FACE_PRIVATE;
}

static int unit_entry_valid_role(uint32_t role)
{
    return role == (uint32_t)LV_UNIT_ENTRY_ATOMIC ||
           role == (uint32_t)LV_UNIT_ENTRY_ROOT ||
           role == (uint32_t)LV_UNIT_ENTRY_AUX;
}

static int unit_edge_valid_kind(uint32_t kind)
{
    return kind == (uint32_t)LV_UNIT_EDGE_ORCHESTRATES ||
           kind == (uint32_t)LV_UNIT_EDGE_REFERENCES;
}

static int unit_decl_face_index(const lv_unit_declaration *decl,
                                uint32_t face_id)
{
    uint32_t i;
    if (face_id == 0u) {
        return -1;
    }
    for (i = 0u; i < decl->face_count; ++i) {
        if (decl->faces[i].face_id == face_id) {
            return (int)i;
        }
    }
    return -1;
}

static int unit_slot_face_index(const unit_slot *slot, uint32_t face_id)
{
    uint32_t i;
    if (face_id == 0u) {
        return -1;
    }
    for (i = 0u; i < slot->face_count; ++i) {
        if (slot->faces[i].face_id == face_id) {
            return (int)i;
        }
    }
    return -1;
}

static int unit_find_slot(const unit_service *st, const char *unit_id,
                          uint64_t unit_version)
{
    uint32_t i;
    for (i = 0u; i < st->unit_count; ++i) {
        if (st->slots[i].unit_version == unit_version &&
            strcmp(st->slots[i].unit_id, unit_id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int unit_slot_less(const unit_service *st, uint32_t a, uint32_t b)
{
    int c = strcmp(st->slots[a].unit_id, st->slots[b].unit_id);
    if (c != 0) {
        return c < 0;
    }
    return st->slots[a].unit_version < st->slots[b].unit_version;
}

static void unit_order_graph(const unit_service *st, const uint8_t *in_graph,
                             uint32_t *order, uint32_t *out_n)
{
    uint32_t n = st->unit_count;
    uint32_t k = 0u;
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        uint32_t pos;
        if (in_graph[i] == 0u) {
            continue;
        }
        pos = k;
        while (pos > 0u && unit_slot_less(st, i, order[pos - 1u])) {
            order[pos] = order[pos - 1u];
            pos--;
        }
        order[pos] = i;
        k++;
    }
    *out_n = k;
}

/* ----------------------------------------------------------- FNV-1a 64 */

typedef struct unit_fnv {
    uint64_t h;
} unit_fnv;

static void unit_fnv_init(unit_fnv *f)
{
    f->h = UINT64_C(0xcbf29ce484222325);
}

static void unit_fnv_bytes(unit_fnv *f, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t i;
    for (i = 0u; i < len; ++i) {
        f->h ^= (uint64_t)p[i];
        f->h *= UINT64_C(0x100000001b3);
    }
}

static void unit_fnv_u32(unit_fnv *f, uint32_t v)
{
    unsigned char b[4];
    b[0] = (unsigned char)(v & 0xffu);
    b[1] = (unsigned char)((v >> 8) & 0xffu);
    b[2] = (unsigned char)((v >> 16) & 0xffu);
    b[3] = (unsigned char)((v >> 24) & 0xffu);
    unit_fnv_bytes(f, b, 4u);
}

static void unit_fnv_u64(unit_fnv *f, uint64_t v)
{
    unsigned char b[8];
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        b[i] = (unsigned char)((v >> (8u * i)) & 0xffu);
    }
    unit_fnv_bytes(f, b, 8u);
}

static void unit_fnv_str(unit_fnv *f, const char *s)
{
    size_t n = (s != NULL) ? strlen(s) : 0u;
    unit_fnv_u32(f, (uint32_t)n);
    if (n > 0u) {
        unit_fnv_bytes(f, s, n);
    }
}

/* Canonical content hash over the canonical (sorted) view of a slot. */
static uint64_t unit_slot_content_hash(const unit_slot *s)
{
    unit_fnv f;
    uint32_t i;
    unit_fnv_init(&f);
    unit_fnv_bytes(&f, LVMPS_UNIT_CONTENT_MAGIC, 8u);
    unit_fnv_u32(&f, (uint32_t)LVMPS_UNIT_CONTRACT_VERSION);
    unit_fnv_u64(&f, s->realm);
    unit_fnv_str(&f, s->unit_id);
    unit_fnv_u64(&f, s->unit_version);
    unit_fnv_u32(&f, s->face_count);
    for (i = 0u; i < s->face_count; ++i) {
        const lv_unit_face *fc = &s->cfaces[i];
        unit_fnv_u32(&f, fc->face_id);
        unit_fnv_u32(&f, fc->flags);
        unit_fnv_u32(&f, fc->visibility);
        unit_fnv_u32(&f, fc->kind);
        unit_fnv_u64(&f, fc->rule_id);
        unit_fnv_str(&f, fc->name);
        unit_fnv_str(&f, fc->signature);
    }
    unit_fnv_u32(&f, s->entry_count);
    for (i = 0u; i < s->entry_count; ++i) {
        const lv_unit_entry_binding *en = &s->centries[i];
        unit_fnv_u32(&f, en->face_id);
        unit_fnv_u32(&f, en->role);
        unit_fnv_u32(&f, en->flags);
    }
    unit_fnv_u32(&f, s->edge_count);
    for (i = 0u; i < s->edge_count; ++i) {
        const lv_unit_edge *ed = &s->cedges[i];
        unit_fnv_u32(&f, ed->kind);
        unit_fnv_u32(&f, ed->flags);
        unit_fnv_u32(&f, ed->target_face_id);
        unit_fnv_u32(&f, ed->order);
        unit_fnv_str(&f, ed->target_unit_id);
        unit_fnv_u64(&f, ed->target_unit_version);
        unit_fnv_u64(&f, ed->target_content_hash);
    }
    unit_fnv_u64(&f, s->expected_reachable_hash);
    return f.h;
}

/* Exact canonical content equality (guards against FNV collisions). */
static int unit_content_equal(const unit_slot *a, const unit_slot *b)
{
    uint32_t i;
    if (a->realm != b->realm || a->unit_version != b->unit_version ||
        a->expected_reachable_hash != b->expected_reachable_hash ||
        a->face_count != b->face_count || a->entry_count != b->entry_count ||
        a->edge_count != b->edge_count ||
        strcmp(a->unit_id, b->unit_id) != 0) {
        return 0;
    }
    for (i = 0u; i < a->face_count; ++i) {
        const lv_unit_face *x = &a->cfaces[i];
        const lv_unit_face *y = &b->cfaces[i];
        if (x->face_id != y->face_id || x->flags != y->flags ||
            x->visibility != y->visibility || x->kind != y->kind ||
            x->rule_id != y->rule_id || strcmp(x->name, y->name) != 0 ||
            strcmp(x->signature, y->signature) != 0) {
            return 0;
        }
    }
    for (i = 0u; i < a->entry_count; ++i) {
        const lv_unit_entry_binding *x = &a->centries[i];
        const lv_unit_entry_binding *y = &b->centries[i];
        if (x->face_id != y->face_id || x->role != y->role ||
            x->flags != y->flags) {
            return 0;
        }
    }
    for (i = 0u; i < a->edge_count; ++i) {
        const lv_unit_edge *x = &a->cedges[i];
        const lv_unit_edge *y = &b->cedges[i];
        if (x->kind != y->kind || x->flags != y->flags ||
            x->target_face_id != y->target_face_id || x->order != y->order ||
            x->target_unit_version != y->target_unit_version ||
            x->target_content_hash != y->target_content_hash ||
            strcmp(x->target_unit_id, y->target_unit_id) != 0) {
            return 0;
        }
    }
    return 1;
}

/* -------------------------------------------------------- record filling */

static void unit_fill_record(const unit_slot *slot, lv_unit_record *out,
                             uint32_t layer, uint32_t layer_valid,
                             uint64_t reachable_count, uint64_t reachable_hash)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->realm = slot->realm;
    out->unit_id = slot->unit_id;
    out->unit_version = slot->unit_version;
    out->content_hash = slot->content_hash;
    out->face_count = slot->face_count;
    out->entry_count = slot->entry_count;
    out->edge_count = slot->edge_count;
    out->orchestrates_count = slot->orchestrates_count;
    out->reference_count = slot->reference_count;
    out->atomic = slot->atomic;
    out->root_face_id = slot->root_face_id;
    out->layer = layer;
    out->layer_valid = layer_valid;
    out->reserved = 0u;
    out->faces = slot->faces;
    out->entries = slot->entries;
    out->edges = slot->edges;
    out->expected_reachable_hash = slot->expected_reachable_hash;
    out->reachable_count = reachable_count;
    out->reachable_hash = reachable_hash;
}

static void unit_fill_row(const unit_slot *slot, lv_unit_analysis_row *row,
                          uint32_t layer, uint64_t reachable_count,
                          uint64_t reachable_hash)
{
    memset(row, 0, sizeof(*row));
    row->struct_size = (uint32_t)sizeof(*row);
    row->flags = 0u;
    row->unit_id = slot->unit_id;
    row->unit_version = slot->unit_version;
    row->content_hash = slot->content_hash;
    row->face_count = slot->face_count;
    row->entry_count = slot->entry_count;
    row->orchestrates_count = slot->orchestrates_count;
    row->reference_count = slot->reference_count;
    row->atomic = slot->atomic;
    row->root_face_id = slot->root_face_id;
    row->layer = layer;
    row->layer_valid = 1u;
    row->reachable_count = reachable_count;
    row->reachable_hash = reachable_hash;
    row->reserved = 0u;
}

/* ------------------------------------------------- canonical sort helpers */

static int unit_decl_face_less(const lv_unit_declaration *d, uint8_t a,
                               uint8_t b)
{
    return d->faces[a].face_id < d->faces[b].face_id;
}

static int unit_decl_entry_less(const lv_unit_declaration *d, uint8_t a,
                                uint8_t b)
{
    const lv_unit_entry_binding *x = &d->entries[a];
    const lv_unit_entry_binding *y = &d->entries[b];
    if (x->role != y->role) {
        return x->role < y->role;
    }
    return x->face_id < y->face_id;
}

static int unit_decl_edge_less(const lv_unit_declaration *d, uint8_t a,
                               uint8_t b)
{
    const lv_unit_edge *x = &d->edges[a];
    const lv_unit_edge *y = &d->edges[b];
    int c;
    if (x->kind != y->kind) {
        return x->kind < y->kind;
    }
    c = strcmp(x->target_unit_id, y->target_unit_id);
    if (c != 0) {
        return c < 0;
    }
    if (x->target_unit_version != y->target_unit_version) {
        return x->target_unit_version < y->target_unit_version;
    }
    if (x->target_face_id != y->target_face_id) {
        return x->target_face_id < y->target_face_id;
    }
    return x->order < y->order;
}

static void unit_sort_face_idx(const lv_unit_declaration *d, uint8_t *idx,
                               uint32_t n)
{
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < n; ++i) {
        idx[i] = (uint8_t)i;
    }
    for (i = 1u; i < n; ++i) {
        uint8_t v = idx[i];
        j = i;
        while (j > 0u && unit_decl_face_less(d, v, idx[j - 1u])) {
            idx[j] = idx[j - 1u];
            j--;
        }
        idx[j] = v;
    }
}

static void unit_sort_entry_idx(const lv_unit_declaration *d, uint8_t *idx,
                                uint32_t n)
{
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < n; ++i) {
        idx[i] = (uint8_t)i;
    }
    for (i = 1u; i < n; ++i) {
        uint8_t v = idx[i];
        j = i;
        while (j > 0u && unit_decl_entry_less(d, v, idx[j - 1u])) {
            idx[j] = idx[j - 1u];
            j--;
        }
        idx[j] = v;
    }
}

static void unit_sort_edge_idx(const lv_unit_declaration *d, uint8_t *idx,
                               uint32_t n)
{
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < n; ++i) {
        idx[i] = (uint8_t)i;
    }
    for (i = 1u; i < n; ++i) {
        uint8_t v = idx[i];
        j = i;
        while (j > 0u && unit_decl_edge_less(d, v, idx[j - 1u])) {
            idx[j] = idx[j - 1u];
            j--;
        }
        idx[j] = v;
    }
}

/* ----------------------------------------------------- register validation */

static lv_err unit_build_cand(const lv_unit_declaration *decl, unit_cand *cand)
{
    unit_slot *slot = &cand->slot;
    uint32_t i;
    uint32_t pos;
    memset(cand, 0, sizeof(*cand));
    slot->used = 1u;
    slot->realm = decl->realm;
    unit_str_copy(slot->unit_id, sizeof(slot->unit_id), decl->unit_id);
    slot->unit_version = decl->unit_version;
    slot->expected_reachable_hash = decl->expected_reachable_hash;
    slot->face_count = decl->face_count;
    slot->entry_count = decl->entry_count;
    slot->edge_count = decl->edge_count;

    for (i = 0u; i < decl->face_count; ++i) {
        slot->faces[i] = decl->faces[i];
        unit_str_copy(slot->face_names[i], sizeof(slot->face_names[i]),
                      decl->faces[i].name);
        unit_str_copy(slot->face_sigs[i], sizeof(slot->face_sigs[i]),
                      decl->faces[i].signature);
        slot->faces[i].name = slot->face_names[i];
        slot->faces[i].signature = slot->face_sigs[i];
    }
    for (i = 0u; i < decl->entry_count; ++i) {
        slot->entries[i] = decl->entries[i];
    }
    for (i = 0u; i < decl->edge_count; ++i) {
        slot->edges[i] = decl->edges[i];
        unit_str_copy(slot->edge_targets[i], sizeof(slot->edge_targets[i]),
                      decl->edges[i].target_unit_id);
        slot->edges[i].target_unit_id = slot->edge_targets[i];
    }

    unit_sort_face_idx(decl, cand->face_map, decl->face_count);
    for (pos = 0u; pos < decl->face_count; ++pos) {
        uint8_t o = cand->face_map[pos];
        slot->cfaces[pos] = slot->faces[o];
    }
    unit_sort_entry_idx(decl, cand->entry_map, decl->entry_count);
    for (pos = 0u; pos < decl->entry_count; ++pos) {
        uint8_t o = cand->entry_map[pos];
        slot->centries[pos] = slot->entries[o];
    }
    unit_sort_edge_idx(decl, cand->edge_map, decl->edge_count);
    for (pos = 0u; pos < decl->edge_count; ++pos) {
        uint8_t o = cand->edge_map[pos];
        slot->cedges[pos] = slot->edges[o];
    }
    slot->content_hash = unit_slot_content_hash(slot);
    return LV_OK;
}

static lv_err unit_validate_decl(unit_service *st,
                                 const lv_unit_declaration *decl,
                                 unit_cand *cand, lv_diag *diag)
{
    uint32_t i;
    uint32_t j;
    uint32_t face_count;
    uint32_t entry_count;
    uint32_t edge_count;
    uint32_t root_count = 0u;
    uint32_t atomic_count = 0u;
    uint32_t orch_edges = 0u;
    uint32_t ref_edges = 0u;
    const lv_unit_entry_binding *root_entry = NULL;
    const lv_unit_entry_binding *atomic_entry = NULL;
    uint32_t atomic_flag = 0u;
    uint32_t root_face_id = 0u;
    uint32_t root_face_idx;
    uint32_t atomic_face_idx;
    int flow;

    /* ---- top-level args and raw record shapes (E_INTERNAL/unit.args) ---- */
    if (decl->struct_size != (uint32_t)sizeof(*decl) || decl->flags != 0u ||
        decl->reserved != 0u || decl->reserved2 != 0u) {
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    if (!unit_id_ok(decl->unit_id) || decl->unit_version == 0u ||
        decl->realm == 0u) {
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    face_count = decl->face_count;
    entry_count = decl->entry_count;
    edge_count = decl->edge_count;
    if (face_count < 1u || face_count > LVMPS_UNIT_FACE_MAX ||
        entry_count < 1u || entry_count > LVMPS_UNIT_ENTRY_MAX ||
        edge_count > LVMPS_UNIT_EDGE_MAX) {
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    if (decl->faces == NULL || decl->entries == NULL ||
        (edge_count > 0u && decl->edges == NULL)) {
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    for (i = 0u; i < face_count; ++i) {
        const lv_unit_face *f = &decl->faces[i];
        if (f->struct_size != (uint32_t)sizeof(*f) ||
            (f->flags & LV_UNIT_FACE_FLAG_RESERVED_MASK) != 0u ||
            f->reserved != 0u || f->face_id == 0u ||
            !unit_name_ok(f->name, (size_t)LVMPS_UNIT_NAME_MAX) ||
            !unit_name_ok(f->signature, (size_t)LVMPS_UNIT_SIGNATURE_MAX)) {
            return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
        }
    }
    for (i = 0u; i < entry_count; ++i) {
        const lv_unit_entry_binding *en = &decl->entries[i];
        if (en->struct_size != (uint32_t)sizeof(*en) || en->flags != 0u ||
            en->face_id == 0u) {
            return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
        }
    }
    for (i = 0u; i < edge_count; ++i) {
        const lv_unit_edge *ed = &decl->edges[i];
        if (ed->struct_size != (uint32_t)sizeof(*ed) || ed->flags != 0u ||
            ed->reserved != 0u || !unit_id_ok(ed->target_unit_id) ||
            ed->target_unit_version == 0u || ed->target_face_id == 0u) {
            return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
        }
    }

    /* ---- faces: semantics (E_TYPE_MISMATCH/unit.face|unit.rule) -------- */
    for (i = 0u; i < face_count; ++i) {
        const lv_unit_face *f = &decl->faces[i];
        for (j = 0u; j < i; ++j) {
            const lv_unit_face *g = &decl->faces[j];
            if (f->face_id == g->face_id) {
                return unit_fail(st, diag, UNIT_REJECT_FACE, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_UNIT_FACE);
            }
            if (strcmp(f->name, g->name) == 0) {
                return unit_fail(st, diag, UNIT_REJECT_FACE, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_UNIT_FACE);
            }
            if (strcmp(f->signature, g->signature) == 0) {
                return unit_fail(st, diag, UNIT_REJECT_FACE, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_UNIT_FACE);
            }
        }
        if (!unit_face_valid_visibility(f->visibility) ||
            !unit_face_valid_kind(f->kind)) {
            return unit_fail(st, diag, UNIT_REJECT_FACE, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_FACE);
        }
        if (f->kind == (uint32_t)LV_UNIT_FACE_DOMAIN) {
            if (f->rule_id == 0u) {
                return unit_fail(st, diag, UNIT_REJECT_RULE, LV_E_TYPE_MISMATCH,
                                 LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_UNIT_RULE);
            }
            for (j = 0u; j < i; ++j) {
                const lv_unit_face *g = &decl->faces[j];
                if (g->kind == (uint32_t)LV_UNIT_FACE_DOMAIN &&
                    g->rule_id == f->rule_id) {
                    return unit_fail(st, diag, UNIT_REJECT_RULE,
                                     LV_E_TYPE_MISMATCH,
                                     LV_REASON_TYPE_MISMATCH,
                                     LVMPS_DETAIL_UNIT_RULE);
                }
            }
        } else if (f->rule_id != 0u) {
            return unit_fail(st, diag, UNIT_REJECT_RULE, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_RULE);
        }
    }

    /* ---- entries: structural validity (role, face existence) ----------- */
    for (i = 0u; i < entry_count; ++i) {
        const lv_unit_entry_binding *en = &decl->entries[i];
        if (!unit_entry_valid_role(en->role)) {
            return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_ENTRY);
        }
        if (unit_decl_face_index(decl, en->face_id) < 0) {
            return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_ENTRY);
        }
    }

    /* ---- edges: semantics (E_TYPE_MISMATCH/unit.edge|unit.edge_order,
     *      E_OUT_OF_SCOPE/unit.cycle for a self reference) --------------- */
    for (i = 0u; i < edge_count; ++i) {
        const lv_unit_edge *ed = &decl->edges[i];
        if (!unit_edge_valid_kind(ed->kind)) {
            return unit_fail(st, diag, UNIT_REJECT_TARGET, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, LVMPS_DETAIL_UNIT_EDGE);
        }
        if (ed->kind == (uint32_t)LV_UNIT_EDGE_ORCHESTRATES) {
            if (ed->order == 0u) {
                return unit_fail(st, diag, UNIT_REJECT_TARGET,
                                 LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_UNIT_EDGE_ORDER);
            }
            for (j = 0u; j < i; ++j) {
                const lv_unit_edge *od = &decl->edges[j];
                if (od->kind == (uint32_t)LV_UNIT_EDGE_ORCHESTRATES &&
                    od->order == ed->order) {
                    return unit_fail(st, diag, UNIT_REJECT_TARGET,
                                     LV_E_TYPE_MISMATCH,
                                     LV_REASON_TYPE_MISMATCH,
                                     LVMPS_DETAIL_UNIT_EDGE_ORDER);
                }
            }
        } else if (ed->order != 0u) {
            return unit_fail(st, diag, UNIT_REJECT_TARGET, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH,
                             LVMPS_DETAIL_UNIT_EDGE_ORDER);
        }
        if (strcmp(ed->target_unit_id, decl->unit_id) == 0 &&
            ed->target_unit_version == decl->unit_version) {
            return unit_fail(st, diag, UNIT_REJECT_CYCLE, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_CYCLE);
        }
        for (j = 0u; j < i; ++j) {
            const lv_unit_edge *od = &decl->edges[j];
            if (od->kind == ed->kind &&
                od->target_unit_version == ed->target_unit_version &&
                od->target_face_id == ed->target_face_id &&
                strcmp(od->target_unit_id, ed->target_unit_id) == 0) {
                return unit_fail(st, diag, UNIT_REJECT_TARGET,
                                 LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_UNIT_EDGE);
            }
        }
    }

    /* ---- entries: role / root / atomic structure ----------------------- */
    for (i = 0u; i < edge_count; ++i) {
        if (decl->edges[i].kind == (uint32_t)LV_UNIT_EDGE_ORCHESTRATES) {
            orch_edges++;
        } else {
            ref_edges++;
        }
    }
    for (i = 0u; i < entry_count; ++i) {
        const lv_unit_entry_binding *en = &decl->entries[i];
        if (en->role == (uint32_t)LV_UNIT_ENTRY_ROOT) {
            if (root_entry == NULL) {
                root_entry = en;
            }
            root_count++;
        } else if (en->role == (uint32_t)LV_UNIT_ENTRY_ATOMIC) {
            if (atomic_entry == NULL) {
                atomic_entry = en;
            }
            atomic_count++;
        }
    }
    /* AUX bindings must target PUBLIC CONTROL faces. This is validated
     * before the root/atomic structure classification so a malformed AUX
     * binding is the first reported violation regardless of whether the unit
     * also lacks a ROOT or ATOMIC entry. */
    for (i = 0u; i < entry_count; ++i) {
        const lv_unit_entry_binding *en = &decl->entries[i];
        int fidx;
        if (en->role != (uint32_t)LV_UNIT_ENTRY_AUX) {
            continue;
        }
        fidx = unit_decl_face_index(decl, en->face_id);
        if (decl->faces[fidx].kind != (uint32_t)LV_UNIT_FACE_CONTROL ||
            decl->faces[fidx].visibility != (uint32_t)LV_UNIT_FACE_PUBLIC) {
            return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_ENTRY);
        }
    }
    flow = (root_count > 0u || orch_edges > 0u) ? 1 : 0;
    if (root_count > 1u) {
        return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_OUT_OF_SCOPE,
                         LV_REASON_OUT_OF_SCOPE,
                         LVMPS_DETAIL_UNIT_ROOT_DUPLICATE);
    }
    if (flow != 0) {
        if (root_count == 0u) {
            return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE,
                             LVMPS_DETAIL_UNIT_ROOT_MISSING);
        }
        root_face_idx = (uint32_t)unit_decl_face_index(decl,
                                                       root_entry->face_id);
        if (decl->faces[root_face_idx].kind !=
            (uint32_t)LV_UNIT_FACE_ORCHESTRATION) {
            return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE,
                             LVMPS_DETAIL_UNIT_ROOT_DOMAIN);
        }
        if (decl->faces[root_face_idx].visibility !=
            (uint32_t)LV_UNIT_FACE_PUBLIC) {
            return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_ENTRY);
        }
        if (orch_edges == 0u) {
            return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE,
                             LVMPS_DETAIL_UNIT_ROOT_EMPTY);
        }
        if (atomic_count > 0u) {
            return unit_fail(st, diag, UNIT_REJECT_ATOMIC, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE,
                             LVMPS_DETAIL_UNIT_ATOMIC_ENTRY);
        }
        for (i = 0u; i < face_count; ++i) {
            if (decl->faces[i].kind ==
                    (uint32_t)LV_UNIT_FACE_ORCHESTRATION &&
                decl->faces[i].face_id !=
                    decl->faces[root_face_idx].face_id) {
                return unit_fail(st, diag, UNIT_REJECT_ROOT,
                                 LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                 LVMPS_DETAIL_UNIT_ENTRY);
            }
        }
        atomic_flag = 0u;
        root_face_id = decl->faces[root_face_idx].face_id;
    } else {
        if (atomic_count != 1u) {
            return unit_fail(st, diag, UNIT_REJECT_ATOMIC, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE,
                             LVMPS_DETAIL_UNIT_ATOMIC_ENTRY);
        }
        atomic_face_idx = (uint32_t)unit_decl_face_index(decl,
                                                         atomic_entry->face_id);
        if (decl->faces[atomic_face_idx].kind !=
            (uint32_t)LV_UNIT_FACE_DOMAIN) {
            return unit_fail(st, diag, UNIT_REJECT_ATOMIC, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE,
                             LVMPS_DETAIL_UNIT_ATOMIC_ENTRY);
        }
        if (decl->faces[atomic_face_idx].visibility !=
            (uint32_t)LV_UNIT_FACE_PUBLIC) {
            return unit_fail(st, diag, UNIT_REJECT_ROOT, LV_E_OUT_OF_SCOPE,
                             LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_ENTRY);
        }
        for (i = 0u; i < face_count; ++i) {
            if (decl->faces[i].kind ==
                (uint32_t)LV_UNIT_FACE_ORCHESTRATION) {
                return unit_fail(st, diag, UNIT_REJECT_ROOT,
                                 LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                 LVMPS_DETAIL_UNIT_ENTRY);
            }
        }
        atomic_flag = 1u;
        root_face_id = 0u;
    }
    /* Duplicate binding of one face (same-role duplicates were classified as
     * root_duplicate / atomic_entry above; mixed-role or AUX duplicates are
     * invalid entry bindings). */
    for (i = 0u; i < entry_count; ++i) {
        for (j = 0u; j < i; ++j) {
            if (decl->entries[i].face_id == decl->entries[j].face_id) {
                return unit_fail(st, diag, UNIT_REJECT_ROOT,
                                 LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                 LVMPS_DETAIL_UNIT_ENTRY);
            }
        }
    }

    /* ---- canonicalise -------------------------------------------------- */
    (void)unit_build_cand(decl, cand);
    cand->slot.orchestrates_count = orch_edges;
    cand->slot.reference_count = ref_edges;
    cand->slot.atomic = atomic_flag;
    cand->slot.root_face_id = root_face_id;
    return LV_OK;
}

static lv_err unit_register_locked(unit_service *st,
                                   const lv_unit_declaration *decl,
                                   lv_unit_record *out, lv_diag *diag)
{
    unit_cand cand;
    unit_slot *slot;
    uint32_t i;
    uint32_t pos;
    int existing;
    lv_err err;
    int realm_seen = 0;

    if (decl == NULL || out == NULL) {
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    if (!unit_out_size_ok(out, sizeof(*out))) {
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);

    err = unit_validate_decl(st, decl, &cand, diag);
    if (err != LV_OK) {
        return err;
    }

    existing = unit_find_slot(st, decl->unit_id, decl->unit_version);
    if (existing >= 0) {
        if (unit_content_equal(&st->slots[existing], &cand.slot)) {
            st->registrations++;
            unit_fill_record(&st->slots[existing], out, 0u, 0u, 0u, 0u);
            return LV_OK;
        }
        return unit_fail(st, diag, UNIT_REJECT_DUPLICATE, LV_E_TYPE_MISMATCH,
                         LV_REASON_VERSION_MISMATCH,
                         LVMPS_DETAIL_UNIT_DUPLICATE);
    }
    if (st->unit_count >= st->max_units) {
        return unit_fail(st, diag, UNIT_REJECT_CAPACITY, LV_E_POOL_FULL,
                         LV_REASON_CAPACITY, LVMPS_DETAIL_UNIT_CAPACITY);
    }

    slot = &st->slots[st->unit_count];
    *slot = cand.slot;
    for (i = 0u; i < slot->face_count; ++i) {
        slot->faces[i].name = slot->face_names[i];
        slot->faces[i].signature = slot->face_sigs[i];
    }
    for (i = 0u; i < slot->edge_count; ++i) {
        slot->edges[i].target_unit_id = slot->edge_targets[i];
    }
    for (pos = 0u; pos < slot->face_count; ++pos) {
        uint8_t o = cand.face_map[pos];
        slot->cfaces[pos].name = slot->face_names[o];
        slot->cfaces[pos].signature = slot->face_sigs[o];
    }
    for (pos = 0u; pos < slot->edge_count; ++pos) {
        uint8_t o = cand.edge_map[pos];
        slot->cedges[pos].target_unit_id = slot->edge_targets[o];
    }
    for (i = 0u; i < st->unit_count; ++i) {
        if (st->slots[i].realm == slot->realm) {
            realm_seen = 1;
            break;
        }
    }
    st->unit_count++;
    if (realm_seen == 0) {
        st->realm_count++;
    }
    if (slot->atomic != 0u) {
        st->atomic_units++;
    } else {
        st->flow_units++;
    }
    st->registrations++;
    unit_fill_record(slot, out, 0u, 0u, 0u, 0u);
    return LV_OK;
}

static lv_err unit_op_configure(void *ctx, const lv_unit_config *cfg,
                                lv_diag *diag)
{
    unit_service *st = (unit_service *)ctx;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || st->magic != UNIT_MAGIC) {
        unit_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        unit_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (st->configured != 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_not_ready_fail(st, diag);
    }
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u || cfg->arena == NULL ||
        cfg->max_units > LVMPS_UNIT_MAX_UNITS) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    st->arena = cfg->arena;
    st->faults = cfg->faults;
    st->max_units = (cfg->max_units == 0u) ? LVMPS_UNIT_MAX_UNITS
                                           : cfg->max_units;
    st->configured = 1u;
    (void)pthread_mutex_unlock(&st->lock);
    unit_diag_set(diag, LV_OK, LV_REASON_NONE, NULL);
    return LV_OK;
}

static lv_err unit_op_register(void *ctx, const lv_unit_declaration *decl,
                               lv_unit_record *out, lv_diag *diag)
{
    unit_service *st = (unit_service *)ctx;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || st->magic != UNIT_MAGIC) {
        unit_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        unit_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (st->configured == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_not_ready_fail(st, diag);
    }
    err = unit_register_locked(st, decl, out, diag);
    (void)pthread_mutex_unlock(&st->lock);
    if (err == LV_OK) {
        unit_diag_set(diag, LV_OK, LV_REASON_NONE, NULL);
    }
    return err;
}

/* ------------------------------------------------------- analysis engine */

typedef struct unit_analysis_fail {
    lv_err err;
    lv_reason reason;
    const char *detail;
    uint32_t unit_slot;
    uint32_t face_id;
    uint32_t edge_index;
    uint64_t cycle_count;
    uint32_t graph_units;
    uint64_t edge_total;
    /* M10 WP-13: first detected cycle chain (borrowed service-owned ids). */
    const char *cycle_chain[LVMPS_UNIT_CYCLE_CHAIN_MAX];
    uint32_t cycle_chain_len;
    uint32_t cycle_chain_truncated;
} unit_analysis_fail;

static lv_err unit_core_fail(unit_service *st, lv_diag *diag,
                             unit_analysis_fail *fail, int kind, lv_err err,
                             lv_reason reason, const char *detail,
                             uint32_t failed_slot, uint32_t face_id,
                             uint32_t edge_index, uint64_t cycle_count,
                             uint32_t graph_units, uint64_t edge_total)
{
    if (fail != NULL) {
        memset(fail, 0, sizeof(*fail));
        fail->err = err;
        fail->reason = reason;
        fail->detail = detail;
        fail->unit_slot = failed_slot;
        fail->face_id = face_id;
        fail->edge_index = edge_index;
        fail->cycle_count = cycle_count;
        fail->graph_units = graph_units;
        fail->edge_total = edge_total;
    }
    return unit_fail(st, diag, kind, err, reason, detail);
}

typedef struct unit_dfs_ctx {
    const unit_service *st;
    const uint16_t (*targets)[LVMPS_UNIT_EDGE_MAX];
    uint8_t *color;
    uint64_t cycle_count;
    uint32_t first_slot;
    uint32_t first_edge;
    uint32_t first_face;
    int have_first;
    /* M10 WP-13: current DFS path and bounded first-cycle chain. */
    uint32_t stack[LVMPS_UNIT_MAX_UNITS];
    uint32_t sp;
    const char *chain[LVMPS_UNIT_CYCLE_CHAIN_MAX];
    uint32_t chain_len;
    uint32_t chain_truncated;
} unit_dfs_ctx;

/* Record the first detected cycle as the gray-ancestor path t -> ... -> u
 * followed by the closing t (closing vertex repeated at the end). Only the
 * first LVMPS_UNIT_CYCLE_CHAIN_MAX ids are stored; longer cycles set
 * chain_truncated and remain fail-closed. */
static void unit_dfs_record_cycle(unit_dfs_ctx *c, uint32_t u, uint32_t t)
{
    uint32_t j;
    uint32_t k;
    uint32_t n = 0u;
    uint32_t total;

    for (j = 0u; j < c->sp; ++j) {
        if (c->stack[j] == t) {
            break;
        }
    }
    if (j >= c->sp) {
        /* Defensive: t is not on the active path (cannot happen with color
         * invariants). Still emit the closing edge and fail closed. */
        c->chain[n++] = c->st->slots[u].unit_id;
        c->chain[n++] = c->st->slots[t].unit_id;
        c->chain_len = n;
        c->chain_truncated = 1u;
        return;
    }
    total = (c->sp - j) + 1u;
    for (k = j; k < c->sp; ++k) {
        if (n < LVMPS_UNIT_CYCLE_CHAIN_MAX) {
            c->chain[n++] = c->st->slots[c->stack[k]].unit_id;
        }
    }
    if (n < LVMPS_UNIT_CYCLE_CHAIN_MAX) {
        c->chain[n++] = c->st->slots[t].unit_id;
    }
    c->chain_len = n;
    c->chain_truncated = (total > n) ? 1u : 0u;
}

static void unit_dfs_visit(unit_dfs_ctx *c, uint32_t u)
{
    const unit_slot *slot = &c->st->slots[u];
    uint32_t e;
    c->stack[c->sp] = u;
    c->sp++;
    c->color[u] = 1u;
    for (e = 0u; e < slot->edge_count; ++e) {
        uint32_t t = (uint32_t)c->targets[u][e];
        if (c->color[t] == 0u) {
            unit_dfs_visit(c, t);
        } else if (c->color[t] == 1u) {
            c->cycle_count++;
            if (c->have_first == 0) {
                c->have_first = 1;
                c->first_slot = u;
                c->first_edge = e;
                c->first_face = slot->edges[e].target_face_id;
                unit_dfs_record_cycle(c, u, t);
            }
        }
    }
    c->sp--;
    c->color[u] = 2u;
}

static uint32_t unit_layer_visit(const unit_service *st,
                                 const uint16_t (*targets)[LVMPS_UNIT_EDGE_MAX],
                                 uint32_t u, uint32_t *layer, uint8_t *state)
{
    const unit_slot *slot = &st->slots[u];
    uint32_t e;
    uint32_t best = 0u;
    int any = 0;
    if (state[u] == 2u) {
        return layer[u];
    }
    if (state[u] == 1u) {
        return 0u; /* unreachable: cycles are rejected before layer work */
    }
    state[u] = 1u;
    for (e = 0u; e < slot->edge_count; ++e) {
        uint32_t t = (uint32_t)targets[u][e];
        uint32_t l = unit_layer_visit(st, targets, t, layer, state);
        if (any == 0 || l > best) {
            best = l;
            any = 1;
        }
    }
    layer[u] = (any != 0) ? (best + 1u) : 0u;
    state[u] = 2u;
    return layer[u];
}

/* Shared graph analysis used by get_unit and analyze_units. On success fills
 * out_order[0..*out_order_n) with the analyzed graph (sorted by unit_id,
 * unit_version), per-slot layer/reachable arrays, and graph summary values.
 * On failure fills fail and returns the first violation; reject statistics and
 * diag are set here. */
static lv_err unit_analyze_core(unit_service *st, const uint32_t *selected,
                                uint32_t selected_count, uint32_t *out_order,
                                uint32_t *out_order_n, uint32_t *out_layer,
                                uint64_t *out_rcount, uint64_t *out_rhash,
                                uint32_t *out_max_layer,
                                uint64_t *out_max_reachable,
                                uint64_t *out_edge_total,
                                unit_analysis_fail *fail, lv_diag *diag)
{
    uint8_t in_graph[LVMPS_UNIT_MAX_UNITS];
    uint8_t processed[LVMPS_UNIT_MAX_UNITS];
    uint8_t color[LVMPS_UNIT_MAX_UNITS];
    uint8_t lstate[LVMPS_UNIT_MAX_UNITS];
    uint16_t targets[LVMPS_UNIT_MAX_UNITS][LVMPS_UNIT_EDGE_MAX];
    uint32_t order[LVMPS_UNIT_MAX_UNITS];
    uint32_t layer[LVMPS_UNIT_MAX_UNITS];
    uint32_t graph_n = 0u;
    uint32_t order_n = 0u;
    uint32_t i;
    uint32_t k;
    uint32_t e;
    uint64_t edge_total = 0u;
    lv_err err;

    memset(fail, 0, sizeof(*fail));
    fail->unit_slot = UNIT_NO_SLOT;
    memset(in_graph, 0, sizeof(in_graph));
    memset(processed, 0, sizeof(processed));
    memset(color, 0, sizeof(color));
    memset(lstate, 0, sizeof(lstate));
    memset(targets, 0xff, sizeof(targets));
    memset(layer, 0, sizeof(layer));

    for (i = 0u; i < selected_count; ++i) {
        uint32_t s = selected[i];
        if (in_graph[s] == 0u) {
            in_graph[s] = 1u;
            graph_n++;
        }
    }

    /* ---- target resolution / edge checks in sorted unit order ---------- */
    for (;;) {
        int pick = -1;
        for (i = 0u; i < st->unit_count; ++i) {
            if (in_graph[i] != 0u && processed[i] == 0u) {
                if (pick < 0 || unit_slot_less(st, i, (uint32_t)pick)) {
                    pick = (int)i;
                }
            }
        }
        if (pick < 0) {
            break;
        }
        processed[pick] = 1u;
        {
            const unit_slot *slot = &st->slots[pick];
            for (e = 0u; e < slot->edge_count; ++e) {
                const lv_unit_edge *ed = &slot->edges[e];
                int t = unit_find_slot(st, ed->target_unit_id,
                                       ed->target_unit_version);
                const unit_slot *tslot;
                int tf;
                if (t < 0) {
                    return unit_core_fail(st, diag, fail, UNIT_REJECT_TARGET,
                                          LV_E_NOT_READY, LV_REASON_NOT_READY,
                                          LVMPS_DETAIL_UNIT_UNKNOWN_TARGET,
                                          (uint32_t)pick, ed->target_face_id,
                                          e, 0u, graph_n, 0u);
                }
                targets[pick][e] = (uint16_t)t;
                tslot = &st->slots[t];
                if (tslot->realm != slot->realm) {
                    return unit_core_fail(st, diag, fail, UNIT_REJECT_TARGET,
                                          LV_E_OUT_OF_SCOPE,
                                          LV_REASON_OUT_OF_SCOPE,
                                          LVMPS_DETAIL_UNIT_EDGE,
                                          (uint32_t)pick, ed->target_face_id,
                                          e, 0u, graph_n, 0u);
                }
                if (ed->target_content_hash != 0u &&
                    ed->target_content_hash != tslot->content_hash) {
                    return unit_core_fail(st, diag, fail, UNIT_REJECT_TARGET,
                                          LV_E_TYPE_MISMATCH,
                                          LV_REASON_TYPE_MISMATCH,
                                          LVMPS_DETAIL_UNIT_EDGE,
                                          (uint32_t)pick, ed->target_face_id,
                                          e, 0u, graph_n, 0u);
                }
                tf = unit_slot_face_index(tslot, ed->target_face_id);
                if (tf < 0) {
                    return unit_core_fail(st, diag, fail, UNIT_REJECT_FACE,
                                          LV_E_OUT_OF_SCOPE,
                                          LV_REASON_OUT_OF_SCOPE,
                                          LVMPS_DETAIL_UNIT_FACE,
                                          (uint32_t)pick, ed->target_face_id,
                                          e, 0u, graph_n, 0u);
                }
                if (tslot->faces[tf].visibility !=
                    (uint32_t)LV_UNIT_FACE_PUBLIC) {
                    return unit_core_fail(st, diag, fail, UNIT_REJECT_FACE,
                                          LV_E_OUT_OF_SCOPE,
                                          LV_REASON_OUT_OF_SCOPE,
                                          LVMPS_DETAIL_UNIT_PRIVATE_FACE,
                                          (uint32_t)pick, ed->target_face_id,
                                          e, 0u, graph_n, 0u);
                }
                if (tslot->faces[tf].kind ==
                    (uint32_t)LV_UNIT_FACE_CONTROL) {
                    return unit_core_fail(st, diag, fail, UNIT_REJECT_FACE,
                                          LV_E_OUT_OF_SCOPE,
                                          LV_REASON_OUT_OF_SCOPE,
                                          LVMPS_DETAIL_UNIT_FACE_KIND,
                                          (uint32_t)pick, ed->target_face_id,
                                          e, 0u, graph_n, 0u);
                }
                if (in_graph[t] == 0u) {
                    in_graph[t] = 1u;
                    graph_n++;
                }
            }
        }
    }

    unit_order_graph(st, in_graph, order, &order_n);
    for (k = 0u; k < order_n; ++k) {
        edge_total += (uint64_t)st->slots[order[k]].edge_count;
    }

    /* ---- direct orchestrated steps must not repeat a non-zero rule_id --- */
    for (k = 0u; k < order_n; ++k) {
        uint32_t u = order[k];
        const unit_slot *slot = &st->slots[u];
        uint64_t seen[LVMPS_UNIT_EDGE_MAX];
        uint32_t seen_n = 0u;
        for (e = 0u; e < slot->edge_count; ++e) {
            const lv_unit_edge *ed = &slot->edges[e];
            uint32_t t;
            const unit_slot *tslot;
            int tf;
            uint64_t rule;
            uint32_t s;
            if (ed->kind != (uint32_t)LV_UNIT_EDGE_ORCHESTRATES) {
                continue;
            }
            t = (uint32_t)targets[u][e];
            tslot = &st->slots[t];
            tf = unit_slot_face_index(tslot, ed->target_face_id);
            rule = tslot->faces[tf].rule_id;
            if (rule == 0u) {
                continue;
            }
            for (s = 0u; s < seen_n; ++s) {
                if (seen[s] == rule) {
                    return unit_core_fail(st, diag, fail, UNIT_REJECT_RULE,
                                          LV_E_TYPE_MISMATCH,
                                          LV_REASON_TYPE_MISMATCH,
                                          LVMPS_DETAIL_UNIT_RULE, u,
                                          ed->target_face_id, e, 0u, graph_n,
                                          edge_total);
                }
            }
            seen[seen_n] = rule;
            seen_n++;
        }
    }

    /* ---- cross-unit cycle detection (before any layer/reachable work) --- */
    {
        unit_dfs_ctx dctx;
        memset(&dctx, 0, sizeof(dctx));
        dctx.st = st;
        dctx.targets = targets;
        dctx.color = color;
        for (k = 0u; k < order_n; ++k) {
            uint32_t u = order[k];
            if (color[u] == 0u) {
                unit_dfs_visit(&dctx, u);
            }
        }
        if (dctx.cycle_count > 0u) {
            lv_err cyc_err = unit_core_fail(
                st, diag, fail, UNIT_REJECT_CYCLE, LV_E_OUT_OF_SCOPE,
                LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_UNIT_CYCLE,
                dctx.first_slot, dctx.first_face, dctx.first_edge,
                dctx.cycle_count, graph_n, edge_total);
            if (fail != NULL) {
                uint32_t ci;
                fail->cycle_chain_len = dctx.chain_len;
                fail->cycle_chain_truncated = dctx.chain_truncated;
                for (ci = 0u; ci < dctx.chain_len; ++ci) {
                    fail->cycle_chain[ci] = dctx.chain[ci];
                }
            }
            return cyc_err;
        }
    }

    /* ---- reachable sets and expected_reachable_hash --------------------- */
    for (k = 0u; k < order_n; ++k) {
        uint32_t u = order[k];
        uint64_t reach[4] = {0u, 0u, 0u, 0u};
        uint32_t stack[LVMPS_UNIT_MAX_UNITS];
        uint32_t sp = 0u;
        const unit_slot *slot = &st->slots[u];
        unit_fnv f;
        uint64_t count = 0u;
        for (e = 0u; e < slot->edge_count; ++e) {
            uint32_t t = (uint32_t)targets[u][e];
            uint64_t bit = UINT64_C(1) << (t & 63u);
            if ((reach[t >> 6] & bit) == 0u) {
                reach[t >> 6] |= bit;
                stack[sp] = t;
                sp++;
            }
        }
        while (sp > 0u) {
            uint32_t x;
            const unit_slot *xslot;
            sp--;
            x = stack[sp];
            xslot = &st->slots[x];
            for (e = 0u; e < xslot->edge_count; ++e) {
                uint32_t t = (uint32_t)targets[x][e];
                uint64_t bit = UINT64_C(1) << (t & 63u);
                if ((reach[t >> 6] & bit) == 0u) {
                    reach[t >> 6] |= bit;
                    stack[sp] = t;
                    sp++;
                }
            }
        }
        reach[u >> 6] &= ~(UINT64_C(1) << (u & 63u));
        unit_fnv_init(&f);
        for (i = 0u; i < order_n; ++i) {
            uint32_t j = order[i];
            if ((reach[j >> 6] & (UINT64_C(1) << (j & 63u))) != 0u) {
                const unit_slot *rslot = &st->slots[j];
                count++;
                unit_fnv_str(&f, rslot->unit_id);
                unit_fnv_u64(&f, rslot->unit_version);
                unit_fnv_u64(&f, rslot->content_hash);
            }
        }
        out_rcount[u] = count;
        out_rhash[u] = f.h;
    }
    for (k = 0u; k < order_n; ++k) {
        uint32_t u = order[k];
        const unit_slot *slot = &st->slots[u];
        if (slot->expected_reachable_hash != 0u &&
            slot->expected_reachable_hash != out_rhash[u]) {
            return unit_core_fail(st, diag, fail, UNIT_REJECT_REACHABLE,
                                  LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                  LVMPS_DETAIL_UNIT_REACHABLE, u, 0u, 0u, 0u,
                                  graph_n, edge_total);
        }
    }

    /* ---- layer computation and depth bound ------------------------------ */
    for (k = 0u; k < order_n; ++k) {
        uint32_t u = order[k];
        if (lstate[u] == 0u) {
            (void)unit_layer_visit(st, targets, u, layer, lstate);
        }
    }
    {
        uint32_t max_layer = 0u;
        uint64_t max_reach = 0u;
        for (k = 0u; k < order_n; ++k) {
            uint32_t u = order[k];
            if (layer[u] > LVMPS_UNIT_MAX_LAYER) {
                return unit_core_fail(st, diag, fail, UNIT_REJECT_DEPTH,
                                      LV_E_DEPTH_EXCEEDED,
                                      LV_REASON_DEPTH_EXCEEDED,
                                      LVMPS_DETAIL_UNIT_DEPTH, u, 0u, 0u, 0u,
                                      graph_n, edge_total);
            }
            if (layer[u] > max_layer) {
                max_layer = layer[u];
            }
            if (out_rcount[u] > max_reach) {
                max_reach = out_rcount[u];
            }
        }
        for (k = 0u; k < order_n; ++k) {
            uint32_t u = order[k];
            out_layer[u] = layer[u];
        }
        *out_max_layer = max_layer;
        *out_max_reachable = max_reach;
        *out_edge_total = edge_total;
    }
    *out_order_n = order_n;
    for (k = 0u; k < order_n; ++k) {
        out_order[k] = order[k];
    }
    (void)err;
    return LV_OK;
}

static lv_err unit_op_get(void *ctx, const lv_unit_key *key,
                          lv_unit_record *out, lv_diag *diag)
{
    unit_service *st = (unit_service *)ctx;
    uint32_t selected[1];
    uint32_t order[LVMPS_UNIT_MAX_UNITS];
    uint32_t order_n = 0u;
    uint32_t layer_arr[LVMPS_UNIT_MAX_UNITS];
    uint64_t rcount_arr[LVMPS_UNIT_MAX_UNITS];
    uint64_t rhash_arr[LVMPS_UNIT_MAX_UNITS];
    uint32_t max_layer = 0u;
    uint64_t max_reach = 0u;
    uint64_t edge_total = 0u;
    unit_analysis_fail fail;
    lv_diag local_diag;
    lv_diag *d = (diag != NULL) ? diag : &local_diag;
    lv_err err;
    int idx;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || st->magic != UNIT_MAGIC) {
        unit_diag_set(d, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        unit_diag_set(d, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (st->configured == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_not_ready_fail(st, d);
    }
    if (key == NULL || out == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_args_fail(st, d, LVMPS_DETAIL_UNIT_ARGS);
    }
    if (!unit_out_size_ok(out, sizeof(*out))) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_args_fail(st, d, LVMPS_DETAIL_UNIT_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (key->struct_size != (uint32_t)sizeof(*key) || key->flags != 0u ||
        !unit_id_ok(key->unit_id) || key->unit_version == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_args_fail(st, d, LVMPS_DETAIL_UNIT_ARGS);
    }
    idx = unit_find_slot(st, key->unit_id, key->unit_version);
    if (idx < 0) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_fail(st, d, UNIT_REJECT_NONE, LV_E_OUT_OF_SCOPE,
                         LV_REASON_MISSING_COVERAGE, LVMPS_DETAIL_UNIT_UNKNOWN);
    }
    selected[0] = (uint32_t)idx;
    memset(&fail, 0, sizeof(fail));
    fail.unit_slot = UNIT_NO_SLOT;
    err = unit_analyze_core(st, selected, 1u, order, &order_n, layer_arr,
                            rcount_arr, rhash_arr, &max_layer, &max_reach,
                            &edge_total, &fail, d);
    if (err != LV_OK) {
        unit_fill_record(&st->slots[idx], out, 0u, 0u, 0u, 0u);
        (void)pthread_mutex_unlock(&st->lock);
        return err;
    }
    unit_fill_record(&st->slots[idx], out, layer_arr[idx], 1u, rcount_arr[idx],
                     rhash_arr[idx]);
    (void)pthread_mutex_unlock(&st->lock);
    unit_diag_set(d, LV_OK, LV_REASON_NONE, NULL);
    return LV_OK;
}

static lv_err unit_op_list(void *ctx, uint64_t realm, lv_unit_record *out,
                           size_t cap, size_t *out_count, lv_diag *diag)
{
    unit_service *st = (unit_service *)ctx;
    uint32_t idxs[LVMPS_UNIT_MAX_UNITS];
    uint32_t n = 0u;
    uint32_t i;
    size_t total;
    size_t written = 0u;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || st->magic != UNIT_MAGIC) {
        unit_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        unit_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (st->configured == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_not_ready_fail(st, diag);
    }
    if (out_count == NULL || (out == NULL && cap > 0u)) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    *out_count = 0u;
    for (i = 0u; i < st->unit_count; ++i) {
        if (realm == 0u || st->slots[i].realm == realm) {
            uint32_t pos = n;
            while (pos > 0u && unit_slot_less(st, i, idxs[pos - 1u])) {
                idxs[pos] = idxs[pos - 1u];
                pos--;
            }
            idxs[pos] = i;
            n++;
        }
    }
    total = (size_t)n;
    *out_count = total;
    for (i = 0u; i < n && written < cap; ++i) {
        unit_fill_record(&st->slots[idxs[i]], &out[written], 0u, 0u, 0u, 0u);
        written++;
    }
    (void)pthread_mutex_unlock(&st->lock);
    if (total > cap) {
        return unit_fail(st, diag, UNIT_REJECT_NONE, LV_E_ARENA_FULL,
                         LV_REASON_CAPACITY, LVMPS_DETAIL_UNIT_CAPACITY);
    }
    unit_diag_set(diag, LV_OK, LV_REASON_NONE, NULL);
    return LV_OK;
}

static void unit_report_init(lv_unit_analysis_report *report, uint64_t realm,
                             size_t write_size)
{
    /* Always clear the current full layout (including the appended cycle
     * fields, which a legacy-size request reports as empty) and record the
     * size the caller asked to be written. A legacy struct_size request gets
     * semantically valid old fields only: the chain is left zeroed. */
    memset(report, 0, sizeof(*report));
    report->struct_size = (uint32_t)write_size;
    report->flags = LV_UNIT_ANALYSIS_FLAG_MASK;
    report->realm = realm;
}

static lv_err unit_analyze_args_fail(unit_service *st, lv_diag *d,
                                     lv_unit_analysis_report *report,
                                     uint64_t realm, size_t report_size,
                                     size_t *out_row_count,
                                     const char *detail)
{
    lv_err err = unit_args_fail(st, d, detail);
    if (report != NULL) {
        unit_report_init(report, realm, report_size);
        report->result = (uint32_t)err;
        report->reason = LV_REASON_INTERNAL;
        report->diag = *d;
    }
    if (out_row_count != NULL) {
        *out_row_count = 0u;
    }
    return err;
}

static lv_err unit_op_analyze(void *ctx,
                              const lv_unit_analysis_request *request,
                              lv_unit_analysis_row *rows, size_t rows_cap,
                              size_t *out_row_count,
                              lv_unit_analysis_report *report, lv_diag *diag)
{
    unit_service *st = (unit_service *)ctx;
    uint32_t selected[LVMPS_UNIT_MAX_UNITS];
    uint32_t selected_n = 0u;
    uint32_t order[LVMPS_UNIT_MAX_UNITS];
    uint32_t order_n = 0u;
    uint32_t layer_arr[LVMPS_UNIT_MAX_UNITS];
    uint64_t rcount_arr[LVMPS_UNIT_MAX_UNITS];
    uint64_t rhash_arr[LVMPS_UNIT_MAX_UNITS];
    uint32_t max_layer = 0u;
    uint64_t max_reach = 0u;
    uint64_t edge_total = 0u;
    unit_analysis_fail fail;
    lv_diag local_diag;
    lv_diag *d = (diag != NULL) ? diag : &local_diag;
    lv_err err;
    uint32_t i;
    size_t total;
    size_t written;
    size_t report_size = 0u;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || st->magic != UNIT_MAGIC) {
        unit_diag_set(d, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        unit_diag_set(d, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (st->configured == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_not_ready_fail(st, d);
    }
    if (report == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        unit_diag_set(d, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (!unit_report_size_ok(report, &report_size)) {
        (void)pthread_mutex_unlock(&st->lock);
        unit_diag_set(d, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (out_row_count == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_analyze_args_fail(st, d, report,
                                      (request != NULL) ? request->realm : 0u,
                                      report_size, NULL,
                                      LVMPS_DETAIL_UNIT_ARGS);
    }
    *out_row_count = 0u;
    if (request == NULL || request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        (request->filter_count > 0u && request->filter == NULL) ||
        (rows == NULL && rows_cap > 0u)) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_analyze_args_fail(st, d, report,
                                      (request != NULL) ? request->realm : 0u,
                                      report_size, out_row_count,
                                      LVMPS_DETAIL_UNIT_ARGS);
    }
    unit_report_init(report, request->realm, report_size);

    /* ---- filter argument shape and existence ---------------------------- */
    if (request->filter_count > 0u) {
        uint8_t sel_seen[LVMPS_UNIT_MAX_UNITS];
        memset(sel_seen, 0, sizeof(sel_seen));
        for (i = 0u; i < request->filter_count; ++i) {
            const lv_unit_key *key = &request->filter[i];
            if (key->struct_size != (uint32_t)sizeof(*key) ||
                key->flags != 0u || !unit_id_ok(key->unit_id) ||
                key->unit_version == 0u) {
                (void)pthread_mutex_unlock(&st->lock);
                return unit_analyze_args_fail(st, d, report,
                                              request->realm, report_size,
                                              out_row_count,
                                              LVMPS_DETAIL_UNIT_ARGS);
            }
        }
        for (i = 0u; i < request->filter_count; ++i) {
            const lv_unit_key *key = &request->filter[i];
            int idx = unit_find_slot(st, key->unit_id, key->unit_version);
            if (idx < 0 ||
                (request->realm != 0u &&
                 st->slots[idx].realm != request->realm)) {
                unit_fail(st, d, UNIT_REJECT_NONE, LV_E_OUT_OF_SCOPE,
                          LV_REASON_MISSING_COVERAGE,
                          LVMPS_DETAIL_UNIT_UNKNOWN);
                unit_str_copy(st->failed_id_buf, sizeof(st->failed_id_buf),
                              key->unit_id);
                report->result = (uint32_t)LV_E_OUT_OF_SCOPE;
                report->reason = (uint32_t)LV_REASON_MISSING_COVERAGE;
                report->failed_unit_id = st->failed_id_buf;
                report->failed_unit_version = key->unit_version;
                report->failed_content_hash = 0u;
                report->failed_face_id = 0u;
                report->failed_edge_index = 0u;
                report->unit_count = 0u;
                report->edge_count = 0u;
                report->cycle_count = 0u;
                report->max_layer = 0u;
                report->max_reachable = 0u;
                report->diag = *d;
                *out_row_count = 0u;
                (void)pthread_mutex_unlock(&st->lock);
                return LV_E_OUT_OF_SCOPE;
            }
            if (sel_seen[idx] == 0u) {
                sel_seen[idx] = 1u;
                selected[selected_n] = (uint32_t)idx;
                selected_n++;
            }
        }
    } else {
        for (i = 0u; i < st->unit_count; ++i) {
            if (request->realm == 0u ||
                st->slots[i].realm == request->realm) {
                selected[selected_n] = i;
                selected_n++;
            }
        }
    }

    memset(&fail, 0, sizeof(fail));
    fail.unit_slot = UNIT_NO_SLOT;
    err = unit_analyze_core(st, selected, selected_n, order, &order_n,
                            layer_arr, rcount_arr, rhash_arr, &max_layer,
                            &max_reach, &edge_total, &fail, d);
    if (err != LV_OK) {
        report->result = (uint32_t)err;
        report->reason = (uint32_t)fail.reason;
        if (fail.unit_slot != UNIT_NO_SLOT &&
            fail.unit_slot < st->unit_count) {
            const unit_slot *fslot = &st->slots[fail.unit_slot];
            report->failed_unit_id = fslot->unit_id;
            report->failed_unit_version = fslot->unit_version;
            report->failed_content_hash = fslot->content_hash;
            report->failed_face_id = fail.face_id;
            report->failed_edge_index = fail.edge_index;
            report->unit_count = (uint64_t)fail.graph_units;
            report->edge_count = fail.edge_total;
            report->cycle_count = fail.cycle_count;
        } else {
            report->failed_unit_id = NULL;
            report->unit_count = (uint64_t)fail.graph_units;
            report->edge_count = fail.edge_total;
            report->cycle_count = fail.cycle_count;
        }
        if (report_size == sizeof(*report)) {
            /* Full-size caller: publish the bounded first-cycle chain. For a
             * legacy-size caller the appended fields are left untouched. */
            uint32_t ci;
            for (ci = 0u; ci < fail.cycle_chain_len &&
                           ci < LVMPS_UNIT_CYCLE_CHAIN_MAX;
                 ++ci) {
                report->cycle_chain[ci] = fail.cycle_chain[ci];
            }
            report->cycle_chain_len = fail.cycle_chain_len;
            report->cycle_chain_truncated = fail.cycle_chain_truncated;
        }
        report->max_layer = 0u;
        report->max_reachable = 0u;
        report->diag = *d;
        *out_row_count = 0u;
        (void)pthread_mutex_unlock(&st->lock);
        return err;
    }

    total = (size_t)order_n;
    written = 0u;
    for (i = 0u; i < order_n && written < rows_cap; ++i) {
        uint32_t u = order[i];
        unit_fill_row(&st->slots[u], &rows[written], layer_arr[u],
                      rcount_arr[u], rhash_arr[u]);
        written++;
    }
    report->result = (uint32_t)LV_OK;
    report->reason = (uint32_t)LV_REASON_NONE;
    report->unit_count = (uint64_t)order_n;
    report->edge_count = edge_total;
    report->cycle_count = 0u;
    report->max_layer = (uint64_t)max_layer;
    report->max_reachable = max_reach;
    report->failed_unit_id = NULL;
    report->failed_unit_version = 0u;
    report->failed_content_hash = 0u;
    report->failed_face_id = 0u;
    report->failed_edge_index = 0u;
    st->analyses++;
    st->analysis_units += (uint64_t)order_n;
    if (total > rows_cap) {
        report->result = (uint32_t)LV_E_ARENA_FULL;
        report->reason = (uint32_t)LV_REASON_CAPACITY;
        unit_diag_set(d, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_DETAIL_UNIT_CAPACITY);
        report->diag = *d;
        *out_row_count = total;
        (void)pthread_mutex_unlock(&st->lock);
        return LV_E_ARENA_FULL;
    }
    *out_row_count = total;
    report->diag = *d;
    (void)pthread_mutex_unlock(&st->lock);
    unit_diag_set(d, LV_OK, LV_REASON_NONE, NULL);
    report->diag = *d;
    return LV_OK;
}

static lv_err unit_op_stats(void *ctx, lv_unit_stats *out, lv_diag *diag)
{
    unit_service *st = (unit_service *)ctx;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || st->magic != UNIT_MAGIC) {
        unit_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        unit_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_UNIT_ARGS);
        return LV_E_INTERNAL;
    }
    if (st->configured == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_not_ready_fail(st, diag);
    }
    if (out == NULL || !unit_out_size_ok(out, sizeof(*out))) {
        (void)pthread_mutex_unlock(&st->lock);
        return unit_args_fail(st, diag, LVMPS_DETAIL_UNIT_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->units = st->unit_count;
    out->realms = st->realm_count;
    out->atomic_units = st->atomic_units;
    out->flow_units = st->flow_units;
    out->registrations = st->registrations;
    out->analyses = st->analyses;
    out->analysis_units = st->analysis_units;
    out->cycle_rejects = st->rejects[UNIT_REJECT_CYCLE];
    out->depth_rejects = st->rejects[UNIT_REJECT_DEPTH];
    out->root_rejects = st->rejects[UNIT_REJECT_ROOT];
    out->atomic_entry_rejects = st->rejects[UNIT_REJECT_ATOMIC];
    out->face_rejects = st->rejects[UNIT_REJECT_FACE];
    out->rule_rejects = st->rejects[UNIT_REJECT_RULE];
    out->reachable_rejects = st->rejects[UNIT_REJECT_REACHABLE];
    out->target_rejects = st->rejects[UNIT_REJECT_TARGET];
    out->duplicate_rejects = st->rejects[UNIT_REJECT_DUPLICATE];
    out->capacity_rejects = st->rejects[UNIT_REJECT_CAPACITY];
    (void)pthread_mutex_unlock(&st->lock);
    unit_diag_set(diag, LV_OK, LV_REASON_NONE, NULL);
    return LV_OK;
}

/* ----------------------------------------------------------- lifecycle */

lv_err lvmps_unit_service_create(void **out_state, const lv_unit_ops **out_ops)
{
    unit_service *st;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    st = (unit_service *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->magic = UNIT_MAGIC;
    st->configured = 0u;
    st->ops.api_version = LVMPS_UNIT_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_unit_ops);
    st->ops.ctx = st;
    st->ops.configure = unit_op_configure;
    st->ops.register_unit = unit_op_register;
    st->ops.get_unit = unit_op_get;
    st->ops.list_units = unit_op_list;
    st->ops.analyze_units = unit_op_analyze;
    st->ops.stats = unit_op_stats;
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

void lvmps_unit_service_destroy(void *state)
{
    unit_service *st = (unit_service *)state;

    if (st == NULL || st->magic != UNIT_MAGIC) {
        return;
    }
    st->magic = 0u;
    st->configured = 0u;
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
}
