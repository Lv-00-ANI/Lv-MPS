/* lv-MPS v1.11: base-root checkers for the M1 base type catalogue.
 *
 * Host implementation behind kplug.base_checkers. Each loaded wrapper mapping
 * owns one instance state; the wrapper exports lvmps_base_checkers_ops_v1 ->
 * ops, and the group loader calls install(ops->ctx, ts, diag) after all seven
 * initial materials are loaded and before base types are installed / the type
 * system is sealed.
 *
 * Each base type has one base-root checker bound to that base type version.
 * Base checkers are kernel material: fast, bounded, O(1), no heap allocation,
 * no blocking, no syscall. They declare a non-zero budget in lv_checker_ops
 * (L0-03). M1 operation facts are empty (facts_codec 0), so a base checker
 * judges the type layer from the query envelope: the query must be bound to
 * the checker's type version, carry a non-zero type content hash, a valid
 * mode/op/subject and a non-zero declared budget, carry no unmodelled
 * operation facts, and (when a target handle is present) a target whose
 * capability type tag matches the base type. Anything outside the model is
 * UNDECIDABLE (fail closed); a mismatched binding is PROBLEM. Checkers never
 * execute constraints or dispositions.
 */
#include "internal/type/type_internal.h"

#include <lvmps/plugin/checker.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------- base root table */

const lvmps_base_root_entry *lvmps_base_root_table(uint32_t *out_count)
{
    static const lvmps_base_root_entry table[LVMPS_BASE_TYPE_COUNT] = {
        {LV_BASE_TYPE_MEMORY, (uint32_t)LV_BASE_TYPE_MEMORY, 1u,
         LVMPS_BASE_TYPE_MEMORY_NAME, LVMPS_BASE_CHECKER_MEMORY_ID, 1u},
        {LV_BASE_TYPE_CPU, (uint32_t)LV_BASE_TYPE_CPU, 1u,
         LVMPS_BASE_TYPE_CPU_NAME, LVMPS_BASE_CHECKER_CPU_ID, 1u},
        {LV_BASE_TYPE_GPU, (uint32_t)LV_BASE_TYPE_GPU, 0u,
         LVMPS_BASE_TYPE_GPU_NAME, LVMPS_BASE_CHECKER_GPU_ID, 1u},
        {LV_BASE_TYPE_PATH, (uint32_t)LV_BASE_TYPE_PATH, 0u,
         LVMPS_BASE_TYPE_PATH_NAME, LVMPS_BASE_CHECKER_PATH_ID, 1u},
        {LV_BASE_TYPE_HANDLE, (uint32_t)LV_BASE_TYPE_HANDLE, 1u,
         LVMPS_BASE_TYPE_HANDLE_NAME, LVMPS_BASE_CHECKER_HANDLE_ID, 1u},
        {LV_BASE_TYPE_QUOTA, (uint32_t)LV_BASE_TYPE_QUOTA, 0u,
         LVMPS_BASE_TYPE_QUOTA_NAME, LVMPS_BASE_CHECKER_QUOTA_ID, 1u},
        {LV_BASE_TYPE_EFFECT, (uint32_t)LV_BASE_TYPE_EFFECT, 0u,
         LVMPS_BASE_TYPE_EFFECT_NAME, LVMPS_BASE_CHECKER_EFFECT_ID, 1u},
        {LV_BASE_TYPE_OWNERSHIP, (uint32_t)LV_BASE_TYPE_OWNERSHIP, 1u,
         LVMPS_BASE_TYPE_OWNERSHIP_NAME, LVMPS_BASE_CHECKER_OWNERSHIP_ID, 1u},
        {LV_BASE_TYPE_SERVICE, (uint32_t)LV_BASE_TYPE_SERVICE, 0u,
         LVMPS_BASE_TYPE_SERVICE_NAME, LVMPS_BASE_CHECKER_SERVICE_ID, 1u},
        {LV_BASE_TYPE_EXTERNAL_IO, (uint32_t)LV_BASE_TYPE_EXTERNAL_IO, 0u,
         LVMPS_BASE_TYPE_EXTERNAL_IO_NAME, LVMPS_BASE_CHECKER_EXTERNAL_IO_ID, 1u},
        {LV_BASE_TYPE_EXEC, (uint32_t)LV_BASE_TYPE_EXEC, 0u,
         LVMPS_BASE_TYPE_EXEC_NAME, LVMPS_BASE_CHECKER_EXEC_ID, 1u}
    };
    if (out_count != NULL) {
        *out_count = (uint32_t)LVMPS_BASE_TYPE_COUNT;
    }
    return table;
}

/* --------------------------------------------------------- base checker */

typedef struct base_checkers_state {
    lv_base_checkers_ops ops;
    lv_checker_ops checkers[LVMPS_BASE_TYPE_COUNT];
    uint32_t installed;
    uint32_t reserved;
} base_checkers_state;

static void base_diag_set(lv_diag *diag, lv_err err, lv_reason reason,
                          const char *detail)
{
    if (diag == NULL) {
        return;
    }
    memset(diag, 0, sizeof(*diag));
    diag->status = err;
    diag->reason = reason;
    diag->component = LVMPS_BASE_CHECKERS_PLUGIN_ID;
    diag->component_version = LVMPS_TYPE_PLUGIN_VERSION;
    diag->detail = detail;
    diag->location = "base_checkers";
}

static void base_check_fail(lv_verdict *out, lv_tri tri, lv_reason reason,
                            lv_err status, const char *detail)
{
    memset(out, 0, sizeof(*out));
    out->verdict = tri;
    out->status = status;
    out->reason = reason;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_NONE;
    out->diag.status = status;
    out->diag.reason = reason;
    out->diag.component = LVMPS_BASE_CHECKERS_PLUGIN_ID;
    out->diag.component_version = LVMPS_TYPE_PLUGIN_VERSION;
    out->diag.detail = detail;
    out->diag.location = "base_check";
}

static int base_handle_is_zero(const lv_handle *handle)
{
    return handle->issuance_domain == 0u && handle->boot_generation == 0u &&
           handle->pool_epoch == 0u && handle->resource_id == 0u &&
           handle->generation == 0u && handle->type == 0u &&
           handle->mode == 0u && handle->flags == 0u;
}

static lv_err base_check(void *ctx, const lv_checker_query *query,
                         lv_verdict *out)
{
    const lvmps_base_root_entry *entry;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    base_check_fail(out, LV_TRI_UNDECIDABLE, LV_REASON_INTERNAL,
                    LV_E_INTERNAL, "checker output is required");
    if (ctx == NULL || query == NULL) {
        out->verdict = LV_TRI_UNDECIDABLE;
        return LV_E_INTERNAL;
    }
    entry = (const lvmps_base_root_entry *)ctx;

    /* Binding: the query must target the exact type version this checker is
     * bound to and carry that registration's content hash. A different type
     * binding is a type-layer violation, never a pass. */
    if (query->type_id != entry->type_id ||
        query->type_version != (uint64_t)entry->checker_version ||
        query->content_hash == 0u) {
        base_check_fail(out, LV_TRI_PROBLEM, LV_REASON_TYPE_MISMATCH, LV_OK,
                        "query is not bound to the checker's type version");
        return LV_OK;
    }
    if (query->mode != (uint32_t)LV_MODE_RESTRICTED &&
        query->mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        base_check_fail(out, LV_TRI_PROBLEM, LV_REASON_MODE_VIOLATION, LV_OK,
                        "query carries an invalid mode");
        return LV_OK;
    }
    if (!lvmps_op_id_valid(query->op) || !lvmps_cell_id_valid(query->subject)) {
        base_check_fail(out, LV_TRI_UNDECIDABLE, LV_REASON_UNDECIDABLE, LV_OK,
                        "query envelope is incomplete");
        return LV_OK;
    }
    /* M1 models no operation facts: non-empty facts are outside the model and
     * must not be treated as satisfied. */
    if (query->facts_codec != 0u || query->facts.len != 0u) {
        base_check_fail(out, LV_TRI_UNDECIDABLE, LV_REASON_MISSING_COVERAGE,
                        LV_OK, "operation facts are not modeled in M1");
        return LV_OK;
    }
    /* A zero declared budget is never a pass. */
    if (query->budget.steps == 0u || query->budget.bytes == 0u ||
        query->budget.depth == 0u) {
        base_check_fail(out, LV_TRI_UNDECIDABLE, LV_REASON_BUDGET_EXHAUSTED,
                        LV_OK, "declared budget is zero");
        return LV_OK;
    }
    /* A target capability, when present, must carry this base type's tag. */
    if (!base_handle_is_zero(&query->target) &&
        (query->target.type != entry->handle_type_tag ||
         (query->target.mode != (uint32_t)LV_MODE_RESTRICTED &&
          query->target.mode != (uint32_t)LV_MODE_UNRESTRICTED))) {
        base_check_fail(out, LV_TRI_PROBLEM, LV_REASON_TYPE_MISMATCH, LV_OK,
                        "target capability does not match the base type");
        return LV_OK;
    }

    base_check_fail(out, LV_TRI_LEGAL, LV_REASON_NONE, LV_OK, NULL);
    return LV_OK;
}

static uint64_t base_checker_content_hash(const lvmps_base_root_entry *entry)
{
    char material[128];
    size_t i;
    size_t j = 0u;
    const char *suffix = "|v1";
    uint64_t hash;

    for (i = 0u; entry->checker_id[i] != '\0' && j + 1u < sizeof(material);
         ++i) {
        material[j++] = entry->checker_id[i];
    }
    for (i = 0u; suffix[i] != '\0' && j + 1u < sizeof(material); ++i) {
        material[j++] = suffix[i];
    }
    material[j] = '\0';
    hash = lvmps_fnv1a64(material, j);
    return hash == 0u ? UINT64_C(1) : hash;
}

static void base_state_fill(base_checkers_state *state)
{
    uint32_t n = 0u;
    const lvmps_base_root_entry *table = lvmps_base_root_table(&n);
    uint32_t i;

    for (i = 0u; i < n; ++i) {
        lv_checker_ops *ops = &state->checkers[i];
        memset(ops, 0, sizeof(*ops));
        ops->api_version = LVMPS_CHECKER_API_VERSION;
        ops->path_class = (uint32_t)LV_CHECKER_FAST;
        ops->version = table[i].checker_version;
        ops->flags = 0u;
        ops->checker_id = table[i].checker_id;
        ops->checker_id_hash =
            lvmps_fnv1a64(table[i].checker_id, strlen(table[i].checker_id));
        ops->type_id = table[i].type_id;
        ops->type_version = (uint64_t)table[i].checker_version;
        ops->content_hash = base_checker_content_hash(&table[i]);
        ops->budget.steps = LVMPS_BASE_CHECKER_BUDGET_STEPS;
        ops->budget.bytes = LVMPS_BASE_CHECKER_BUDGET_BYTES;
        ops->budget.depth = LVMPS_BASE_CHECKER_BUDGET_DEPTH;
        ops->budget.reserved = 0u;
        ops->dependencies = NULL;
        ops->dependency_count = 0u;
        ops->reserved = 0u;
        ops->ctx = (void *)&table[i];
        ops->check = base_check;
    }
}

static lv_err base_checkers_install(void *ctx, const lv_type_system_ops *ts,
                                    lv_diag *diag)
{
    base_checkers_state *state = (base_checkers_state *)ctx;
    uint32_t n = 0u;
    uint32_t i;
    lv_err err = LV_OK;

    if (state == NULL || ts == NULL || ts->ctx == NULL ||
        ts->register_checker == NULL ||
        ts->api_version != LVMPS_TYPE_SYSTEM_API_VERSION) {
        base_diag_set(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      "base checker install arguments are invalid");
        return LV_E_INTERNAL;
    }
    if (state->installed != 0u) {
        base_diag_set(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      "base checkers already installed");
        return LV_E_NOT_READY;
    }
    (void)lvmps_base_root_table(&n);
    for (i = 0u; i < n; ++i) {
        lv_checker_registration reg;
        lv_checker_record rec;
        memset(&reg, 0, sizeof(reg));
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        reg.struct_size = (uint32_t)sizeof(reg);
        reg.origin = (uint32_t)LV_TYPE_ORIGIN_BASE_ROOT;
        reg.flags = 0u;
        reg.reserved = 0u;
        reg.ops = &state->checkers[i];
        err = ts->register_checker(ts->ctx, &reg, &rec, diag);
        if (err != LV_OK) {
            base_diag_set(diag, err, LV_REASON_INTERNAL,
                          "base checker registration failed");
            return err;
        }
    }
    state->installed = 1u;
    base_diag_set(diag, LV_OK, LV_REASON_NONE, NULL);
    return LV_OK;
}

lv_err lvmps_base_checkers_plugin_init(const lv_kernel_plugin_env *env,
                                       void **out_state,
                                       const lv_base_checkers_ops **out_ops)
{
    base_checkers_state *state;

    if (out_state == NULL || out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    if (env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION) {
        return LV_E_INTERNAL;
    }
    state = (base_checkers_state *)calloc(1u, sizeof(*state));
    if (state == NULL) {
        return LV_E_ARENA_FULL;
    }
    base_state_fill(state);
    state->ops.api_version = LVMPS_INITIAL_API_VERSION;
    state->ops.struct_size = (uint32_t)sizeof(lv_base_checkers_ops);
    state->ops.ctx = state;
    state->ops.install = base_checkers_install;
    *out_state = state;
    *out_ops = &state->ops;
    return LV_OK;
}

lv_err lvmps_base_checkers_plugin_fini(void *state)
{
    if (state == NULL) {
        return LV_OK;
    }
    free(state);
    return LV_OK;
}
