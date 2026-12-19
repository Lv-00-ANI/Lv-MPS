/* lv-MPS v1.11: internal contract for the type system and base root.
 *
 * NOT a public include/lvmps ABI. Shared by the host type-system
 * implementation (src/v111/kernel/type/) and the initial-material plugin
 * wrappers (src/v111/plugins/initial/kplug_{type_system,base_checkers,
 * base_types}.c). The wrappers are built as separate .so files that do not
 * link the host libraries; they call the host-exported helper functions
 * declared here (resolved from the host executable at dlopen time).
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_TYPE_H
#define LVMPS_INTERNAL_TYPE_H

#include <lvmps/common.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/type.h>
#include <lvmps/type.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------ initial-material plugins */

#define LVMPS_TYPE_PLUGIN_ID "kplug.type_system"
#define LVMPS_TYPE_PLUGIN_ID_HASH UINT64_C(0x972a2cfc1c54e1a0)
#define LVMPS_BASE_CHECKERS_PLUGIN_ID "kplug.base_checkers"
#define LVMPS_BASE_CHECKERS_PLUGIN_ID_HASH UINT64_C(0xb6fc18b2397cf762)
#define LVMPS_BASE_TYPES_PLUGIN_ID "kplug.base_types"
#define LVMPS_BASE_TYPES_PLUGIN_ID_HASH UINT64_C(0xeb3024a1cfa0fb43)

#define LVMPS_TYPE_PLUGIN_VERSION 1u
#define LVMPS_TYPE_PLUGIN_BUILD_ID "lvmps-m1-types-v1"
#define LVMPS_TYPE_CHECK_HOOK_ID "kplug.type_system.check"
#define LVMPS_TYPE_MODEL_SCOPE_MAX 96u

/* Dependency ids of the three initial materials (must match the catalogue in
 * lvmps_initial_catalog and the plan order in kernel/initial.h). */
#define LVMPS_TYPE_DEP_KERNEL_AUTH "kplug.kernel_auth"
#define LVMPS_TYPE_DEP_DECIDER_CIC "kplug.decider_cic"
#define LVMPS_TYPE_DEP_BASE_CHECKERS "kplug.base_checkers"

/* Base-root checker identifiers. Base checkers live in the reserved
 * "base.checker." namespace; user checkers must not use it. */
#define LVMPS_BASE_CHECKER_PREFIX "base.checker."
#define LVMPS_BASE_CHECKER_MEMORY_ID "base.checker.memory"
#define LVMPS_BASE_CHECKER_CPU_ID "base.checker.cpu"
#define LVMPS_BASE_CHECKER_GPU_ID "base.checker.gpu"
#define LVMPS_BASE_CHECKER_PATH_ID "base.checker.path"
#define LVMPS_BASE_CHECKER_HANDLE_ID "base.checker.handle"
#define LVMPS_BASE_CHECKER_QUOTA_ID "base.checker.quota"
#define LVMPS_BASE_CHECKER_EFFECT_ID "base.checker.effect"
#define LVMPS_BASE_CHECKER_OWNERSHIP_ID "base.checker.ownership"
#define LVMPS_BASE_CHECKER_SERVICE_ID "base.checker.service"
#define LVMPS_BASE_CHECKER_EXTERNAL_IO_ID "base.checker.external_io"
#define LVMPS_BASE_CHECKER_EXEC_ID "base.checker.exec"

/* Declared budgets of the base-root checkers (L0-03: every checker declares
 * non-zero steps/bytes/depth in lv_checker_ops.budget; the type system copies
 * the declaration into the checker binding and the gate query; there is no
 * implicit default budget). Base checkers are bounded kernel material: O(1)
 * steps, no heap allocation and no recursion. */
#define LVMPS_BASE_CHECKER_BUDGET_STEPS UINT64_C(1024)
#define LVMPS_BASE_CHECKER_BUDGET_BYTES UINT64_C(4096)
#define LVMPS_BASE_CHECKER_BUDGET_DEPTH 8u

/* Registry capacities (bounded, static). Exhaustion fails closed with
 * LV_E_POOL_FULL and never evicts an existing registration. */
#define LVMPS_TS_MAX_CHECKERS 128u
#define LVMPS_TS_MAX_TYPES 128u
#define LVMPS_TS_MAX_DEPS 16u
#define LVMPS_TS_MAX_MEMBERS 16u
#define LVMPS_TS_MAX_LIST 16u

/* ------------------------------------------------ host-exported wrappers */

/* Type system plugin lifecycle. Each loaded wrapper mapping owns one
 * instance: init allocates an instance state, registers the fast CHECK hook
 * on env->gate and returns the instance ops (ops->ctx is the instance state).
 * init requires a gate (hook registration) and a judge (CIC validation; the
 * decider itself is bound to the judge by kplug.decider_cic); missing either
 * fails closed with LV_E_NOT_READY. fini releases the instance state. */
lv_err lvmps_type_plugin_init(const lv_kernel_plugin_env *env,
                              void **out_state,
                              const lv_type_system_ops **out_ops);
lv_err lvmps_type_plugin_fini(void *state);

/* M3 optional retirement extension ops for an active type system instance
 * (returned by lvmps_type_plugin_init as *out_state; NULL when state is NULL).
 * Exported by kplug.type_system as lvmps_type_system_retire_ops_v1. */
const lv_type_retire_ops *lvmps_type_plugin_retire_ops(void *state);

/* Base checker plugin lifecycle and ops. install(ctx, ts, diag) registers the
 * 11 base-root checkers into ts; it must be called exactly once after init
 * and before seal. */
lv_err lvmps_base_checkers_plugin_init(const lv_kernel_plugin_env *env,
                                       void **out_state,
                                       const lv_base_checkers_ops **out_ops);
lv_err lvmps_base_checkers_plugin_fini(void *state);

/* Base type plugin lifecycle and ops. install(ctx, ts, diag) registers the 11
 * base types (required roots memory/cpu/handle/ownership plus the catalogue
 * extensions) bound to the base-root checkers; it must be called after
 * base_checkers install and before seal. */
lv_err lvmps_base_types_plugin_init(const lv_kernel_plugin_env *env,
                                    void **out_state,
                                    const lv_base_types_ops **out_ops);
lv_err lvmps_base_types_plugin_fini(void *state);

/* Base root table shared by base_checkers and base_types. The table is
 * derived from the public catalogue in type.h; checker_id is the base-root
 * checker bound to that base type. */
typedef struct lvmps_base_root_entry {
    uint64_t type_id;
    uint32_t handle_type_tag;
    uint32_t required;
    const char *name;
    const char *checker_id;
    uint32_t checker_version;
} lvmps_base_root_entry;

const lvmps_base_root_entry *lvmps_base_root_table(uint32_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_TYPE_H */
