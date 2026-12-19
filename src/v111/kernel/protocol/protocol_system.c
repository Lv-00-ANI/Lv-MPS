/* lv-MPS v1.11 protocol system (kplug.protocol_system).
 *
 * Implements kernel/protocol.h: immutable content-addressed protocol
 * definitions, protocol instances (CONSTRUCTED -> PUBLISHED -> WITHDRAWN ->
 * RETIRED), implementation claims, module-group predicates/classification,
 * per-realm meta-protocol governance (controller/control_gen, audited
 * installs), the domain table (realm identity only, no bare-name lookup), and
 * read-only selfcheck/stats. Responsibilities A-G map onto these operations
 * as documented in kernel/protocol.h; the service grants no business right:
 * a governance record is evidence of an already-admitted operation and every
 * governed effect still passes the gate.
 *
 * All state lives in one heap-backed instance (ops.ctx == state) guarded by an
 * instance mutex; capacity is bounded by LVMPS_PROTOCOL_SYSTEM_MAX_* and
 * never silently evicts. Strings/arrays returned in records are owned by the
 * state for its lifetime. No callback is invoked while the lock is held.
 *
 * ASCII-only by contract.
 */
#include "internal/protocol/protocol_internal.h"
#include "internal/protocol/service_registry.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/image.h>
#include <lvmps/protocol.h>

#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PS_COMPONENT "kplug.protocol_system"
#define PS_COMPONENT_VERSION 1u
#define PS_MAGIC 0x50535953u
#define PS_CANON_BYTES 196608u

#define PS_ID_BUF (LVMPS_PROTOCOL_ID_MAX + 1u)
#define PS_METHOD_NAME_BUF (LVMPS_PROTOCOL_METHOD_NAME_MAX + 1u)
#define PS_SIG_BUF (LVMPS_PROTOCOL_SIGNATURE_MAX + 1u)
#define PS_CAP_NAME_BUF (LVMPS_PROTOCOL_CAPABILITY_NAME_MAX + 1u)
#define PS_TEXT_BUF (LVMPS_PROTOCOL_TEXT_MAX + 1u)
#define PS_GROUP_ID_BUF (LVMPS_MODULE_GROUP_ID_MAX + 1u)
#define PS_METHOD_MAX LVMPS_PROTOCOL_METHOD_MAX
#define PS_CAP_MAX LVMPS_PROTOCOL_CAPABILITY_MAX
#define PS_GROUP_PROTO_MAX LVMPS_MODULE_GROUP_PROTOCOL_MAX
#define PS_GROUP_CAP_MAX LVMPS_MODULE_GROUP_CAPABILITY_MAX
#define PS_GROUP_TYPE_MAX LVMPS_MODULE_GROUP_TYPE_MAX
#define PS_GROUP_CONFLICT_MAX LVMPS_MODULE_GROUP_CONFLICT_MAX
#define PS_MEMBERS_MAX LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS
#define PS_META_INSTALL_MAX LVMPS_PROTOCOL_SYSTEM_MAX_META_INSTALLS
#define PS_SEM_COUNT 7u

/* ------------------------------------------------------------- state tables */

typedef struct ps_def_slot {
    uint32_t used;
    uint32_t major;
    uint32_t minor;
    uint32_t handover_class;
    uint32_t method_count;
    uint32_t capability_count;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    char id[PS_ID_BUF];
    char method_name[PS_METHOD_MAX][PS_METHOD_NAME_BUF];
    char method_sig[PS_METHOD_MAX][PS_SIG_BUF];
    lv_protocol_method methods[PS_METHOD_MAX];
    char cap_name[PS_CAP_MAX][PS_CAP_NAME_BUF];
    lv_protocol_capability caps[PS_CAP_MAX];
    char sem[PS_SEM_COUNT][PS_TEXT_BUF];
    lv_protocol_semantics semantics;
} ps_def_slot;

typedef struct ps_group_req {
    char protocol_id[PS_ID_BUF];
    uint64_t protocol_version;
    uint64_t content_hash;
    uint32_t flag;
    uint32_t cap_count;
    char cap_names[PS_GROUP_CAP_MAX][PS_CAP_NAME_BUF];
    const char *cap_ptrs[PS_GROUP_CAP_MAX];
} ps_group_req;

typedef struct ps_group_slot {
    uint32_t used;
    uint32_t match_mode;
    uint32_t protocol_count;
    uint32_t required_type_count;
    uint32_t conflict_count;
    uint64_t group_version;
    uint64_t content_hash;
    char group_id[PS_GROUP_ID_BUF];
    ps_group_req reqs[PS_GROUP_PROTO_MAX];
    lv_group_protocol_req req_recs[PS_GROUP_PROTO_MAX];
    lv_type_pin required_types[PS_GROUP_TYPE_MAX];
    char conflict_ids[PS_GROUP_CONFLICT_MAX][PS_ID_BUF];
    const char *conflict_ptrs[PS_GROUP_CONFLICT_MAX];
} ps_group_slot;

typedef struct ps_impl_entry {
    char protocol_id[PS_ID_BUF];
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    uint32_t flags;
    uint32_t cap_count;
    char cap_names[PS_CAP_MAX][PS_CAP_NAME_BUF];
    const char *cap_ptrs[PS_CAP_MAX];
    lv_protocol_impl_ref ref;
} ps_impl_entry;

typedef struct ps_impl_slot {
    uint32_t used;
    uint32_t plugin_version;
    uint32_t handover_class;
    uint32_t impl_count;
    uint32_t type_pin_count;
    uint64_t load_id;
    uint64_t realm;
    uint64_t plugin_id_hash;
    lv_cell_id cell;
    char plugin_id[PS_ID_BUF];
    ps_impl_entry entries[PS_MEMBERS_MAX];
    lv_protocol_impl_ref refs[PS_MEMBERS_MAX];
    lv_type_pin type_pins[PS_MEMBERS_MAX];
    lv_evidence evidence;
} ps_impl_slot;

typedef struct ps_inst_slot {
    uint32_t used;
    uint32_t state;
    uint32_t handover_class;
    uint32_t member_count;
    uint32_t exposed_count;
    uint32_t remaining_count;
    uint64_t instance_id;
    uint64_t realm;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    uint64_t generation;
    uint64_t control_gen;
    lv_cell_id cell;
    lv_cell_id governor;
    lv_op_id created_op;
    char protocol_id[PS_ID_BUF];
    lv_protocol_member_ref members[PS_MEMBERS_MAX];
    char exposed[PS_MEMBERS_MAX][PS_ID_BUF];
    const char *exposed_ptrs[PS_MEMBERS_MAX];
    char remaining[PS_MEMBERS_MAX][PS_ID_BUF];
    const char *remaining_ptrs[PS_MEMBERS_MAX];
    lv_mono_time created_at;
    lv_mono_time published_at;
    lv_mono_time retired_at;
} ps_inst_slot;

typedef struct ps_domain_slot {
    uint32_t used;
    uint64_t realm;
    uint64_t control_gen;
    lv_cell_id system_cell;
    lv_cell_id controller;
    uint64_t installed_at_op;
    char name[PS_ID_BUF];
    lv_mono_time created_at;
} ps_domain_slot;

typedef struct ps_meta_slot {
    uint32_t used;
    uint32_t outcome;
    uint32_t checks_passed;
    uint32_t checks_failed;
    uint32_t mode;
    uint64_t install_id;
    uint64_t realm;
    uint64_t old_control_gen;
    uint64_t new_control_gen;
    uint64_t candidate_content_hash;
    uint64_t rules_control_gen;
    uint64_t kernel_auth_ref;
    lv_cell_id old_controller;
    lv_cell_id new_controller;
    lv_cell_id candidate_cell;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    lv_mono_time installed_at;
} ps_meta_slot;

typedef struct ps_state {
    lv_protocol_system_ops ops; /* first member: ops.ctx == state */
    uint32_t magic;
    uint32_t configured;
    pthread_mutex_t lock;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    uint64_t boot_generation;
    uint64_t next_instance_id;
    uint64_t next_install_id;
    uint32_t max_definitions;
    uint32_t max_instances;
    uint32_t max_groups;
    uint32_t max_implementations;
    uint32_t max_domains;
    uint32_t max_members;
    /* counters */
    uint64_t stat_definitions;
    uint64_t stat_instances;
    uint64_t stat_published;
    uint64_t stat_withdrawn;
    uint64_t stat_retired;
    uint64_t stat_groups;
    uint64_t stat_implementations;
    uint64_t stat_domains;
    uint64_t stat_meta_installs;
    uint64_t stat_rejected;
    uint64_t stat_identity_mismatches;
    uint64_t stat_stale_control_rejects;
    uint64_t stat_self_publish_rejects;
    uint64_t stat_member_evaluations;
    uint64_t stat_members;
    uint64_t stat_undecidable_members;
    uint64_t stat_conflict_members;
    uint64_t stat_capacity_rejects;
    ps_def_slot *defs;
    ps_inst_slot *instances;
    ps_group_slot *groups;
    ps_impl_slot *impls;
    ps_domain_slot *domains;
    ps_meta_slot *meta_installs;
} ps_state;

/* --------------------------------------------------------------- diagnostics */

static lv_err ps_fail(ps_state *st, lv_diag *diag, lv_err err, lv_reason reason,
                      const char *detail, const char *location) {
    if (st != NULL) {
        st->stat_rejected += 1u;
    }
    lvmps_diag_clear(diag);
    if (diag != NULL) {
        diag->status = err;
        diag->reason = reason;
        diag->component = PS_COMPONENT;
        diag->component_version = PS_COMPONENT_VERSION;
        diag->detail = detail;
        diag->location = location;
    }
    return err;
}

/* ------------------------------------------------------------- text helpers */

static bool ps_ascii_text(const char *s, size_t max_len, bool allow_empty) {
    size_t i;
    size_t n;

    if (s == NULL) {
        return false;
    }
    n = strlen(s);
    if (n == 0u) {
        return allow_empty;
    }
    if (n > max_len) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c > 0x7Eu) {
            return false;
        }
    }
    return true;
}

/* ----------------------------------------------------------- canonical bytes */

typedef struct ps_canon {
    uint8_t *buf;
    size_t len;
    size_t cap;
    bool overflow;
} ps_canon;

static bool ps_canon_init(ps_canon *c) {
    c->buf = (uint8_t *)malloc(PS_CANON_BYTES);
    c->len = 0u;
    c->cap = PS_CANON_BYTES;
    c->overflow = false;
    return c->buf != NULL;
}

static void ps_canon_free(ps_canon *c) {
    free(c->buf);
    c->buf = NULL;
    c->len = 0u;
    c->cap = 0u;
}

static void ps_canon_raw(ps_canon *c, const void *data, size_t n) {
    if (c->overflow || n > c->cap - c->len) {
        c->overflow = true;
        return;
    }
    memcpy(c->buf + c->len, data, n);
    c->len += n;
}

static void ps_canon_u32(ps_canon *c, uint32_t v) {
    uint8_t b[4];

    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
    ps_canon_raw(c, b, sizeof(b));
}

static void ps_canon_u64(ps_canon *c, uint64_t v) {
    uint8_t b[8];
    uint32_t i;

    for (i = 0u; i < 8u; ++i) {
        b[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
    ps_canon_raw(c, b, sizeof(b));
}

static void ps_canon_str(ps_canon *c, const char *s) {
    size_t n = s != NULL ? strlen(s) : 0u;

    ps_canon_u32(c, (uint32_t)n);
    ps_canon_raw(c, s, n);
}

/* ------------------------------------------------------------- slot helpers */

static ps_domain_slot *ps_find_domain(ps_state *st, uint64_t realm) {
    uint32_t i;

    for (i = 0u; i < st->max_domains; ++i) {
        if (st->domains[i].used != 0u && st->domains[i].realm == realm) {
            return &st->domains[i];
        }
    }
    return NULL;
}

static ps_def_slot *ps_find_def_key(ps_state *st, const char *id,
                                    uint64_t version) {
    uint32_t i;

    for (i = 0u; i < st->max_definitions; ++i) {
        if (st->defs[i].used != 0u && st->defs[i].protocol_version == version &&
            strcmp(st->defs[i].id, id) == 0) {
            return &st->defs[i];
        }
    }
    return NULL;
}

static ps_def_slot *ps_find_def_hash(ps_state *st, uint64_t content_hash) {
    uint32_t i;

    for (i = 0u; i < st->max_definitions; ++i) {
        if (st->defs[i].used != 0u &&
            st->defs[i].content_hash == content_hash) {
            return &st->defs[i];
        }
    }
    return NULL;
}

static ps_inst_slot *ps_find_inst(ps_state *st, uint64_t instance_id) {
    uint32_t i;

    for (i = 0u; i < st->max_instances; ++i) {
        if (st->instances[i].used != 0u &&
            st->instances[i].instance_id == instance_id) {
            return &st->instances[i];
        }
    }
    return NULL;
}

static ps_group_slot *ps_find_group(ps_state *st, const char *group_id,
                                    uint64_t group_version) {
    uint32_t i;

    for (i = 0u; i < st->max_groups; ++i) {
        if (st->groups[i].used != 0u &&
            st->groups[i].group_version == group_version &&
            strcmp(st->groups[i].group_id, group_id) == 0) {
            return &st->groups[i];
        }
    }
    return NULL;
}

static ps_impl_slot *ps_find_impl_cell(ps_state *st, lv_cell_id cell) {
    uint32_t i;

    for (i = 0u; i < st->max_implementations; ++i) {
        ps_impl_slot *s = &st->impls[i];
        if (s->used != 0u && s->cell.realm == cell.realm &&
            s->cell.instance == cell.instance &&
            s->cell.generation == cell.generation) {
            return s;
        }
    }
    return NULL;
}

/* Fill a public definition record from a slot (pointers owned by slot). */
static void ps_fill_def_record(const ps_def_slot *s, lv_protocol_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    out->encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    out->protocol_version = s->protocol_version;
    out->major = s->major;
    out->minor = s->minor;
    out->content_hash = s->content_hash;
    out->interface_hash = s->interface_hash;
    out->handover_class = s->handover_class;
    out->method_count = s->method_count;
    out->capability_count = s->capability_count;
    out->protocol_id = s->id;
    out->methods = s->methods;
    out->capabilities = s->caps;
    out->semantics = s->semantics;
}

/* --------------------------------------------- definition validation & hash */

static lv_err ps_validate_def(ps_state *st, const lv_protocol_definition *def,
                              lv_diag *diag, const char *loc) {
    uint32_t i;
    uint32_t j;

    if (def == NULL || def->struct_size != (uint32_t)sizeof(*def) ||
        def->flags != 0u || def->reserved != 0u || def->reserved2 != 0u) {
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (def->definition_format != LVMPS_PROTOCOL_DEFINITION_FORMAT_V1 ||
        def->encoding_version != LVMPS_PROTOCOL_DEFINITION_ENCODING_V1) {
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                       LV_REASON_VERSION_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_VERSION, loc);
    }
    if (!ps_ascii_text(def->protocol_id, LVMPS_PROTOCOL_ID_MAX, false) ||
        def->protocol_version == 0u ||
        def->handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY ||
        def->method_count == 0u || def->method_count > PS_METHOD_MAX ||
        def->methods == NULL || def->capability_count > PS_CAP_MAX ||
        (def->capability_count > 0u && def->capabilities == NULL)) {
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
    }
    if (!ps_ascii_text(def->semantics.applicable_scope, LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !ps_ascii_text(def->semantics.io, LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !ps_ascii_text(def->semantics.pre_post, LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !ps_ascii_text(def->semantics.timing, LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !ps_ascii_text(def->semantics.effects, LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !ps_ascii_text(def->semantics.ownership, LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !ps_ascii_text(def->semantics.observation, LVMPS_PROTOCOL_TEXT_MAX, false)) {
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
    }
    for (i = 0u; i < def->method_count; ++i) {
        const lv_protocol_method *m = &def->methods[i];
        if (!ps_ascii_text(m->name, LVMPS_PROTOCOL_METHOD_NAME_MAX, false) ||
            !ps_ascii_text(m->signature, LVMPS_PROTOCOL_SIGNATURE_MAX, false) ||
            (m->flags & LV_PROTOCOL_METHOD_RESERVED_MASK) != 0u ||
            m->effect_kind > (uint32_t)LV_PROTOCOL_EFFECT_EXTERNAL ||
            m->reserved != 0u || m->reserved2 != 0u) {
            return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(def->methods[j].name, m->name) == 0) {
                return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
            }
        }
    }
    /* Interface hash is computed before capability validation for the content
     * hash; capability validation is independent. */
    for (i = 0u; i < def->capability_count; ++i) {
        const lv_protocol_capability *c = &def->capabilities[i];
        if (!ps_ascii_text(c->name, LVMPS_PROTOCOL_CAPABILITY_NAME_MAX, false) ||
            c->name_hash != lvmps_fnv1a64(c->name, strlen(c->name)) ||
            c->flags != 0u || c->reserved != 0u) {
            return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(def->capabilities[j].name, c->name) == 0) {
                return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
            }
        }
    }
    return LV_OK;
}

static uint64_t ps_interface_hash(const lv_protocol_definition *def) {
    uint32_t order[PS_METHOD_MAX];
    uint32_t n = def->method_count;
    uint32_t i;
    uint32_t j;
    ps_canon c;

    if (!ps_canon_init(&c)) {
        return 0u;
    }
    for (i = 0u; i < n; ++i) {
        order[i] = i;
    }
    for (i = 1u; i < n; ++i) {
        uint32_t key = order[i];
        j = i;
        while (j > 0u) {
            const lv_protocol_method *a = &def->methods[order[j - 1u]];
            const lv_protocol_method *b = &def->methods[key];
            int cmp = strcmp(a->signature, b->signature);
            if (cmp == 0) {
                cmp = strcmp(a->name, b->name);
            }
            if (cmp <= 0) {
                break;
            }
            order[j] = order[j - 1u];
            j -= 1u;
        }
        order[j] = key;
    }
    for (i = 0u; i < n; ++i) {
        ps_canon_str(&c, def->methods[order[i]].signature);
    }
    if (c.overflow) {
        ps_canon_free(&c);
        return 0u;
    }
    j = 0u;
    (void)j;
    {
        uint64_t h = lvmps_fnv1a64(c.buf, c.len);
        ps_canon_free(&c);
        return h;
    }
}

static uint64_t ps_content_hash(const lv_protocol_definition *def,
                                uint64_t iface_hash) {
    uint32_t order[PS_METHOD_MAX];
    uint32_t cap_order[PS_CAP_MAX];
    uint32_t i;
    uint32_t j;
    ps_canon c;

    if (!ps_canon_init(&c)) {
        return 0u;
    }
    ps_canon_raw(&c, LVMPS_PROTOCOL_CONTENT_MAGIC,
                 strlen(LVMPS_PROTOCOL_CONTENT_MAGIC));
    ps_canon_u32(&c, def->definition_format);
    ps_canon_u32(&c, def->encoding_version);
    ps_canon_u32(&c, LVMPS_PROTOCOL_CONTRACT_VERSION);
    ps_canon_str(&c, def->protocol_id);
    ps_canon_u64(&c, def->protocol_version);
    ps_canon_u32(&c, def->major);
    ps_canon_u32(&c, def->minor);
    ps_canon_u32(&c, def->handover_class);
    ps_canon_u32(&c, 0u);
    for (i = 0u; i < def->method_count; ++i) {
        order[i] = i;
    }
    for (i = 1u; i < def->method_count; ++i) {
        uint32_t key = order[i];
        j = i;
        while (j > 0u) {
            const lv_protocol_method *a = &def->methods[order[j - 1u]];
            const lv_protocol_method *b = &def->methods[key];
            int cmp = strcmp(a->name, b->name);
            if (cmp == 0) {
                cmp = strcmp(a->signature, b->signature);
            }
            if (cmp <= 0) {
                break;
            }
            order[j] = order[j - 1u];
            j -= 1u;
        }
        order[j] = key;
    }
    ps_canon_u32(&c, def->method_count);
    for (i = 0u; i < def->method_count; ++i) {
        const lv_protocol_method *m = &def->methods[order[i]];
        ps_canon_str(&c, m->name);
        ps_canon_str(&c, m->signature);
        ps_canon_u32(&c, m->flags);
        ps_canon_u32(&c, m->effect_kind);
    }
    for (i = 0u; i < def->capability_count; ++i) {
        cap_order[i] = i;
    }
    for (i = 1u; i < def->capability_count; ++i) {
        uint32_t key = cap_order[i];
        j = i;
        while (j > 0u &&
               strcmp(def->capabilities[cap_order[j - 1u]].name,
                      def->capabilities[key].name) > 0) {
            cap_order[j] = cap_order[j - 1u];
            j -= 1u;
        }
        cap_order[j] = key;
    }
    ps_canon_u32(&c, def->capability_count);
    for (i = 0u; i < def->capability_count; ++i) {
        const lv_protocol_capability *cap = &def->capabilities[cap_order[i]];
        ps_canon_str(&c, cap->name);
        ps_canon_u64(&c, cap->name_hash);
        ps_canon_u32(&c, cap->flags);
    }
    ps_canon_str(&c, def->semantics.applicable_scope);
    ps_canon_str(&c, def->semantics.io);
    ps_canon_str(&c, def->semantics.pre_post);
    ps_canon_str(&c, def->semantics.timing);
    ps_canon_str(&c, def->semantics.effects);
    ps_canon_str(&c, def->semantics.ownership);
    ps_canon_str(&c, def->semantics.observation);
    ps_canon_u64(&c, iface_hash);
    if (c.overflow) {
        ps_canon_free(&c);
        return 0u;
    }
    {
        uint64_t h = lvmps_fnv1a64(c.buf, c.len);
        ps_canon_free(&c);
        return h;
    }
}

/* ------------------------------------------------------ governance checks */

static lv_err ps_check_gov(ps_state *st, const lv_protocol_governance *gov,
                           uint64_t want_realm, lv_diag *diag,
                           const char *loc) {
    ps_domain_slot *d;

    if (gov == NULL || gov->struct_size != (uint32_t)sizeof(*gov) ||
        gov->flags != 0u || gov->reserved != 0u || gov->realm == 0u ||
        !lvmps_op_id_valid(gov->op) || !lvmps_cell_id_valid(gov->actor) ||
        !lvmps_cell_id_valid(gov->controller) || gov->control_gen == 0u ||
        gov->auth_version == 0u ||
        (gov->mode != (uint32_t)LV_MODE_RESTRICTED &&
         gov->mode != (uint32_t)LV_MODE_UNRESTRICTED)) {
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (want_realm != 0u && gov->realm != want_realm) {
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
    }
    d = ps_find_domain(st, gov->realm);
    if (d == NULL) {
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
    }
    if (d->control_gen != gov->control_gen ||
        d->controller.realm != gov->controller.realm ||
        d->controller.instance != gov->controller.instance ||
        d->controller.generation != gov->controller.generation) {
        st->stat_stale_control_rejects += 1u;
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DETAIL_PROTOCOL_CONTROL_STALE, loc);
    }
    return LV_OK;
}

static lv_err ps_check_att(ps_state *st, const lv_protocol_attestation *att,
                           lv_diag *diag, const char *loc) {
    if (att == NULL) {
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_RELATION, loc);
    }
    if (att->struct_size != (uint32_t)sizeof(*att) || att->reserved != 0u ||
        att->reserved2 != 0u) {
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (att->flags == 0u || (att->flags & ~(uint32_t)LV_PROTOCOL_ATTEST_MASK) != 0u ||
        !lvmps_op_id_valid(att->op)) {
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_RELATION, loc);
    }
    return LV_OK;
}

/* ------------------------------------------------------------- lock helper */

static lv_err ps_lock_ready(void *ctx, ps_state **out, lv_diag *diag,
                            const char *loc) {
    ps_state *s = (ps_state *)ctx;

    if (s == NULL || s->magic != PS_MAGIC) {
        return ps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return ps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (s->configured == 0u) {
        (void)pthread_mutex_unlock(&s->lock);
        return ps_fail(NULL, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_STATE, loc);
    }
    *out = s;
    return LV_OK;
}

static bool ps_out_size_ok(const void *out, size_t expect) {
    uint32_t sz;

    if (out == NULL) {
        return false;
    }
    memcpy(&sz, out, sizeof(sz));
    return sz == 0u || sz == (uint32_t)expect;
}

/* ---------------------------------------------------------- definitions ops */

static lv_err ps_op_register_definition(void *ctx,
                                        const lv_protocol_definition *def,
                                        const lv_protocol_governance *gov,
                                        lv_protocol_record *out,
                                        lv_diag *diag) {
    static const char *loc = "register_definition";
    ps_state *st;
    lv_err e;
    ps_def_slot *slot;
    ps_def_slot *existing;
    uint32_t i;
    uint64_t iface;
    uint64_t content;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out))) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    e = ps_check_gov(st, gov, 0u, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    e = ps_validate_def(st, def, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    iface = ps_interface_hash(def);
    content = ps_content_hash(def, iface);
    if (iface == 0u || content == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    existing = ps_find_def_key(st, def->protocol_id, def->protocol_version);
    if (existing != NULL) {
        if (existing->content_hash == content) {
            ps_fill_def_record(existing, out);
            (void)pthread_mutex_unlock(&st->lock);
            if (diag != NULL) {
                lvmps_diag_clear(diag);
            }
            return LV_OK;
        }
        st->stat_identity_mismatches += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_DUPLICATE, loc);
    }
    slot = NULL;
    for (i = 0u; i < st->max_definitions; ++i) {
        if (st->defs[i].used == 0u) {
            slot = &st->defs[i];
            break;
        }
    }
    if (slot == NULL) {
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_PROTOCOL_CAPACITY, loc);
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = 1u;
    slot->major = def->major;
    slot->minor = def->minor;
    slot->handover_class = def->handover_class;
    slot->method_count = def->method_count;
    slot->capability_count = def->capability_count;
    slot->protocol_version = def->protocol_version;
    slot->content_hash = content;
    slot->interface_hash = iface;
    (void)snprintf(slot->id, sizeof(slot->id), "%s", def->protocol_id);
    for (i = 0u; i < def->method_count; ++i) {
        (void)snprintf(slot->method_name[i], sizeof(slot->method_name[i]), "%s",
                       def->methods[i].name);
        (void)snprintf(slot->method_sig[i], sizeof(slot->method_sig[i]), "%s",
                       def->methods[i].signature);
        slot->methods[i].name = slot->method_name[i];
        slot->methods[i].signature = slot->method_sig[i];
        slot->methods[i].flags = def->methods[i].flags;
        slot->methods[i].effect_kind = def->methods[i].effect_kind;
    }
    for (i = 0u; i < def->capability_count; ++i) {
        (void)snprintf(slot->cap_name[i], sizeof(slot->cap_name[i]), "%s",
                       def->capabilities[i].name);
        slot->caps[i].name = slot->cap_name[i];
        slot->caps[i].name_hash = def->capabilities[i].name_hash;
        slot->caps[i].flags = def->capabilities[i].flags;
    }
    (void)snprintf(slot->sem[0], sizeof(slot->sem[0]), "%s",
                   def->semantics.applicable_scope);
    (void)snprintf(slot->sem[1], sizeof(slot->sem[1]), "%s", def->semantics.io);
    (void)snprintf(slot->sem[2], sizeof(slot->sem[2]), "%s",
                   def->semantics.pre_post);
    (void)snprintf(slot->sem[3], sizeof(slot->sem[3]), "%s",
                   def->semantics.timing);
    (void)snprintf(slot->sem[4], sizeof(slot->sem[4]), "%s",
                   def->semantics.effects);
    (void)snprintf(slot->sem[5], sizeof(slot->sem[5]), "%s",
                   def->semantics.ownership);
    (void)snprintf(slot->sem[6], sizeof(slot->sem[6]), "%s",
                   def->semantics.observation);
    slot->semantics.applicable_scope = slot->sem[0];
    slot->semantics.io = slot->sem[1];
    slot->semantics.pre_post = slot->sem[2];
    slot->semantics.timing = slot->sem[3];
    slot->semantics.effects = slot->sem[4];
    slot->semantics.ownership = slot->sem[5];
    slot->semantics.observation = slot->sem[6];
    st->stat_definitions += 1u;
    ps_fill_def_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_get_definition(void *ctx, const char *protocol_id,
                                   uint64_t protocol_version,
                                   lv_protocol_record *out, lv_diag *diag) {
    static const char *loc = "get_definition";
    ps_state *st;
    lv_err e;
    ps_def_slot *slot;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        !ps_ascii_text(protocol_id, LVMPS_PROTOCOL_ID_MAX, false) ||
        protocol_version == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    slot = ps_find_def_key(st, protocol_id, protocol_version);
    if (slot == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    ps_fill_def_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_get_definition_by_hash(void *ctx, uint64_t content_hash,
                                           lv_protocol_record *out,
                                           lv_diag *diag) {
    static const char *loc = "get_definition_by_hash";
    ps_state *st;
    lv_err e;
    ps_def_slot *slot;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        content_hash == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    slot = ps_find_def_hash(st, content_hash);
    if (slot == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    ps_fill_def_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static int ps_handover_rank(uint32_t hclass) {
    /* Higher is stronger: STATELESS(1) < SERIALIZABLE(2); REINIT_ONLY(3) is
     * a state-loss declaration, never ranked above SERIALIZABLE. */
    if (hclass == (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS) {
        return 1;
    }
    if (hclass == (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE) {
        return 2;
    }
    return 0;
}

static lv_err ps_op_compare_definitions(void *ctx, uint64_t consumer_hash,
                                        uint64_t provider_hash, uint32_t purpose,
                                        lv_protocol_compat *out,
                                        lv_diag *diag) {
    static const char *loc = "compare_definitions";
    ps_state *st;
    lv_err e;
    ps_def_slot *cons;
    ps_def_slot *prov;
    lv_tri verdict = LV_TRI_LEGAL;
    uint32_t kind = (uint32_t)LV_PROTOCOL_COMPAT_SAME;
    uint32_t reclassify = 0u;
    uint32_t i;
    uint32_t j;
    bool handover;
    bool surface_problem = false;
    bool cap_problem = false;
    bool handover_problem = false;
    bool handover_unknown = false;
    bool sem_changed = false;
    bool extra_methods = false;
    bool extra_caps = false;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        consumer_hash == 0u || provider_hash == 0u || purpose == 0u ||
        (purpose & ~(uint32_t)LV_PROTOCOL_COMPARE_MASK) != 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    cons = ps_find_def_hash(st, consumer_hash);
    prov = ps_find_def_hash(st, provider_hash);
    if (cons == NULL || prov == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    handover = (purpose & (uint32_t)LV_PROTOCOL_COMPARE_HANDOVER) != 0u;
    /* Required methods: every consumer method must exist in provider by name
     * with an identical signature. */
    for (i = 0u; i < cons->method_count; ++i) {
        bool found = false;
        for (j = 0u; j < prov->method_count; ++j) {
            if (strcmp(cons->methods[i].name, prov->methods[j].name) == 0) {
                found = true;
                if (strcmp(cons->methods[i].signature,
                           prov->methods[j].signature) != 0) {
                    surface_problem = true;
                }
                break;
            }
        }
        if (!found) {
            surface_problem = true;
        }
    }
    /* Provider extra methods. */
    for (j = 0u; j < prov->method_count; ++j) {
        bool found = false;
        for (i = 0u; i < cons->method_count; ++i) {
            if (strcmp(cons->methods[i].name, prov->methods[j].name) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            extra_methods = true;
        }
    }
    if (extra_methods) {
        if (handover) {
            surface_problem = true;
        }
    }
    /* Capabilities: provider must cover every consumer capability. */
    for (i = 0u; i < cons->capability_count; ++i) {
        bool found = false;
        for (j = 0u; j < prov->capability_count; ++j) {
            if (strcmp(cons->caps[i].name, prov->caps[j].name) == 0 &&
                cons->caps[i].name_hash == prov->caps[j].name_hash) {
                found = true;
                break;
            }
        }
        if (!found) {
            cap_problem = true;
        }
    }
    for (j = 0u; j < prov->capability_count; ++j) {
        bool found = false;
        for (i = 0u; i < cons->capability_count; ++i) {
            if (strcmp(cons->caps[i].name, prov->caps[j].name) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            extra_caps = true;
        }
    }
    /* Semantics: any textual difference is UNDECIDABLE (never inferred equal). */
    if (strcmp(cons->semantics.applicable_scope,
               prov->semantics.applicable_scope) != 0 ||
        strcmp(cons->semantics.io, prov->semantics.io) != 0 ||
        strcmp(cons->semantics.pre_post, prov->semantics.pre_post) != 0 ||
        strcmp(cons->semantics.timing, prov->semantics.timing) != 0 ||
        strcmp(cons->semantics.effects, prov->semantics.effects) != 0 ||
        strcmp(cons->semantics.ownership, prov->semantics.ownership) != 0 ||
        strcmp(cons->semantics.observation, prov->semantics.observation) != 0) {
        sem_changed = true;
    }
    /* Handover class rules. */
    if (cons->handover_class == (uint32_t)LV_PROTOCOL_HANDOVER_UNKNOWN ||
        prov->handover_class == (uint32_t)LV_PROTOCOL_HANDOVER_UNKNOWN) {
        handover_unknown = true;
    } else if (prov->handover_class ==
                   (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY &&
               cons->handover_class !=
                   (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY) {
        handover_problem = true;
        reclassify = 1u;
    } else if (cons->handover_class ==
                   (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE &&
               prov->handover_class ==
                   (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS) {
        handover_problem = true;
    } else if (ps_handover_rank(prov->handover_class) != 0 &&
               ps_handover_rank(cons->handover_class) != 0 &&
               ps_handover_rank(prov->handover_class) <
                   ps_handover_rank(cons->handover_class)) {
        handover_problem = true;
    }
    if (surface_problem) {
        verdict = LV_TRI_PROBLEM;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_INCOMPATIBLE_SURFACE;
    } else if (cap_problem) {
        verdict = LV_TRI_PROBLEM;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_INCOMPATIBLE_CAPABILITY;
    } else if (handover_problem) {
        verdict = LV_TRI_PROBLEM;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_INCOMPATIBLE_HANDOVER;
    } else if (sem_changed) {
        verdict = LV_TRI_UNDECIDABLE;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_SEMANTICS_CHANGED;
    } else if (handover_unknown) {
        verdict = LV_TRI_UNDECIDABLE;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_UNDECIDABLE;
    } else if (extra_methods) {
        /* Only reachable for REQUIREMENT (HANDOVER rejects extras above). */
        verdict = LV_TRI_LEGAL;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_PROVIDER_SUPERSET;
        reclassify = 1u;
    } else if (extra_caps) {
        verdict = LV_TRI_LEGAL;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_CAPABILITY_ADDED;
    } else if (cons->content_hash == prov->content_hash) {
        verdict = LV_TRI_LEGAL;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_SAME;
    } else {
        /* Interface, semantics, capabilities and handover class are equal;
         * only non-normative metadata (e.g. major/minor labels) differs. */
        verdict = LV_TRI_LEGAL;
        kind = (uint32_t)LV_PROTOCOL_COMPAT_SAME;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = purpose;
    out->verdict = verdict;
    out->kind = kind;
    out->reclassify_required = reclassify;
    out->consumer_content_hash = cons->content_hash;
    out->consumer_interface_hash = cons->interface_hash;
    out->provider_content_hash = prov->content_hash;
    out->provider_interface_hash = prov->interface_hash;
    out->consumer_handover_class = cons->handover_class;
    out->provider_handover_class = prov->handover_class;
    lvmps_diag_clear(&out->diag);
    out->diag.status = LV_OK;
    out->diag.component = PS_COMPONENT;
    out->diag.component_version = PS_COMPONENT_VERSION;
    out->diag.location = loc;
    out->diag.detail = "protocol.compare";
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

/* ------------------------------------------------------------ instance ops */

static void ps_fill_inst_record(const ps_inst_slot *s,
                                lv_protocol_instance_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = s->state;
    out->handover_class = s->handover_class;
    out->instance_id = s->instance_id;
    out->realm = s->realm;
    out->cell = s->cell;
    out->protocol_version = s->protocol_version;
    out->content_hash = s->content_hash;
    out->interface_hash = s->interface_hash;
    out->generation = s->generation;
    out->control_gen = s->control_gen;
    out->created_op = s->created_op;
    out->governor = s->governor;
    out->protocol_id = s->protocol_id;
    out->member_count = s->member_count;
    out->exposed_method_count = s->exposed_count;
    out->remaining_requirement_count = s->remaining_count;
    out->members = s->members;
    out->exposed_methods = s->exposed_ptrs;
    out->remaining_requirements = s->remaining_ptrs;
    out->created_at = s->created_at;
    out->published_at = s->published_at;
    out->retired_at = s->retired_at;
}

static bool ps_inst_cell_ok(ps_state *st, lv_cell_id cell, uint64_t realm,
                            lv_cell_info *info, lv_diag *diag,
                            const char *loc) {
    if (lvmps_cell_core_get(st->cells, &cell, info) != LV_OK) {
        (void)ps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                      LVMPS_DETAIL_PROTOCOL_CANDIDATE, loc);
        return false;
    }
    if (info->mode == (uint32_t)LV_MODE_UNRESTRICTED) {
        /* Protocol instances live in restricted domains in M3; an
         * unrestricted Cell needs an explicit M4 grant and is not silently
         * accepted here. */
        (void)ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                      LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
        return false;
    }
    if (info->state == (uint32_t)LV_CELL_DESTROYED ||
        info->state == (uint32_t)LV_CELL_FAILED) {
        (void)ps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                      LVMPS_DETAIL_PROTOCOL_CANDIDATE, loc);
        return false;
    }
    if (info->id.realm != realm) {
        (void)ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                      LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
        return false;
    }
    if ((info->roles & (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE) == 0u) {
        (void)ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                      LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
        return false;
    }
    return true;
}

/* Validate composition members and exposed/remaining lists; returns false with
 * diag filled on failure. */
static bool ps_validate_composition(ps_state *st,
                                    const lv_protocol_instance_spec *spec,
                                    lv_diag *diag, const char *loc) {
    uint32_t i;
    uint32_t j;
    uint32_t k;
    uint32_t x;

    if (spec->member_count > st->max_members ||
        spec->exposed_method_count > st->max_members ||
        spec->remaining_requirement_count > st->max_members) {
        (void)ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_PROTOCOL_ARGS, loc);
        return false;
    }
    if ((spec->member_count > 0u && spec->members == NULL) ||
        (spec->exposed_method_count > 0u && spec->exposed_methods == NULL) ||
        (spec->remaining_requirement_count > 0u &&
         spec->remaining_requirements == NULL)) {
        (void)ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_DETAIL_PROTOCOL_ARGS, loc);
        return false;
    }
    if (spec->member_count == 0u &&
        (spec->exposed_method_count != 0u ||
         spec->remaining_requirement_count != 0u)) {
        (void)ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                      LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
        return false;
    }
    for (i = 0u; i < spec->member_count; ++i) {
        const lv_protocol_member_ref *m = &spec->members[i];
        ps_inst_slot *mi;
        if (m->flags != 0u || m->reserved != 0u || m->instance_id == 0u ||
            m->realm != spec->realm || m->content_hash == 0u) {
            (void)ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          LVMPS_DETAIL_PROTOCOL_ARGS, loc);
            return false;
        }
        for (j = 0u; j < i; ++j) {
            if (spec->members[j].instance_id == m->instance_id) {
                (void)ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
                return false;
            }
        }
        mi = ps_find_inst(st, m->instance_id);
        if (mi == NULL) {
            (void)ps_fail(st, diag, LV_E_OUT_OF_SCOPE,
                          LV_REASON_MISSING_COVERAGE,
                          LVMPS_DETAIL_PROTOCOL_MEMBER, loc);
            return false;
        }
        if (mi->realm != spec->realm) {
            (void)ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
            return false;
        }
        if (mi->state == (uint32_t)LV_PROTOCOL_INSTANCE_RETIRED) {
            (void)ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          LVMPS_DETAIL_PROTOCOL_PHASE, loc);
            return false;
        }
        if (mi->content_hash != m->content_hash) {
            (void)ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH,
                          LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
            return false;
        }
    }
    /* Same-name methods with different signatures across members conflict;
     * load order never overrides a declaration. */
    for (i = 0u; i < spec->member_count; ++i) {
        ps_inst_slot *a = ps_find_inst(st, spec->members[i].instance_id);
        ps_def_slot *da;
        if (a == NULL) {
            continue;
        }
        da = ps_find_def_hash(st, a->content_hash);
        if (da == NULL) {
            continue;
        }
        for (j = i + 1u; j < spec->member_count; ++j) {
            ps_inst_slot *b = ps_find_inst(st, spec->members[j].instance_id);
            ps_def_slot *db;
            if (b == NULL) {
                continue;
            }
            db = ps_find_def_hash(st, b->content_hash);
            if (db == NULL) {
                continue;
            }
            for (k = 0u; k < da->method_count; ++k) {
                for (x = 0u; x < db->method_count; ++x) {
                    if (strcmp(da->methods[k].name, db->methods[x].name) == 0 &&
                        strcmp(da->methods[k].signature,
                               db->methods[x].signature) != 0) {
                        (void)ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                                      LV_REASON_TYPE_MISMATCH,
                                      LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
                        return false;
                    }
                }
            }
        }
    }
    /* Exposed methods: unique, non-empty/bounded, and supplied by a member. */
    for (i = 0u; i < spec->exposed_method_count; ++i) {
        const char *name = spec->exposed_methods[i];
        bool supplied = false;
        if (!ps_ascii_text(name, LVMPS_PROTOCOL_METHOD_NAME_MAX, false)) {
            (void)ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH,
                          LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
            return false;
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(spec->exposed_methods[j], name) == 0) {
                (void)ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
                return false;
            }
        }
        for (k = 0u; k < spec->member_count && !supplied; ++k) {
            ps_inst_slot *mi = ps_find_inst(st, spec->members[k].instance_id);
            ps_def_slot *md;
            if (mi == NULL) {
                continue;
            }
            md = ps_find_def_hash(st, mi->content_hash);
            if (md == NULL) {
                continue;
            }
            for (x = 0u; x < md->method_count; ++x) {
                if (strcmp(md->methods[x].name, name) == 0) {
                    supplied = true;
                    break;
                }
            }
        }
        if (!supplied) {
            (void)ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                          LV_REASON_TYPE_MISMATCH,
                          LVMPS_DETAIL_PROTOCOL_MEMBER, loc);
            return false;
        }
    }
    for (i = 0u; i < spec->remaining_requirement_count; ++i) {
        const char *name = spec->remaining_requirements[i];
        if (!ps_ascii_text(name, LVMPS_PROTOCOL_METHOD_NAME_MAX, false)) {
            (void)ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          LVMPS_DETAIL_PROTOCOL_ARGS, loc);
            return false;
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(spec->remaining_requirements[j], name) == 0) {
                (void)ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH,
                              LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
                return false;
            }
        }
    }
    return true;
}

static lv_err ps_op_create_instance(void *ctx,
                                    const lv_protocol_instance_spec *spec,
                                    lv_protocol_instance_record *out,
                                    lv_diag *diag) {
    static const char *loc = "create_instance";
    ps_state *st;
    lv_err e;
    ps_inst_slot *slot = NULL;
    ps_def_slot *def;
    ps_domain_slot *dom;
    lv_cell_info cinfo;
    lv_mono_time now;
    uint32_t i;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) || spec == NULL ||
        spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u ||
        spec->realm == 0u || !lvmps_cell_id_valid(spec->cell) ||
        spec->protocol_version == 0u || spec->content_hash == 0u ||
        !ps_ascii_text(spec->protocol_id, LVMPS_PROTOCOL_ID_MAX, false) ||
        spec->handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    e = ps_check_gov(st, &spec->gov, spec->realm, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    dom = ps_find_domain(st, spec->realm);
    if (dom == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_PHASE, loc);
    }
    if (!ps_inst_cell_ok(st, spec->cell, spec->realm, &cinfo, diag, loc)) {
        (void)pthread_mutex_unlock(&st->lock);
        return diag != NULL ? diag->status : LV_E_STALE_HANDLE;
    }
    def = ps_find_def_key(st, spec->protocol_id, spec->protocol_version);
    if (def == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_PHASE, loc);
    }
    if (def->content_hash != spec->content_hash) {
        st->stat_identity_mismatches += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
    }
    if (def->handover_class != spec->handover_class) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
    }
    if (!ps_validate_composition(st, spec, diag, loc)) {
        lv_err werr = diag != NULL ? diag->status : LV_E_TYPE_MISMATCH;
        (void)pthread_mutex_unlock(&st->lock);
        return werr;
    }
    for (i = 0u; i < st->max_instances; ++i) {
        if (st->instances[i].used == 0u) {
            slot = &st->instances[i];
            break;
        }
    }
    if (slot == NULL) {
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_PROTOCOL_CAPACITY, loc);
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = 1u;
    slot->state = (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED;
    slot->handover_class = def->handover_class;
    slot->instance_id = ++st->next_instance_id;
    slot->realm = spec->realm;
    slot->cell = spec->cell;
    slot->protocol_version = def->protocol_version;
    slot->content_hash = def->content_hash;
    slot->interface_hash = def->interface_hash;
    slot->generation = cinfo.id.generation;
    slot->control_gen = dom->control_gen;
    slot->created_op = spec->gov.op;
    slot->governor = spec->gov.actor;
    (void)snprintf(slot->protocol_id, sizeof(slot->protocol_id), "%s",
                   def->id);
    slot->member_count = spec->member_count;
    for (i = 0u; i < spec->member_count; ++i) {
        slot->members[i] = spec->members[i];
    }
    slot->exposed_count = spec->exposed_method_count;
    for (i = 0u; i < spec->exposed_method_count; ++i) {
        (void)snprintf(slot->exposed[i], sizeof(slot->exposed[i]), "%s",
                       spec->exposed_methods[i]);
        slot->exposed_ptrs[i] = slot->exposed[i];
    }
    slot->remaining_count = spec->remaining_requirement_count;
    for (i = 0u; i < spec->remaining_requirement_count; ++i) {
        (void)snprintf(slot->remaining[i], sizeof(slot->remaining[i]), "%s",
                       spec->remaining_requirements[i]);
        slot->remaining_ptrs[i] = slot->remaining[i];
    }
    slot->created_at = now;
    st->stat_instances += 1u;
    ps_fill_inst_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_publish_instance(void *ctx, uint64_t instance_id,
                                     const lv_protocol_governance *gov,
                                     lv_protocol_instance_record *out,
                                     lv_diag *diag) {
    static const char *loc = "publish_instance";
    ps_state *st;
    lv_err e;
    ps_inst_slot *inst;
    lv_cell_info cinfo;
    lv_mono_time now;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        instance_id == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    inst = ps_find_inst(st, instance_id);
    if (inst == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    e = ps_check_gov(st, gov, inst->realm, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    if (inst->state != (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_STATE, loc);
    }
    if (ps_find_def_hash(st, inst->content_hash) == NULL ||
        ps_find_domain(st, inst->realm) == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_PHASE, loc);
    }
    if (!ps_inst_cell_ok(st, inst->cell, inst->realm, &cinfo, diag, loc)) {
        lv_err cerr = diag != NULL ? diag->status : LV_E_STALE_HANDLE;
        (void)pthread_mutex_unlock(&st->lock);
        return cerr;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    inst->state = (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED;
    inst->published_at = now;
    inst->generation = cinfo.id.generation;
    st->stat_published += 1u;
    ps_fill_inst_record(inst, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_withdraw_instance(void *ctx, uint64_t instance_id,
                                      const lv_protocol_governance *gov,
                                      const lv_protocol_attestation *att,
                                      lv_protocol_instance_record *out,
                                      lv_diag *diag) {
    static const char *loc = "withdraw_instance";
    ps_state *st;
    lv_err e;
    ps_inst_slot *inst;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        instance_id == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    inst = ps_find_inst(st, instance_id);
    if (inst == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    e = ps_check_gov(st, gov, inst->realm, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    if (inst->state != (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_STATE, loc);
    }
    e = ps_check_att(st, att, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    inst->state = (uint32_t)LV_PROTOCOL_INSTANCE_WITHDRAWN;
    st->stat_withdrawn += 1u;
    ps_fill_inst_record(inst, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_retire_instance(void *ctx, uint64_t instance_id,
                                    const lv_protocol_governance *gov,
                                    const lv_protocol_attestation *att,
                                    lv_protocol_instance_record *out,
                                    lv_diag *diag) {
    static const char *loc = "retire_instance";
    ps_state *st;
    lv_err e;
    ps_inst_slot *inst;
    lv_mono_time now;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        instance_id == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    inst = ps_find_inst(st, instance_id);
    if (inst == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    e = ps_check_gov(st, gov, inst->realm, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    if (inst->state != (uint32_t)LV_PROTOCOL_INSTANCE_WITHDRAWN) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_STATE, loc);
    }
    e = ps_check_att(st, att, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    inst->state = (uint32_t)LV_PROTOCOL_INSTANCE_RETIRED;
    inst->retired_at = now;
    st->stat_retired += 1u;
    ps_fill_inst_record(inst, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_get_instance(void *ctx, uint64_t instance_id,
                                 lv_protocol_instance_record *out,
                                 lv_diag *diag) {
    static const char *loc = "get_instance";
    ps_state *st;
    lv_err e;
    ps_inst_slot *inst;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        instance_id == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    inst = ps_find_inst(st, instance_id);
    if (inst == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    ps_fill_inst_record(inst, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_list_instances(void *ctx, uint64_t realm,
                                   lv_protocol_instance_record *out, size_t cap,
                                   size_t *out_count, lv_diag *diag) {
    static const char *loc = "list_instances";
    ps_state *st;
    lv_err e;
    size_t total = 0u;
    size_t written = 0u;
    uint32_t i;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out_count == NULL || (cap > 0u && out == NULL) ||
        (cap > 0u && !ps_out_size_ok(out, sizeof(*out)))) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    for (i = 0u; i < st->max_instances; ++i) {
        ps_inst_slot *s = &st->instances[i];
        if (s->used == 0u) {
            continue;
        }
        if (realm != 0u && s->realm != realm) {
            continue;
        }
        total += 1u;
        if (written < cap) {
            ps_fill_inst_record(s, &out[written]);
            written += 1u;
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (total > written) {
        if (diag != NULL) {
            diag->status = LV_E_ARENA_FULL;
            diag->reason = LV_REASON_CAPACITY;
            diag->component = PS_COMPONENT;
            diag->component_version = PS_COMPONENT_VERSION;
            diag->detail = LVMPS_DETAIL_PROTOCOL_CAPACITY;
            diag->location = loc;
        }
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

/* __CHUNK_B__ */
/* --------------------------------------------------- implementation claims */

static bool ps_pin_valid(const lv_type_pin *pin) {
    return pin != NULL && pin->struct_size == (uint32_t)sizeof(*pin) &&
           pin->format == LVMPS_TYPE_PIN_FORMAT_V1 && pin->reserved == 0u &&
           pin->type_id != 0u && pin->type_version != 0u;
}

static bool ps_pin_equal(const lv_type_pin *a, const lv_type_pin *b) {
    return a->type_id == b->type_id && a->type_version == b->type_version &&
           a->content_hash == b->content_hash;
}

static void ps_fill_impl_record(const ps_impl_slot *s,
                                lv_protocol_impl_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->cell = s->cell;
    out->load_id = s->load_id;
    out->realm = s->realm;
    out->plugin_id_hash = s->plugin_id_hash;
    out->plugin_id = s->plugin_id;
    out->plugin_version = s->plugin_version;
    out->handover_class = s->handover_class;
    out->impl_count = s->impl_count;
    out->type_pin_count = s->type_pin_count;
    out->impls = s->refs;
    out->type_pins = s->type_pins;
    out->declared_at_op = 0u;
}

static bool ps_impl_decl_equal(const ps_impl_slot *s,
                               const lv_protocol_impl_decl *d) {
    uint32_t i;
    uint32_t j;

    if (s->load_id != d->load_id || s->plugin_id_hash != d->plugin_id_hash ||
        s->plugin_version != d->plugin_version ||
        s->handover_class != d->handover_class ||
        s->impl_count != d->impl_count ||
        s->type_pin_count != d->type_pin_count ||
        strcmp(s->plugin_id, d->plugin_id) != 0) {
        return false;
    }
    for (i = 0u; i < s->type_pin_count; ++i) {
        if (!ps_pin_equal(&s->type_pins[i], &d->type_pins[i])) {
            return false;
        }
    }
    for (i = 0u; i < s->impl_count; ++i) {
        const lv_protocol_impl_ref *a = &s->refs[i];
        const lv_protocol_impl_ref *b = &d->impls[i];
        if (a->protocol_version != b->protocol_version ||
            a->content_hash != b->content_hash ||
            a->interface_hash != b->interface_hash ||
            a->capability_count != b->capability_count || a->flags != b->flags) {
            return false;
        }
        if (b->protocol_id == NULL || strcmp(a->protocol_id, b->protocol_id) != 0) {
            return false;
        }
        for (j = 0u; j < a->capability_count; ++j) {
            if (b->capabilities == NULL || b->capabilities[j] == NULL ||
                strcmp(a->capabilities[j], b->capabilities[j]) != 0) {
                return false;
            }
        }
    }
    return true;
}

static lv_err ps_op_register_implementation(void *ctx,
                                            const lv_protocol_impl_decl *decl,
                                            lv_protocol_impl_record *out,
                                            lv_diag *diag) {
    static const char *loc = "register_implementation";
    ps_state *st;
    lv_err e;
    lv_cell_info cinfo;
    ps_impl_slot *slot = NULL;
    ps_impl_slot *existing;
    uint32_t i;
    uint32_t j;
    uint32_t k;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) || decl == NULL ||
        decl->struct_size != (uint32_t)sizeof(*decl) || decl->flags != 0u ||
        decl->reserved != 0u || decl->reserved2 != 0u ||
        !lvmps_cell_id_valid(decl->cell) ||
        !ps_ascii_text(decl->plugin_id, LVMPS_PROTOCOL_ID_MAX, false) ||
        decl->plugin_id_hash !=
            lvmps_fnv1a64(decl->plugin_id, strlen(decl->plugin_id)) ||
        decl->plugin_version == 0u ||
        decl->handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY ||
        decl->impl_count == 0u || decl->impl_count > st->max_members ||
        decl->impls == NULL || decl->type_pin_count > st->max_members ||
        (decl->type_pin_count > 0u && decl->type_pins == NULL)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    e = ps_check_gov(st, &decl->gov, 0u, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    if (lvmps_cell_core_get(st->cells, &decl->cell, &cinfo) != LV_OK ||
        cinfo.state == (uint32_t)LV_CELL_DESTROYED ||
        cinfo.state == (uint32_t)LV_CELL_FAILED) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                       LVMPS_DETAIL_PROTOCOL_CANDIDATE, loc);
    }
    if (cinfo.id.realm != decl->gov.realm) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
    }
    for (i = 0u; i < decl->type_pin_count; ++i) {
        if (!ps_pin_valid(&decl->type_pins[i])) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_PROTOCOL_ARGS, loc);
        }
    }
    for (i = 0u; i < decl->impl_count; ++i) {
        const lv_protocol_impl_ref *r = &decl->impls[i];
        ps_def_slot *def;
        if (!ps_ascii_text(r->protocol_id, LVMPS_PROTOCOL_ID_MAX, false) ||
            r->protocol_version == 0u || r->content_hash == 0u ||
            r->flags != 0u || r->capability_count > PS_CAP_MAX ||
            (r->capability_count > 0u && r->capabilities == NULL)) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_PROTOCOL_ARGS, loc);
        }
        for (j = 0u; j < i; ++j) {
            if (decl->impls[j].content_hash == r->content_hash) {
                (void)pthread_mutex_unlock(&st->lock);
                return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
            }
        }
        def = ps_find_def_hash(st, r->content_hash);
        if (def == NULL) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_DETAIL_PROTOCOL_PHASE, loc);
        }
        if (strcmp(def->id, r->protocol_id) != 0 ||
            def->protocol_version != r->protocol_version) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
        }
        if (r->interface_hash != 0u &&
            r->interface_hash != def->interface_hash) {
            st->stat_identity_mismatches += 1u;
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
        }
        if (decl->handover_class != def->handover_class) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
        }
        for (j = 0u; j < r->capability_count; ++j) {
            const char *cap_name = r->capabilities[j];
            bool found = false;
            if (!ps_ascii_text(cap_name, LVMPS_PROTOCOL_CAPABILITY_NAME_MAX,
                               false)) {
                (void)pthread_mutex_unlock(&st->lock);
                return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_DETAIL_PROTOCOL_ARGS, loc);
            }
            for (k = 0u; k < j; ++k) {
                if (strcmp(r->capabilities[k], cap_name) == 0) {
                    (void)pthread_mutex_unlock(&st->lock);
                    return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
                }
            }
            for (k = 0u; k < def->capability_count; ++k) {
                if (strcmp(def->cap_name[k], cap_name) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                (void)pthread_mutex_unlock(&st->lock);
                return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
            }
        }
    }
    existing = ps_find_impl_cell(st, decl->cell);
    if (existing != NULL) {
        if (ps_impl_decl_equal(existing, decl)) {
            ps_fill_impl_record(existing, out);
            (void)pthread_mutex_unlock(&st->lock);
            if (diag != NULL) {
                lvmps_diag_clear(diag);
            }
            return LV_OK;
        }
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_CONFLICT, loc);
    }
    for (i = 0u; i < st->max_implementations; ++i) {
        if (st->impls[i].used == 0u) {
            slot = &st->impls[i];
            break;
        }
    }
    if (slot == NULL) {
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_PROTOCOL_CAPACITY, loc);
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = 1u;
    slot->cell = decl->cell;
    slot->load_id = decl->load_id;
    slot->realm = decl->gov.realm;
    slot->plugin_id_hash = decl->plugin_id_hash;
    slot->plugin_version = decl->plugin_version;
    slot->handover_class = decl->handover_class;
    slot->impl_count = decl->impl_count;
    slot->type_pin_count = decl->type_pin_count;
    slot->evidence = decl->declaration_evidence;
    (void)snprintf(slot->plugin_id, sizeof(slot->plugin_id), "%s",
                   decl->plugin_id);
    for (i = 0u; i < decl->impl_count; ++i) {
        const lv_protocol_impl_ref *r = &decl->impls[i];
        ps_impl_entry *pe = &slot->entries[i];
        (void)snprintf(pe->protocol_id, sizeof(pe->protocol_id), "%s",
                       r->protocol_id);
        pe->protocol_version = r->protocol_version;
        pe->content_hash = r->content_hash;
        pe->interface_hash = r->interface_hash;
        pe->flags = r->flags;
        pe->cap_count = r->capability_count;
        for (j = 0u; j < r->capability_count; ++j) {
            (void)snprintf(pe->cap_names[j], sizeof(pe->cap_names[j]), "%s",
                           r->capabilities[j]);
            pe->cap_ptrs[j] = pe->cap_names[j];
        }
        pe->ref.protocol_id = pe->protocol_id;
        pe->ref.protocol_version = pe->protocol_version;
        pe->ref.content_hash = pe->content_hash;
        pe->ref.interface_hash = pe->interface_hash;
        pe->ref.capability_count = pe->cap_count;
        pe->ref.flags = pe->flags;
        pe->ref.capabilities = pe->cap_ptrs;
        slot->refs[i] = pe->ref;
    }
    for (i = 0u; i < decl->type_pin_count; ++i) {
        slot->type_pins[i] = decl->type_pins[i];
    }
    st->stat_implementations += 1u;
    ps_fill_impl_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_revoke_implementation(void *ctx, lv_cell_id cell,
                                          uint64_t load_id,
                                          const lv_protocol_governance *gov,
                                          lv_diag *diag) {
    static const char *loc = "revoke_implementation";
    ps_state *st;
    lv_err e;
    ps_impl_slot *slot;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (!lvmps_cell_id_valid(cell)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    e = ps_check_gov(st, gov, 0u, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    slot = ps_find_impl_cell(st, cell);
    if (slot == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    if (slot->realm != gov->realm ||
        (load_id != 0u && load_id != slot->load_id)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    slot->used = 0u;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_get_implementation(void *ctx, lv_cell_id cell,
                                       lv_protocol_impl_record *out,
                                       lv_diag *diag) {
    static const char *loc = "get_implementation";
    ps_state *st;
    lv_err e;
    ps_impl_slot *slot;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        !lvmps_cell_id_valid(cell)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    slot = ps_find_impl_cell(st, cell);
    if (slot == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    ps_fill_impl_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}


/* ---------------------------------------------------------- module groups */

static int ps_cmp_u64(uint64_t a, uint64_t b) {
    return a < b ? -1 : (a > b ? 1 : 0);
}

static uint64_t ps_group_hash(const lv_module_group *g) {
    uint32_t order[PS_GROUP_PROTO_MAX];
    uint32_t type_order[PS_GROUP_TYPE_MAX];
    uint32_t conflict_order[PS_GROUP_CONFLICT_MAX];
    uint32_t i;
    uint32_t j;
    ps_canon c;

    if (!ps_canon_init(&c)) {
        return 0u;
    }
    ps_canon_raw(&c, LVMPS_PROTOCOL_GROUP_MAGIC,
                 strlen(LVMPS_PROTOCOL_GROUP_MAGIC));
    ps_canon_u32(&c, LVMPS_PROTOCOL_GROUP_FORMAT_V1);
    ps_canon_u32(&c, LVMPS_PROTOCOL_CONTRACT_VERSION);
    ps_canon_str(&c, g->group_id);
    ps_canon_u64(&c, g->group_version);
    ps_canon_u32(&c, g->match_mode);
    ps_canon_u32(&c, g->flags);
    for (i = 0u; i < g->protocol_count; ++i) {
        order[i] = i;
    }
    for (i = 1u; i < g->protocol_count; ++i) {
        uint32_t key = order[i];
        j = i;
        while (j > 0u) {
            const lv_group_protocol_req *a = &g->protocols[order[j - 1u]];
            const lv_group_protocol_req *b = &g->protocols[key];
            int cmp = strcmp(a->protocol_id, b->protocol_id);
            if (cmp == 0) {
                cmp = ps_cmp_u64(a->content_hash, b->content_hash);
            }
            if (cmp == 0) {
                cmp = ps_cmp_u64(a->protocol_version, b->protocol_version);
            }
            if (cmp <= 0) {
                break;
            }
            order[j] = order[j - 1u];
            j -= 1u;
        }
        order[j] = key;
    }
    ps_canon_u32(&c, g->protocol_count);
    for (i = 0u; i < g->protocol_count; ++i) {
        const lv_group_protocol_req *r = &g->protocols[order[i]];
        uint32_t cap_order[PS_GROUP_CAP_MAX];
        uint32_t k;
        ps_canon_str(&c, r->protocol_id);
        ps_canon_u64(&c, r->protocol_version);
        ps_canon_u64(&c, r->content_hash);
        ps_canon_u32(&c, r->flags);
        ps_canon_u32(&c, r->required_capability_count);
        for (k = 0u; k < r->required_capability_count; ++k) {
            cap_order[k] = k;
        }
        for (k = 1u; k < r->required_capability_count; ++k) {
            uint32_t key = cap_order[k];
            uint32_t m = k;
            while (m > 0u &&
                   strcmp(r->required_capabilities[cap_order[m - 1u]],
                          r->required_capabilities[key]) > 0) {
                cap_order[m] = cap_order[m - 1u];
                m -= 1u;
            }
            cap_order[m] = key;
        }
        for (k = 0u; k < r->required_capability_count; ++k) {
            ps_canon_str(&c, r->required_capabilities[cap_order[k]]);
        }
    }
    for (i = 0u; i < g->required_type_count; ++i) {
        type_order[i] = i;
    }
    for (i = 1u; i < g->required_type_count; ++i) {
        uint32_t key = type_order[i];
        j = i;
        while (j > 0u) {
            const lv_type_pin *a = &g->required_types[type_order[j - 1u]];
            const lv_type_pin *b = &g->required_types[key];
            int cmp = ps_cmp_u64(a->type_id, b->type_id);
            if (cmp == 0) {
                cmp = ps_cmp_u64(a->type_version, b->type_version);
            }
            if (cmp <= 0) {
                break;
            }
            type_order[j] = type_order[j - 1u];
            j -= 1u;
        }
        type_order[j] = key;
    }
    ps_canon_u32(&c, g->required_type_count);
    for (i = 0u; i < g->required_type_count; ++i) {
        const lv_type_pin *pin = &g->required_types[type_order[i]];
        ps_canon_u64(&c, pin->type_id);
        ps_canon_u64(&c, pin->type_version);
        ps_canon_u64(&c, pin->content_hash);
        ps_canon_u64(&c, 0u);
    }
    for (i = 0u; i < g->conflict_count; ++i) {
        conflict_order[i] = i;
    }
    for (i = 1u; i < g->conflict_count; ++i) {
        uint32_t key = conflict_order[i];
        j = i;
        while (j > 0u &&
               strcmp(g->conflict_protocol_ids[conflict_order[j - 1u]],
                      g->conflict_protocol_ids[key]) > 0) {
            conflict_order[j] = conflict_order[j - 1u];
            j -= 1u;
        }
        conflict_order[j] = key;
    }
    ps_canon_u32(&c, g->conflict_count);
    for (i = 0u; i < g->conflict_count; ++i) {
        ps_canon_str(&c, g->conflict_protocol_ids[conflict_order[i]]);
    }
    if (c.overflow) {
        ps_canon_free(&c);
        return 0u;
    }
    {
        uint64_t h = lvmps_fnv1a64(c.buf, c.len);
        ps_canon_free(&c);
        return h;
    }
}

static lv_err ps_validate_group(ps_state *st, const lv_module_group *g,
                                lv_diag *diag, const char *loc) {
    uint32_t i;
    uint32_t j;
    uint32_t k;

    if (g == NULL || g->struct_size != (uint32_t)sizeof(*g) || g->flags != 0u ||
        g->reserved != 0u || g->reserved2 != 0u ||
        !ps_ascii_text(g->group_id, LVMPS_MODULE_GROUP_ID_MAX, false) ||
        g->group_version == 0u ||
        (g->match_mode != (uint32_t)LV_GROUP_MATCH_ALL &&
         g->match_mode != (uint32_t)LV_GROUP_MATCH_ANY) ||
        g->protocol_count == 0u || g->protocol_count > PS_GROUP_PROTO_MAX ||
        g->protocols == NULL ||
        g->required_type_count > PS_GROUP_TYPE_MAX ||
        (g->required_type_count > 0u && g->required_types == NULL) ||
        g->conflict_count > PS_GROUP_CONFLICT_MAX ||
        (g->conflict_count > 0u && g->conflict_protocol_ids == NULL)) {
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    for (i = 0u; i < g->protocol_count; ++i) {
        const lv_group_protocol_req *r = &g->protocols[i];
        if (!ps_ascii_text(r->protocol_id, LVMPS_PROTOCOL_ID_MAX, false) ||
            r->content_hash == 0u || r->flags != 0u ||
            r->required_capability_count > PS_GROUP_CAP_MAX ||
            (r->required_capability_count > 0u &&
             r->required_capabilities == NULL)) {
            return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_DETAIL_PROTOCOL_ARGS, loc);
        }
        for (j = 0u; j < r->required_capability_count; ++j) {
            if (!ps_ascii_text(r->required_capabilities[j],
                               LVMPS_PROTOCOL_CAPABILITY_NAME_MAX, false)) {
                return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DETAIL_PROTOCOL_GROUP, loc);
            }
            for (k = 0u; k < j; ++k) {
                if (strcmp(r->required_capabilities[k],
                           r->required_capabilities[j]) == 0) {
                    return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_PROTOCOL_GROUP, loc);
                }
            }
        }
        for (j = 0u; j < i; ++j) {
            const lv_group_protocol_req *prev = &g->protocols[j];
            if (prev->content_hash == r->content_hash &&
                prev->protocol_version == r->protocol_version &&
                strcmp(prev->protocol_id, r->protocol_id) == 0) {
                return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DETAIL_PROTOCOL_GROUP, loc);
            }
        }
    }
    for (i = 0u; i < g->required_type_count; ++i) {
        if (!ps_pin_valid(&g->required_types[i])) {
            return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DETAIL_PROTOCOL_GROUP, loc);
        }
        for (j = 0u; j < i; ++j) {
            if (ps_pin_equal(&g->required_types[j], &g->required_types[i])) {
                return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DETAIL_PROTOCOL_GROUP, loc);
            }
        }
    }
    for (i = 0u; i < g->conflict_count; ++i) {
        if (!ps_ascii_text(g->conflict_protocol_ids[i],
                           LVMPS_PROTOCOL_ID_MAX, false)) {
            return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DETAIL_PROTOCOL_GROUP, loc);
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(g->conflict_protocol_ids[j],
                       g->conflict_protocol_ids[i]) == 0) {
                return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_DETAIL_PROTOCOL_GROUP, loc);
            }
        }
    }
    return LV_OK;
}

static void ps_fill_group_record(const ps_group_slot *s,
                                 lv_module_group_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->group_id = s->group_id;
    out->group_version = s->group_version;
    out->content_hash = s->content_hash;
    out->match_mode = s->match_mode;
    out->protocol_count = s->protocol_count;
    out->protocols = s->req_recs;
    out->required_type_count = s->required_type_count;
    out->required_types = s->required_types;
    out->conflict_count = s->conflict_count;
    out->conflict_protocol_ids = s->conflict_ptrs;
}

static lv_err ps_op_register_group(void *ctx, const lv_module_group *group,
                                   const lv_protocol_governance *gov,
                                   lv_module_group_record *out,
                                   lv_diag *diag) {
    static const char *loc = "register_group";
    ps_state *st;
    lv_err e;
    ps_group_slot *slot = NULL;
    ps_group_slot *existing;
    uint64_t hash;
    uint32_t i;
    uint32_t j;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out))) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    e = ps_check_gov(st, gov, 0u, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    e = ps_validate_group(st, group, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    hash = ps_group_hash(group);
    if (hash == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    existing = ps_find_group(st, group->group_id, group->group_version);
    if (existing != NULL) {
        if (existing->content_hash == hash) {
            ps_fill_group_record(existing, out);
            (void)pthread_mutex_unlock(&st->lock);
            if (diag != NULL) {
                lvmps_diag_clear(diag);
            }
            return LV_OK;
        }
        st->stat_identity_mismatches += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_DUPLICATE, loc);
    }
    for (i = 0u; i < st->max_groups; ++i) {
        if (st->groups[i].used == 0u) {
            slot = &st->groups[i];
            break;
        }
    }
    if (slot == NULL) {
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_PROTOCOL_CAPACITY, loc);
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = 1u;
    slot->match_mode = group->match_mode;
    slot->protocol_count = group->protocol_count;
    slot->required_type_count = group->required_type_count;
    slot->conflict_count = group->conflict_count;
    slot->group_version = group->group_version;
    slot->content_hash = hash;
    (void)snprintf(slot->group_id, sizeof(slot->group_id), "%s", group->group_id);
    for (i = 0u; i < group->protocol_count; ++i) {
        const lv_group_protocol_req *r = &group->protocols[i];
        ps_group_req *dst = &slot->reqs[i];
        (void)snprintf(dst->protocol_id, sizeof(dst->protocol_id), "%s",
                       r->protocol_id);
        dst->protocol_version = r->protocol_version;
        dst->content_hash = r->content_hash;
        dst->flag = r->flags;
        dst->cap_count = r->required_capability_count;
        for (j = 0u; j < r->required_capability_count; ++j) {
            (void)snprintf(dst->cap_names[j], sizeof(dst->cap_names[j]), "%s",
                           r->required_capabilities[j]);
            dst->cap_ptrs[j] = dst->cap_names[j];
        }
        slot->req_recs[i].protocol_id = dst->protocol_id;
        slot->req_recs[i].protocol_version = dst->protocol_version;
        slot->req_recs[i].content_hash = dst->content_hash;
        slot->req_recs[i].required_capability_count = dst->cap_count;
        slot->req_recs[i].flags = dst->flag;
        slot->req_recs[i].required_capabilities = dst->cap_ptrs;
    }
    for (i = 0u; i < group->required_type_count; ++i) {
        slot->required_types[i] = group->required_types[i];
    }
    for (i = 0u; i < group->conflict_count; ++i) {
        (void)snprintf(slot->conflict_ids[i], sizeof(slot->conflict_ids[i]),
                       "%s", group->conflict_protocol_ids[i]);
        slot->conflict_ptrs[i] = slot->conflict_ids[i];
    }
    st->stat_groups += 1u;
    ps_fill_group_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_get_group(void *ctx, const char *group_id,
                              uint64_t group_version,
                              lv_module_group_record *out, lv_diag *diag) {
    static const char *loc = "get_group";
    ps_state *st;
    lv_err e;
    ps_group_slot *slot;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        !ps_ascii_text(group_id, LVMPS_MODULE_GROUP_ID_MAX, false) ||
        group_version == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    slot = ps_find_group(st, group_id, group_version);
    if (slot == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    ps_fill_group_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static uint32_t ps_eval_candidate(ps_state *st, const ps_group_slot *g,
                                  const ps_impl_slot *impl,
                                  const char **detail_out) {
    uint32_t i;
    uint32_t j;
    uint32_t k;
    bool any_member = false;
    bool any_undecidable = false;
    bool any_not_member = false;
    const char *detail = "protocol.member";

    *detail_out = detail;
    if (impl == NULL) {
        return (uint32_t)LV_MEMBER_NOT_MEMBER;
    }
    for (i = 0u; i < impl->impl_count; ++i) {
        for (j = 0u; j < g->conflict_count; ++j) {
            if (strcmp(impl->entries[i].protocol_id,
                       g->conflict_ids[j]) == 0) {
                *detail_out = "protocol.conflict";
                return (uint32_t)LV_MEMBER_CONFLICT;
            }
        }
    }
    for (i = 0u; i < impl->impl_count; ++i) {
        const ps_impl_entry *pe = &impl->entries[i];
        ps_def_slot *def = ps_find_def_hash(st, pe->content_hash);
        if (def == NULL) {
            continue;
        }
        if (strcmp(def->id, pe->protocol_id) != 0 ||
            def->protocol_version != pe->protocol_version) {
            *detail_out = "protocol.conflict";
            return (uint32_t)LV_MEMBER_CONFLICT;
        }
        for (j = 0u; j < pe->cap_count; ++j) {
            bool found = false;
            for (k = 0u; k < def->capability_count; ++k) {
                if (strcmp(def->cap_name[k], pe->cap_names[j]) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                *detail_out = "protocol.conflict";
                return (uint32_t)LV_MEMBER_CONFLICT;
            }
        }
    }
    for (i = 0u; i < g->protocol_count; ++i) {
        const ps_group_req *r = &g->reqs[i];
        ps_def_slot *def = ps_find_def_hash(st, r->content_hash);
        const ps_impl_entry *hit = NULL;
        bool req_ok = true;
        bool req_unknown = false;
        if (def == NULL || strcmp(def->id, r->protocol_id) != 0 ||
            (r->protocol_version != 0u &&
             def->protocol_version != r->protocol_version)) {
            req_unknown = true;
        } else {
            for (j = 0u; j < impl->impl_count; ++j) {
                const ps_impl_entry *pe = &impl->entries[j];
                if (pe->content_hash == r->content_hash &&
                    strcmp(pe->protocol_id, r->protocol_id) == 0 &&
                    (r->protocol_version == 0u ||
                     pe->protocol_version == r->protocol_version)) {
                    hit = pe;
                    break;
                }
            }
            if (hit == NULL) {
                req_ok = false;
            } else {
                for (j = 0u; j < r->cap_count && req_ok; ++j) {
                    bool found = false;
                    for (k = 0u; k < hit->cap_count; ++k) {
                        if (strcmp(hit->cap_names[k], r->cap_names[j]) == 0) {
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        req_ok = false;
                    }
                }
            }
        }
        for (j = 0u; j < g->required_type_count; ++j) {
            const lv_type_pin *need = &g->required_types[j];
            bool found = false;
            for (k = 0u; k < impl->type_pin_count; ++k) {
                if (ps_pin_equal(&impl->type_pins[k], need)) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                req_ok = false;
            }
        }
        if (req_unknown) {
            any_undecidable = true;
        } else if (req_ok) {
            any_member = true;
        } else {
            any_not_member = true;
        }
    }
    if (g->match_mode == (uint32_t)LV_GROUP_MATCH_ANY) {
        if (any_member) {
            return (uint32_t)LV_MEMBER_MEMBER;
        }
        if (any_undecidable) {
            return (uint32_t)LV_MEMBER_UNDECIDABLE;
        }
        return (uint32_t)LV_MEMBER_NOT_MEMBER;
    }
    if (any_not_member) {
        return (uint32_t)LV_MEMBER_NOT_MEMBER;
    }
    if (any_undecidable) {
        return (uint32_t)LV_MEMBER_UNDECIDABLE;
    }
    return (uint32_t)LV_MEMBER_MEMBER;
}

static lv_reason ps_member_reason(uint32_t state) {
    if (state == (uint32_t)LV_MEMBER_MEMBER) {
        return LV_REASON_NONE;
    }
    if (state == (uint32_t)LV_MEMBER_UNDECIDABLE) {
        return LV_REASON_UNDECIDABLE;
    }
    if (state == (uint32_t)LV_MEMBER_CONFLICT) {
        return LV_REASON_TYPE_MISMATCH;
    }
    return LV_REASON_MISSING_COVERAGE;
}

static void ps_fill_member_eval(const ps_group_slot *g, lv_cell_id candidate,
                                const ps_impl_slot *impl, uint32_t state,
                                const char *detail, const char *loc,
                                lv_group_member_eval *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = state;
    out->reason = (uint32_t)ps_member_reason(state);
    out->group_id = g->group_id;
    out->group_version = g->group_version;
    out->group_content_hash = g->content_hash;
    out->candidate = candidate;
    out->plugin_id = impl != NULL ? impl->plugin_id : NULL;
    out->plugin_id_hash = impl != NULL ? impl->plugin_id_hash : 0u;
    out->diag.status = LV_OK;
    out->diag.reason = (lv_reason)out->reason;
    out->diag.component = PS_COMPONENT;
    out->diag.component_version = PS_COMPONENT_VERSION;
    out->diag.detail = detail;
    out->diag.location = loc;
}

static bool ps_candidate_live(ps_state *st, lv_cell_id candidate) {
    lv_cell_info info;

    if (lvmps_cell_core_get(st->cells, &candidate, &info) != LV_OK) {
        return false;
    }
    return info.state != (uint32_t)LV_CELL_DESTROYED &&
           info.state != (uint32_t)LV_CELL_FAILED;
}

static lv_err ps_op_evaluate_member(void *ctx, const char *group_id,
                                    uint64_t group_version,
                                    lv_cell_id candidate,
                                    lv_group_member_eval *out,
                                    lv_diag *diag) {
    static const char *loc = "evaluate_member";
    ps_state *st;
    lv_err e;
    ps_group_slot *g;
    ps_impl_slot *impl;
    uint32_t state;
    const char *detail = "protocol.member";

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        !ps_ascii_text(group_id, LVMPS_MODULE_GROUP_ID_MAX, false) ||
        group_version == 0u || !lvmps_cell_id_valid(candidate)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    g = ps_find_group(st, group_id, group_version);
    if (g == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    if (!ps_candidate_live(st, candidate)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                       LVMPS_DETAIL_PROTOCOL_CANDIDATE, loc);
    }
    impl = ps_find_impl_cell(st, candidate);
    state = ps_eval_candidate(st, g, impl, &detail);
    st->stat_member_evaluations += 1u;
    if (state == (uint32_t)LV_MEMBER_MEMBER) {
        st->stat_members += 1u;
    } else if (state == (uint32_t)LV_MEMBER_UNDECIDABLE) {
        st->stat_undecidable_members += 1u;
    } else if (state == (uint32_t)LV_MEMBER_CONFLICT) {
        st->stat_conflict_members += 1u;
    }
    ps_fill_member_eval(g, candidate, impl, state, detail, loc, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_classify(void *ctx, const char *group_id,
                             uint64_t group_version, uint64_t realm,
                             lv_group_member_eval *out, size_t cap,
                             size_t *out_count, lv_diag *diag) {
    static const char *loc = "classify";
    ps_state *st;
    lv_err e;
    ps_group_slot *g;
    size_t total = 0u;
    size_t written = 0u;
    uint32_t i;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out_count == NULL || (cap > 0u && out == NULL) ||
        (cap > 0u && !ps_out_size_ok(out, sizeof(*out))) ||
        !ps_ascii_text(group_id, LVMPS_MODULE_GROUP_ID_MAX, false) ||
        group_version == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    g = ps_find_group(st, group_id, group_version);
    if (g == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    for (i = 0u; i < st->max_implementations; ++i) {
        ps_impl_slot *impl = &st->impls[i];
        uint32_t state;
        const char *detail = "protocol.member";
        if (impl->used == 0u) {
            continue;
        }
        if (realm != 0u && impl->realm != realm) {
            continue;
        }
        total += 1u;
        state = ps_eval_candidate(st, g, impl, &detail);
        st->stat_member_evaluations += 1u;
        if (state == (uint32_t)LV_MEMBER_MEMBER) {
            st->stat_members += 1u;
        } else if (state == (uint32_t)LV_MEMBER_UNDECIDABLE) {
            st->stat_undecidable_members += 1u;
        } else if (state == (uint32_t)LV_MEMBER_CONFLICT) {
            st->stat_conflict_members += 1u;
        }
        if (written < cap) {
            ps_fill_member_eval(g, impl->cell, impl, state, detail, loc,
                                &out[written]);
            written += 1u;
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (total > written) {
        if (diag != NULL) {
            diag->status = LV_E_ARENA_FULL;
            diag->reason = LV_REASON_CAPACITY;
            diag->component = PS_COMPONENT;
            diag->component_version = PS_COMPONENT_VERSION;
            diag->detail = LVMPS_DETAIL_PROTOCOL_CAPACITY;
            diag->location = loc;
        }
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

static lv_err ps_op_remove_group(void *ctx, const char *group_id,
                                 uint64_t group_version,
                                 const lv_protocol_governance *gov,
                                 const lv_protocol_attestation *att,
                                 lv_diag *diag) {
    static const char *loc = "remove_group";
    ps_state *st;
    lv_err e;
    ps_group_slot *g;
    bool relations = false;
    uint32_t i;
    uint32_t j;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (!ps_ascii_text(group_id, LVMPS_MODULE_GROUP_ID_MAX, false) ||
        group_version == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    e = ps_check_gov(st, gov, 0u, diag, loc);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return e;
    }
    g = ps_find_group(st, group_id, group_version);
    if (g == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    for (i = 0u; i < st->max_instances && !relations; ++i) {
        ps_inst_slot *inst = &st->instances[i];
        if (inst->used == 0u ||
            inst->state != (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) {
            continue;
        }
        for (j = 0u; j < g->protocol_count; ++j) {
            if (g->reqs[j].content_hash == inst->content_hash) {
                relations = true;
                break;
            }
        }
    }
    if (relations || att != NULL) {
        e = ps_check_att(st, att, diag, loc);
        if (e != LV_OK) {
            (void)pthread_mutex_unlock(&st->lock);
            return e;
        }
    }
    g->used = 0u;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

/* ------------------------------------------------------------- domain table */

static void ps_fill_domain_record(const ps_domain_slot *d,
                                  lv_protocol_domain_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->realm = d->realm;
    out->domain_name = d->name;
    out->system_cell = d->system_cell;
    out->controller = d->controller;
    out->control_gen = d->control_gen;
    out->installed_at_op = d->installed_at_op;
    out->created_at = d->created_at;
}

static lv_err ps_op_register_domain(void *ctx,
                                    const lv_protocol_domain_spec *spec,
                                    lv_protocol_domain_record *out,
                                    lv_diag *diag) {
    static const char *loc = "register_domain";
    ps_state *st;
    lv_err e;
    ps_domain_slot *slot = NULL;
    lv_mono_time now;
    uint32_t i;
    bool has_controller;
    bool has_gen;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) || spec == NULL ||
        spec->struct_size != (uint32_t)sizeof(*spec) || spec->reserved != 0u ||
        (spec->flags & ~(uint32_t)LV_PROTOCOL_DOMAIN_FLAG_MASK) != 0u ||
        spec->realm == 0u || !lvmps_cell_id_valid(spec->system_cell) ||
        !ps_ascii_text(spec->domain_name, LVMPS_PROTOCOL_ID_MAX, false)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if ((spec->flags & (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT) == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
    }
    has_controller = lvmps_cell_id_valid(spec->controller);
    has_gen = spec->control_gen != 0u;
    if (has_controller != has_gen) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (has_controller && spec->controller.realm != spec->realm) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
    }
    if (ps_find_domain(st, spec->realm) != NULL) {
        st->stat_identity_mismatches += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_DETAIL_PROTOCOL_DUPLICATE, loc);
    }
    for (i = 0u; i < st->max_domains; ++i) {
        if (st->domains[i].used == 0u) {
            slot = &st->domains[i];
            break;
        }
    }
    if (slot == NULL) {
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_PROTOCOL_CAPACITY, loc);
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = 1u;
    slot->realm = spec->realm;
    slot->system_cell = spec->system_cell;
    slot->controller = spec->controller;
    slot->control_gen = spec->control_gen;
    slot->created_at = now;
    (void)snprintf(slot->name, sizeof(slot->name), "%s", spec->domain_name);
    st->stat_domains += 1u;
    ps_fill_domain_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_get_domain(void *ctx, uint64_t realm,
                               lv_protocol_domain_record *out,
                               lv_diag *diag) {
    static const char *loc = "get_domain";
    ps_state *st;
    lv_err e;
    ps_domain_slot *d;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) || realm == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    d = ps_find_domain(st, realm);
    if (d == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    ps_fill_domain_record(d, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

/* ------------------------------------------------------- meta installation */

static void ps_fill_meta_record(const ps_meta_slot *m,
                                lv_meta_install_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = m->outcome;
    out->install_id = m->install_id;
    out->realm = m->realm;
    out->old_control_gen = m->old_control_gen;
    out->new_control_gen = m->new_control_gen;
    out->old_controller = m->old_controller;
    out->new_controller = m->new_controller;
    out->candidate_cell = m->candidate_cell;
    out->candidate_content_hash = m->candidate_content_hash;
    out->rules_control_gen = m->rules_control_gen;
    out->kernel_auth_ref = m->kernel_auth_ref;
    out->checks_passed = m->checks_passed;
    out->checks_failed = m->checks_failed;
    out->mode = m->mode;
    out->op = m->op;
    out->actor = m->actor;
    out->evidence = m->evidence;
    out->installed_at = m->installed_at;
}

static bool ps_cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static lv_err ps_op_install_meta(void *ctx, const lv_meta_install_spec *spec,
                                 lv_meta_install_record *out,
                                 lv_diag *diag) {
    static const char *loc = "install_meta";
    ps_state *st;
    lv_err e;
    ps_domain_slot *dom;
    ps_meta_slot *slot = NULL;
    lv_cell_info cinfo;
    lv_mono_time now;
    uint32_t i;
    bool initial_root;
    bool replace;
    bool current;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) || spec == NULL ||
        spec->struct_size != (uint32_t)sizeof(*spec) || spec->reserved != 0u ||
        (spec->flags & ~(uint32_t)LV_META_INSTALL_FLAG_MASK) != 0u ||
        spec->realm == 0u || !lvmps_cell_id_valid(spec->candidate_cell) ||
        (spec->mode != (uint32_t)LV_MODE_RESTRICTED &&
         spec->mode != (uint32_t)LV_MODE_UNRESTRICTED)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    initial_root = (spec->flags & (uint32_t)LV_META_INSTALL_INITIAL_ROOT) != 0u;
    replace = (spec->flags & (uint32_t)LV_META_INSTALL_REPLACE) != 0u;
    if (initial_root == replace) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (spec->checks_failed != 0u ||
        (spec->checks_passed & ~(uint32_t)LV_BOOT_CHECK_MASK) != 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DETAIL_PROTOCOL_VALIDATE, loc);
    }
    if (!lvmps_op_id_valid(spec->gov.op) ||
        !lvmps_cell_id_valid(spec->gov.actor) ||
        spec->gov.auth_version == 0u ||
        (spec->gov.mode != (uint32_t)LV_MODE_RESTRICTED &&
         spec->gov.mode != (uint32_t)LV_MODE_UNRESTRICTED) ||
        spec->gov.struct_size != (uint32_t)sizeof(spec->gov) ||
        spec->gov.flags != 0u || spec->gov.reserved != 0u ||
        spec->gov.realm != spec->realm) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    dom = ps_find_domain(st, spec->realm);
    if (dom == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    current = lvmps_cell_id_valid(dom->controller) && dom->control_gen != 0u;
    if (initial_root) {
        if (current) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_DETAIL_PROTOCOL_PHASE, loc);
        }
        if (spec->old_control_gen != 0u || spec->rules_control_gen != 0u) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_DETAIL_PROTOCOL_VALIDATE, loc);
        }
        if (spec->gov.control_gen != 0u ||
            lvmps_cell_id_valid(spec->gov.controller)) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_DETAIL_PROTOCOL_CONTROL_STALE, loc);
        }
    } else {
        if (!current) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_DETAIL_PROTOCOL_PHASE, loc);
        }
        if (spec->gov.control_gen != dom->control_gen ||
            !ps_cell_eq(spec->gov.controller, dom->controller)) {
            st->stat_stale_control_rejects += 1u;
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_DETAIL_PROTOCOL_CONTROL_STALE, loc);
        }
        if (spec->old_control_gen != dom->control_gen) {
            st->stat_stale_control_rejects += 1u;
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_DETAIL_PROTOCOL_CONTROL_STALE, loc);
        }
        if (spec->rules_control_gen != dom->control_gen) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_DETAIL_PROTOCOL_VALIDATE, loc);
        }
        if (ps_cell_eq(spec->gov.actor, spec->candidate_cell)) {
            st->stat_self_publish_rejects += 1u;
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_DETAIL_PROTOCOL_SELF_PUBLISH, loc);
        }
    }
    if (spec->candidate_protocol_id != NULL &&
        !ps_ascii_text(spec->candidate_protocol_id, LVMPS_PROTOCOL_ID_MAX,
                       false)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (spec->rules_ref != NULL &&
        !ps_ascii_text(spec->rules_ref, LVMPS_PROTOCOL_ID_MAX, true)) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (lvmps_cell_core_get(st->cells, &spec->candidate_cell, &cinfo) != LV_OK ||
        cinfo.state == (uint32_t)LV_CELL_DESTROYED ||
        cinfo.state == (uint32_t)LV_CELL_FAILED) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                       LVMPS_DETAIL_PROTOCOL_CANDIDATE, loc);
    }
    if (cinfo.id.realm != spec->realm) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
    }
    if (spec->candidate_instance_id != 0u) {
        ps_inst_slot *ci = ps_find_inst(st, spec->candidate_instance_id);
        if (ci == NULL) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_OUT_OF_SCOPE,
                           LV_REASON_MISSING_COVERAGE,
                           LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
        }
        if (ci->realm != spec->realm) {
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_DETAIL_PROTOCOL_SCOPE, loc);
        }
        if ((spec->candidate_content_hash != 0u &&
             ci->content_hash != spec->candidate_content_hash) ||
            (spec->candidate_protocol_id != NULL &&
             strcmp(ci->protocol_id, spec->candidate_protocol_id) != 0) ||
            (spec->candidate_protocol_version != 0u &&
             ci->protocol_version != spec->candidate_protocol_version)) {
            st->stat_identity_mismatches += 1u;
            (void)pthread_mutex_unlock(&st->lock);
            return ps_fail(st, diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_TYPE_MISMATCH,
                           LVMPS_DETAIL_PROTOCOL_DEFINITION, loc);
        }
    }
    for (i = 0u; i < PS_META_INSTALL_MAX; ++i) {
        if (st->meta_installs[i].used == 0u) {
            slot = &st->meta_installs[i];
            break;
        }
    }
    if (slot == NULL) {
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_PROTOCOL_CAPACITY, loc);
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = 1u;
    slot->outcome = 1u;
    slot->checks_passed = spec->checks_passed;
    slot->checks_failed = spec->checks_failed;
    slot->mode = spec->mode;
    slot->install_id = ++st->next_install_id;
    slot->realm = spec->realm;
    slot->old_control_gen = dom->control_gen;
    slot->new_control_gen = dom->control_gen + 1u;
    slot->old_controller = dom->controller;
    slot->new_controller = spec->candidate_cell;
    slot->candidate_cell = spec->candidate_cell;
    slot->candidate_content_hash = spec->candidate_content_hash;
    slot->rules_control_gen = spec->rules_control_gen;
    slot->kernel_auth_ref = spec->kernel_auth_ref;
    slot->op = spec->gov.op;
    slot->actor = spec->gov.actor;
    slot->evidence = spec->evidence;
    slot->installed_at = now;
    dom->controller = spec->candidate_cell;
    dom->control_gen = slot->new_control_gen;
    dom->installed_at_op = spec->gov.op.sequence;
    st->stat_meta_installs += 1u;
    ps_fill_meta_record(slot, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_get_meta_install(void *ctx, uint64_t install_id,
                                     lv_meta_install_record *out,
                                     lv_diag *diag) {
    static const char *loc = "get_meta_install";
    ps_state *st;
    lv_err e;
    uint32_t i;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) ||
        install_id == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    for (i = 0u; i < PS_META_INSTALL_MAX; ++i) {
        if (st->meta_installs[i].used != 0u &&
            st->meta_installs[i].install_id == install_id) {
            ps_fill_meta_record(&st->meta_installs[i], out);
            (void)pthread_mutex_unlock(&st->lock);
            if (diag != NULL) {
                lvmps_diag_clear(diag);
            }
            return LV_OK;
        }
    }
    (void)pthread_mutex_unlock(&st->lock);
    return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                   LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
}

/* ------------------------------------------------------- live count helper */

static void ps_counts(const ps_state *st, uint64_t *defs, uint64_t *insts,
                      uint64_t *pub, uint64_t *wd, uint64_t *ret,
                      uint64_t *groups, uint64_t *impls, uint64_t *domains,
                      uint64_t *metas) {
    uint32_t i;

    *defs = 0u;
    *insts = 0u;
    *pub = 0u;
    *wd = 0u;
    *ret = 0u;
    *groups = 0u;
    *impls = 0u;
    *domains = 0u;
    *metas = 0u;
    for (i = 0u; i < st->max_definitions; ++i) {
        if (st->defs[i].used != 0u) {
            *defs += 1u;
        }
    }
    for (i = 0u; i < st->max_instances; ++i) {
        if (st->instances[i].used == 0u) {
            continue;
        }
        *insts += 1u;
        if (st->instances[i].state == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) {
            *pub += 1u;
        } else if (st->instances[i].state ==
                   (uint32_t)LV_PROTOCOL_INSTANCE_WITHDRAWN) {
            *wd += 1u;
        } else if (st->instances[i].state ==
                   (uint32_t)LV_PROTOCOL_INSTANCE_RETIRED) {
            *ret += 1u;
        }
    }
    for (i = 0u; i < st->max_groups; ++i) {
        if (st->groups[i].used != 0u) {
            *groups += 1u;
        }
    }
    for (i = 0u; i < st->max_implementations; ++i) {
        if (st->impls[i].used != 0u) {
            *impls += 1u;
        }
    }
    for (i = 0u; i < st->max_domains; ++i) {
        if (st->domains[i].used != 0u) {
            *domains += 1u;
        }
    }
    for (i = 0u; i < PS_META_INSTALL_MAX; ++i) {
        if (st->meta_installs[i].used != 0u) {
            *metas += 1u;
        }
    }
}

/* ------------------------------------------------------------- observation */

static lv_err ps_op_get_system_info(void *ctx, uint64_t realm,
                                    lv_protocol_system_info *out,
                                    lv_diag *diag) {
    static const char *loc = "get_system_info";
    ps_state *st;
    lv_err e;
    ps_domain_slot *dom;
    uint64_t defs;
    uint64_t insts;
    uint64_t pub;
    uint64_t wd;
    uint64_t ret;
    uint64_t groups;
    uint64_t impls;
    uint64_t domains;
    uint64_t metas;
    uint64_t r_insts = 0u;
    uint64_t r_pub = 0u;
    uint64_t r_impls = 0u;
    uint64_t r_metas = 0u;
    uint32_t i;
    lv_mono_time now;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) || realm == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    dom = ps_find_domain(st, realm);
    if (dom == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    ps_counts(st, &defs, &insts, &pub, &wd, &ret, &groups, &impls, &domains,
              &metas);
    for (i = 0u; i < st->max_instances; ++i) {
        if (st->instances[i].used != 0u && st->instances[i].realm == realm) {
            r_insts += 1u;
            if (st->instances[i].state ==
                (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) {
                r_pub += 1u;
            }
        }
    }
    for (i = 0u; i < st->max_implementations; ++i) {
        if (st->impls[i].used != 0u && st->impls[i].realm == realm) {
            r_impls += 1u;
        }
    }
    for (i = 0u; i < PS_META_INSTALL_MAX; ++i) {
        if (st->meta_installs[i].used != 0u &&
            st->meta_installs[i].realm == realm) {
            r_metas += 1u;
        }
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->realm = realm;
    out->control_gen = dom->control_gen;
    out->controller = dom->controller;
    out->system_cell = dom->system_cell;
    out->definition_count = defs;
    out->instance_count = r_insts;
    out->published_instances = r_pub;
    out->group_count = groups;
    out->implementation_count = r_impls;
    out->meta_install_count = r_metas;
    (void)lvmps_clock_mono(&now);
    out->sampled_at = now;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_selfcheck(void *ctx, uint64_t realm, uint32_t checks,
                              lv_meta_selfcheck_report *out, lv_diag *diag) {
    static const char *loc = "selfcheck";
    ps_state *st;
    lv_err e;
    uint32_t failed = 0u;
    uint64_t defs;
    uint64_t insts;
    uint64_t pub;
    uint64_t wd;
    uint64_t ret;
    uint64_t groups;
    uint64_t impls;
    uint64_t domains;
    uint64_t metas;
    uint32_t i;
    const char *first_detail = NULL;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out)) || checks == 0u ||
        (checks & ~(uint32_t)LV_META_SELFCHECK_ALL) != 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (realm != 0u && ps_find_domain(st, realm) == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DETAIL_PROTOCOL_UNKNOWN, loc);
    }
    ps_counts(st, &defs, &insts, &pub, &wd, &ret, &groups, &impls, &domains,
              &metas);
    if ((checks & (uint32_t)LV_META_SELFCHECK_GOVERNANCE) != 0u) {
        for (i = 0u; i < st->max_domains; ++i) {
            ps_domain_slot *d = &st->domains[i];
            if (d->used == 0u || (realm != 0u && d->realm != realm)) {
                continue;
            }
            if (d->control_gen == 0u || !lvmps_cell_id_valid(d->controller)) {
                failed |= (uint32_t)LV_META_SELFCHECK_GOVERNANCE;
                if (first_detail == NULL) {
                    first_detail = "protocol.governance";
                }
            }
        }
    }
    if ((checks & (uint32_t)LV_META_SELFCHECK_DEFINITIONS) != 0u) {
        for (i = 0u; i < st->max_definitions; ++i) {
            ps_def_slot *d = &st->defs[i];
            if (d->used == 0u) {
                continue;
            }
            if (d->method_count == 0u || d->content_hash == 0u ||
                d->interface_hash == 0u || d->id[0] == '\0') {
                failed |= (uint32_t)LV_META_SELFCHECK_DEFINITIONS;
                if (first_detail == NULL) {
                    first_detail = "protocol.definition";
                }
            }
        }
    }
    if ((checks & (uint32_t)LV_META_SELFCHECK_INSTANCES) != 0u) {
        for (i = 0u; i < st->max_instances; ++i) {
            ps_inst_slot *s = &st->instances[i];
            if (s->used == 0u || (realm != 0u && s->realm != realm)) {
                continue;
            }
            if (s->state < (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED ||
                s->state > (uint32_t)LV_PROTOCOL_INSTANCE_RETIRED ||
                ps_find_def_hash(st, s->content_hash) == NULL ||
                ps_find_domain(st, s->realm) == NULL ||
                (s->state >= (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED &&
                 s->published_at.boot_generation == 0u) ||
                (s->state == (uint32_t)LV_PROTOCOL_INSTANCE_RETIRED &&
                 s->retired_at.boot_generation == 0u)) {
                failed |= (uint32_t)LV_META_SELFCHECK_INSTANCES;
                if (first_detail == NULL) {
                    first_detail = "protocol.instance";
                }
            }
        }
    }
    if ((checks & (uint32_t)LV_META_SELFCHECK_GROUPS) != 0u) {
        for (i = 0u; i < st->max_groups; ++i) {
            ps_group_slot *g = &st->groups[i];
            if (g->used == 0u) {
                continue;
            }
            if (g->content_hash == 0u || g->protocol_count == 0u ||
                g->group_id[0] == '\0') {
                failed |= (uint32_t)LV_META_SELFCHECK_GROUPS;
                if (first_detail == NULL) {
                    first_detail = "protocol.group";
                }
            }
        }
    }
    if ((checks & (uint32_t)LV_META_SELFCHECK_IMPLS) != 0u) {
        for (i = 0u; i < st->max_implementations; ++i) {
            ps_impl_slot *s = &st->impls[i];
            uint32_t j;
            if (s->used == 0u || (realm != 0u && s->realm != realm)) {
                continue;
            }
            if (s->impl_count == 0u || s->plugin_id[0] == '\0' ||
                s->plugin_id_hash !=
                    lvmps_fnv1a64(s->plugin_id, strlen(s->plugin_id))) {
                failed |= (uint32_t)LV_META_SELFCHECK_IMPLS;
                if (first_detail == NULL) {
                    first_detail = "protocol.impl";
                }
                continue;
            }
            for (j = 0u; j < s->impl_count; ++j) {
                ps_def_slot *d = ps_find_def_hash(st, s->refs[j].content_hash);
                if (d == NULL || strcmp(d->id, s->refs[j].protocol_id) != 0) {
                    failed |= (uint32_t)LV_META_SELFCHECK_IMPLS;
                    if (first_detail == NULL) {
                        first_detail = "protocol.impl";
                    }
                }
            }
        }
    }
    if ((checks & (uint32_t)LV_META_SELFCHECK_DOMAINS) != 0u) {
        for (i = 0u; i < st->max_domains; ++i) {
            ps_domain_slot *d = &st->domains[i];
            if (d->used == 0u || (realm != 0u && d->realm != realm)) {
                continue;
            }
            if (d->realm == 0u || d->name[0] == '\0' ||
                !lvmps_cell_id_valid(d->system_cell) || d->control_gen == 0u) {
                failed |= (uint32_t)LV_META_SELFCHECK_DOMAINS;
                if (first_detail == NULL) {
                    first_detail = "protocol.domain";
                }
            }
        }
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->checks = checks;
    out->failed = failed;
    out->definition_count = defs;
    out->instance_count = insts;
    out->published_instances = pub;
    out->group_count = groups;
    out->implementation_count = impls;
    out->domain_count = domains;
    out->meta_install_count = metas;
    lvmps_diag_clear(&out->diag);
    out->diag.status = failed != 0u ? LV_E_INTERNAL : LV_OK;
    out->diag.reason = failed != 0u ? LV_REASON_INTERNAL : LV_REASON_NONE;
    out->diag.component = PS_COMPONENT;
    out->diag.component_version = PS_COMPONENT_VERSION;
    out->diag.detail = first_detail != NULL ? first_detail : "protocol.selfcheck";
    out->diag.location = loc;
    if (failed != 0u) {
        if (diag != NULL) {
            *diag = out->diag;
        }
        (void)pthread_mutex_unlock(&st->lock);
        st->stat_rejected += 1u;
        return LV_E_INTERNAL;
    }
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err ps_op_stats(void *ctx, lv_protocol_system_stats *out,
                          lv_diag *diag) {
    static const char *loc = "stats";
    ps_state *st;
    lv_err e;
    uint64_t defs;
    uint64_t insts;
    uint64_t pub;
    uint64_t wd;
    uint64_t ret;
    uint64_t groups;
    uint64_t impls;
    uint64_t domains;
    uint64_t metas;

    e = ps_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !ps_out_size_ok(out, sizeof(*out))) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    ps_counts(st, &defs, &insts, &pub, &wd, &ret, &groups, &impls, &domains,
              &metas);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->definitions = defs;
    out->instances = insts;
    out->published = pub;
    out->withdrawn = wd;
    out->retired = ret;
    out->groups = groups;
    out->implementations = impls;
    out->domains = domains;
    out->meta_installs = metas;
    out->rejected_operations = st->stat_rejected;
    out->identity_mismatches = st->stat_identity_mismatches;
    out->stale_control_rejects = st->stat_stale_control_rejects;
    out->self_publish_rejects = st->stat_self_publish_rejects;
    out->member_evaluations = st->stat_member_evaluations;
    out->members = st->stat_members;
    out->undecidable_members = st->stat_undecidable_members;
    out->conflict_members = st->stat_conflict_members;
    out->capacity_rejects = st->stat_capacity_rejects;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

/* --------------------------------------------------------------- lifecycle */

static lv_err ps_op_configure(void *ctx, const lv_protocol_system_config *cfg,
                              lv_diag *diag) {
    static const char *loc = "configure";
    ps_state *st = (ps_state *)ctx;
    uint32_t defs;
    uint32_t insts;
    uint32_t groups;
    uint32_t impls;
    uint32_t domains;

    if (st == NULL || st->magic != PS_MAGIC) {
        return ps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return ps_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    if (st->configured != 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_DETAIL_PROTOCOL_STATE, loc);
    }
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u || cfg->cells == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_DETAIL_PROTOCOL_ARGS, loc);
    }
    defs = cfg->max_definitions != 0u ? cfg->max_definitions
                                      : LVMPS_PROTOCOL_SYSTEM_MAX_DEFINITIONS;
    insts = cfg->max_instances != 0u ? cfg->max_instances
                                     : LVMPS_PROTOCOL_SYSTEM_MAX_INSTANCES;
    groups = cfg->max_groups != 0u ? cfg->max_groups
                                   : LVMPS_PROTOCOL_SYSTEM_MAX_GROUPS;
    impls = cfg->max_implementations != 0u
                ? cfg->max_implementations
                : LVMPS_PROTOCOL_SYSTEM_MAX_IMPLEMENTATIONS;
    domains = cfg->max_domains != 0u ? cfg->max_domains
                                     : LVMPS_PROTOCOL_SYSTEM_MAX_DOMAINS;
    if (defs > LVMPS_PROTOCOL_SYSTEM_MAX_DEFINITIONS) {
        defs = LVMPS_PROTOCOL_SYSTEM_MAX_DEFINITIONS;
    }
    if (insts > LVMPS_PROTOCOL_SYSTEM_MAX_INSTANCES) {
        insts = LVMPS_PROTOCOL_SYSTEM_MAX_INSTANCES;
    }
    if (groups > LVMPS_PROTOCOL_SYSTEM_MAX_GROUPS) {
        groups = LVMPS_PROTOCOL_SYSTEM_MAX_GROUPS;
    }
    if (impls > LVMPS_PROTOCOL_SYSTEM_MAX_IMPLEMENTATIONS) {
        impls = LVMPS_PROTOCOL_SYSTEM_MAX_IMPLEMENTATIONS;
    }
    if (domains > LVMPS_PROTOCOL_SYSTEM_MAX_DOMAINS) {
        domains = LVMPS_PROTOCOL_SYSTEM_MAX_DOMAINS;
    }
    st->defs = (ps_def_slot *)calloc(defs, sizeof(ps_def_slot));
    st->instances = (ps_inst_slot *)calloc(insts, sizeof(ps_inst_slot));
    st->groups = (ps_group_slot *)calloc(groups, sizeof(ps_group_slot));
    st->impls = (ps_impl_slot *)calloc(impls, sizeof(ps_impl_slot));
    st->domains = (ps_domain_slot *)calloc(domains, sizeof(ps_domain_slot));
    st->meta_installs =
        (ps_meta_slot *)calloc(PS_META_INSTALL_MAX, sizeof(ps_meta_slot));
    if (st->defs == NULL || st->instances == NULL || st->groups == NULL ||
        st->impls == NULL || st->domains == NULL ||
        st->meta_installs == NULL) {
        free(st->defs);
        free(st->instances);
        free(st->groups);
        free(st->impls);
        free(st->domains);
        free(st->meta_installs);
        st->defs = NULL;
        st->instances = NULL;
        st->groups = NULL;
        st->impls = NULL;
        st->domains = NULL;
        st->meta_installs = NULL;
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return ps_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_DETAIL_PROTOCOL_CAPACITY, loc);
    }
    st->max_definitions = defs;
    st->max_instances = insts;
    st->max_groups = groups;
    st->max_implementations = impls;
    st->max_domains = domains;
    st->max_members = LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS;
    st->arena = cfg->arena;
    st->cells = cfg->cells;
    st->gate = cfg->gate;
    st->faults = cfg->faults;
    st->boot_generation = lvmps_boot_generation();
    st->configured = 1u;
    (void)lvmps_host_service_register((uint32_t)LV_HOST_SVC_PROTOCOL_SYSTEM,
                                      &st->ops, st->arena, st->cells,
                                      st->gate);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

lv_err lvmps_protocol_system_create(void **out_state,
                                    const lv_protocol_system_ops **out_ops) {
    ps_state *st;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    st = (ps_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->magic = PS_MAGIC;
    st->ops.api_version = LVMPS_PROTOCOL_SYSTEM_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_protocol_system_ops);
    st->ops.ctx = st;
    st->ops.configure = ps_op_configure;
    st->ops.register_definition = ps_op_register_definition;
    st->ops.get_definition = ps_op_get_definition;
    st->ops.get_definition_by_hash = ps_op_get_definition_by_hash;
    st->ops.compare_definitions = ps_op_compare_definitions;
    st->ops.create_instance = ps_op_create_instance;
    st->ops.publish_instance = ps_op_publish_instance;
    st->ops.withdraw_instance = ps_op_withdraw_instance;
    st->ops.retire_instance = ps_op_retire_instance;
    st->ops.get_instance = ps_op_get_instance;
    st->ops.list_instances = ps_op_list_instances;
    st->ops.register_implementation = ps_op_register_implementation;
    st->ops.revoke_implementation = ps_op_revoke_implementation;
    st->ops.get_implementation = ps_op_get_implementation;
    st->ops.register_group = ps_op_register_group;
    st->ops.get_group = ps_op_get_group;
    st->ops.evaluate_member = ps_op_evaluate_member;
    st->ops.classify = ps_op_classify;
    st->ops.remove_group = ps_op_remove_group;
    st->ops.register_domain = ps_op_register_domain;
    st->ops.get_domain = ps_op_get_domain;
    st->ops.install_meta = ps_op_install_meta;
    st->ops.get_meta_install = ps_op_get_meta_install;
    st->ops.get_system_info = ps_op_get_system_info;
    st->ops.selfcheck = ps_op_selfcheck;
    st->ops.stats = ps_op_stats;
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

void lvmps_protocol_system_destroy(void *state) {
    ps_state *st = (ps_state *)state;

    if (st == NULL || st->magic != PS_MAGIC) {
        return;
    }
    if (st->configured != 0u) {
        lvmps_host_service_unregister(
            (uint32_t)LV_HOST_SVC_PROTOCOL_SYSTEM, &st->ops);
    }
    free(st->defs);
    free(st->instances);
    free(st->groups);
    free(st->impls);
    free(st->domains);
    free(st->meta_installs);
    st->magic = 0u;
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
}

const lv_protocol_system_ops *lvmps_protocol_system_ops_for(
    const lv_arena *arena, lv_cell_core *cells, lv_gate *gate) {
    return (const lv_protocol_system_ops *)lvmps_host_service_lookup(
        (uint32_t)LV_HOST_SVC_PROTOCOL_SYSTEM, arena, cells, gate);
}
