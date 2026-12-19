/* lv-MPS v1.11: base type catalogue and base-root type registration.
 *
 * Host implementation behind kplug.base_types. lvmps_base_type_catalog()
 * returns the static M1 catalogue (required roots memory/cpu/handle/ownership
 * plus the GPU/path/quota/effect/service/external_io/exec extensions). The
 * plugin's install(ctx, ts, diag) registers every catalogue entry as a
 * BASE_ROOT type bound to its base-root checker, with a minimal canonical
 * CIC model (built with lvcic_model_build_minimal), an explicit model scope /
 * residual declaration, a declarative composition and a five-dimension
 * ownership description. Ownership here is declarative: actual ownership
 * transfers and END actions are executed by kernel resource/ownership
 * mechanisms in later milestones; the type layer only judges admissibility.
 *
 * Base type registration must happen after base checkers are installed and
 * before seal; the type system rejects BASE_ROOT registrations after seal.
 */
#include "internal/type/type_internal.h"

#include "cic/cic.h"

#include <lvmps/plugin/checker.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- catalogue */

static const lv_base_type_entry k_catalog[LVMPS_BASE_TYPE_COUNT] = {
    {LV_BASE_TYPE_MEMORY, (uint32_t)LV_BASE_TYPE_MEMORY, 1u,
     LVMPS_BASE_TYPE_MEMORY_NAME, 0u, 0u},
    {LV_BASE_TYPE_CPU, (uint32_t)LV_BASE_TYPE_CPU, 1u,
     LVMPS_BASE_TYPE_CPU_NAME, 0u, 0u},
    {LV_BASE_TYPE_GPU, (uint32_t)LV_BASE_TYPE_GPU, 0u,
     LVMPS_BASE_TYPE_GPU_NAME, 0u, 0u},
    {LV_BASE_TYPE_PATH, (uint32_t)LV_BASE_TYPE_PATH, 0u,
     LVMPS_BASE_TYPE_PATH_NAME, 0u, 0u},
    {LV_BASE_TYPE_HANDLE, (uint32_t)LV_BASE_TYPE_HANDLE, 1u,
     LVMPS_BASE_TYPE_HANDLE_NAME, 0u, 0u},
    {LV_BASE_TYPE_QUOTA, (uint32_t)LV_BASE_TYPE_QUOTA, 0u,
     LVMPS_BASE_TYPE_QUOTA_NAME, 0u, 0u},
    {LV_BASE_TYPE_EFFECT, (uint32_t)LV_BASE_TYPE_EFFECT, 0u,
     LVMPS_BASE_TYPE_EFFECT_NAME, 0u, 0u},
    {LV_BASE_TYPE_OWNERSHIP, (uint32_t)LV_BASE_TYPE_OWNERSHIP, 1u,
     LVMPS_BASE_TYPE_OWNERSHIP_NAME, 0u, 0u},
    {LV_BASE_TYPE_SERVICE, (uint32_t)LV_BASE_TYPE_SERVICE, 0u,
     LVMPS_BASE_TYPE_SERVICE_NAME, 0u, 0u},
    {LV_BASE_TYPE_EXTERNAL_IO, (uint32_t)LV_BASE_TYPE_EXTERNAL_IO, 0u,
     LVMPS_BASE_TYPE_EXTERNAL_IO_NAME, 0u, 0u},
    {LV_BASE_TYPE_EXEC, (uint32_t)LV_BASE_TYPE_EXEC, 0u,
     LVMPS_BASE_TYPE_EXEC_NAME, 0u, 0u}
};

lv_err lvmps_base_type_catalog(const lv_base_type_entry **out_entries,
                               uint32_t *out_count)
{
    if (out_entries == NULL || out_count == NULL) {
        return LV_E_INTERNAL;
    }
    *out_entries = k_catalog;
    *out_count = (uint32_t)LVMPS_BASE_TYPE_COUNT;
    return LV_OK;
}

/* --------------------------------------------------- per-type descriptors */

static const char *const k_checker_ids[LVMPS_BASE_TYPE_COUNT] = {
    LVMPS_BASE_CHECKER_MEMORY_ID, LVMPS_BASE_CHECKER_CPU_ID,
    LVMPS_BASE_CHECKER_GPU_ID, LVMPS_BASE_CHECKER_PATH_ID,
    LVMPS_BASE_CHECKER_HANDLE_ID, LVMPS_BASE_CHECKER_QUOTA_ID,
    LVMPS_BASE_CHECKER_EFFECT_ID, LVMPS_BASE_CHECKER_OWNERSHIP_ID,
    LVMPS_BASE_CHECKER_SERVICE_ID, LVMPS_BASE_CHECKER_EXTERNAL_IO_ID,
    LVMPS_BASE_CHECKER_EXEC_ID
};

/* Ownership dimensions derived for each base type (D13 v1.11 19.2). */
static const uint32_t k_dims[LVMPS_BASE_TYPE_COUNT] = {
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
        LV_OWNERSHIP_DIM_LIFECYCLE,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
        LV_OWNERSHIP_DIM_LIFECYCLE,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_DEFINITION |
        LV_OWNERSHIP_DIM_LIFECYCLE | LV_OWNERSHIP_DIM_DOMAIN,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_DEFINITION |
        LV_OWNERSHIP_DIM_LIFECYCLE | LV_OWNERSHIP_DIM_DOMAIN,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_LIFECYCLE,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
        LV_OWNERSHIP_DIM_LIFECYCLE | LV_OWNERSHIP_DIM_DEFINITION |
        LV_OWNERSHIP_DIM_DOMAIN,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_DEFINITION |
        LV_OWNERSHIP_DIM_DOMAIN,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
        LV_OWNERSHIP_DIM_DOMAIN,
    LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
        LV_OWNERSHIP_DIM_DEFINITION
};

/* M2 ownership extension material (D13 v1.11 19.2): per-dimension holder /
 * derivation rule / flags and the effect attribution rule. Every base type
 * fills a complete extension; the type layer judges the declaration only. */
static const char *const k_dim_holder[5u] = {
    "resource owner",
    "producing cell/task",
    "creating parent cell",
    "type authority",
    "domain owner"
};
static const char *const k_dim_rule[5u] = {
    "derived from the resource owner declared by the type",
    "effects belong to the cell/task that produced the contribution",
    "lifecycle ownership stays with the creator until explicit handover",
    "definition authority derives from the type registration authority",
    "domain/governance ownership belongs to the logical domain owner"
};
static const uint32_t k_dim_flag[5u] = {
    (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE |
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_END_ON_TERMINATE,
    (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED |
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_END_ON_TERMINATE,
    (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED |
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_END_ON_TERMINATE,
    (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE,
    (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE |
        (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED
};
static const uint32_t k_dim_bit[5u] = {
    LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_DIM_EFFECT,
    LV_OWNERSHIP_DIM_LIFECYCLE, LV_OWNERSHIP_DIM_DEFINITION,
    LV_OWNERSHIP_DIM_DOMAIN
};
static const char *const k_base_effect_attr =
    "effects and contributions are attributed to the producing cell/task; "
    "resource and lifecycle ownership derive from the type declaration";

static const char *const k_subjects[LVMPS_BASE_TYPE_COUNT] = {
    "memory buffers, capacity and accessible scope",
    "compute quota and CPU budget",
    "GPU device, memory and context",
    "file and directory scope, access mode and real target",
    "capability handles, generation and mode tag",
    "quota shares, splittable or exclusive",
    "effect contribution, disposal and compensation duty",
    "owner, transfer, END action and holder obligations",
    "service slots, binding and provider generation",
    "external I/O, commands, network and devices",
    "execution entry and calling convention"
};

/* ------------------------------------------------------ base types plugin */

typedef struct base_types_state {
    lv_base_types_ops ops;
    uint32_t installed;
    uint32_t reserved;
} base_types_state;

static void base_types_diag_set(lv_diag *diag, lv_err err, lv_reason reason,
                                const char *detail)
{
    if (diag == NULL) {
        return;
    }
    memset(diag, 0, sizeof(*diag));
    diag->status = err;
    diag->reason = reason;
    diag->component = LVMPS_BASE_TYPES_PLUGIN_ID;
    diag->component_version = LVMPS_TYPE_PLUGIN_VERSION;
    diag->detail = detail;
    diag->location = "base_types";
}

static lv_err base_type_register_one(const lv_type_system_ops *ts, uint32_t i,
                                     lv_diag *diag)
{
    const lv_base_type_entry *cat = &k_catalog[i];
    const char *name = cat->name;
    lv_cic_model model;
    uint8_t model_bytes[LVCIC_MODEL_MAX_BYTES];
    size_t model_len = 0u;
    uint64_t model_hash = 0u;
    lv_err err;
    lv_type_registration reg;
    lv_type_record rec;
    lv_model_scope scope;
    lv_checker_ref cref;
    lv_type_composition comp;
    lv_type_ownership own;
    const char *scope_summary;
    const char *scope_residual;
    const char *abstractions[1];
    const char *residuals[1];
    const char *obligations[1];
    char summary_buf[192];
    char ctor_name[64];
    char field_name[64];
    char proto_name[64];
    char effect_name[64];
    char owner_buf[96];
    char transfer_buf[96];
    char end_buf[96];
    char obligation_buf[128];
    char derivation_buf[128];
    const char *ctor_list[1];
    const char *field_list[1];
    const char *proto_list[1];
    const char *effect_list[1];
    const char *transfer_list[1];
    const char *end_list[1];
    const char *obligation_list[1];
    const char *derivation_list[1];
    lv_ownership_dim_decl dim_decls[5u];
    lv_ownership_action_rule action_rules[3];
    uint32_t dim_n = 0u;
    uint32_t act_n = 0u;
    uint32_t mask_transfer = 0u;
    uint32_t mask_end = 0u;
    uint32_t mask_delegate = 0u;
    uint32_t d;
    static const char k_act_transfer[] = "transfer";
    static const char k_act_end[] = "end";
    static const char k_act_delegate[] = "delegate";

    memset(&reg, 0, sizeof(reg));
    memset(dim_decls, 0, sizeof(dim_decls));
    memset(action_rules, 0, sizeof(action_rules));
    memset(&rec, 0, sizeof(rec));
    memset(&scope, 0, sizeof(scope));
    memset(&own, 0, sizeof(own));
    memset(&comp, 0, sizeof(comp));
    memset(&cref, 0, sizeof(cref));
    memset(&model, 0, sizeof(model));

    /* Minimal canonical CIC model for the type-layer constraints of this base
     * type (declaration P : Sort 0; no obligations; behavior unmodeled). */
    err = lvcic_model_build_minimal(&model, name, "resource scope abstracted",
                                    "runtime behavior unmodeled");
    if (err != LV_OK) {
        base_types_diag_set(diag, err, LV_REASON_INTERNAL,
                            "base type model construction failed");
        return err;
    }
    err = lvcic_model_encode(&model, model_bytes, sizeof(model_bytes),
                             &model_len);
    if (err != LV_OK || model_len == 0u) {
        base_types_diag_set(diag, err != LV_OK ? err : LV_E_INTERNAL,
                            LV_REASON_INTERNAL,
                            "base type model encoding failed");
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    err = lvcic_model_hash(&model, &model_hash);
    if (err != LV_OK || model_hash == 0u ||
        model_hash != lvmps_fnv1a64(model_bytes, model_len)) {
        base_types_diag_set(diag, err != LV_OK ? err : LV_E_INTERNAL,
                            LV_REASON_INTERNAL,
                            "base type model hash is inconsistent");
        return err != LV_OK ? err : LV_E_INTERNAL;
    }

    (void)snprintf(summary_buf, sizeof(summary_buf),
                   "%s: %s (M1 type-layer model)", name, k_subjects[i]);
    scope_summary = summary_buf;
    scope_residual = "runtime behavior and enforcement are not modeled; "
                     "type layer judges admissibility only";
    abstractions[0] = "resource scope abstracted";
    residuals[0] = "runtime behavior unmodeled";
    obligations[0] = "type-layer admission judgement only";
    scope.abstractions = abstractions;
    scope.abstraction_count = 1u;
    scope.residuals = residuals;
    scope.residual_count = 1u;
    scope.obligations = obligations;
    scope.obligation_count = 1u;
    scope.summary = scope_summary;
    scope.residual_note = scope_residual;
    scope.flags = 0u;
    scope.reserved = 0u;

    cref.checker_id = k_checker_ids[i];
    cref.checker_id_hash =
        lvmps_fnv1a64(cref.checker_id, strlen(cref.checker_id));
    cref.checker_version = 1u;
    cref.flags = LV_CHECKER_REF_FLAG_BASE_ROOT;

    (void)snprintf(ctor_name, sizeof(ctor_name), "%s.construct", name);
    (void)snprintf(field_name, sizeof(field_name), "%s.field", name);
    (void)snprintf(proto_name, sizeof(proto_name), "%s.protocol", name);
    (void)snprintf(effect_name, sizeof(effect_name), "%s.effect", name);
    ctor_list[0] = ctor_name;
    field_list[0] = field_name;
    proto_list[0] = proto_name;
    effect_list[0] = effect_name;
    comp.constructors = ctor_list;
    comp.constructor_count = 1u;
    comp.fields = field_list;
    comp.field_count = 1u;
    comp.protocols = proto_list;
    comp.protocol_count = 1u;
    comp.effect_specs = effect_list;
    comp.effect_spec_count = 1u;
    comp.members = NULL;
    comp.member_count = 0u;
    comp.flags = 0u;
    comp.reserved = 0u;

    (void)snprintf(owner_buf, sizeof(owner_buf),
                   "cell holding %s rights", name);
    (void)snprintf(transfer_buf, sizeof(transfer_buf),
                   "explicit handover of %s ownership", name);
    (void)snprintf(end_buf, sizeof(end_buf), "release %s on END", name);
    (void)snprintf(obligation_buf, sizeof(obligation_buf),
                   "holder keeps %s within its declared scope", name);
    (void)snprintf(derivation_buf, sizeof(derivation_buf),
                   "ownership of %s derives from the type declaration", name);
    transfer_list[0] = transfer_buf;
    end_list[0] = end_buf;
    obligation_list[0] = obligation_buf;
    derivation_list[0] = derivation_buf;
    own.dimensions = k_dims[i];
    own.flags = 0u;
    own.default_owner = owner_buf;
    own.transfer_rules = transfer_list;
    own.transfer_rule_count = 1u;
    own.end_actions = end_list;
    own.end_action_count = 1u;
    own.obligations = obligation_list;
    own.obligation_count = 1u;
    own.derivation_rules = derivation_list;
    own.derivation_rule_count = 1u;

    /* M2 ownership extension: complete per-dimension declarations, structured
     * action -> dimension requirements and the effect-attribution rule. */
    for (d = 0u; d < 5u; ++d) {
        uint32_t bit = k_dim_bit[d];
        if ((k_dims[i] & bit) == 0u) {
            continue;
        }
        dim_decls[dim_n].dimension = bit;
        dim_decls[dim_n].flags = k_dim_flag[d];
        dim_decls[dim_n].default_holder = k_dim_holder[d];
        dim_decls[dim_n].derivation_rule = k_dim_rule[d];
        dim_n += 1u;
        mask_end |= bit;
        if ((k_dim_flag[d] & (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE) ==
            0u) {
            mask_transfer |= bit;
        }
        if ((k_dim_flag[d] & (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE) != 0u) {
            mask_delegate |= bit;
        }
    }
    if (mask_transfer != 0u) {
        action_rules[act_n].action = k_act_transfer;
        action_rules[act_n].dimension_mask = mask_transfer;
        action_rules[act_n].flags = 0u;
        act_n += 1u;
    }
    if (mask_end != 0u) {
        action_rules[act_n].action = k_act_end;
        action_rules[act_n].dimension_mask = mask_end;
        action_rules[act_n].flags = 0u;
        act_n += 1u;
    }
    if (mask_delegate != 0u) {
        action_rules[act_n].action = k_act_delegate;
        action_rules[act_n].dimension_mask = mask_delegate;
        action_rules[act_n].flags = 0u;
        act_n += 1u;
    }
    own.dim_decls = dim_decls;
    own.dim_decl_count = dim_n;
    own.action_rules = action_rules;
    own.action_rule_count = act_n;
    own.effect_attribution_rules = k_base_effect_attr;

    reg.struct_size = (uint32_t)sizeof(reg);
    reg.origin = (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT;
    reg.flags = (uint32_t)LV_TYPE_FLAG_BASE_ROOT;
    reg.handle_type_tag = cat->handle_type_tag;
    reg.type_id = cat->type_id;
    reg.type_version = 1u;
    reg.type_id_name = name;
    reg.model.format = LVMPS_CIC_MODEL_FORMAT_CANON_V1;
    reg.model.encoding_version = LVMPS_CIC_MODEL_ENCODING_V1;
    reg.model.bytes = model_bytes;
    reg.model.len = model_len;
    reg.model.content_hash = model_hash;
    reg.scope = scope;
    reg.checker = cref;
    reg.composition = comp;
    reg.ownership = own;
    reg.reserved = 0u;
    reg.reserved2 = 0u;

    rec.struct_size = (uint32_t)sizeof(rec);
    err = ts->register_type(ts->ctx, &reg, &rec, diag);
    if (err != LV_OK) {
        if (diag != NULL && diag->status == LV_OK) {
            base_types_diag_set(diag, err, LV_REASON_INTERNAL,
                                "base type registration failed");
        }
        return err;
    }
    return LV_OK;
}

static lv_err base_types_install(void *ctx, const lv_type_system_ops *ts,
                                 lv_diag *diag)
{
    base_types_state *state = (base_types_state *)ctx;
    uint32_t i;
    lv_err err;

    if (state == NULL || ts == NULL || ts->ctx == NULL ||
        ts->register_type == NULL ||
        ts->api_version != LVMPS_TYPE_SYSTEM_API_VERSION) {
        base_types_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            "base type install arguments are invalid");
        return LV_E_INTERNAL;
    }
    if (state->installed != 0u) {
        base_types_diag_set(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            "base types already installed");
        return LV_E_NOT_READY;
    }
    for (i = 0u; i < (uint32_t)LVMPS_BASE_TYPE_COUNT; ++i) {
        err = base_type_register_one(ts, i, diag);
        if (err != LV_OK) {
            return err;
        }
    }
    state->installed = 1u;
    base_types_diag_set(diag, LV_OK, LV_REASON_NONE, NULL);
    return LV_OK;
}

lv_err lvmps_base_types_plugin_init(const lv_kernel_plugin_env *env,
                                    void **out_state,
                                    const lv_base_types_ops **out_ops)
{
    base_types_state *state;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    if (env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION) {
        return LV_E_INTERNAL;
    }
    state = (base_types_state *)calloc(1u, sizeof(*state));
    if (state == NULL) {
        return LV_E_ARENA_FULL;
    }
    state->ops.api_version = LVMPS_INITIAL_API_VERSION;
    state->ops.struct_size = (uint32_t)sizeof(lv_base_types_ops);
    state->ops.ctx = state;
    state->ops.install = base_types_install;
    *out_state = state;
    *out_ops = &state->ops;
    return LV_OK;
}

lv_err lvmps_base_types_plugin_fini(void *state)
{
    if (state == NULL) {
        return LV_OK;
    }
    free(state);
    return LV_OK;
}
