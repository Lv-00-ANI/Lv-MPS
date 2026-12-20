/* lv-MPS v1.11 internal header: constraint service / compiled allow view (M1).
 *
 * Host-side implementation API called by the kplug.constraint wrapper .so
 * (src/v111/plugins/initial/kplug_constraint.c). The wrapper is built as a
 * standalone shared object that resolves these symbols from the host
 * executable (lead M1 freeze: exported host symbols + whole-archive). This
 * header is internal (never included by public headers or user plugins).
 *
 * Per-instance state: each successful create() allocates an independent
 * service state (compiled views, entry pool, task bindings, counters, lock,
 * ops with ctx == state) and registers a fast CHECK hook whose ctx is a small
 * hook token owned by that state. Two hosts/instances in one process never
 * share view or binding state. The token is intentionally kept after
 * destroy() so a stale gate hook that can no longer be removed (M1 gate has
 * no remove-hook API) observes "inactive" and fails closed instead of
 * dereferencing freed state; this costs one small token per service lifetime.
 * Ops pointers returned by create() are valid until the matching destroy().
 */
#ifndef LVMPS_INTERNAL_CONSTRAINT_H
#define LVMPS_INTERNAL_CONSTRAINT_H

#include <lvmps/common.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Create an independent constraint service instance from the kernel plugin
 * environment. Requires env->gate and env->cells; registers the fast CHECK
 * hook on env->gate. On success stores the instance state in *out_state and
 * the borrowed ops (ops->ctx == state) in *out_ops. Fails closed with no
 * state retained on bad env, missing gate/cells, allocation failure or hook
 * registration error. */
lv_err lvmps_constraint_service_create(const lv_kernel_plugin_env *env,
                                       void **out_state,
                                       lv_constraint_ops **out_ops);

/* Destroy an instance created by lvmps_constraint_service_create: marks the
 * hook inactive (subsequent evaluations fail closed), drops views/bindings and
 * frees the state. Returns LV_E_INTERNAL for NULL or unknown state. */
lv_err lvmps_constraint_service_destroy(void *state);

/* Instance-scoped lookup for kernel consumers (assembly stage 8): returns the
 * ops of the unique active instance configured with the same (arena, cells,
 * gate) context, or NULL when absent/ambiguous. Does not change M1 semantics. */
const lv_constraint_ops *lvmps_constraint_ops_for(const lv_arena *arena,
                                                  lv_cell_core *cells,
                                                  lv_gate *gate);

/* M10 WP-08: read-only allow-view validation for assembly verify_admission.
 * Applies the exact compile validation/canonical hash/capacity checks but
 * allocates no view, increments no counters and leaves all service state
 * untouched. Returns the view_id/view_version/content_hash that the next
 * compile would produce (used only for the pure pre-check report). */
lv_err lvmps_constraint_peek_compile(const lv_constraint_ops *ops,
                                     const lv_allow_view_spec *spec,
                                     lv_allow_view_info *out,
                                     lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_CONSTRAINT_H */
