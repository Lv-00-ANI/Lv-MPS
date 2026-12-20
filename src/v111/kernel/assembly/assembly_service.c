/* lv-MPS v1.11 assembly service (nine stages, four-segment config).
 *
 * Implements kernel/assembly.h. One heap-backed instance per op state guarded
 * by an instance mutex; each begin() normalizes and freezes a request by
 * stable identity (supporting permutation invariance), advance() executes the
 * next stage deterministically and on failure runs reverse withdrawal of the
 * completed stages of this attempt. Definitions are append-only and never
 * deleted by rollback; newly published instances/slots/admissions/impls are
 * undone in reverse; any undo failure becomes residual responsibility
 * (ISOLATED + cleanup_ref). Sibling kernel services are bound by instance key
 * (arena/cells/gate) through the host binding table; absent or ambiguous
 * bindings fail closed.
 *
 * ASCII-only by contract.
 */
#include "internal/assembly/assembly_internal.h"
#include "internal/assembly/assembly_lookup.h"
#include "internal/assembly/assembly_verify_internal.h"
#include "internal/cell/gate_internal.h"
#include "internal/constraint/constraint_internal.h"
#include "internal/protocol/protocol_internal.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/protocol.h>

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Weak instance-keyed slots lookup provided by kplug.slots_handover's host
 * side; absent symbol => slot entries fail closed. */
extern const lv_slots_ops *lvmps_slots_ops_for(const lv_arena *arena,
                                               lv_cell_core *cells,
                                               lv_gate *gate)
    __attribute__((weak));

#define ASM_COMPONENT "lvmps.kernel.assembly"
#define ASM_COMPONENT_VERSION 1u
#define ASM_MAGIC 0x41534D31u
#define ASM_DEFAULT_MAX_ASSEMBLIES 16u
#define ASM_MAX_ASSEMBLIES 32u
#define ASM_STR_BUF 97u
#define ASM_VAL_BUF 513u
#define ASM_CFG_RAW_MAX 1024u
#define ASM_CFG_MERGED_MAX LVMPS_ASSEMBLY_MAX_CONFIG_ENTRIES
#define ASM_DEF_MAX LVMPS_ASSEMBLY_MAX_DEFINITIONS
#define ASM_GROUP_MAX LVMPS_ASSEMBLY_MAX_GROUPS
#define ASM_IMPL_MAX LVMPS_ASSEMBLY_MAX_IMPLEMENTATIONS
#define ASM_COMP_MAX LVMPS_ASSEMBLY_MAX_COMPONENTS
#define ASM_GB_MAX LVMPS_ASSEMBLY_MAX_GROUP_BINDINGS
#define ASM_ADM_MAX LVMPS_ASSEMBLY_MAX_ADMISSIONS
#define ASM_ENTRY_MAX LVMPS_ASSEMBLY_MAX_ENTRIES
#define ASM_STAGE_COUNT LVMPS_ASSEMBLY_STAGE_COUNT

typedef struct asm_cfg_cell {
    char key[ASM_STR_BUF];
    char value[ASM_VAL_BUF];
    char carrier[ASM_STR_BUF];
    char location[ASM_STR_BUF];
    char scope[ASM_STR_BUF];
    uint32_t segment;
    uint32_t reserved;
    uint64_t version;
} asm_cfg_cell;

typedef struct asm_method {
    char name[LVMPS_PROTOCOL_METHOD_NAME_MAX + 1u];
    char sig[LVMPS_PROTOCOL_SIGNATURE_MAX + 1u];
    uint32_t flags;
    uint32_t effect;
} asm_method;

typedef struct asm_cap {
    char name[LVMPS_PROTOCOL_CAPABILITY_NAME_MAX + 1u];
    uint64_t hash;
    uint32_t flags;
    uint32_t reserved;
} asm_cap;

typedef struct asm_def {
    char id[ASM_STR_BUF];
    uint64_t version;
    uint32_t major;
    uint32_t minor;
    uint32_t handover_class;
    uint32_t method_count;
    uint32_t cap_count;
    uint32_t pad;
    asm_method methods[LVMPS_PROTOCOL_METHOD_MAX];
    asm_cap caps[LVMPS_PROTOCOL_CAPABILITY_MAX];
    char sem[7][LVMPS_PROTOCOL_TEXT_MAX + 1u];
} asm_def;

typedef struct asm_greq {
    char id[ASM_STR_BUF];
    uint64_t version;
    uint64_t content_hash;
    uint32_t cap_count;
    uint32_t pad;
    char cap_names[LVMPS_MODULE_GROUP_CAPABILITY_MAX][LVMPS_PROTOCOL_CAPABILITY_NAME_MAX + 1u];
} asm_greq;

typedef struct asm_grp {
    char id[ASM_STR_BUF];
    uint64_t version;
    uint32_t match_mode;
    uint32_t proto_count;
    uint32_t type_count;
    uint32_t conflict_count;
    asm_greq reqs[LVMPS_MODULE_GROUP_PROTOCOL_MAX];
    lv_type_pin types[LVMPS_MODULE_GROUP_TYPE_MAX];
    char conflicts[LVMPS_MODULE_GROUP_CONFLICT_MAX][ASM_STR_BUF];
} asm_grp;

typedef struct asm_iref {
    char id[ASM_STR_BUF];
    uint64_t version;
    uint64_t content_hash;
    uint64_t interface_hash;
    uint32_t cap_count;
    uint32_t flags;
    char caps[LVMPS_PROTOCOL_CAPABILITY_MAX][LVMPS_PROTOCOL_CAPABILITY_NAME_MAX + 1u];
} asm_iref;

typedef struct asm_impl {
    lv_cell_id cell;
    uint64_t load_id;
    char plugin_id[ASM_STR_BUF];
    uint64_t plugin_hash;
    uint32_t plugin_version;
    uint32_t handover_class;
    uint32_t impl_count;
    uint32_t type_pin_count;
    uint32_t roles;
    uint32_t pad;
    lv_type_pin pins[LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS];
    asm_iref refs[LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS];
} asm_impl;

typedef struct asm_comp {
    lv_cell_id cell;
    uint32_t roles;
    uint32_t flags;
} asm_comp;

typedef struct asm_gb {
    char id[ASM_STR_BUF];
    uint64_t version;
} asm_gb;

typedef struct asm_adm {
    lv_cell_id cell;
    lv_type_pin type_pin;
    uint64_t auth_version;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t disposal_version;
    uint64_t service_gen;
    uint32_t mode;
    uint32_t view_entry_count;
    lv_allow_view_spec view;
    lv_allow_entry view_entries[LVMPS_ALLOW_VIEW_MAX_ENTRIES];
    lv_evidence evidence;
} asm_adm;

typedef struct asm_entry {
    lv_cell_id provider;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t slot_id;
    char service_key[ASM_STR_BUF];
    uint32_t flags;
    uint32_t pad;
} asm_entry;

typedef struct asm_new_group {
    char id[ASM_STR_BUF];
    uint64_t version;
    uint32_t undone;
    uint32_t pad;
} asm_new_group;

typedef struct asm_new_impl {
    lv_cell_id cell;
    uint64_t load_id;
    uint32_t undone;
    uint32_t pad;
} asm_new_impl;

typedef struct asm_new_inst {
    uint64_t instance_id;
    uint32_t published;
    uint32_t pad;
} asm_new_inst;

typedef struct asm_act_comp {
    lv_cell_id cell;
    uint32_t undone;
    uint32_t pad;
} asm_act_comp;

typedef struct asm_adm_led {
    lv_cell_id cell;
    uint64_t view_id;
    uint64_t view_version;
    uint64_t old_view_id;
    uint64_t old_view_version;
    uint32_t installed;
    uint32_t had_old;
    lv_gate_versions old_ver;
} asm_adm_led;

typedef struct asm_bound {
    uint64_t slot_id;
    uint32_t bound;
    uint32_t pad;
} asm_bound;

typedef struct asm_rec {
    uint32_t used;
    uint32_t state;
    uint32_t stages_completed;
    uint32_t stage_failed;
    uint64_t id;
    uint64_t realm;
    uint64_t config_version;
    lv_cell_id parent;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    lv_mono_time started_at;
    lv_mono_time finished_at;
    lv_err last_error;
    uint32_t last_reason;
    uint64_t items_expected;
    uint64_t items_executed;
    uint64_t items_failed;
    uint64_t items_undone;
    uint64_t residual_items;
    uint64_t cleanup_ref;
    lv_assembly_stage_record stages[ASM_STAGE_COUNT];
    uint32_t cfg_raw_count;
    uint32_t cfg_count;
    asm_cfg_cell *cfg;
    uint32_t def_count;
    asm_def *defs;
    uint32_t group_count;
    asm_grp *groups;
    uint32_t impl_count;
    asm_impl *impls;
    uint32_t comp_count;
    asm_comp *comps;
    uint32_t gb_count;
    asm_gb *gbs;
    uint32_t adm_count;
    asm_adm *adms;
    uint32_t entry_count;
    asm_entry *entries;
    uint32_t ng_count;
    asm_new_group *new_groups;
    uint32_t ni_count;
    asm_new_impl *new_impls;
    uint32_t ninst_count;
    asm_new_inst *new_insts;
    uint32_t act_count;
    asm_act_comp *act_comps;
    uint32_t adm_led_count;
    asm_adm_led *adm_led;
    uint32_t bound_count;
    asm_bound *bound;
    /* M10 C2: stored stage-8 verification reports (retained for the assembly
     * record lifetime, including after failure/abort/rollback). */
    lv_assembly_verify_report vreports[ASM_ADM_MAX];
    uint32_t vreport_present[ASM_ADM_MAX];
} asm_rec;

typedef struct asm_state {
    lv_assembly_ops ops; /* first member: ops.ctx == state */
    uint32_t magic;
    uint32_t configured;
    pthread_mutex_t lock;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    uint32_t max_assemblies;
    uint64_t next_id;
    asm_rec *asms;
    /* Service-owned merged-config result backing the pointers of the last
     * merge_config() call (valid until the next merge_config()/destroy). */
    asm_cfg_cell *merge_buf;
    uint32_t merge_buf_count;
    /* cumulative counters */
    uint64_t stat_attempts;
    uint64_t stat_stage_failures;
    uint64_t stat_rollbacks;
    uint64_t stat_residual_items;
    uint64_t stat_config_merges;
    uint64_t stat_config_rejects;
    uint64_t stat_entry_enables;
    uint64_t stat_admission_installs;
    uint64_t stat_capacity_rejects;
    /* M10 C2: optional explicit verifier (borrowed ctx) or the default
     * real-service verifier environment. */
    lv_assembly_verifier verifier;
    uint32_t has_verifier;
    uint32_t reserved_v;
    lvmps_assembly_verify_env venv;
} asm_state;

/* --------------------------------------------------------------- diagnostics */

static lv_err asm_fail(asm_state *st, lv_diag *diag, lv_err err,
                       lv_reason reason, const char *detail,
                       const char *location) {
    lvmps_diag_clear(diag);
    if (diag != NULL) {
        diag->status = err;
        diag->reason = reason;
        diag->component = ASM_COMPONENT;
        diag->component_version = ASM_COMPONENT_VERSION;
        diag->detail = detail;
        diag->location = location;
    }
    (void)st;
    return err;
}

static lv_err asm_lock_ready(void *ctx, asm_state **out, lv_diag *diag,
                             const char *loc) {
    asm_state *s = (asm_state *)ctx;

    if (s == NULL || s->magic != ASM_MAGIC) {
        return asm_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return asm_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    if (s->configured == 0u) {
        (void)pthread_mutex_unlock(&s->lock);
        return asm_fail(NULL, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_PHASE, loc);
    }
    *out = s;
    return LV_OK;
}

static bool asm_out_size_ok(const void *out, size_t expect) {
    uint32_t sz;

    if (out == NULL) {
        return false;
    }
    memcpy(&sz, out, sizeof(sz));
    return sz == 0u || sz == (uint32_t)expect;
}

static bool asm_text(const char *s, size_t max_len, bool allow_empty) {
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

static bool asm_copy_str(char *dst, size_t cap, const char *src,
                         size_t max_len, bool allow_empty) {
    if (!asm_text(src, max_len, allow_empty)) {
        return false;
    }
    (void)snprintf(dst, cap, "%s", src);
    return true;
}

/* ------------------------------------------------------------ config merge */

static const char *asm_segment_scope(uint32_t segment) {
    if (segment == (uint32_t)LV_CONFIG_SEGMENT_ENTRY) {
        return "entry";
    }
    if (segment == (uint32_t)LV_CONFIG_SEGMENT_MODULE_GROUP) {
        return "module_group";
    }
    if (segment == (uint32_t)LV_CONFIG_SEGMENT_RUN_GROUP) {
        return "run_group";
    }
    if (segment == (uint32_t)LV_CONFIG_SEGMENT_PLUGIN) {
        return "plugin";
    }
    return NULL;
}

/* Validate + merge four ordered segments. out must hold ASM_CFG_MERGED_MAX
 * cells; *out_count is the merged count, *out_raw the raw entry count. */
static lv_err asm_merge_config(const lv_assembly_config *cfg,
                               asm_cfg_cell *out, uint32_t *out_count,
                               uint64_t *out_raw, lv_diag *diag) {
    static const char *loc = "merge_config";
    uint32_t seg;
    uint32_t i;
    uint32_t j;
    uint32_t merged = 0u;
    uint64_t raw = 0u;

    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u || cfg->config_version == 0u ||
        cfg->segment_count != LVMPS_CONFIG_SEGMENT_COUNT ||
        cfg->segments == NULL) {
        return asm_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    for (seg = 0u; seg < LVMPS_CONFIG_SEGMENT_COUNT; ++seg) {
        const lv_config_layer *layer = &cfg->segments[seg];
        uint32_t want_seg = seg + 1u;
        const char *want_scope = asm_segment_scope(want_seg);
        if (layer->count > LVMPS_ASSEMBLY_MAX_CONFIG_ENTRIES ||
            (layer->count > 0u && layer->entries == NULL)) {
            return asm_fail(NULL, diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE, LVMPS_DETAIL_ASSEMBLY_CONFIG,
                            loc);
        }
        raw += layer->count;
        if (raw > ASM_CFG_RAW_MAX) {
            return asm_fail(NULL, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                            LVMPS_DETAIL_ASSEMBLY_CAPACITY, loc);
        }
        for (i = 0u; i < layer->count; ++i) {
            const lv_config_entry *e = &layer->entries[i];
            asm_cfg_cell cell;
            bool replaced = false;
            if (e->struct_size != (uint32_t)sizeof(*e) || e->flags != 0u ||
                e->segment != want_seg || e->reserved != 0u) {
                return asm_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
            }
            if (!asm_text(e->key, LVMPS_CONFIG_KEY_MAX, false) ||
                !asm_text(e->value, LVMPS_CONFIG_VALUE_MAX, false) ||
                !asm_text(e->carrier, LVMPS_CONFIG_CARRIER_MAX, false) ||
                !asm_text(e->key_location, LVMPS_CONFIG_LOCATION_MAX, false) ||
                !asm_text(e->scope, LVMPS_CONFIG_LOCATION_MAX, false) ||
                strcmp(e->scope, want_scope) != 0) {
                return asm_fail(NULL, diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_OUT_OF_SCOPE,
                                LVMPS_DETAIL_ASSEMBLY_CONFIG, loc);
            }
            memset(&cell, 0, sizeof(cell));
            (void)snprintf(cell.key, sizeof(cell.key), "%s", e->key);
            (void)snprintf(cell.value, sizeof(cell.value), "%s", e->value);
            (void)snprintf(cell.carrier, sizeof(cell.carrier), "%s", e->carrier);
            (void)snprintf(cell.location, sizeof(cell.location), "%s",
                           e->key_location);
            (void)snprintf(cell.scope, sizeof(cell.scope), "%s", e->scope);
            cell.segment = want_seg;
            cell.version = e->version;
            for (j = 0u; j < merged; ++j) {
                if (strcmp(out[j].key, cell.key) == 0) {
                    if (out[j].segment == want_seg) {
                        /* Duplicate key inside one segment is rejected. */
                        return asm_fail(NULL, diag, LV_E_OUT_OF_SCOPE,
                                        LV_REASON_OUT_OF_SCOPE,
                                        LVMPS_DETAIL_ASSEMBLY_CONFIG, loc);
                    }
                    replaced = true;
                    break;
                }
            }
            if (replaced) {
                /* A later segment replaces an earlier segment's cell whole. */
                uint32_t idx = j;
                out[idx] = cell;
            } else {
                if (merged >= ASM_CFG_MERGED_MAX) {
                    return asm_fail(NULL, diag, LV_E_POOL_FULL,
                                    LV_REASON_CAPACITY,
                                    LVMPS_DETAIL_ASSEMBLY_CAPACITY, loc);
                }
                out[merged] = cell;
                merged += 1u;
            }
        }
    }
    /* Key-sorted final provenance. */
    for (i = 1u; i < merged; ++i) {
        asm_cfg_cell key = out[i];
        j = i;
        while (j > 0u && strcmp(out[j - 1u].key, key.key) > 0) {
            out[j] = out[j - 1u];
            j -= 1u;
        }
        out[j] = key;
    }
    *out_count = merged;
    *out_raw = raw;
    return LV_OK;
}

static void asm_fill_provenance(const asm_cfg_cell *c,
                                lv_config_provenance *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->winning_segment = c->segment;
    out->key = c->key;
    out->value = c->value;
    out->carrier = c->carrier;
    out->key_location = c->location;
    out->scope = c->scope;
    out->version = c->version;
}

/* --------------------------------------------------------- request freezing */

static bool asm_copy_def(const lv_protocol_definition *d, asm_def *out) {
    uint32_t i;

    memset(out, 0, sizeof(*out));
    if (d == NULL || d->struct_size != (uint32_t)sizeof(*d) ||
        d->flags != 0u || d->reserved != 0u || d->reserved2 != 0u ||
        d->definition_format != LVMPS_PROTOCOL_DEFINITION_FORMAT_V1 ||
        d->encoding_version != LVMPS_PROTOCOL_DEFINITION_ENCODING_V1 ||
        !asm_text(d->protocol_id, LVMPS_PROTOCOL_ID_MAX, false) ||
        d->protocol_version == 0u ||
        d->handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY ||
        d->method_count == 0u || d->method_count > LVMPS_PROTOCOL_METHOD_MAX ||
        d->methods == NULL ||
        d->capability_count > LVMPS_PROTOCOL_CAPABILITY_MAX ||
        (d->capability_count > 0u && d->capabilities == NULL)) {
        return false;
    }
    (void)snprintf(out->id, sizeof(out->id), "%s", d->protocol_id);
    out->version = d->protocol_version;
    out->major = d->major;
    out->minor = d->minor;
    out->handover_class = d->handover_class;
    out->method_count = d->method_count;
    out->cap_count = d->capability_count;
    for (i = 0u; i < d->method_count; ++i) {
        if (!asm_copy_str(out->methods[i].name,
                          sizeof(out->methods[i].name), d->methods[i].name,
                          LVMPS_PROTOCOL_METHOD_NAME_MAX, false) ||
            !asm_copy_str(out->methods[i].sig, sizeof(out->methods[i].sig),
                          d->methods[i].signature,
                          LVMPS_PROTOCOL_SIGNATURE_MAX, false)) {
            return false;
        }
        out->methods[i].flags = d->methods[i].flags;
        out->methods[i].effect = d->methods[i].effect_kind;
    }
    for (i = 0u; i < d->capability_count; ++i) {
        if (!asm_copy_str(out->caps[i].name, sizeof(out->caps[i].name),
                          d->capabilities[i].name,
                          LVMPS_PROTOCOL_CAPABILITY_NAME_MAX, false)) {
            return false;
        }
        out->caps[i].hash = d->capabilities[i].name_hash;
        out->caps[i].flags = d->capabilities[i].flags;
    }
    if (!asm_copy_str(out->sem[0], sizeof(out->sem[0]),
                      d->semantics.applicable_scope,
                      LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !asm_copy_str(out->sem[1], sizeof(out->sem[1]), d->semantics.io,
                      LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !asm_copy_str(out->sem[2], sizeof(out->sem[2]), d->semantics.pre_post,
                      LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !asm_copy_str(out->sem[3], sizeof(out->sem[3]), d->semantics.timing,
                      LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !asm_copy_str(out->sem[4], sizeof(out->sem[4]), d->semantics.effects,
                      LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !asm_copy_str(out->sem[5], sizeof(out->sem[5]),
                      d->semantics.ownership, LVMPS_PROTOCOL_TEXT_MAX, false) ||
        !asm_copy_str(out->sem[6], sizeof(out->sem[6]),
                      d->semantics.observation, LVMPS_PROTOCOL_TEXT_MAX,
                      false)) {
        return false;
    }
    return true;
}

static bool asm_copy_group(const lv_module_group *g, asm_grp *out) {
    uint32_t i;
    uint32_t j;

    memset(out, 0, sizeof(*out));
    if (g == NULL || g->struct_size != (uint32_t)sizeof(*g) || g->flags != 0u ||
        g->reserved != 0u || g->reserved2 != 0u ||
        !asm_text(g->group_id, LVMPS_MODULE_GROUP_ID_MAX, false) ||
        g->group_version == 0u ||
        (g->match_mode != (uint32_t)LV_GROUP_MATCH_ALL &&
         g->match_mode != (uint32_t)LV_GROUP_MATCH_ANY) ||
        g->protocol_count == 0u ||
        g->protocol_count > LVMPS_MODULE_GROUP_PROTOCOL_MAX ||
        g->protocols == NULL ||
        g->required_type_count > LVMPS_MODULE_GROUP_TYPE_MAX ||
        (g->required_type_count > 0u && g->required_types == NULL) ||
        g->conflict_count > LVMPS_MODULE_GROUP_CONFLICT_MAX ||
        (g->conflict_count > 0u && g->conflict_protocol_ids == NULL)) {
        return false;
    }
    (void)snprintf(out->id, sizeof(out->id), "%s", g->group_id);
    out->version = g->group_version;
    out->match_mode = g->match_mode;
    out->proto_count = g->protocol_count;
    out->type_count = g->required_type_count;
    out->conflict_count = g->conflict_count;
    for (i = 0u; i < g->protocol_count; ++i) {
        const lv_group_protocol_req *r = &g->protocols[i];
        asm_greq *dst = &out->reqs[i];
        if (!asm_copy_str(dst->id, sizeof(dst->id), r->protocol_id,
                          LVMPS_PROTOCOL_ID_MAX, false) ||
            r->content_hash == 0u || r->flags != 0u ||
            r->required_capability_count > LVMPS_MODULE_GROUP_CAPABILITY_MAX ||
            (r->required_capability_count > 0u &&
             r->required_capabilities == NULL)) {
            return false;
        }
        dst->version = r->protocol_version;
        dst->content_hash = r->content_hash;
        dst->cap_count = r->required_capability_count;
        for (j = 0u; j < r->required_capability_count; ++j) {
            if (!asm_copy_str(dst->cap_names[j], sizeof(dst->cap_names[j]),
                              r->required_capabilities[j],
                              LVMPS_PROTOCOL_CAPABILITY_NAME_MAX, false)) {
                return false;
            }
        }
    }
    for (i = 0u; i < g->required_type_count; ++i) {
        out->types[i] = g->required_types[i];
    }
    for (i = 0u; i < g->conflict_count; ++i) {
        if (!asm_copy_str(out->conflicts[i], sizeof(out->conflicts[i]),
                          g->conflict_protocol_ids[i], LVMPS_PROTOCOL_ID_MAX,
                          false)) {
            return false;
        }
    }
    return true;
}

static bool asm_copy_impl(const lv_assembly_implementation *im,
                          asm_impl *out) {
    uint32_t i;
    uint32_t j;

    memset(out, 0, sizeof(*out));
    if (im == NULL || im->struct_size != (uint32_t)sizeof(*im) ||
        im->flags != 0u || im->reserved != 0u ||
        !lvmps_cell_id_valid(im->cell) ||
        !asm_text(im->plugin_id, LVMPS_PROTOCOL_ID_MAX, false) ||
        im->plugin_id_hash !=
            lvmps_fnv1a64(im->plugin_id, strlen(im->plugin_id)) ||
        im->plugin_version == 0u ||
        im->handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY ||
        im->impl_count == 0u ||
        im->impl_count > LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS ||
        im->impls == NULL ||
        im->type_pin_count > LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS ||
        (im->type_pin_count > 0u && im->type_pins == NULL)) {
        return false;
    }
    out->cell = im->cell;
    out->load_id = im->load_id;
    (void)snprintf(out->plugin_id, sizeof(out->plugin_id), "%s", im->plugin_id);
    out->plugin_hash = im->plugin_id_hash;
    out->plugin_version = im->plugin_version;
    out->handover_class = im->handover_class;
    out->impl_count = im->impl_count;
    out->type_pin_count = im->type_pin_count;
    out->roles = im->roles;
    for (i = 0u; i < im->type_pin_count; ++i) {
        out->pins[i] = im->type_pins[i];
    }
    for (i = 0u; i < im->impl_count; ++i) {
        const lv_protocol_impl_ref *r = &im->impls[i];
        asm_iref *dst = &out->refs[i];
        if (r == NULL ||
            !asm_copy_str(dst->id, sizeof(dst->id), r->protocol_id,
                          LVMPS_PROTOCOL_ID_MAX, false) ||
            r->protocol_version == 0u || r->content_hash == 0u ||
            r->flags != 0u ||
            r->capability_count > LVMPS_PROTOCOL_CAPABILITY_MAX ||
            (r->capability_count > 0u && r->capabilities == NULL)) {
            return false;
        }
        dst->version = r->protocol_version;
        dst->content_hash = r->content_hash;
        dst->interface_hash = r->interface_hash;
        dst->cap_count = r->capability_count;
        dst->flags = r->flags;
        for (j = 0u; j < r->capability_count; ++j) {
            if (!asm_copy_str(dst->caps[j], sizeof(dst->caps[j]),
                              r->capabilities[j],
                              LVMPS_PROTOCOL_CAPABILITY_NAME_MAX, false)) {
                return false;
            }
        }
    }
    return true;
}

/* --------------------------------------------------------- build helpers */

static void asm_build_def(const asm_def *d, lv_protocol_definition *out,
                          lv_protocol_method methods[LVMPS_PROTOCOL_METHOD_MAX],
                          lv_protocol_capability caps[LVMPS_PROTOCOL_CAPABILITY_MAX]) {
    uint32_t i;

    memset(out, 0, sizeof(*out));
    memset(methods, 0, sizeof(*methods) * LVMPS_PROTOCOL_METHOD_MAX);
    memset(caps, 0, sizeof(*caps) * LVMPS_PROTOCOL_CAPABILITY_MAX);
    out->struct_size = (uint32_t)sizeof(*out);
    out->definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    out->encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    out->protocol_id = d->id;
    out->protocol_version = d->version;
    out->major = d->major;
    out->minor = d->minor;
    out->handover_class = d->handover_class;
    out->method_count = d->method_count;
    out->capability_count = d->cap_count;
    for (i = 0u; i < d->method_count; ++i) {
        methods[i].name = d->methods[i].name;
        methods[i].signature = d->methods[i].sig;
        methods[i].flags = d->methods[i].flags;
        methods[i].effect_kind = d->methods[i].effect;
    }
    for (i = 0u; i < d->cap_count; ++i) {
        caps[i].name = d->caps[i].name;
        caps[i].name_hash = d->caps[i].hash;
        caps[i].flags = d->caps[i].flags;
    }
    out->methods = methods;
    out->capabilities = caps;
    out->semantics.applicable_scope = d->sem[0];
    out->semantics.io = d->sem[1];
    out->semantics.pre_post = d->sem[2];
    out->semantics.timing = d->sem[3];
    out->semantics.effects = d->sem[4];
    out->semantics.ownership = d->sem[5];
    out->semantics.observation = d->sem[6];
}

static void asm_build_group(const asm_grp *g, lv_module_group *out,
                            lv_group_protocol_req reqs[LVMPS_MODULE_GROUP_PROTOCOL_MAX],
                            const char *cap_ptrs[LVMPS_MODULE_GROUP_PROTOCOL_MAX][LVMPS_MODULE_GROUP_CAPABILITY_MAX],
                            lv_type_pin types[LVMPS_MODULE_GROUP_TYPE_MAX],
                            const char *conflicts[LVMPS_MODULE_GROUP_CONFLICT_MAX]) {
    uint32_t i;
    uint32_t j;

    memset(out, 0, sizeof(*out));
    memset(reqs, 0, sizeof(*reqs) * LVMPS_MODULE_GROUP_PROTOCOL_MAX);
    memset(cap_ptrs, 0,
           sizeof(*cap_ptrs) * LVMPS_MODULE_GROUP_PROTOCOL_MAX);
    memset(types, 0, sizeof(*types) * LVMPS_MODULE_GROUP_TYPE_MAX);
    memset(conflicts, 0, sizeof(*conflicts) * LVMPS_MODULE_GROUP_CONFLICT_MAX);
    out->struct_size = (uint32_t)sizeof(*out);
    out->group_id = g->id;
    out->group_version = g->version;
    out->match_mode = g->match_mode;
    out->protocol_count = g->proto_count;
    out->required_type_count = g->type_count;
    out->conflict_count = g->conflict_count;
    for (i = 0u; i < g->proto_count; ++i) {
        reqs[i].protocol_id = g->reqs[i].id;
        reqs[i].protocol_version = g->reqs[i].version;
        reqs[i].content_hash = g->reqs[i].content_hash;
        reqs[i].required_capability_count = g->reqs[i].cap_count;
        reqs[i].flags = 0u;
        for (j = 0u; j < g->reqs[i].cap_count; ++j) {
            cap_ptrs[i][j] = g->reqs[i].cap_names[j];
        }
        reqs[i].required_capabilities = cap_ptrs[i];
    }
    for (i = 0u; i < g->type_count; ++i) {
        types[i] = g->types[i];
    }
    for (i = 0u; i < g->conflict_count; ++i) {
        conflicts[i] = g->conflicts[i];
    }
    out->protocols = reqs;
    out->required_types = types;
    out->conflict_protocol_ids = conflicts;
}

static void asm_build_impl(const asm_impl *im, lv_protocol_impl_decl *out,
                           lv_protocol_impl_ref refs[LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS],
                           const char *cap_ptrs[LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS][LVMPS_PROTOCOL_CAPABILITY_MAX]) {
    uint32_t i;
    uint32_t j;

    memset(out, 0, sizeof(*out));
    memset(refs, 0, sizeof(*refs) * LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS);
    memset(cap_ptrs, 0,
           sizeof(*cap_ptrs) * LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS);
    out->struct_size = (uint32_t)sizeof(*out);
    out->cell = im->cell;
    out->load_id = im->load_id;
    out->plugin_id = im->plugin_id;
    out->plugin_id_hash = im->plugin_hash;
    out->plugin_version = im->plugin_version;
    out->handover_class = im->handover_class;
    out->impl_count = im->impl_count;
    out->type_pin_count = im->type_pin_count;
    out->type_pins = im->pins;
    for (i = 0u; i < im->impl_count; ++i) {
        refs[i].protocol_id = im->refs[i].id;
        refs[i].protocol_version = im->refs[i].version;
        refs[i].content_hash = im->refs[i].content_hash;
        refs[i].interface_hash = im->refs[i].interface_hash;
        refs[i].capability_count = im->refs[i].cap_count;
        refs[i].flags = im->refs[i].flags;
        for (j = 0u; j < im->refs[i].cap_count; ++j) {
            cap_ptrs[i][j] = im->refs[i].caps[j];
        }
        refs[i].capabilities = cap_ptrs[i];
    }
    out->impls = refs;
}

/* Build the governance record for one assembly action. Assembly acts as the
 * meta/loading kernel material of the realm: op is freshly admitted by the
 * gate, actor is the assembly parent Cell, control_gen/controller are the
 * realm's current ones. A missing gate fails closed before this is used. */
/* --------------------------------------------- M10 stage-8 verification */

static void asm_build_admission(const asm_adm *src,
                                lv_assembly_admission *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->cell = src->cell;
    out->type_pin = src->type_pin;
    out->view = src->view;
    out->view.entries = src->view_entries;
    out->auth_version = src->auth_version;
    out->binding_gen = src->binding_gen;
    out->task_gen = src->task_gen;
    out->disposal_version = src->disposal_version;
    out->service_gen = src->service_gen;
    out->mode = src->mode;
    out->evidence = src->evidence;
}

static bool asm_admission_args_ok(const lv_assembly_admission *ad) {
    if (ad == NULL || ad->struct_size != (uint32_t)sizeof(*ad) ||
        ad->flags != 0u || ad->reserved != 0u ||
        !lvmps_cell_id_valid(ad->cell)) {
        return false;
    }
    if (ad->view.struct_size != (uint32_t)sizeof(ad->view) ||
        ad->view.flags != 0u ||
        ad->view.entry_count > LVMPS_ALLOW_VIEW_MAX_ENTRIES ||
        (ad->view.entry_count > 0u && ad->view.entries == NULL) ||
        (ad->view.entry_count > 0u &&
         ad->view.entry_size != (uint32_t)sizeof(lv_allow_entry))) {
        return false;
    }
    if (ad->type_pin.struct_size != 0u) {
        if (ad->type_pin.struct_size != (uint32_t)sizeof(ad->type_pin) ||
            ad->type_pin.format != LVMPS_TYPE_PIN_FORMAT_V1 ||
            ad->type_pin.reserved != 0u || ad->type_pin.type_id == 0u ||
            ad->type_pin.type_version == 0u ||
            ad->type_pin.content_hash == 0u) {
            return false;
        }
    } else if (ad->type_pin.format != 0u || ad->type_pin.type_id != 0u ||
               ad->type_pin.type_version != 0u ||
               ad->type_pin.content_hash != 0u ||
               ad->type_pin.reserved != 0u) {
        return false;
    }
    if (ad->service_gen == 0u || ad->binding_gen == 0u ||
        ad->task_gen == 0u) {
        return false;
    }
    if (ad->mode != (uint32_t)LV_MODE_RESTRICTED &&
        ad->mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return false;
    }
    return true;
}

static bool asm_same_cell(const lv_cell_id *a, const lv_cell_id *b) {
    return a != NULL && b != NULL && a->realm == b->realm &&
           a->instance == b->instance && a->generation == b->generation;
}

static int asm_vreport_index(const asm_rec *a, const lv_cell_id *cell) {
    uint32_t i;
    for (i = 0u; i < a->adm_count && i < ASM_ADM_MAX; ++i) {
        if (a->vreport_present[i] != 0u &&
            asm_same_cell(&a->adms[i].cell, cell)) {
            return (int)i;
        }
    }
    return -1;
}

static void asm_store_vreport(asm_rec *a, uint32_t idx,
                              const lv_assembly_verify_report *rep) {
    if (a == NULL || rep == NULL || idx >= ASM_ADM_MAX) {
        return;
    }
    a->vreports[idx] = *rep;
    a->vreports[idx].struct_size = (uint32_t)sizeof(a->vreports[idx]);
    a->vreport_present[idx] = 1u;
}

static void asm_rep_item_fail(lv_assembly_verify_item *it, uint32_t state,
                              lv_err status, lv_reason reason,
                              const char *loc) {
    it->state = state;
    it->status = status != LV_OK ? status : LV_E_NOT_READY;
    it->reason = reason != LV_REASON_NONE ? reason : LV_REASON_NOT_READY;
    lvmps_diag_clear(&it->diag);
    it->diag.status = it->status;
    it->diag.reason = it->reason;
    it->diag.component = ASM_COMPONENT;
    it->diag.component_version = ASM_COMPONENT_VERSION;
    it->diag.detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
    it->diag.location = loc;
}

static void asm_rep_mark_constraint_fail(lv_assembly_verify_report *rep,
                                         lv_err e, lv_reason reason,
                                         const char *loc) {
    rep->all_ready = 0u;
    rep->first_failed_dimension = (uint32_t)LV_ASSEMBLY_VERIFY_CONSTRAINT;
    rep->first_status = e != LV_OK ? e : LV_E_NOT_READY;
    rep->first_reason = reason != LV_REASON_NONE ? reason : LV_REASON_NOT_READY;
    asm_rep_item_fail(&rep->items[4], (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                      e, reason, loc);
    rep->diag = rep->items[4].diag;
}

/* Normalize and independently validate a verifier report against the
 * admission and real Cell state. Returns LV_E_INTERNAL only when the report
 * is structurally invalid (fail closed at stage 8). */
static lv_err asm_normalize_report(lv_assembly_verify_report *rep,
                                   const lv_assembly_admission *ad,
                                   const lv_cell_info *ci) {
    uint32_t i;
    bool all = true;
    uint32_t first_dim = 0u;
    lv_err first_status = LV_OK;
    lv_reason first_reason = LV_REASON_NONE;

    if (rep->struct_size != 0u &&
        rep->struct_size != (uint32_t)sizeof(*rep)) {
        return LV_E_INTERNAL;
    }
    if (rep->flags != 0u) {
        return LV_E_INTERNAL;
    }
    rep->struct_size = (uint32_t)sizeof(*rep);
    rep->cell = ad->cell;
    rep->mode = ci->mode;
    for (i = 0u; i < LVMPS_ASSEMBLY_VERIFY_DIM_COUNT; ++i) {
        lv_assembly_verify_item *it = &rep->items[i];
        bool ok;
        if (it->struct_size != 0u && it->struct_size != (uint32_t)sizeof(*it)) {
            return LV_E_INTERNAL;
        }
        it->struct_size = (uint32_t)sizeof(*it);
        if (it->dimension == 0u) {
            it->dimension = i + 1u;
        }
        if (it->dimension != i + 1u) {
            return LV_E_INTERNAL;
        }
        if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NONE ||
            it->state > (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
            return LV_E_INTERNAL;
        }
        ok = (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY ||
              it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) &&
             it->status == LV_OK;
        if (!ok) {
            if (it->status == LV_OK) {
                it->status = LV_E_NOT_READY;
                if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_MODE) {
                    it->status = LV_E_OUT_OF_SCOPE;
                } else if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE &&
                           it->dimension != (uint32_t)LV_ASSEMBLY_VERIFY_CONSTRAINT) {
                    it->status = LV_E_UNJUDGED;
                }
            }
            if (it->reason == LV_REASON_NONE) {
                if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH) {
                    it->reason = LV_REASON_AUTH_MISSING;
                } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL) {
                    it->reason = LV_REASON_DISPOSAL_UNAVAILABLE;
                } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_MODE) {
                    it->reason = LV_REASON_MODE_VIOLATION;
                } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE) {
                    it->reason = it->state == (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE
                                     ? LV_REASON_CHECKER_UNAVAILABLE
                                     : LV_REASON_MISSING_COVERAGE;
                } else {
                    it->reason = LV_REASON_NOT_READY;
                }
            }
        }
        if (!ok) {
            all = false;
            if (first_dim == 0u) {
                first_dim = it->dimension;
                first_status = it->status;
                first_reason = it->reason != LV_REASON_NONE
                                   ? it->reason
                                   : LV_REASON_NOT_READY;
            }
        }
    }
    /* NOT_APPLICABLE is legal only where the admission genuinely does not
     * require the dimension (TYPE without a declared pin; DISPOSAL with no
     * declared disposal_version). Legal N/A requires status OK/reason NONE/zero
     * observations, drops REQUIRED and carries an explicit criterion in
     * diag.location. Everywhere else N/A is an illegal claim -> fail closed;
     * a non-OK status on legal N/A is never coerced to OK. */
    {
        lv_assembly_verify_item *it = &rep->items[0];
        if (ad->type_pin.type_id == 0u) {
            if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                it->status == LV_OK && it->reason == LV_REASON_NONE &&
                it->observed_version == 0u && it->expected_version == 0u) {
                it->flags &= ~(uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED;
                lvmps_diag_clear(&it->diag);
                it->diag.status = LV_OK;
                it->diag.reason = LV_REASON_NONE;
                it->diag.component = ASM_COMPONENT;
                it->diag.component_version = ASM_COMPONENT_VERSION;
                it->diag.location = "not_applicable.type_pin_absent";
            } else if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
                asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNDECIDABLE,
                                  it->status != LV_OK ? it->status : LV_E_INTERNAL,
                                  it->reason != LV_REASON_NONE ? it->reason
                                                              : LV_REASON_INTERNAL,
                                  "verify.type.not_applicable_invalid");
            } else {
                asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                                  LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                  "verify.type.not_applicable_required");
            }
        } else if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
            asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNDECIDABLE,
                              LV_E_UNJUDGED, LV_REASON_CHECKER_UNAVAILABLE,
                              "verify.type.not_applicable_illegal");
        }
    }
    {
        lv_assembly_verify_item *it = &rep->items[2];
        if (ad->disposal_version == 0u) {
            if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                it->status == LV_OK && it->reason == LV_REASON_NONE &&
                it->observed_version == 0u && it->expected_version == 0u) {
                it->flags &= ~(uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED;
                lvmps_diag_clear(&it->diag);
                it->diag.status = LV_OK;
                it->diag.reason = LV_REASON_NONE;
                it->diag.component = ASM_COMPONENT;
                it->diag.component_version = ASM_COMPONENT_VERSION;
                it->diag.location = "not_applicable.disposal_undeclared";
            } else if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
                asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNDECIDABLE,
                                  it->status != LV_OK ? it->status : LV_E_INTERNAL,
                                  it->reason != LV_REASON_NONE ? it->reason
                                                              : LV_REASON_INTERNAL,
                                  "verify.disposal.not_applicable_invalid");
            } else {
                asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                                  LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                  "verify.disposal.not_applicable_required");
            }
        } else if (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
            asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNDECIDABLE,
                              LV_E_NOT_READY, LV_REASON_DISPOSAL_UNAVAILABLE,
                              "verify.disposal.not_applicable_illegal");
        }
    }
    if (rep->items[1].state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
        lv_assembly_verify_item *it = &rep->items[1];
        asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNDECIDABLE,
                          it->status != LV_OK ? it->status : LV_E_NOT_READY,
                          it->reason != LV_REASON_NONE ? it->reason
                                                      : LV_REASON_AUTH_MISSING,
                          "verify.auth.not_applicable_illegal");
    }
    if (rep->items[3].state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
        lv_assembly_verify_item *it = &rep->items[3];
        asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNDECIDABLE,
                          it->status != LV_OK ? it->status : LV_E_OUT_OF_SCOPE,
                          it->reason != LV_REASON_NONE ? it->reason
                                                      : LV_REASON_MODE_VIOLATION,
                          "verify.mode.not_applicable_illegal");
    }
    if (rep->items[4].state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) {
        lv_assembly_verify_item *it = &rep->items[4];
        asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNDECIDABLE,
                          it->status != LV_OK ? it->status : LV_E_NOT_READY,
                          it->reason != LV_REASON_NONE ? it->reason
                                                      : LV_REASON_NOT_READY,
                          "verify.constraint.not_applicable_illegal");
    }
    /* Cross-check observed versions against the admission expectations. */
    if (rep->items[0].state == (uint32_t)LV_ASSEMBLY_VERIFY_READY) {
        lv_assembly_verify_item *it = &rep->items[0];
        it->expected_version = ad->type_pin.type_version;
        if (it->observed_version == 0u ||
            it->observed_version != ad->type_pin.type_version) {
            asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                              LV_E_CONSTRAINT_CHANGED,
                              LV_REASON_VERSION_MISMATCH,
                              "verify.type.expected_mismatch");
        }
    }
    if (rep->items[1].state == (uint32_t)LV_ASSEMBLY_VERIFY_READY) {
        lv_assembly_verify_item *it = &rep->items[1];
        it->expected_version = ad->auth_version;
        if (it->observed_version == 0u) {
            asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                              LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                              "verify.auth.observed_zero");
        } else if (ad->auth_version != 0u &&
                   it->observed_version != ad->auth_version) {
            asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                              LV_E_CONSTRAINT_CHANGED,
                              LV_REASON_VERSION_MISMATCH,
                              "verify.auth.expected_mismatch");
        }
    }
    if (rep->items[2].state == (uint32_t)LV_ASSEMBLY_VERIFY_READY) {
        lv_assembly_verify_item *it = &rep->items[2];
        it->expected_version = ad->disposal_version;
        if (it->observed_version == 0u ||
            it->observed_version != ad->disposal_version) {
            asm_rep_item_fail(it, (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                              LV_E_CONSTRAINT_CHANGED,
                              LV_REASON_VERSION_MISMATCH,
                              "verify.disposal.expected_mismatch");
        }
    }
    if (ad->mode != ci->mode ||
        (ad->mode != (uint32_t)LV_MODE_RESTRICTED &&
         ad->mode != (uint32_t)LV_MODE_UNRESTRICTED)) {
        asm_rep_item_fail(&rep->items[3],
                          (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          "verify.mode.expected_mismatch");
    } else if (rep->items[3].state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
               ad->mode == (uint32_t)LV_MODE_UNRESTRICTED &&
               rep->items[3].observed_version == 0u) {
        asm_rep_item_fail(&rep->items[3],
                          (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          "verify.mode.observed_zero");
    }
    if (rep->items[4].state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
        rep->items[4].observed_version == 0u) {
        asm_rep_item_fail(&rep->items[4],
                          (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                          LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "verify.constraint.observed_zero");
    }
    /* Recompute readiness from the authoritative item states. */
    all = true;
    first_dim = 0u;
    first_status = LV_OK;
    first_reason = LV_REASON_NONE;
    rep->type_version = 0u;
    rep->auth_version = 0u;
    rep->disposal_version = 0u;
    rep->constraint_version = 0u;
    for (i = 0u; i < LVMPS_ASSEMBLY_VERIFY_DIM_COUNT; ++i) {
        lv_assembly_verify_item *it = &rep->items[i];
        bool ok = (it->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY ||
                   it->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE) &&
                  it->status == LV_OK;
        if (!ok) {
            all = false;
            if (first_dim == 0u) {
                first_dim = it->dimension;
                first_status = it->status != LV_OK ? it->status : LV_E_NOT_READY;
                first_reason = it->reason != LV_REASON_NONE
                                   ? it->reason
                                   : LV_REASON_NOT_READY;
            }
        } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE) {
            rep->type_version = it->observed_version;
        } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH) {
            rep->auth_version = it->observed_version;
        } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL) {
            rep->disposal_version = it->observed_version;
        } else if (it->dimension == (uint32_t)LV_ASSEMBLY_VERIFY_CONSTRAINT) {
            rep->constraint_version = it->observed_version;
        }
    }
    rep->all_ready = all ? 1u : 0u;
    rep->first_failed_dimension = first_dim;
    rep->first_status = first_status;
    rep->first_reason = first_reason;
    if (all) {
        lvmps_diag_clear(&rep->diag);
    } else if (first_dim >= 1u &&
               first_dim <= LVMPS_ASSEMBLY_VERIFY_DIM_COUNT) {
        rep->diag = rep->items[first_dim - 1u].diag;
    }
    return LV_OK;
}

/* Observe the real authorization version and mode for a governance actor. */
static lv_err asm_observe_actor_auth(asm_state *st, const lv_cell_id *actor,
                                     uint64_t *out_auth_version,
                                     uint32_t *out_mode, lv_diag *diag,
                                     const char *loc) {
    const lv_kernel_auth_ops *aops;
    lvmps_auth_actor_observation obs;
    lv_cell_info ci;
    lv_diag d;
    lv_err e;

    if (actor == NULL || out_auth_version == NULL || out_mode == NULL) {
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    memset(&ci, 0, sizeof(ci));
    e = lvmps_cell_core_get(st->cells, actor, &ci);
    if (e != LV_OK) {
        return asm_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
    }
    aops = lvmps_auth_service_ops_for(st->arena, st->cells, st->gate);
    if (aops == NULL || aops->ctx == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    memset(&obs, 0, sizeof(obs));
    obs.struct_size = (uint32_t)sizeof(obs);
    lvmps_diag_clear(&d);
    e = lvmps_auth_service_observe_actor(aops->ctx, actor, &obs, &d);
    if (e != LV_OK || obs.auth_version == 0u) {
        lv_err se = e != LV_OK ? e : LV_E_NOT_READY;
        lv_reason sr = (e != LV_OK && d.reason != LV_REASON_NONE)
                           ? d.reason
                           : LV_REASON_AUTH_MISSING;
        return asm_fail(st, diag, se, sr, LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    *out_auth_version = obs.auth_version;
    *out_mode = ci.mode;
    return LV_OK;
}
static lv_err asm_make_gov(asm_state *st, const asm_rec *a,
                           lv_protocol_governance *gov, lv_diag *diag,
                           const char *loc) {
    lv_protocol_system_ops const *ps;
    lv_protocol_domain_record dom;
    uint64_t auth_version = 0u;
    uint32_t mode = 0u;
    lv_err ae;

    if (st->gate == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
    if (ps == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    memset(&dom, 0, sizeof(dom));
    dom.struct_size = (uint32_t)sizeof(dom);
    if (ps->get_domain(ps->ctx, a->realm, &dom, diag) != LV_OK) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
    }
    ae = asm_observe_actor_auth(st, &a->parent, &auth_version, &mode, diag,
                                loc);
    if (ae != LV_OK) {
        return ae;
    }
    memset(gov, 0, sizeof(*gov));
    gov->struct_size = (uint32_t)sizeof(*gov);
    if (lvmps_gate_op_id(st->gate, &gov->op) != LV_OK) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    gov->realm = a->realm;
    gov->actor = a->parent;
    gov->control_gen = dom.control_gen;
    gov->controller = dom.controller;
    gov->auth_version = auth_version;
    gov->mode = mode;
    return LV_OK;
}

/* --------------------------------------------------------- begin / freeze */

static void asm_rec_free(asm_rec *a) {
    free(a->cfg);
    free(a->defs);
    free(a->groups);
    free(a->impls);
    free(a->comps);
    free(a->gbs);
    free(a->adms);
    free(a->entries);
    free(a->new_groups);
    free(a->new_impls);
    free(a->new_insts);
    free(a->act_comps);
    free(a->adm_led);
    free(a->bound);
    memset(a, 0, sizeof(*a));
}

static void asm_fill_info(const asm_rec *a, lv_assembly_info *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = a->state;
    out->stages_completed = a->stages_completed;
    out->assembly_id = a->id;
    out->realm = a->realm;
    out->config_version = a->config_version;
    out->items_expected = a->items_expected;
    out->items_executed = a->items_executed;
    out->items_failed = a->items_failed;
    out->items_undone = a->items_undone;
    out->residual_items = a->residual_items;
    out->cleanup_ref = a->cleanup_ref;
    out->last_error = a->last_error;
    out->last_reason = a->last_reason;
    out->op = a->op;
    out->actor = a->actor;
    out->evidence = a->evidence;
    out->started_at = a->started_at;
    out->finished_at = a->finished_at;
}

static int asm_cmp_cell(lv_cell_id a, lv_cell_id b) {
    if (a.realm != b.realm) {
        return a.realm < b.realm ? -1 : 1;
    }
    if (a.instance != b.instance) {
        return a.instance < b.instance ? -1 : 1;
    }
    if (a.generation != b.generation) {
        return a.generation < b.generation ? -1 : 1;
    }
    return 0;
}

static bool asm_cell_eq(lv_cell_id a, lv_cell_id b) {
    return asm_cmp_cell(a, b) == 0;
}

static lv_err asm_begin(void *ctx, const lv_assembly_request *request,
                        lv_assembly_info *out, lv_diag *diag) {
    static const char *loc = "begin";
    asm_state *st;
    lv_err e;
    asm_rec *a = NULL;
    lv_cell_info pinfo;
    lv_mono_time now;
    uint32_t i;
    uint32_t j;
    uint32_t idx;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !asm_out_size_ok(out, sizeof(*out)) ||
        request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        request->reserved2 != 0u || request->realm == 0u ||
        !lvmps_cell_id_valid(request->parent) ||
        request->definition_count > ASM_DEF_MAX ||
        request->group_count > ASM_GROUP_MAX ||
        request->implementation_count > ASM_IMPL_MAX ||
        request->component_count > ASM_COMP_MAX ||
        request->group_binding_count > ASM_GB_MAX ||
        request->admission_count > ASM_ADM_MAX ||
        request->entry_count > ASM_ENTRY_MAX ||
        (request->definition_count > 0u && request->definitions == NULL) ||
        (request->group_count > 0u && request->groups == NULL) ||
        (request->implementation_count > 0u &&
         request->implementations == NULL) ||
        (request->component_count > 0u && request->components == NULL) ||
        (request->group_binding_count > 0u &&
         request->group_bindings == NULL) ||
        (request->admission_count > 0u && request->admissions == NULL) ||
        (request->entry_count > 0u && request->entries == NULL) ||
        request->config.struct_size != (uint32_t)sizeof(request->config) ||
        request->config.config_version == 0u ||
        request->config.segment_count != LVMPS_CONFIG_SEGMENT_COUNT ||
        request->config.segments == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    /* An empty body is not a valid assembly request ("empty body" in the
     * assembly.h request error map). */
    if (request->definition_count == 0u && request->group_count == 0u &&
        request->implementation_count == 0u &&
        request->component_count == 0u &&
        request->group_binding_count == 0u &&
        request->admission_count == 0u && request->entry_count == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
    }
    if (lvmps_cell_core_get(st->cells, &request->parent, &pinfo) != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                        LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
    }
    if (pinfo.id.realm != request->realm) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                        LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
    }
    if (pinfo.state != (uint32_t)LV_CELL_RUNNING) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_PHASE, loc);
    }
    for (i = 0u; i < st->max_assemblies; ++i) {
        if (st->asms[i].used == 0u) {
            a = &st->asms[i];
            break;
        }
    }
    if (a == NULL) {
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                        LVMPS_DETAIL_ASSEMBLY_CAPACITY, loc);
    }
    memset(a, 0, sizeof(*a));
    a->used = 1u;
    a->state = (uint32_t)LV_ASSEMBLY_STATE_READY;
    a->realm = request->realm;
    a->parent = request->parent;
    a->config_version = request->config.config_version;
    a->actor = request->parent;
    a->def_count = request->definition_count;
    a->group_count = request->group_count;
    a->impl_count = request->implementation_count;
    a->comp_count = request->component_count;
    a->gb_count = request->group_binding_count;
    a->adm_count = request->admission_count;
    a->entry_count = request->entry_count;
    if (a->def_count > 0u) {
        a->defs = (asm_def *)calloc(a->def_count, sizeof(asm_def));
    }
    if (a->group_count > 0u) {
        a->groups = (asm_grp *)calloc(a->group_count, sizeof(asm_grp));
    }
    if (a->impl_count > 0u) {
        a->impls = (asm_impl *)calloc(a->impl_count, sizeof(asm_impl));
    }
    if (a->comp_count > 0u) {
        a->comps = (asm_comp *)calloc(a->comp_count, sizeof(asm_comp));
    }
    if (a->gb_count > 0u) {
        a->gbs = (asm_gb *)calloc(a->gb_count, sizeof(asm_gb));
    }
    if (a->adm_count > 0u) {
        a->adms = (asm_adm *)calloc(a->adm_count, sizeof(asm_adm));
    }
    if (a->entry_count > 0u) {
        a->entries = (asm_entry *)calloc(a->entry_count, sizeof(asm_entry));
    }
    a->new_groups =
        (asm_new_group *)calloc(a->group_count + 1u, sizeof(asm_new_group));
    a->new_impls =
        (asm_new_impl *)calloc(a->impl_count + 1u, sizeof(asm_new_impl));
    a->new_insts =
        (asm_new_inst *)calloc(a->def_count + 1u, sizeof(asm_new_inst));
    a->act_comps =
        (asm_act_comp *)calloc(a->comp_count + 1u, sizeof(asm_act_comp));
    a->adm_led =
        (asm_adm_led *)calloc(a->adm_count + 1u, sizeof(asm_adm_led));
    a->bound = (asm_bound *)calloc(a->entry_count + 1u, sizeof(asm_bound));
    if ((a->def_count > 0u && a->defs == NULL) ||
        (a->group_count > 0u && a->groups == NULL) ||
        (a->impl_count > 0u && a->impls == NULL) ||
        (a->comp_count > 0u && a->comps == NULL) ||
        (a->gb_count > 0u && a->gbs == NULL) ||
        (a->adm_count > 0u && a->adms == NULL) ||
        (a->entry_count > 0u && a->entries == NULL) ||
        a->new_groups == NULL || a->new_impls == NULL ||
        a->new_insts == NULL || a->act_comps == NULL || a->adm_led == NULL ||
        a->bound == NULL) {
        asm_rec_free(a);
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                        LVMPS_DETAIL_ASSEMBLY_CAPACITY, loc);
    }
    /* Copy + frozen set canonicalization by stable identity. */
    for (i = 0u; i < a->def_count; ++i) {
        if (!asm_copy_def(&request->definitions[i], &a->defs[i])) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
        }
    }
    for (i = 0u; i < a->group_count; ++i) {
        if (!asm_copy_group(&request->groups[i], &a->groups[i])) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
        }
    }
    for (i = 0u; i < a->impl_count; ++i) {
        if (!asm_copy_impl(&request->implementations[i], &a->impls[i])) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
        }
    }
    for (i = 0u; i < a->comp_count; ++i) {
        const lv_assembly_component *c = &request->components[i];
        if (c->struct_size != (uint32_t)sizeof(*c) ||
            !lvmps_cell_id_valid(c->cell) ||
            (c->flags & ~(uint32_t)LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY) != 0u ||
            c->reserved != 0u) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
        }
        a->comps[i].cell = c->cell;
        a->comps[i].roles = c->roles;
        a->comps[i].flags = c->flags;
    }
    for (i = 0u; i < a->gb_count; ++i) {
        const lv_assembly_group_binding *g = &request->group_bindings[i];
        if (g->struct_size != (uint32_t)sizeof(*g) || g->flags != 0u ||
            g->reserved != 0u || g->reserved2 != 0u ||
            g->group_version == 0u ||
            !asm_copy_str(a->gbs[i].id, sizeof(a->gbs[i].id), g->group_id,
                          LVMPS_MODULE_GROUP_ID_MAX, false)) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
        }
        a->gbs[i].version = g->group_version;
    }
    for (i = 0u; i < a->adm_count; ++i) {
        const lv_assembly_admission *ad = &request->admissions[i];
        asm_adm *dst = &a->adms[i];
        if (ad->struct_size != (uint32_t)sizeof(*ad) || ad->flags != 0u ||
            ad->reserved != 0u || !lvmps_cell_id_valid(ad->cell) ||
            ad->view.struct_size != (uint32_t)sizeof(ad->view) ||
            ad->view.flags != 0u ||
            ad->view.entry_count > LVMPS_ALLOW_VIEW_MAX_ENTRIES ||
            (ad->view.entry_count > 0u && ad->view.entries == NULL) ||
            (ad->view.entry_count > 0u &&
             ad->view.entry_size != (uint32_t)sizeof(lv_allow_entry))) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
        }
        dst->cell = ad->cell;
        dst->type_pin = ad->type_pin;
        dst->auth_version = ad->auth_version;
        dst->binding_gen = ad->binding_gen;
        dst->task_gen = ad->task_gen;
        dst->disposal_version = ad->disposal_version;
        dst->service_gen = ad->service_gen;
        dst->mode = ad->mode;
        dst->evidence = ad->evidence;
        dst->view = ad->view;
        dst->view_entry_count = ad->view.entry_count;
        for (j = 0u; j < ad->view.entry_count; ++j) {
            dst->view_entries[j] = ad->view.entries[j];
        }
        dst->view.entries = dst->view_entries;
    }
    for (i = 0u; i < a->entry_count; ++i) {
        const lv_assembly_service_entry *en = &request->entries[i];
        asm_entry *dst = &a->entries[i];
        if (en->struct_size != (uint32_t)sizeof(*en) ||
            (en->flags & ~(uint32_t)LV_ASSEMBLY_ENTRY_PROTOCOL_ONLY) != 0u ||
            en->reserved != 0u || en->reserved2 != 0u ||
            !lvmps_cell_id_valid(en->provider) ||
            en->protocol_version == 0u || en->content_hash == 0u ||
            ((en->flags & (uint32_t)LV_ASSEMBLY_ENTRY_PROTOCOL_ONLY) != 0u &&
             en->slot_id != 0u) ||
            (en->slot_id != 0u &&
             !asm_text(en->service_key, LVMPS_SLOT_SERVICE_KEY_MAX, false))) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
        }
        dst->provider = en->provider;
        dst->protocol_version = en->protocol_version;
        dst->content_hash = en->content_hash;
        dst->slot_id = en->slot_id;
        dst->flags = en->flags;
        dst->service_key[0] = '\0';
        if (en->service_key != NULL) {
            (void)snprintf(dst->service_key, sizeof(dst->service_key), "%s",
                           en->service_key);
        }
    }
    /* Validate + merge the four config segments now (frozen input version). */
    a->cfg = (asm_cfg_cell *)calloc(ASM_CFG_MERGED_MAX, sizeof(asm_cfg_cell));
    if (a->cfg == NULL) {
        asm_rec_free(a);
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                        LVMPS_DETAIL_ASSEMBLY_CAPACITY, loc);
    }
    {
        uint32_t merged_cfg = 0u;
        uint64_t raw_cfg = 0u;
        lv_diag cdiag;
        lv_err ce;
        lvmps_diag_clear(&cdiag);
        ce = asm_merge_config(&request->config, a->cfg, &merged_cfg,
                              &raw_cfg, &cdiag);
        if (ce != LV_OK) {
            st->stat_config_rejects += 1u;
            if (diag != NULL) {
                *diag = cdiag;
            }
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return ce;
        }
        a->cfg_count = merged_cfg;
        a->cfg_raw_count = raw_cfg;
        st->stat_config_merges += 1u;
    }
    /* Canonical sorts + duplicate detection (input arrays are sets). */
    for (i = 1u; i < a->def_count; ++i) {
        asm_def key = a->defs[i];
        j = i;
        while (j > 0u) {
            int cmp = strcmp(a->defs[j - 1u].id, key.id);
            if (cmp == 0) {
                cmp = a->defs[j - 1u].version < key.version
                          ? -1
                          : (a->defs[j - 1u].version > key.version ? 1 : 0);
            }
            if (cmp <= 0) {
                break;
            }
            a->defs[j] = a->defs[j - 1u];
            j -= 1u;
        }
        a->defs[j] = key;
    }
    for (i = 1u; i < a->def_count; ++i) {
        if (a->defs[i - 1u].version == a->defs[i].version &&
            strcmp(a->defs[i - 1u].id, a->defs[i].id) == 0) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
        }
    }
    for (i = 1u; i < a->group_count; ++i) {
        asm_grp key = a->groups[i];
        j = i;
        while (j > 0u) {
            int cmp = strcmp(a->groups[j - 1u].id, key.id);
            if (cmp == 0) {
                cmp = a->groups[j - 1u].version < key.version
                          ? -1
                          : (a->groups[j - 1u].version > key.version ? 1 : 0);
            }
            if (cmp <= 0) {
                break;
            }
            a->groups[j] = a->groups[j - 1u];
            j -= 1u;
        }
        a->groups[j] = key;
    }
    for (i = 1u; i < a->group_count; ++i) {
        if (a->groups[i - 1u].version == a->groups[i].version &&
            strcmp(a->groups[i - 1u].id, a->groups[i].id) == 0) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
        }
    }
    for (i = 1u; i < a->impl_count; ++i) {
        asm_impl key = a->impls[i];
        j = i;
        while (j > 0u && asm_cmp_cell(a->impls[j - 1u].cell, key.cell) > 0) {
            a->impls[j] = a->impls[j - 1u];
            j -= 1u;
        }
        a->impls[j] = key;
    }
    for (i = 1u; i < a->impl_count; ++i) {
        if (asm_cell_eq(a->impls[i - 1u].cell, a->impls[i].cell)) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
        }
    }
    for (i = 1u; i < a->comp_count; ++i) {
        asm_comp key = a->comps[i];
        j = i;
        while (j > 0u && asm_cmp_cell(a->comps[j - 1u].cell, key.cell) > 0) {
            a->comps[j] = a->comps[j - 1u];
            j -= 1u;
        }
        a->comps[j] = key;
    }
    for (i = 1u; i < a->comp_count; ++i) {
        if (asm_cell_eq(a->comps[i - 1u].cell, a->comps[i].cell)) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
        }
    }
    for (i = 1u; i < a->gb_count; ++i) {
        asm_gb key = a->gbs[i];
        j = i;
        while (j > 0u) {
            int cmp = strcmp(a->gbs[j - 1u].id, key.id);
            if (cmp == 0) {
                cmp = a->gbs[j - 1u].version < key.version
                          ? -1
                          : (a->gbs[j - 1u].version > key.version ? 1 : 0);
            }
            if (cmp <= 0) {
                break;
            }
            a->gbs[j] = a->gbs[j - 1u];
            j -= 1u;
        }
        a->gbs[j] = key;
    }
    for (i = 1u; i < a->gb_count; ++i) {
        if (a->gbs[i - 1u].version == a->gbs[i].version &&
            strcmp(a->gbs[i - 1u].id, a->gbs[i].id) == 0) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
        }
    }
    for (i = 1u; i < a->adm_count; ++i) {
        asm_adm key = a->adms[i];
        j = i;
        while (j > 0u && asm_cmp_cell(a->adms[j - 1u].cell, key.cell) > 0) {
            a->adms[j] = a->adms[j - 1u];
            j -= 1u;
        }
        a->adms[j] = key;
    }
    for (i = 1u; i < a->adm_count; ++i) {
        if (asm_cell_eq(a->adms[i - 1u].cell, a->adms[i].cell)) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
        }
    }
    for (i = 1u; i < a->entry_count; ++i) {
        asm_entry key = a->entries[i];
        j = i;
        while (j > 0u) {
            const asm_entry *p = &a->entries[j - 1u];
            int cmp = p->content_hash < key.content_hash
                          ? -1
                          : (p->content_hash > key.content_hash ? 1 : 0);
            if (cmp == 0) {
                cmp = p->slot_id < key.slot_id
                          ? -1
                          : (p->slot_id > key.slot_id ? 1 : 0);
            }
            if (cmp <= 0) {
                break;
            }
            a->entries[j] = a->entries[j - 1u];
            j -= 1u;
        }
        a->entries[j] = key;
    }
    for (i = 1u; i < a->entry_count; ++i) {
        if (a->entries[i - 1u].content_hash == a->entries[i].content_hash &&
            a->entries[i - 1u].slot_id == a->entries[i].slot_id) {
            asm_rec_free(a);
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
        }
    }
    a->id = ++st->next_id;
    if (lvmps_clock_mono(&now) != LV_OK) {
        asm_rec_free(a);
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    a->started_at = now;
    a->op = (lv_op_id){0u, 0u, 0u};
    for (idx = 0u; idx < ASM_STAGE_COUNT; ++idx) {
        a->stages[idx].struct_size = (uint32_t)sizeof(a->stages[idx]);
        a->stages[idx].stage = idx + 1u;
        a->stages[idx].outcome = (uint32_t)LV_ASSEMBLY_OUTCOME_PENDING;
        a->stages[idx].assembly_id = a->id;
    }
    st->stat_attempts += 1u;
    asm_fill_info(a, out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

/* ------------------------------------------------------------ stage helpers */

static lv_err asm_make_att(asm_state *st, lv_protocol_attestation *att,
                           lv_diag *diag, const char *loc) {
    lv_op_id op;

    if (st->gate == NULL || lvmps_gate_op_id(st->gate, &op) != LV_OK) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    memset(att, 0, sizeof(*att));
    att->struct_size = (uint32_t)sizeof(*att);
    att->flags = (uint32_t)(LV_PROTOCOL_ATTEST_NO_USERS |
                            LV_PROTOCOL_ATTEST_NO_BINDINGS);
    att->op = op;
    return LV_OK;
}

static lv_err asm_stage1(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    (void)st;
    (void)diag;
    rec->input_version = a->config_version;
    rec->items_expected = a->cfg_raw_count;
    rec->items_executed = a->cfg_count;
    return LV_OK;
}

static lv_err asm_stage2(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    static const char *loc = "stage.route_skeleton";
    const lv_protocol_system_ops *ps;
    lv_protocol_domain_record dom;
    lv_diag pdiag;
    lv_err e;

    ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
    if (ps == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    memset(&dom, 0, sizeof(dom));
    dom.struct_size = (uint32_t)sizeof(dom);
    lvmps_diag_clear(&pdiag);
    if (ps->get_domain(ps->ctx, a->realm, &dom, &pdiag) != LV_OK) {
        lv_protocol_domain_spec spec;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.flags = (uint32_t)LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        spec.realm = a->realm;
        spec.domain_name = "assembly.domain";
        spec.system_cell = a->parent;
        spec.controller = a->parent;
        spec.control_gen = 1u;
        memset(&dom, 0, sizeof(dom));
        dom.struct_size = (uint32_t)sizeof(dom);
        lvmps_diag_clear(&pdiag);
        e = ps->register_domain(ps->ctx, &spec, &dom, &pdiag);
        if (e != LV_OK) {
            if (diag != NULL) {
                *diag = pdiag;
            }
            return e;
        }
    } else if (!lvmps_cell_id_valid(dom.controller) || dom.control_gen == 0u) {
        lv_meta_install_spec ispec;
        lv_protocol_governance gov;
        lv_meta_install_record irec;
        memset(&ispec, 0, sizeof(ispec));
        memset(&gov, 0, sizeof(gov));
        if (asm_make_gov(st, a, &gov, diag, loc) != LV_OK) {
            return diag != NULL ? diag->status : LV_E_NOT_READY;
        }
        gov.control_gen = 0u;
        gov.controller = (lv_cell_id){0u, 0u, 0u};
        ispec.struct_size = (uint32_t)sizeof(ispec);
        ispec.flags = (uint32_t)LV_META_INSTALL_INITIAL_ROOT;
        ispec.gov = gov;
        ispec.realm = a->realm;
        ispec.candidate_cell = a->parent;
        ispec.mode = (uint32_t)LV_MODE_RESTRICTED;
        memset(&irec, 0, sizeof(irec));
        lvmps_diag_clear(&pdiag);
        e = ps->install_meta(ps->ctx, &ispec, &irec, &pdiag);
        if (e != LV_OK) {
            if (diag != NULL) {
                *diag = pdiag;
            }
            return e;
        }
    }
    rec->items_expected = 1u;
    rec->items_executed = 1u;
    return LV_OK;
}

/* Existence check for a definition on a group requirement. */
static bool asm_def_exists(const lv_protocol_system_ops *ps,
                           uint64_t content_hash) {
    lv_protocol_record r;
    lv_diag d;

    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    lvmps_diag_clear(&d);
    return ps->get_definition_by_hash(ps->ctx, content_hash, &r, &d) == LV_OK;
}

static lv_err asm_stage3(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    static const char *loc = "stage.load_group_protocols";
    const lv_protocol_system_ops *ps;
    uint32_t i;
    uint32_t k;
    uint64_t expected = 0u;
    uint64_t executed = 0u;
    uint32_t ninst = 0u;
    lv_err e;

    ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
    if (ps == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    expected = (uint64_t)a->def_count * 3u + (uint64_t)a->group_count;
    /* Definitions (append-only; never deleted by rollback). */
    for (i = 0u; i < a->def_count; ++i) {
        lv_protocol_definition def;
        lv_protocol_method methods[LVMPS_PROTOCOL_METHOD_MAX];
        lv_protocol_capability caps[LVMPS_PROTOCOL_CAPABILITY_MAX];
        lv_protocol_governance gov;
        lv_protocol_record out;
        lv_diag sdiag;
        asm_build_def(&a->defs[i], &def, methods, caps);
        if (asm_make_gov(st, a, &gov, diag, loc) != LV_OK) {
            rec->items_expected = expected;
            rec->items_executed = executed;
            return diag != NULL ? diag->status : LV_E_NOT_READY;
        }
        memset(&out, 0, sizeof(out));
        out.struct_size = (uint32_t)sizeof(out);
        lvmps_diag_clear(&sdiag);
        e = ps->register_definition(ps->ctx, &def, &gov, &out, &sdiag);
        if (e != LV_OK) {
            if (diag != NULL) {
                *diag = sdiag;
            }
            rec->items_expected = expected;
            rec->items_executed = executed;
            return e;
        }
        executed += 1u;
    }
    /* Groups: required definitions must already exist (blocking relation). */
    for (i = 0u; i < a->group_count; ++i) {
        asm_grp *g = &a->groups[i];
        for (k = 0u; k < g->proto_count; ++k) {
            if (!asm_def_exists(ps, g->reqs[k].content_hash)) {
                rec->items_expected = expected;
                rec->items_executed = executed;
                return asm_fail(st, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY,
                                LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
            }
        }
    }
    for (i = 0u; i < a->group_count; ++i) {
        lv_module_group grp;
        lv_group_protocol_req reqs[LVMPS_MODULE_GROUP_PROTOCOL_MAX];
        const char *cap_ptrs[LVMPS_MODULE_GROUP_PROTOCOL_MAX][LVMPS_MODULE_GROUP_CAPABILITY_MAX];
        lv_type_pin types[LVMPS_MODULE_GROUP_TYPE_MAX];
        const char *conflicts[LVMPS_MODULE_GROUP_CONFLICT_MAX];
        lv_protocol_governance gov;
        lv_module_group_record gr;
        lv_diag sdiag;
        bool existed;
        asm_build_group(&a->groups[i], &grp, reqs, cap_ptrs, types, conflicts);
        existed = false;
        memset(&gr, 0, sizeof(gr));
        gr.struct_size = (uint32_t)sizeof(gr);
        lvmps_diag_clear(&sdiag);
        if (ps->get_group(ps->ctx, a->groups[i].id, a->groups[i].version,
                          &gr, &sdiag) == LV_OK) {
            existed = true;
        }
        if (asm_make_gov(st, a, &gov, diag, loc) != LV_OK) {
            rec->items_expected = expected;
            rec->items_executed = executed;
            return diag != NULL ? diag->status : LV_E_NOT_READY;
        }
        memset(&gr, 0, sizeof(gr));
        gr.struct_size = (uint32_t)sizeof(gr);
        lvmps_diag_clear(&sdiag);
        e = ps->register_group(ps->ctx, &grp, &gov, &gr, &sdiag);
        if (e != LV_OK) {
            if (diag != NULL) {
                *diag = sdiag;
            }
            rec->items_expected = expected;
            rec->items_executed = executed;
            return e;
        }
        if (!existed) {
            (void)snprintf(a->new_groups[a->ng_count].id,
                           sizeof(a->new_groups[a->ng_count].id), "%s",
                           a->groups[i].id);
            a->new_groups[a->ng_count].version = a->groups[i].version;
            a->ng_count += 1u;
        }
        executed += 1u;
    }
    /* One protocol-instance Cell + CONSTRUCTED instance per definition. */
    for (i = 0u; i < a->def_count; ++i) {
        lv_protocol_definition def;
        lv_protocol_method methods[LVMPS_PROTOCOL_METHOD_MAX];
        lv_protocol_capability caps[LVMPS_PROTOCOL_CAPABILITY_MAX];
        lv_protocol_governance gov;
        lv_protocol_record defrec;
        lv_protocol_instance_spec ispec;
        lv_protocol_instance_record irec;
        lv_diag sdiag;
        lv_cell_spec cspec;
        lv_cell_id child;
        lv_cell_info cinfo;
        lv_err ce;
        asm_build_def(&a->defs[i], &def, methods, caps);
        memset(&defrec, 0, sizeof(defrec));
        defrec.struct_size = (uint32_t)sizeof(defrec);
        lvmps_diag_clear(&sdiag);
        e = ps->get_definition(ps->ctx, a->defs[i].id, a->defs[i].version,
                               &defrec, &sdiag);
        if (e != LV_OK) {
            if (diag != NULL) {
                *diag = sdiag;
            }
            rec->items_expected = expected;
            rec->items_executed = executed;
            return e;
        }
        memset(&cspec, 0, sizeof(cspec));
        cspec.parent = a->parent;
        cspec.mode = (uint32_t)LV_MODE_RESTRICTED;
        cspec.roles = (uint32_t)LVMPS_ROLE_PROTOCOL_INSTANCE;
        cspec.max_inflight = 1u;
        cspec.quota_units = 0u;
        lvmps_diag_clear(&sdiag);
        e = lvmps_cell_core_add(st->cells, &cspec, &child);
        if (e != LV_OK) {
            if (diag != NULL) {
                *diag = sdiag;
            }
            rec->items_expected = expected;
            rec->items_executed = executed;
            return e;
        }
        (void)lvmps_cell_core_transition(st->cells, &child,
                                         (uint32_t)LV_CELL_LOADING);
        (void)lvmps_cell_core_transition(st->cells, &child,
                                         (uint32_t)LV_CELL_READY);
        if (lvmps_cell_core_get(st->cells, &child, &cinfo) != LV_OK) {
            return asm_fail(st, diag, LV_E_STALE_HANDLE,
                            LV_REASON_BINDING_STALE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        /* Repair the child generation from CellCore before creating the
         * instance; create_instance re-reads the Cell as well. */
        if (asm_make_gov(st, a, &gov, diag, loc) != LV_OK) {
            rec->items_expected = expected;
            rec->items_executed = executed;
            return diag != NULL ? diag->status : LV_E_NOT_READY;
        }
        memset(&ispec, 0, sizeof(ispec));
        ispec.struct_size = (uint32_t)sizeof(ispec);
        ispec.gov = gov;
        ispec.realm = a->realm;
        ispec.cell = child;
        ispec.protocol_id = a->defs[i].id;
        ispec.protocol_version = defrec.protocol_version;
        ispec.content_hash = defrec.content_hash;
        ispec.handover_class = defrec.handover_class;
        memset(&irec, 0, sizeof(irec));
        irec.struct_size = (uint32_t)sizeof(irec);
        lvmps_diag_clear(&sdiag);
        e = ps->create_instance(ps->ctx, &ispec, &irec, &sdiag);
        if (e != LV_OK) {
            lv_diag cdiag;
            lvmps_diag_clear(&cdiag);
            (void)lvmps_cell_core_transition(st->cells, &child,
                                             (uint32_t)LV_CELL_FAILED);
            (void)lvmps_cell_core_transition(st->cells, &child,
                                             (uint32_t)LV_CELL_DESTROYED);
            if (diag != NULL) {
                *diag = sdiag;
            }
            rec->items_expected = expected;
            rec->items_executed = executed;
            return e;
        }
        ce = LV_OK;
        (void)ce;
        a->new_insts[ninst].instance_id = irec.instance_id;
        a->new_insts[ninst].published = 0u;
        ninst += 1u;
        a->ninst_count = ninst;
        executed += 1u;
    }
    rec->items_expected = expected;
    rec->items_executed = executed;
    return LV_OK;
}

static lv_err asm_stage4(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    static const char *loc = "stage.load_plugin_decls";
    const lv_protocol_system_ops *ps;
    uint32_t i;
    uint32_t j;
    uint32_t k;

    ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
    if (ps == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    rec->items_expected = a->impl_count;
    for (i = 0u; i < a->impl_count; ++i) {
        asm_impl *im = &a->impls[i];
        lv_cell_info cinfo;
        if (lvmps_cell_core_get(st->cells, &im->cell, &cinfo) != LV_OK ||
            cinfo.state == (uint32_t)LV_CELL_DESTROYED ||
            cinfo.state == (uint32_t)LV_CELL_FAILED) {
            return asm_fail(st, diag, LV_E_STALE_HANDLE,
                            LV_REASON_BINDING_STALE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        if (cinfo.id.realm != a->realm) {
            return asm_fail(st, diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        if (im->roles != 0u &&
            (cinfo.roles & im->roles) != im->roles) {
            return asm_fail(st, diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        for (j = 0u; j < im->type_pin_count; ++j) {
            const lv_type_pin *pin = &im->pins[j];
            if (pin->struct_size != (uint32_t)sizeof(*pin) ||
                pin->format != LVMPS_TYPE_PIN_FORMAT_V1 ||
                pin->reserved != 0u || pin->type_id == 0u ||
                pin->type_version == 0u) {
                return asm_fail(st, diag, LV_E_INTERNAL,
                                LV_REASON_INTERNAL,
                                LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
            }
        }
        for (j = 0u; j < im->impl_count; ++j) {
            lv_protocol_record def;
            lv_diag d;
            memset(&def, 0, sizeof(def));
            def.struct_size = (uint32_t)sizeof(def);
            lvmps_diag_clear(&d);
            if (ps->get_definition_by_hash(ps->ctx, im->refs[j].content_hash,
                                           &def, &d) != LV_OK) {
                return asm_fail(st, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY,
                                LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
            }
            if (strcmp(def.protocol_id, im->refs[j].id) != 0 ||
                def.protocol_version != im->refs[j].version) {
                return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
            }
            for (k = 0u; k < im->refs[j].cap_count; ++k) {
                bool found = false;
                uint32_t c;
                for (c = 0u; c < def.capability_count; ++c) {
                    if (strcmp(def.capabilities[c].name,
                               im->refs[j].caps[k]) == 0) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH,
                                    LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
                }
            }
        }
        rec->items_executed += 1u;
    }
    return LV_OK;
}

static lv_err asm_stage5(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    static const char *loc = "stage.register_impls";
    const lv_protocol_system_ops *ps;
    uint32_t i;

    ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
    if (ps == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    rec->items_expected = a->impl_count;
    for (i = 0u; i < a->impl_count; ++i) {
        asm_impl *im = &a->impls[i];
        lv_protocol_impl_decl decl;
        lv_protocol_impl_ref refs[LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS];
        const char *cap_ptrs[LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS][LVMPS_PROTOCOL_CAPABILITY_MAX];
        lv_protocol_governance gov;
        lv_protocol_impl_record irec;
        lv_protocol_impl_record existing;
        lv_diag sdiag;
        lv_err e;
        bool existed;
        asm_build_impl(im, &decl, refs, cap_ptrs);
        if (asm_make_gov(st, a, &gov, diag, loc) != LV_OK) {
            return diag != NULL ? diag->status : LV_E_NOT_READY;
        }
        decl.gov = gov;
        memset(&existing, 0, sizeof(existing));
        existing.struct_size = (uint32_t)sizeof(existing);
        lvmps_diag_clear(&sdiag);
        existed = ps->get_implementation(ps->ctx, im->cell, &existing,
                                         &sdiag) == LV_OK;
        memset(&irec, 0, sizeof(irec));
        irec.struct_size = (uint32_t)sizeof(irec);
        lvmps_diag_clear(&sdiag);
        e = ps->register_implementation(ps->ctx, &decl, &irec, &sdiag);
        if (e != LV_OK) {
            if (diag != NULL) {
                *diag = sdiag;
            }
            return e;
        }
        if (!existed) {
            a->new_impls[a->ni_count].cell = im->cell;
            a->new_impls[a->ni_count].load_id = im->load_id;
            a->ni_count += 1u;
        }
        rec->items_executed += 1u;
    }
    return LV_OK;
}

static lv_err asm_stage6(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    static const char *loc = "stage.activate_components";
    uint32_t i;

    rec->items_expected = a->comp_count;
    for (i = 0u; i < a->comp_count; ++i) {
        asm_comp *c = &a->comps[i];
        lv_cell_info cinfo;
        if ((c->flags & (uint32_t)LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY) == 0u) {
            return asm_fail(st, diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        if (lvmps_cell_core_get(st->cells, &c->cell, &cinfo) != LV_OK ||
            cinfo.state == (uint32_t)LV_CELL_DESTROYED ||
            cinfo.state == (uint32_t)LV_CELL_FAILED) {
            return asm_fail(st, diag, LV_E_STALE_HANDLE,
                            LV_REASON_BINDING_STALE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        if (cinfo.id.realm != a->realm) {
            return asm_fail(st, diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        if (cinfo.mode != (uint32_t)LV_MODE_RESTRICTED) {
            return asm_fail(st, diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_MODE_VIOLATION,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        if (cinfo.state == (uint32_t)LV_CELL_READY) {
            lv_err e = lvmps_cell_core_transition(
                st->cells, &c->cell, (uint32_t)LV_CELL_RUNNING);
            if (e != LV_OK) {
                return asm_fail(st, diag, e, LV_REASON_NOT_READY,
                                LVMPS_DETAIL_ASSEMBLY_STAGE, loc);
            }
            a->act_comps[a->act_count].cell = c->cell;
            a->act_comps[a->act_count].undone = 0u;
            a->act_count += 1u;
        } else if (cinfo.state != (uint32_t)LV_CELL_RUNNING) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        rec->items_executed += 1u;
    }
    return LV_OK;
}

static lv_err asm_stage7(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    static const char *loc = "stage.load_group_config";
    const lv_protocol_system_ops *ps;
    uint32_t i;
    uint32_t k;

    ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
    if (ps == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    rec->input_version = a->config_version;
    rec->items_expected = a->gb_count;
    for (i = 0u; i < a->gb_count; ++i) {
        lv_module_group_record gr;
        lv_diag sdiag;
        char prefix1[160];
        char prefix2[160];
        size_t l1;
        size_t l2;
        memset(&gr, 0, sizeof(gr));
        gr.struct_size = (uint32_t)sizeof(gr);
        lvmps_diag_clear(&sdiag);
        if (ps->get_group(ps->ctx, a->gbs[i].id, a->gbs[i].version, &gr,
                          &sdiag) != LV_OK) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        (void)snprintf(prefix1, sizeof(prefix1), "group.%s.", a->gbs[i].id);
        (void)snprintf(prefix2, sizeof(prefix2), "run_group.%s.", a->gbs[i].id);
        l1 = strlen(prefix1);
        l2 = strlen(prefix2);
        /* Empty groups are recorded explicitly by the stage item count; keys
         * belong to the group's resolved parameter tree when prefixed. */
        for (k = 0u; k < a->cfg_count; ++k) {
            if (strncmp(a->cfg[k].key, prefix1, l1) == 0 ||
                strncmp(a->cfg[k].key, prefix2, l2) == 0) {
                /* Parameter provenance already carries winning segment. */
            }
        }
        rec->items_executed += 1u;
    }
    return LV_OK;
}

static lv_err asm_stage8(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    static const char *loc = "stage.install_admission";
    const lv_constraint_ops *cops;
    uint32_t i;

    cops = lvmps_constraint_ops_for(st->arena, st->cells, st->gate);
    rec->items_expected = a->adm_count;
    for (i = 0u; i < a->adm_count; ++i) {
        asm_adm *adm = &a->adms[i];
        lv_cell_info cinfo;
        lv_assembly_admission ad;
        lv_assembly_verify_report rep;
        lv_allow_view_info vinfo;
        lv_allow_binding binding;
        lv_allow_binding old_binding;
        lv_gate_versions old_ver;
        lv_gate_versions new_ver;
        lv_diag sdiag;
        lv_err e;
        bool had_old_binding = false;
        bool had_old_tuple = false;
        bool installed = false;
        uint64_t view_id = 0u;
        uint64_t view_version = 0u;

        memset(&cinfo, 0, sizeof(cinfo));
        if (asm_cell_eq(adm->cell, (lv_cell_id){0u, 0u, 0u}) ||
            lvmps_cell_core_get(st->cells, &adm->cell, &cinfo) != LV_OK ||
            cinfo.state == (uint32_t)LV_CELL_DESTROYED ||
            cinfo.state == (uint32_t)LV_CELL_FAILED) {
            return asm_fail(st, diag, LV_E_STALE_HANDLE,
                            LV_REASON_BINDING_STALE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        if (cinfo.id.realm != a->realm) {
            return asm_fail(st, diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        asm_build_admission(adm, &ad);
        if (!asm_admission_args_ok(&ad)) {
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
        }
        /* Real five-dimension verification (configured verifier or the
         * kernel default real-service verifier). */
        memset(&rep, 0, sizeof(rep));
        lvmps_diag_clear(&sdiag);
        if (st->has_verifier != 0u) {
            e = st->verifier.verify(st->verifier.ctx, &ad, &rep, &sdiag);
        } else {
            st->venv.pending_valid = 0u;
            st->venv.pending_view_id = 0u;
            st->venv.pending_view_version = 0u;
            st->venv.pending_view_hash = 0u;
            st->venv.precheck_only = 0u;
            e = lvmps_assembly_default_verify(&st->venv, &ad, &rep, &sdiag);
        }
        if (e != LV_OK) {
            lv_reason rr = sdiag.reason != LV_REASON_NONE
                               ? sdiag.reason
                               : LV_REASON_NOT_READY;
            lv_err se = e != LV_OK ? e : LV_E_NOT_READY;
            memset(&rep, 0, sizeof(rep));
            rep.struct_size = (uint32_t)sizeof(rep);
            rep.cell = adm->cell;
            rep.all_ready = 0u;
            rep.first_status = se;
            rep.first_reason = rr;
            rep.diag = sdiag;
            if (rep.diag.status == LV_OK) {
                rep.diag.status = se;
            }
            if (rep.diag.detail == NULL) {
                rep.diag.detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
            }
            rep.diag.location = loc;
            asm_store_vreport(a, i, &rep);
            return asm_fail(st, diag, se, rr,
                            LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
        }
        e = asm_normalize_report(&rep, &ad, &cinfo);
        if (e != LV_OK) {
            asm_rep_item_fail(&rep.items[0],
                              (uint32_t)LV_ASSEMBLY_VERIFY_UNDECIDABLE,
                              LV_E_INTERNAL, LV_REASON_INTERNAL,
                              "stage8.report_invalid");
            asm_store_vreport(a, i, &rep);
            return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
        }
        asm_store_vreport(a, i, &rep);
        if (rep.all_ready != 1u) {
            lv_err fs = rep.first_status != LV_OK ? rep.first_status
                                                  : LV_E_NOT_READY;
            lv_reason fr = rep.first_reason != LV_REASON_NONE
                               ? rep.first_reason
                               : LV_REASON_NOT_READY;
            return asm_fail(st, diag, fs, fr,
                            LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
        }
        /* Every READY dimension must have a real observed authorization/type/
         * disposal/constraint version; no synthetic tuple values. */
        if (rep.auth_version == 0u ||
            rep.items[1].observed_version == 0u ||
            rep.items[1].state != (uint32_t)LV_ASSEMBLY_VERIFY_READY) {
            asm_rep_item_fail(&rep.items[1],
                              (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE,
                              LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                              "stage8.auth_version_missing");
            rep.all_ready = 0u;
            asm_store_vreport(a, i, &rep);
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                            LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
        }
        if (cops == NULL || cops->compile == NULL || cops->install == NULL) {
            asm_rep_mark_constraint_fail(&rep, LV_E_NOT_READY,
                                         LV_REASON_NOT_READY, loc);
            asm_store_vreport(a, i, &rep);
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
        }
        if (st->has_verifier == 0u && st->venv.pending_valid != 0u) {
            view_id = st->venv.pending_view_id;
            view_version = st->venv.pending_view_version;
            st->venv.pending_valid = 0u;
        } else {
            lv_allow_view_spec view = ad.view;
            memset(&vinfo, 0, sizeof(vinfo));
            vinfo.struct_size = (uint32_t)sizeof(vinfo);
            lvmps_diag_clear(&sdiag);
            e = cops->compile(cops->ctx, &view, &vinfo, &sdiag);
            if (e != LV_OK) {
                asm_rep_mark_constraint_fail(
                    &rep, e,
                    sdiag.reason != LV_REASON_NONE ? sdiag.reason
                                                   : LV_REASON_NOT_READY,
                    loc);
                asm_store_vreport(a, i, &rep);
                if (diag != NULL) {
                    *diag = sdiag;
                    diag->detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
                    diag->location = loc;
                    if (diag->status == LV_OK) {
                        diag->status = e;
                    }
                }
                return e != LV_OK ? e : LV_E_NOT_READY;
            }
            view_id = vinfo.view_id;
            view_version = vinfo.view_version;
        }
        if (view_id == 0u || view_version == 0u) {
            asm_rep_mark_constraint_fail(&rep, LV_E_NOT_READY,
                                         LV_REASON_NOT_READY, loc);
            asm_store_vreport(a, i, &rep);
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
        }
        /* Capture the previous view/tuple BEFORE replacing them so reverse
         * withdrawal restores the previously published version. */
        memset(&old_binding, 0, sizeof(old_binding));
        old_binding.struct_size = (uint32_t)sizeof(old_binding);
        if (cops->get_binding != NULL) {
            lv_diag bd;
            lvmps_diag_clear(&bd);
            if (cops->get_binding(cops->ctx, &adm->cell, &old_binding,
                                  &bd) == LV_OK &&
                old_binding.view_id != 0u) {
                had_old_binding = true;
            }
        }
        memset(&old_ver, 0, sizeof(old_ver));
        {
            lv_diag gd;
            lvmps_diag_clear(&gd);
            if (lvmps_gate_get_versions(st->gate, &adm->cell, &old_ver,
                                        &gd) == LV_OK) {
                had_old_tuple = true;
            }
        }
        memset(&binding, 0, sizeof(binding));
        binding.struct_size = (uint32_t)sizeof(binding);
        lvmps_diag_clear(&sdiag);
        e = cops->install(cops->ctx, &adm->cell, view_id, view_version,
                          &binding, &sdiag);
        if (e != LV_OK) {
            asm_rep_mark_constraint_fail(
                &rep, e,
                sdiag.reason != LV_REASON_NONE ? sdiag.reason
                                               : LV_REASON_NOT_READY,
                loc);
            asm_store_vreport(a, i, &rep);
            if (diag != NULL) {
                *diag = sdiag;
                diag->detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
                diag->location = loc;
                if (diag->status == LV_OK) {
                    diag->status = e;
                }
            }
            return e;
        }
        installed = true;
        /* Record the actually installed constraint observation in the stored
         * report before the gate tuple is written. */
        rep.constraint_version = binding.constraint_version;
        rep.view_epoch = binding.view_epoch;
        rep.items[4].state = (uint32_t)LV_ASSEMBLY_VERIFY_READY;
        rep.items[4].status = LV_OK;
        rep.items[4].reason = LV_REASON_NONE;
        rep.items[4].observed_version = binding.constraint_version;
        rep.items[4].observed_generation = binding.view_epoch;
        rep.items[4].observed_ref_hash = binding.content_hash;
        lvmps_diag_clear(&rep.items[4].diag);
        memset(&new_ver, 0, sizeof(new_ver));
        new_ver.view_epoch = binding.view_epoch;
        new_ver.service_gen = adm->service_gen;
        new_ver.binding_gen = adm->binding_gen;
        new_ver.task_gen = adm->task_gen;
        new_ver.type_version = rep.type_version;
        new_ver.auth_version = rep.auth_version;
        new_ver.constraint_version = binding.constraint_version;
        new_ver.disposal_version = rep.disposal_version;
        if (binding.constraint_version == 0u || binding.view_epoch == 0u ||
            binding.view_version != view_version) {
            lvmps_diag_clear(&sdiag);
            sdiag.status = LV_E_INTERNAL;
            sdiag.reason = LV_REASON_INTERNAL;
            sdiag.component = ASM_COMPONENT;
            sdiag.component_version = ASM_COMPONENT_VERSION;
            sdiag.detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
            sdiag.location = loc;
            e = LV_E_INTERNAL;
        } else {
            lvmps_diag_clear(&sdiag);
            e = lvmps_gate_set_versions(st->gate, &adm->cell, &new_ver,
                                        &sdiag);
        }
        if (e != LV_OK) {
            lv_diag ud;
            lvmps_diag_clear(&ud);
            (void)cops->uninstall(cops->ctx, &adm->cell, &ud);
            if (had_old_binding) {
                lv_allow_binding rb;
                memset(&rb, 0, sizeof(rb));
                rb.struct_size = (uint32_t)sizeof(rb);
                lvmps_diag_clear(&ud);
                if (cops->install(cops->ctx, &adm->cell,
                                  old_binding.view_id,
                                  old_binding.view_version, &rb,
                                  &ud) == LV_OK) {
                    lv_gate_versions restored = old_ver;
                    restored.view_epoch = rb.view_epoch;
                    restored.constraint_version = rb.constraint_version;
                    lvmps_diag_clear(&ud);
                    (void)lvmps_gate_set_versions(st->gate, &adm->cell,
                                                  &restored, &ud);
                }
            } else if (had_old_tuple) {
                lvmps_diag_clear(&ud);
                (void)lvmps_gate_set_versions(st->gate, &adm->cell,
                                              &old_ver, &ud);
            } else if (st->gate != NULL) {
                lvmps_diag_clear(&ud);
                (void)lvmps_gate_clear_versions(st->gate, &adm->cell, &ud);
            }
            asm_rep_mark_constraint_fail(
                &rep, e,
                sdiag.reason != LV_REASON_NONE ? sdiag.reason
                                               : LV_REASON_NOT_READY,
                loc);
            asm_store_vreport(a, i, &rep);
            if (diag != NULL) {
                *diag = sdiag;
                diag->detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
                diag->location = loc;
                if (diag->status == LV_OK) {
                    diag->status = e;
                }
            }
            return e;
        }
        a->adm_led[a->adm_led_count].cell = adm->cell;
        a->adm_led[a->adm_led_count].view_id = binding.view_id;
        a->adm_led[a->adm_led_count].view_version = binding.view_version;
        a->adm_led[a->adm_led_count].installed = installed ? 1u : 0u;
        a->adm_led[a->adm_led_count].had_old = had_old_binding ? 1u : 0u;
        a->adm_led[a->adm_led_count].old_ver = old_ver;
        a->adm_led[a->adm_led_count].old_view_id =
            had_old_binding ? old_binding.view_id : 0u;
        a->adm_led[a->adm_led_count].old_view_version =
            had_old_binding ? old_binding.view_version : 0u;
        a->adm_led_count += 1u;
        st->stat_admission_installs += 1u;
        rec->items_executed += 1u;
        asm_store_vreport(a, i, &rep);
    }
    return LV_OK;
}

/* Undo any publish/bind already performed inside stage 9. */
static void asm_stage9_undo(asm_state *st, asm_rec *a) {
    const lv_protocol_system_ops *ps;
    const lv_slots_ops *slots;
    uint32_t i;

    ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
    slots = lvmps_slots_ops_for != NULL
                ? lvmps_slots_ops_for(st->arena, st->cells, st->gate)
                : NULL;
    for (i = a->bound_count; i > 0u; --i) {
        asm_bound *b = &a->bound[i - 1u];
        if (b->bound == 0u) {
            continue;
        }
        if (slots == NULL) {
            a->residual_items += 1u;
            continue;
        }
        {
            lv_slot_unbind_request ureq;
            lv_slot_binding bd;
            lv_diag d;
            memset(&ureq, 0, sizeof(ureq));
            memset(&bd, 0, sizeof(bd));
            bd.struct_size = (uint32_t)sizeof(bd);
            lvmps_diag_clear(&d);
            ureq.struct_size = (uint32_t)sizeof(ureq);
            ureq.slot_id = b->slot_id;
            ureq.actor = a->parent;
            if (st->gate != NULL) {
                (void)lvmps_gate_op_id(st->gate, &ureq.op);
            }
            if (slots->unbind(slots->ctx, &ureq, &bd, &d) != LV_OK) {
                a->residual_items += 1u;
            } else {
                b->bound = 0u;
                a->items_undone += 1u;
            }
        }
    }
    if (ps == NULL) {
        for (i = 0u; i < a->ninst_count; ++i) {
            if (a->new_insts[i].published != 0u) {
                a->residual_items += 1u;
            }
        }
        return;
    }
    for (i = a->ninst_count; i > 0u; --i) {
        asm_new_inst *ni = &a->new_insts[i - 1u];
        if (ni->published == 0u) {
            continue;
        }
        {
            lv_protocol_governance gov;
            lv_protocol_attestation att;
            lv_protocol_instance_record ir;
            lv_diag d;
            lvmps_diag_clear(&d);
            if (asm_make_gov(st, a, &gov, &d, "stage9.undo") != LV_OK ||
                asm_make_att(st, &att, &d, "stage9.undo") != LV_OK) {
                a->residual_items += 1u;
                continue;
            }
            memset(&ir, 0, sizeof(ir));
            ir.struct_size = (uint32_t)sizeof(ir);
            if (ps->withdraw_instance(ps->ctx, ni->instance_id, &gov, &att,
                                      &ir, &d) != LV_OK) {
                a->residual_items += 1u;
            } else {
                ni->published = 0u;
                a->items_undone += 1u;
            }
        }
    }
}

static lv_err asm_stage9(asm_state *st, asm_rec *a,
                         lv_assembly_stage_record *rec, lv_diag *diag) {
    static const char *loc = "stage.enable_entries";
    const lv_protocol_system_ops *ps;
    const lv_slots_ops *slots = NULL;
    uint32_t i;
    uint32_t j;
    uint32_t k;
    uint64_t seen_hash[LVMPS_ASSEMBLY_MAX_ENTRIES];
    uint32_t seen_count = 0u;
    uint64_t seen_slot[LVMPS_ASSEMBLY_MAX_ENTRIES];
    uint32_t seen_slot_count = 0u;
    uint64_t actor_auth_version = 0u;
    uint32_t actor_mode = 0u;
    lv_err e;

    ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
    if (ps == NULL) {
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    rec->items_expected = a->entry_count;
    /* The governance actor must still hold a real observed authorization
     * snapshot before any entry is published. */
    e = asm_observe_actor_auth(st, &a->parent, &actor_auth_version,
                               &actor_mode, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    /* Whole-stage preconditions: nothing is published unless every entry is
     * fully ready (no partial visibility). */
    for (i = 0u; i < a->entry_count; ++i) {
        asm_entry *en = &a->entries[i];
        lv_cell_info cinfo;
        lv_protocol_record defrec;
        lv_protocol_impl_record impl;
        lv_protocol_instance_record inst;
        lv_diag d;
        uint32_t def_idx = 0u;
        bool def_found = false;
        bool adm_found = false;
        bool covers = false;

        for (j = 0u; j < seen_count; ++j) {
            if (seen_hash[j] == en->content_hash) {
                return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
            }
        }
        seen_hash[seen_count++] = en->content_hash;
        if (en->slot_id != 0u) {
            for (j = 0u; j < seen_slot_count; ++j) {
                if (seen_slot[j] == en->slot_id) {
                    return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH,
                                    LVMPS_DETAIL_ASSEMBLY_REQUEST, loc);
                }
            }
            seen_slot[seen_slot_count++] = en->slot_id;
        }
        if (lvmps_cell_core_get(st->cells, &en->provider, &cinfo) != LV_OK ||
            cinfo.state != (uint32_t)LV_CELL_RUNNING) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        if (cinfo.id.realm != a->realm) {
            return asm_fail(st, diag, LV_E_OUT_OF_SCOPE,
                            LV_REASON_OUT_OF_SCOPE,
                            LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
        }
        for (j = 0u; j < a->adm_led_count; ++j) {
            if (a->adm_led[j].installed != 0u &&
                asm_cell_eq(a->adm_led[j].cell, en->provider)) {
                adm_found = true;
                break;
            }
        }
        if (!adm_found) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        {
            int vi = asm_vreport_index(a, &en->provider);
            if (vi < 0 || a->vreports[vi].all_ready != 1u) {
                return asm_fail(st, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY,
                                LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
            }
        }
        memset(&defrec, 0, sizeof(defrec));
        defrec.struct_size = (uint32_t)sizeof(defrec);
        lvmps_diag_clear(&d);
        if (ps->get_definition_by_hash(ps->ctx, en->content_hash, &defrec,
                                       &d) != LV_OK) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        if (defrec.protocol_version != en->protocol_version) {
            return asm_fail(st, diag, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        for (j = 0u; j < a->def_count; ++j) {
            if (a->defs[j].version == defrec.protocol_version &&
                strcmp(a->defs[j].id, defrec.protocol_id) == 0) {
                def_idx = j;
                def_found = true;
                break;
            }
        }
        if (!def_found || def_idx >= a->ninst_count) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        memset(&inst, 0, sizeof(inst));
        inst.struct_size = (uint32_t)sizeof(inst);
        if (ps->get_instance(ps->ctx, a->new_insts[def_idx].instance_id,
                             &inst, &d) != LV_OK ||
            inst.state != (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED ||
            inst.content_hash != en->content_hash ||
            inst.protocol_version != en->protocol_version) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        memset(&impl, 0, sizeof(impl));
        impl.struct_size = (uint32_t)sizeof(impl);
        lvmps_diag_clear(&d);
        if (ps->get_implementation(ps->ctx, en->provider, &impl, &d) != LV_OK) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        for (j = 0u; j < impl.impl_count && !covers; ++j) {
            const lv_protocol_impl_ref *r = &impl.impls[j];
            if (r->content_hash == en->content_hash &&
                r->protocol_version == en->protocol_version &&
                strcmp(r->protocol_id, defrec.protocol_id) == 0) {
                covers = true;
            }
        }
        if (!covers) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        if (en->slot_id != 0u) {
            lv_slot_info sinfo;
            if (slots == NULL) {
                if (lvmps_slots_ops_for != NULL) {
                    slots = lvmps_slots_ops_for(st->arena, st->cells,
                                                st->gate);
                }
            }
            if (slots == NULL) {
                return asm_fail(st, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY,
                                LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
            }
            memset(&sinfo, 0, sizeof(sinfo));
            sinfo.struct_size = (uint32_t)sizeof(sinfo);
            lvmps_diag_clear(&d);
            if (slots->get_slot(slots->ctx, en->slot_id, &sinfo, &d) !=
                LV_OK) {
                if (diag != NULL) {
                    *diag = d;
                    diag->detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
                    diag->location = loc;
                }
                return d.status != LV_OK ? d.status : LV_E_NOT_READY;
            }
            if (sinfo.realm != a->realm ||
                (sinfo.state != (uint32_t)LV_SLOT_STATE_EMPTY &&
                 sinfo.state != (uint32_t)LV_SLOT_STATE_UNBOUND) ||
                sinfo.protocol_id == NULL ||
                strcmp(sinfo.protocol_id, defrec.protocol_id) != 0) {
                return asm_fail(st, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY,
                                LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
            }
        }
    }
    /* Every installed admission must also carry a stored all-ready report. */
    for (i = 0u; i < a->adm_led_count; ++i) {
        int vi = asm_vreport_index(a, &a->adm_led[i].cell);
        if (a->adm_led[i].installed == 0u || vi < 0 ||
            a->vreports[vi].all_ready != 1u) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
    }
    /* Execute: publish instances; bind slots where requested. */
    for (i = 0u; i < a->entry_count; ++i) {
        asm_entry *en = &a->entries[i];
        lv_protocol_record defrec;
        lv_protocol_governance gov;
        lv_protocol_instance_record ir;
        lv_diag d;
        uint32_t def_idx = 0u;
        uint64_t inst_id = 0u;
        bool def_found = false;
        bool inst_was_published = false;

        lvmps_diag_clear(&d);
        memset(&defrec, 0, sizeof(defrec));
        defrec.struct_size = (uint32_t)sizeof(defrec);
        (void)ps->get_definition_by_hash(ps->ctx, en->content_hash, &defrec,
                                         &d);
        for (j = 0u; j < a->def_count; ++j) {
            if (a->defs[j].version == defrec.protocol_version &&
                strcmp(a->defs[j].id, defrec.protocol_id) == 0) {
                def_idx = j;
                def_found = true;
                break;
            }
        }
        if (!def_found) {
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
        }
        inst_id = a->new_insts[def_idx].instance_id;
        inst_was_published = a->new_insts[def_idx].published != 0u;
        if (!inst_was_published) {
            lvmps_diag_clear(&d);
            if (asm_make_gov(st, a, &gov, diag, loc) != LV_OK) {
                asm_stage9_undo(st, a);
                return diag != NULL ? diag->status : LV_E_NOT_READY;
            }
            memset(&ir, 0, sizeof(ir));
            ir.struct_size = (uint32_t)sizeof(ir);
            e = ps->publish_instance(ps->ctx, inst_id, &gov, &ir, &d);
            if (e != LV_OK) {
                asm_stage9_undo(st, a);
                if (diag != NULL) {
                    *diag = d;
                    diag->detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
                    diag->location = loc;
                }
                return e;
            }
            a->new_insts[def_idx].published = 1u;
            rec->items_executed += 1u;
        }
        if (en->slot_id != 0u) {
            lv_slot_bind_spec bspec;
            lv_slot_binding bd;
            lvmps_diag_clear(&d);
            memset(&bspec, 0, sizeof(bspec));
            bspec.struct_size = (uint32_t)sizeof(bspec);
            bspec.slot_id = en->slot_id;
            bspec.provider = en->provider;
            bspec.provider_kind = (uint32_t)LV_PROVIDER_DIRECT;
            bspec.handover_class = defrec.handover_class;
            bspec.protocol_version = defrec.protocol_version;
            bspec.content_hash = defrec.content_hash;
            bspec.interface_hash = defrec.interface_hash;
            bspec.expected_slot_epoch = 0u;
            bspec.actor = a->parent;
            if (st->gate == NULL ||
                lvmps_gate_op_id(st->gate, &bspec.op) != LV_OK) {
                asm_stage9_undo(st, a);
                return asm_fail(st, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY,
                                LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
            }
            memset(&bd, 0, sizeof(bd));
            bd.struct_size = (uint32_t)sizeof(bd);
            e = slots->bind(slots->ctx, &bspec, &bd, &d);
            if (e != LV_OK) {
                asm_stage9_undo(st, a);
                if (diag != NULL) {
                    *diag = d;
                    diag->detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
                    diag->location = loc;
                }
                return e;
            }
            a->bound[a->bound_count].slot_id = en->slot_id;
            a->bound[a->bound_count].bound = 1u;
            a->bound_count += 1u;
            st->stat_entry_enables += 1u;
        }
        if (a->new_insts[def_idx].published != 0u && en->slot_id == 0u) {
            st->stat_entry_enables += 1u;
        }
    }
    (void)k;
    return LV_OK;
}

/* Reverse withdrawal of completed stages 1..from_stage. Returns residual
 * count; a->items_undone / a->residual_items are updated. */
static uint64_t asm_rollback(asm_state *st, asm_rec *a,
                             uint32_t from_stage) {
    const lv_protocol_system_ops *ps = NULL;
    const lv_constraint_ops *cops = NULL;
    const lv_slots_ops *slots = NULL;
    uint64_t residual = 0u;
    uint64_t undone = 0u;
    uint32_t i;

    if (from_stage >= 9u) {
        ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
        if (lvmps_slots_ops_for != NULL) {
            slots = lvmps_slots_ops_for(st->arena, st->cells, st->gate);
        }
        for (i = a->bound_count; i > 0u; --i) {
            asm_bound *b = &a->bound[i - 1u];
            if (b->bound == 0u) {
                continue;
            }
            if (slots == NULL) {
                residual += 1u;
                continue;
            }
            {
                lv_slot_unbind_request ureq;
                lv_slot_binding bd;
                lv_diag d;
                memset(&ureq, 0, sizeof(ureq));
                memset(&bd, 0, sizeof(bd));
                bd.struct_size = (uint32_t)sizeof(bd);
                lvmps_diag_clear(&d);
                ureq.struct_size = (uint32_t)sizeof(ureq);
                ureq.slot_id = b->slot_id;
                ureq.actor = a->parent;
                if (st->gate != NULL) {
                    (void)lvmps_gate_op_id(st->gate, &ureq.op);
                }
                if (slots->unbind(slots->ctx, &ureq, &bd, &d) != LV_OK) {
                    residual += 1u;
                } else {
                    b->bound = 0u;
                    undone += 1u;
                }
            }
        }
        if (ps == NULL) {
            for (i = 0u; i < a->ninst_count; ++i) {
                if (a->new_insts[i].published != 0u) {
                    residual += 1u;
                }
            }
        } else {
            for (i = a->ninst_count; i > 0u; --i) {
                asm_new_inst *ni = &a->new_insts[i - 1u];
                lv_protocol_governance gov;
                lv_protocol_attestation att;
                lv_protocol_instance_record ir;
                lv_diag d;
                if (ni->published == 0u) {
                    continue;
                }
                lvmps_diag_clear(&d);
                if (asm_make_gov(st, a, &gov, &d, "rollback") != LV_OK ||
                    asm_make_att(st, &att, &d, "rollback") != LV_OK) {
                    residual += 1u;
                    continue;
                }
                memset(&ir, 0, sizeof(ir));
                ir.struct_size = (uint32_t)sizeof(ir);
                if (ps->withdraw_instance(ps->ctx, ni->instance_id, &gov,
                                          &att, &ir, &d) != LV_OK) {
                    residual += 1u;
                } else {
                    ni->published = 0u;
                    undone += 1u;
                }
            }
        }
    }
    if (from_stage >= 8u) {
        cops = lvmps_constraint_ops_for(st->arena, st->cells, st->gate);
        for (i = a->adm_led_count; i > 0u; --i) {
            asm_adm_led *al = &a->adm_led[i - 1u];
            lv_diag d;
            lv_err ue = LV_OK;
            if (al->installed == 0u) {
                continue;
            }
            lvmps_diag_clear(&d);
            if (cops == NULL) {
                ue = LV_E_NOT_READY;
            } else {
                ue = cops->uninstall(cops->ctx, &al->cell, &d);
            }
            if (al->had_old != 0u && cops != NULL) {
                /* Re-install the prior allow view so the previous admission
                 * binding remains effective; its view_epoch advances while
                 * view_version (constraint_version) is preserved. */
                lv_diag rdiag;
                lv_allow_binding rb;
                memset(&rb, 0, sizeof(rb));
                rb.struct_size = (uint32_t)sizeof(rb);
                lvmps_diag_clear(&rdiag);
                if (al->old_view_id == 0u ||
                    cops->install(cops->ctx, &al->cell, al->old_view_id,
                                  al->old_view_version, &rb,
                                  &rdiag) != LV_OK) {
                    ue = ue == LV_OK ? LV_E_INTERNAL : ue;
                } else {
                    lv_gate_versions restored = al->old_ver;
                    restored.view_epoch = rb.view_epoch;
                    restored.constraint_version = rb.constraint_version;
                    lvmps_diag_clear(&rdiag);
                    if (lvmps_gate_set_versions(st->gate, &al->cell,
                                                &restored,
                                                &rdiag) != LV_OK) {
                        ue = ue == LV_OK ? LV_E_INTERNAL : ue;
                    }
                }
            } else if (st->gate != NULL) {
                lv_diag cdiag;
                lvmps_diag_clear(&cdiag);
                if (lvmps_gate_clear_versions(st->gate, &al->cell,
                                              &cdiag) != LV_OK) {
                    ue = ue == LV_OK ? LV_E_INTERNAL : ue;
                }
            }
            if (ue != LV_OK) {
                residual += 1u;
            } else {
                al->installed = 0u;
                undone += 1u;
            }
        }
    }
    if (from_stage >= 6u) {
        for (i = a->act_count; i > 0u; --i) {
            asm_act_comp *ac = &a->act_comps[i - 1u];
            lv_err e;
            if (ac->undone != 0u) {
                continue;
            }
            e = lvmps_cell_core_transition(st->cells, &ac->cell,
                                           (uint32_t)LV_CELL_DRAINING);
            if (e == LV_OK) {
                e = lvmps_cell_core_transition(st->cells, &ac->cell,
                                               (uint32_t)LV_CELL_DRAINED);
            }
            if (e != LV_OK) {
                residual += 1u;
            } else {
                ac->undone = 1u;
                undone += 1u;
            }
        }
    }
    if (from_stage >= 5u) {
        ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
        for (i = a->ni_count; i > 0u; --i) {
            asm_new_impl *nim = &a->new_impls[i - 1u];
            lv_protocol_governance gov;
            lv_diag d;
            if (nim->undone != 0u) {
                continue;
            }
            lvmps_diag_clear(&d);
            if (ps == NULL ||
                asm_make_gov(st, a, &gov, &d, "rollback") != LV_OK) {
                residual += 1u;
                continue;
            }
            if (ps->revoke_implementation(ps->ctx, nim->cell, nim->load_id,
                                          &gov, &d) != LV_OK) {
                residual += 1u;
            } else {
                nim->undone = 1u;
                undone += 1u;
            }
        }
    }
    if (from_stage >= 3u) {
        ps = lvmps_protocol_system_ops_for(st->arena, st->cells, st->gate);
        for (i = a->ng_count; i > 0u; --i) {
            asm_new_group *ng = &a->new_groups[i - 1u];
            lv_protocol_governance gov;
            lv_protocol_attestation att;
            lv_diag d;
            if (ng->undone != 0u) {
                continue;
            }
            lvmps_diag_clear(&d);
            if (ps == NULL ||
                asm_make_gov(st, a, &gov, &d, "rollback") != LV_OK ||
                asm_make_att(st, &att, &d, "rollback") != LV_OK) {
                residual += 1u;
                continue;
            }
            if (ps->remove_group(ps->ctx, ng->id, ng->version, &gov, &att,
                                 &d) != LV_OK) {
                residual += 1u;
            } else {
                ng->undone = 1u;
                undone += 1u;
            }
        }
    }
    a->items_undone += undone;
    a->residual_items += residual;
    /* Attribute residual obligations across completed stage records; the
     * aggregate counters remain authoritative. */
    if (from_stage > 0u) {
        a->stages[from_stage - 1u].residual_items += residual;
        for (i = 0u; i < from_stage && i < ASM_STAGE_COUNT; ++i) {
            if (residual != 0u) {
                a->stages[i].residual_items = residual;
                a->stages[i].cleanup_ref = a->id;
            }
        }
    }
    a->cleanup_ref = residual != 0u ? a->id : 0u;
    return residual;
}

/* --------------------------------------------------------------- advance */

static lv_err asm_run_stage(asm_state *st, asm_rec *a, uint32_t stage,
                            lv_assembly_stage_record *rec, lv_diag *diag) {
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_READ_CONFIG) {
        return asm_stage1(st, a, rec, diag);
    }
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_ROUTE_SKELETON) {
        return asm_stage2(st, a, rec, diag);
    }
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_LOAD_GROUP_PROTOCOLS) {
        return asm_stage3(st, a, rec, diag);
    }
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_LOAD_PLUGIN_DECLS) {
        return asm_stage4(st, a, rec, diag);
    }
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_REGISTER_IMPLS) {
        return asm_stage5(st, a, rec, diag);
    }
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_ACTIVATE_COMPONENTS) {
        return asm_stage6(st, a, rec, diag);
    }
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_LOAD_GROUP_CONFIG) {
        return asm_stage7(st, a, rec, diag);
    }
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_INSTALL_ADMISSION) {
        return asm_stage8(st, a, rec, diag);
    }
    if (stage == (uint32_t)LV_ASSEMBLY_STAGE_ENABLE_ENTRIES) {
        return asm_stage9(st, a, rec, diag);
    }
    return LV_E_INTERNAL;
}

static lv_err asm_advance(void *ctx, uint64_t assembly_id,
                          lv_assembly_stage_record *out, lv_diag *diag) {
    static const char *loc = "advance";
    asm_state *st;
    lv_err e;
    asm_rec *a = NULL;
    lv_assembly_stage_record *rec;
    lv_diag sdiag;
    lv_mono_time now;
    uint32_t stage;
    uint32_t i;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !asm_out_size_ok(out, sizeof(*out)) ||
        assembly_id == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    for (i = 0u; i < st->max_assemblies; ++i) {
        if (st->asms[i].used != 0u && st->asms[i].id == assembly_id) {
            a = &st->asms[i];
            break;
        }
    }
    if (a == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DETAIL_ASSEMBLY_UNKNOWN, loc);
    }
    if (a->state != (uint32_t)LV_ASSEMBLY_STATE_READY &&
        a->state != (uint32_t)LV_ASSEMBLY_STATE_RUNNING) {
        (void)pthread_mutex_unlock(&st->lock);
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->assembly_id = a->id;
        out->stage = a->stages_completed + 1u;
        out->outcome = (uint32_t)LV_ASSEMBLY_OUTCOME_PENDING;
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_PHASE, loc);
    }
    if (a->stages_completed >= ASM_STAGE_COUNT) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_PHASE, loc);
    }
    stage = a->stages_completed + 1u;
    rec = &a->stages[stage - 1u];
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    rec->stage = stage;
    rec->assembly_id = a->id;
    rec->input_version = a->config_version;
    rec->outcome = (uint32_t)LV_ASSEMBLY_OUTCOME_PENDING;
    (void)lvmps_clock_mono(&now);
    rec->started_at = now;
    if (st->gate != NULL && lvmps_gate_op_id(st->gate, &a->op) == LV_OK) {
        rec->op = a->op;
    }
    lvmps_diag_clear(&sdiag);
    e = asm_run_stage(st, a, stage, rec, &sdiag);
    rec->finished_at = now;
    if (e == LV_OK) {
        rec->outcome = (uint32_t)LV_ASSEMBLY_OUTCOME_EXECUTED;
        rec->last_error = LV_OK;
        rec->reason = (uint32_t)LV_REASON_NONE;
        lvmps_diag_clear(&rec->diag);
        a->stages_completed = stage;
        a->items_expected += rec->items_expected;
        a->items_executed += rec->items_executed;
        if (stage == ASM_STAGE_COUNT) {
            a->state = (uint32_t)LV_ASSEMBLY_STATE_COMPLETED;
            a->finished_at = now;
        } else {
            a->state = (uint32_t)LV_ASSEMBLY_STATE_RUNNING;
        }
        *out = *rec;
        (void)pthread_mutex_unlock(&st->lock);
        if (diag != NULL) {
            lvmps_diag_clear(diag);
        }
        return LV_OK;
    }
    /* Stage failed: preserve the first error, withdraw completed stages. */
    rec->outcome = (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED;
    rec->last_error = e;
    rec->reason = (uint32_t)sdiag.reason;
    rec->diag = sdiag;
    if (rec->diag.status == LV_OK) {
        rec->diag.status = e;
    }
    if (rec->diag.reason == LV_REASON_NONE) {
        rec->diag.reason = sdiag.reason;
    }
    rec->items_failed = rec->items_expected > rec->items_executed
                            ? rec->items_expected - rec->items_executed
                            : 1u;
    a->items_failed += rec->items_failed;
    a->last_error = e;
    a->last_reason = rec->reason;
    a->stage_failed = stage;
    st->stat_stage_failures += 1u;
    {
        uint64_t res = asm_rollback(st, a, stage);
        st->stat_rollbacks += 1u;
        st->stat_residual_items += res;
        a->state = res != 0u ? (uint32_t)LV_ASSEMBLY_STATE_ISOLATED
                             : (uint32_t)LV_ASSEMBLY_STATE_ABORTED;
        a->finished_at = now;
        a->cleanup_ref = res != 0u ? a->id : 0u;
    }
    *out = *rec;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        *diag = sdiag;
        diag->status = e;
        if (diag->location == NULL) {
            diag->location = loc;
        }
    }
    return e;
}

static lv_err asm_abort(void *ctx, uint64_t assembly_id,
                        const lv_assembly_abort *request,
                        lv_assembly_rollback_report *out, lv_diag *diag) {
    static const char *loc = "abort";
    asm_state *st;
    lv_err e;
    asm_rec *a = NULL;
    lv_mono_time now;
    uint32_t i;
    uint64_t res;
    uint64_t undone_before;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !asm_out_size_ok(out, sizeof(*out)) ||
        assembly_id == 0u || request == NULL ||
        request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    for (i = 0u; i < st->max_assemblies; ++i) {
        if (st->asms[i].used != 0u && st->asms[i].id == assembly_id) {
            a = &st->asms[i];
            break;
        }
    }
    if (a == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DETAIL_ASSEMBLY_UNKNOWN, loc);
    }
    if (a->state == (uint32_t)LV_ASSEMBLY_STATE_COMPLETED ||
        a->state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED ||
        a->state == (uint32_t)LV_ASSEMBLY_STATE_ISOLATED) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_PHASE, loc);
    }
    undone_before = a->items_undone;
    res = asm_rollback(st, a, a->stages_completed);
    a->state = res != 0u ? (uint32_t)LV_ASSEMBLY_STATE_ISOLATED
                         : (uint32_t)LV_ASSEMBLY_STATE_ABORTED;
    (void)lvmps_clock_mono(&now);
    a->finished_at = now;
    a->cleanup_ref = res != 0u ? a->id : 0u;
    a->op = request->op;
    st->stat_rollbacks += 1u;
    st->stat_residual_items += res;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = a->state;
    out->stages_undone = a->stages_completed;
    out->assembly_id = a->id;
    out->items_undone = a->items_undone - undone_before;
    out->residual_items = res;
    out->cleanup_ref = a->cleanup_ref;
    out->last_error = a->last_error;
    out->reason = a->last_reason;
    lvmps_diag_clear(&out->diag);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err asm_get(void *ctx, uint64_t assembly_id, lv_assembly_info *out,
                      lv_diag *diag) {
    static const char *loc = "get";
    asm_state *st;
    lv_err e;
    uint32_t i;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !asm_out_size_ok(out, sizeof(*out)) ||
        assembly_id == 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    for (i = 0u; i < st->max_assemblies; ++i) {
        if (st->asms[i].used != 0u && st->asms[i].id == assembly_id) {
            asm_fill_info(&st->asms[i], out);
            (void)pthread_mutex_unlock(&st->lock);
            if (diag != NULL) {
                lvmps_diag_clear(diag);
            }
            return LV_OK;
        }
    }
    (void)pthread_mutex_unlock(&st->lock);
    return asm_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                    LVMPS_DETAIL_ASSEMBLY_UNKNOWN, loc);
}

static lv_err asm_get_stage(void *ctx, uint64_t assembly_id, uint32_t stage,
                            lv_assembly_stage_record *out, lv_diag *diag) {
    static const char *loc = "get_stage";
    asm_state *st;
    lv_err e;
    uint32_t i;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !asm_out_size_ok(out, sizeof(*out)) ||
        assembly_id == 0u || stage < 1u || stage > ASM_STAGE_COUNT) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    for (i = 0u; i < st->max_assemblies; ++i) {
        asm_rec *a = &st->asms[i];
        if (a->used == 0u || a->id != assembly_id) {
            continue;
        }
        *out = a->stages[stage - 1u];
        if (a->stages[stage - 1u].outcome ==
            (uint32_t)LV_ASSEMBLY_OUTCOME_PENDING) {
            (void)pthread_mutex_unlock(&st->lock);
            return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_DETAIL_ASSEMBLY_PHASE, loc);
        }
        (void)pthread_mutex_unlock(&st->lock);
        if (diag != NULL) {
            lvmps_diag_clear(diag);
        }
        return LV_OK;
    }
    (void)pthread_mutex_unlock(&st->lock);
    return asm_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                    LVMPS_DETAIL_ASSEMBLY_UNKNOWN, loc);
}

static lv_err asm_merge_config_op(void *ctx, const lv_assembly_config *config,
                                  lv_config_provenance *out, size_t cap,
                                  size_t *out_count, lv_diag *diag) {
    static const char *loc = "merge_config";
    asm_state *st;
    lv_err e;
    asm_cfg_cell *tmp;
    uint32_t merged = 0u;
    uint64_t raw = 0u;
    size_t written = 0u;
    size_t i;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out_count == NULL || (cap > 0u && out == NULL) ||
        (cap > 0u && !asm_out_size_ok(out, sizeof(*out)))) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    tmp = (asm_cfg_cell *)calloc(ASM_CFG_MERGED_MAX, sizeof(asm_cfg_cell));
    if (tmp == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                        LVMPS_DETAIL_ASSEMBLY_CAPACITY, loc);
    }
    {
        lv_diag cdiag;
        lvmps_diag_clear(&cdiag);
        e = asm_merge_config(config, tmp, &merged, &raw, &cdiag);
        if (e != LV_OK) {
            st->stat_config_rejects += 1u;
            free(tmp);
            (void)pthread_mutex_unlock(&st->lock);
            if (diag != NULL) {
                *diag = cdiag;
            }
            return e;
        }
    }
    st->stat_config_merges += 1u;
    /* Persist the merged cells in service-owned storage: output provenance
     * pointers must stay valid after this call (header: "Pointers are owned by
     * the service"), never point into a freed temporary. The previous result
     * is replaced; pointers are valid until the next merge_config()/destroy. */
    free(st->merge_buf);
    st->merge_buf = tmp;
    st->merge_buf_count = merged;
    for (i = 0u; i < merged && written < cap; ++i) {
        asm_fill_provenance(&st->merge_buf[i], &out[written]);
        written += 1u;
    }
    *out_count = merged;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (written < merged) {
        if (diag != NULL) {
            diag->status = LV_E_ARENA_FULL;
            diag->reason = LV_REASON_CAPACITY;
            diag->component = ASM_COMPONENT;
            diag->component_version = ASM_COMPONENT_VERSION;
            diag->detail = LVMPS_DETAIL_ASSEMBLY_CAPACITY;
            diag->location = loc;
        }
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

static lv_err asm_stats_op(void *ctx, lv_assembly_stats *out, lv_diag *diag) {
    static const char *loc = "stats";
    asm_state *st;
    lv_err e;
    uint32_t i;
    uint32_t active = 0u;
    uint32_t completed = 0u;
    uint32_t aborted = 0u;
    uint32_t isolated = 0u;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (out == NULL || !asm_out_size_ok(out, sizeof(*out))) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    for (i = 0u; i < st->max_assemblies; ++i) {
        const asm_rec *a = &st->asms[i];
        if (a->used == 0u) {
            continue;
        }
        if (a->state == (uint32_t)LV_ASSEMBLY_STATE_READY ||
            a->state == (uint32_t)LV_ASSEMBLY_STATE_RUNNING) {
            active += 1u;
        } else if (a->state == (uint32_t)LV_ASSEMBLY_STATE_COMPLETED) {
            completed += 1u;
        } else if (a->state == (uint32_t)LV_ASSEMBLY_STATE_ABORTED) {
            aborted += 1u;
        } else if (a->state == (uint32_t)LV_ASSEMBLY_STATE_ISOLATED) {
            isolated += 1u;
        }
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->active = active;
    out->completed = completed;
    out->aborted = aborted;
    out->isolated = isolated;
    out->attempts = st->stat_attempts;
    out->stage_failures = st->stat_stage_failures;
    out->rollbacks = st->stat_rollbacks;
    out->residual_items = st->stat_residual_items;
    out->config_merges = st->stat_config_merges;
    out->config_rejects = st->stat_config_rejects;
    out->entry_enables = st->stat_entry_enables;
    out->admission_installs = st->stat_admission_installs;
    out->capacity_rejects = st->stat_capacity_rejects;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

/* -------------------------------------- M10 C2 observable verifier ops */

static lv_err asm_verify_admission(void *ctx,
                                   const lv_assembly_admission *admission,
                                   lv_assembly_verify_report *out,
                                   lv_diag *diag) {
    static const char *loc = "verify_admission";
    asm_state *st;
    lv_cell_info ci;
    lv_diag sd;
    lv_err e;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (admission == NULL || out == NULL ||
        !asm_admission_args_ok(admission) ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    memset(&ci, 0, sizeof(ci));
    if (lvmps_cell_core_get(st->cells, &admission->cell, &ci) != LV_OK ||
        ci.state == (uint32_t)LV_CELL_DESTROYED ||
        ci.state == (uint32_t)LV_CELL_FAILED) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_STALE_HANDLE,
                        LV_REASON_BINDING_STALE,
                        LVMPS_DETAIL_ASSEMBLY_SCOPE, loc);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->cell = admission->cell;
    lvmps_diag_clear(&sd);
    if (st->has_verifier != 0u) {
        e = st->verifier.verify(st->verifier.ctx, admission, out, &sd);
    } else {
        st->venv.pending_valid = 0u;
        st->venv.pending_view_id = 0u;
        st->venv.pending_view_version = 0u;
        st->venv.pending_view_hash = 0u;
        st->venv.precheck_only = 1u;
        e = lvmps_assembly_default_verify(&st->venv, admission, out, &sd);
        st->venv.precheck_only = 0u;
    }
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        if (diag != NULL) {
            *diag = sd;
            diag->status = e;
            if (diag->detail == NULL) {
                diag->detail = LVMPS_DETAIL_ASSEMBLY_BINDING;
            }
            diag->location = loc;
        }
        return e;
    }
    e = asm_normalize_report(out, admission, &ci);
    if (e != LV_OK) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_BINDING, loc);
    }
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err asm_get_verification(void *ctx, uint64_t assembly_id,
                                   const lv_cell_id *cell,
                                   lv_assembly_verify_report *out,
                                   lv_diag *diag) {
    static const char *loc = "get_verification";
    asm_state *st;
    asm_rec *a = NULL;
    uint32_t i;
    int vi;
    lv_err e;

    e = asm_lock_ready(ctx, &st, diag, loc);
    if (e != LV_OK) {
        return e;
    }
    if (assembly_id == 0u || cell == NULL || out == NULL ||
        (out->struct_size != 0u &&
         out->struct_size != (uint32_t)sizeof(*out))) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    for (i = 0u; i < st->max_assemblies; ++i) {
        if (st->asms[i].used != 0u && st->asms[i].id == assembly_id) {
            a = &st->asms[i];
            break;
        }
    }
    if (a == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                        LVMPS_DETAIL_ASSEMBLY_UNKNOWN, loc);
    }
    vi = asm_vreport_index(a, cell);
    if (vi < 0) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_RELATION, loc);
    }
    *out = a->vreports[vi];
    out->struct_size = (uint32_t)sizeof(*out);
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

static lv_err asm_configure(void *ctx, const lv_assembly_service_config *cfg,
                            lv_diag *diag) {
    static const char *loc = "configure";
    asm_state *st = (asm_state *)ctx;
    uint32_t max_asms;

    if (st == NULL || st->magic != ASM_MAGIC) {
        return asm_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return asm_fail(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    if (st->configured != 0u) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_DETAIL_ASSEMBLY_PHASE, loc);
    }
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg) ||
        cfg->flags != 0u || cfg->reserved != 0u || cfg->cells == NULL) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    if (cfg->verifier != NULL &&
        (cfg->verifier->api_version !=
             (uint32_t)LVMPS_ASSEMBLY_VERIFIER_API_VERSION ||
         cfg->verifier->struct_size !=
             (uint32_t)sizeof(lv_assembly_verifier) ||
         cfg->verifier->verify == NULL)) {
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_DETAIL_ASSEMBLY_ARGS, loc);
    }
    max_asms = cfg->max_assemblies != 0u ? cfg->max_assemblies
                                         : ASM_DEFAULT_MAX_ASSEMBLIES;
    if (max_asms > ASM_MAX_ASSEMBLIES) {
        max_asms = ASM_MAX_ASSEMBLIES;
    }
    st->asms = (asm_rec *)calloc(max_asms, sizeof(asm_rec));
    if (st->asms == NULL) {
        st->stat_capacity_rejects += 1u;
        (void)pthread_mutex_unlock(&st->lock);
        return asm_fail(st, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                        LVMPS_DETAIL_ASSEMBLY_CAPACITY, loc);
    }
    st->max_assemblies = max_asms;
    st->arena = cfg->arena;
    st->cells = cfg->cells;
    st->gate = cfg->gate;
    st->faults = cfg->faults;
    memset(&st->venv, 0, sizeof(st->venv));
    st->venv.arena = cfg->arena;
    st->venv.cells = cfg->cells;
    st->venv.gate = cfg->gate;
    st->venv.faults = cfg->faults;
    if (cfg->verifier != NULL) {
        st->verifier = *cfg->verifier;
        st->has_verifier = 1u;
    } else {
        memset(&st->verifier, 0, sizeof(st->verifier));
        st->has_verifier = 0u;
    }
    st->configured = 1u;
    (void)pthread_mutex_unlock(&st->lock);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    return LV_OK;
}

lv_err lvmps_assembly_create(void **out_state,
                             const lv_assembly_ops **out_ops) {
    asm_state *st;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    st = (asm_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->magic = ASM_MAGIC;
    st->ops.api_version = LVMPS_ASSEMBLY_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_assembly_ops);
    st->ops.ctx = st;
    st->ops.configure = asm_configure;
    st->ops.begin = asm_begin;
    st->ops.advance = asm_advance;
    st->ops.abort = asm_abort;
    st->ops.get = asm_get;
    st->ops.get_stage = asm_get_stage;
    st->ops.merge_config = asm_merge_config_op;
    st->ops.stats = asm_stats_op;
    st->ops.verify_admission = asm_verify_admission;
    st->ops.get_verification = asm_get_verification;
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

void lvmps_assembly_destroy(void *state) {
    asm_state *st = (asm_state *)state;
    uint32_t i;

    if (st == NULL || st->magic != ASM_MAGIC) {
        return;
    }
    if (st->asms != NULL) {
        for (i = 0u; i < st->max_assemblies; ++i) {
            if (st->asms[i].used != 0u) {
                asm_rec_free(&st->asms[i]);
            }
        }
        free(st->asms);
        st->asms = NULL;
    }
    free(st->merge_buf);
    st->merge_buf = NULL;
    st->merge_buf_count = 0u;
    st->magic = 0u;
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
}
