/* lv-MPS v1.11 initial material group load and service wiring (M1).
 *
 * Implements lvmps_boot_load_initial_group (kernel/initial.h):
 *   1. run inside the boot attempt transaction (boot lock held, STAGING
 *      required, loader and selected ProgramImage supplied by boot);
 *   2. validate the plan against the selected image (ordering, completeness,
 *      artifact membership);
 *   3. load each material in plan order through lvmps_boot_load_initial with
 *      its catalogue plugin id/hash/expected version (kernel role, minimal
 *      cell geometry);
 *   4. after all materials are loaded, resolve every service ops symbol via
 *      lvmps_plugin_loader_resolve and call the zero-argument entry;
 *   5. validate the ops API versions/sizes, call base_checkers.install(ts),
 *      base_types.install(ts) and type_system.seal() in that order;
 *   6. only after seal succeeds fill lv_initial_services and return the load
 *      records.
 * Any failure leaves out_services zeroed, the boot attempt FAILED and every
 * material loaded by this attempt unloaded in reverse order; out_count is the
 * number of materials loaded before the failure and out_records (after the
 * failure cleanup) carries their final non-ACTIVE records.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/type.h>

#include "../internal/boot/boot_internal.h"
#include "../internal/initial/initial_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Resolved service ops for the seven M1 materials (plus the base install
 * callbacks that are not exposed through lv_initial_services). */
typedef struct initial_service_set {
    const lv_meta_loader_ops *meta_loader;
    const lv_kernel_auth_ops *kernel_auth;
    const lv_type_system_ops *type_system;
    const lv_constraint_ops *constraint;
    const lv_decider *type_decider;
    const lv_base_checkers_ops *base_checkers;
    const lv_base_types_ops *base_types;
} initial_service_set;

typedef struct initial_group_ctx {
    const lv_initial_plan *plan;
    lv_initial_services *services;
    lv_plugin_load_record *records;
    uint32_t records_cap;
    uint32_t *out_count;
    uint32_t loaded;
    uint64_t load_ids[LVMPS_INITIAL_PLAN_MAX];
} initial_group_ctx;

/* Per-material detail strings for service-symbol resolution failures. */
static const char *const k_resolve_detail[LVMPS_INITIAL_CATALOG_MAX] = {
    "service ops symbol could not be resolved for initial material: kplug.meta_loader",
    "service ops symbol could not be resolved for initial material: kplug.kernel_auth",
    "service ops symbol could not be resolved for initial material: kplug.type_system",
    "service ops symbol could not be resolved for initial material: kplug.decider_cic",
    "service ops symbol could not be resolved for initial material: kplug.base_checkers",
    "service ops symbol could not be resolved for initial material: kplug.base_types",
    "service ops symbol could not be resolved for initial material: kplug.constraint",
    "service ops symbol could not be resolved for initial material: kplug.boot_update"
};

/* Return a failed step's error, propagating its diagnostic when it carries a
 * status, otherwise synthesizing one from the (normalized) error code. */
static lv_err initial_group_step_fail(lv_diag *out_diag, lv_err err,
                                      const lv_diag *step_diag,
                                      const char *fallback_detail)
{
    lv_err normalized = lvmps_boot_err_normalize(err);

    if (step_diag != NULL && step_diag->status != LV_OK) {
        if (out_diag != NULL) {
            *out_diag = *step_diag;
            out_diag->status = normalized;
        }
        return normalized;
    }
    return lvmps_initial_internal_fail(out_diag, normalized,
                                       lvmps_boot_reason_for_err(normalized),
                                       fallback_detail);
}

/* Reason for a service-symbol resolution failure. The public
 * lvmps_plugin_loader_resolve interface has no diagnostic parameter, so a
 * missing symbol (LV_E_OUT_OF_SCOPE) is reported as MISSING_COVERAGE here. */
static lv_reason initial_resolve_reason(lv_err err)
{
    switch (err) {
    case LV_E_OUT_OF_SCOPE:
        return LV_REASON_MISSING_COVERAGE;
    case LV_E_STALE_HANDLE:
        return LV_REASON_HANDLE_STALE;
    case LV_E_NOT_READY:
        return LV_REASON_NOT_READY;
    default:
        return lvmps_boot_reason_for_err(err);
    }
}

/* Resolve one material's exported service entry symbol and call it. The
 * loader returns the plugin-owned function address; the symbol contract is a
 * zero-argument function returning the ops/decider pointer. */
static lv_err initial_group_resolve_entry(lv_plugin_loader *loader,
                                          const initial_group_ctx *ctx,
                                          uint32_t index,
                                          initial_service_set *svc,
                                          lv_diag *out_diag)
{
    const lv_initial_material_desc *desc =
        lvmps_initial_internal_desc(ctx->plan->entries[index].id);
    void *sym = NULL;
    lv_err err;

    if (desc == NULL || desc->ops_symbol == NULL) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
            "initial material has no service symbol in the catalogue");
    }
    err = lvmps_plugin_loader_resolve(loader, ctx->load_ids[index],
                                      desc->ops_symbol, &sym);
    if (err != LV_OK || sym == NULL) {
        size_t idx = lvmps_initial_internal_index(desc);
        lv_err code = err != LV_OK ? lvmps_boot_err_normalize(err)
                                   : LV_E_OUT_OF_SCOPE;

        if (idx >= (size_t)LVMPS_INITIAL_CATALOG_MAX) {
            return lvmps_initial_internal_fail(
                out_diag, code, initial_resolve_reason(code),
                "service ops symbol could not be resolved");
        }
        return lvmps_initial_internal_fail(out_diag, code,
                                           initial_resolve_reason(code),
                                           k_resolve_detail[idx]);
    }

    switch (desc->id) {
    case (uint32_t)LV_INIT_META_LOADER: {
        const lv_meta_loader_ops *(*fn)(void) = NULL;
        memcpy(&fn, &sym, sizeof(fn));
        svc->meta_loader = fn();
        break;
    }
    case (uint32_t)LV_INIT_KERNEL_AUTH: {
        const lv_kernel_auth_ops *(*fn)(void) = NULL;
        memcpy(&fn, &sym, sizeof(fn));
        svc->kernel_auth = fn();
        break;
    }
    case (uint32_t)LV_INIT_TYPE_SYSTEM: {
        const lv_type_system_ops *(*fn)(void) = NULL;
        memcpy(&fn, &sym, sizeof(fn));
        svc->type_system = fn();
        break;
    }
    case (uint32_t)LV_INIT_DECIDER_CIC: {
        const lv_decider *(*fn)(void) = NULL;
        memcpy(&fn, &sym, sizeof(fn));
        svc->type_decider = fn();
        break;
    }
    case (uint32_t)LV_INIT_BASE_CHECKERS: {
        const lv_base_checkers_ops *(*fn)(void) = NULL;
        memcpy(&fn, &sym, sizeof(fn));
        svc->base_checkers = fn();
        break;
    }
    case (uint32_t)LV_INIT_BASE_TYPES: {
        const lv_base_types_ops *(*fn)(void) = NULL;
        memcpy(&fn, &sym, sizeof(fn));
        svc->base_types = fn();
        break;
    }
    case (uint32_t)LV_INIT_CONSTRAINT: {
        const lv_constraint_ops *(*fn)(void) = NULL;
        memcpy(&fn, &sym, sizeof(fn));
        svc->constraint = fn();
        break;
    }
    default:
        return lvmps_initial_internal_fail(
            out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
            "initial material has an unexpected service symbol");
    }
    return LV_OK;
}

/* Validate the resolved service tables before any wiring: every required ops
 * pointer must be present, carry its expected API version and be at least as
 * large as the frozen ops structure; the base install callbacks must exist. */
static lv_err initial_group_validate_services(const initial_service_set *svc,
                                              lv_diag *out_diag)
{
    if (svc->meta_loader == NULL || svc->kernel_auth == NULL ||
        svc->type_system == NULL || svc->constraint == NULL ||
        svc->type_decider == NULL || svc->base_checkers == NULL ||
        svc->base_types == NULL) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
            "initial material service entry returned a NULL ops pointer");
    }
    if (svc->meta_loader->api_version != LVMPS_META_API_VERSION ||
        svc->kernel_auth->api_version != LVMPS_KERNEL_AUTH_API_VERSION ||
        svc->type_system->api_version != LVMPS_TYPE_SYSTEM_API_VERSION ||
        svc->constraint->api_version != LVMPS_CONSTRAINT_API_VERSION ||
        svc->base_checkers->api_version != LVMPS_INITIAL_API_VERSION ||
        svc->base_types->api_version != LVMPS_INITIAL_API_VERSION) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
            "initial material service API version mismatch");
    }
    if (svc->meta_loader->struct_size < (uint32_t)sizeof(lv_meta_loader_ops) ||
        svc->kernel_auth->struct_size < (uint32_t)sizeof(lv_kernel_auth_ops) ||
        svc->type_system->struct_size < (uint32_t)sizeof(lv_type_system_ops) ||
        svc->constraint->struct_size < (uint32_t)sizeof(lv_constraint_ops) ||
        svc->base_checkers->struct_size <
            (uint32_t)sizeof(lv_base_checkers_ops) ||
        svc->base_types->struct_size < (uint32_t)sizeof(lv_base_types_ops)) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
            "initial material service ops structure is too small");
    }
    if (svc->base_checkers->install == NULL ||
        svc->base_types->install == NULL) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
            "initial material base install callback is missing");
    }
    return LV_OK;
}

/* Boot transaction callback: runs with the boot lock held, in STAGING, with
 * the kernel loader and the selected ProgramImage. Returns LV_OK only after
 * all seven materials are loaded, resolved, wired and sealed. */
static lv_err initial_group_run(void *vctx, lv_boot *boot,
                                lv_plugin_loader *loader,
                                const lv_program_image *image,
                                lv_diag *out_diag)
{
    initial_group_ctx *ctx = (initial_group_ctx *)vctx;
    initial_service_set svc;
    lv_diag ld;
    lv_err err;
    uint32_t i;

    memset(&svc, 0, sizeof(svc));
    memset(&ld, 0, sizeof(ld));

    /* Plan/order/completeness/image membership validation. */
    err = lvmps_initial_plan_validate(ctx->plan, image, &ld);
    if (err != LV_OK) {
        ctx->loaded = 0u;
        if (out_diag != NULL) {
            *out_diag = ld;
        }
        return err;
    }

    /* Load in plan order through the kernel loader. The loader invokes each
     * material's init with the host-provided environment; boot tracks the
     * loaded plugin and cleans up in reverse order on failure. */
    for (i = 0u; i < ctx->plan->entry_count; ++i) {
        const lv_initial_material_entry *entry = &ctx->plan->entries[i];
        const lv_initial_material_desc *desc =
            lvmps_initial_internal_desc(entry->id);
        lv_plugin_load_spec spec;
        lv_plugin_load_record rec;

        if (desc == NULL || desc->plugin_id == NULL ||
            ctx->loaded >= LVMPS_INITIAL_PLAN_MAX) {
            ctx->loaded = i;
            return lvmps_initial_internal_fail(
                out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "validated initial plan entry has no catalogue description");
        }
        memset(&spec, 0, sizeof(spec));
        spec.expected_id = desc->plugin_id;
        spec.expected_id_hash = desc->plugin_id_hash;
        spec.expected_version = desc->expected_version;
        spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
        memset(&spec.parent, 0, sizeof(spec.parent));
        spec.cell_max_inflight = LVMPS_INITIAL_GROUP_CELL_MAX_INFLIGHT;
        spec.flags = 0u;
        spec.cell_quota_units = LVMPS_INITIAL_GROUP_CELL_QUOTA_UNITS;
        spec.reserved = 0u;

        memset(&rec, 0, sizeof(rec));
        lvmps_diag_clear(&ld);
        err = lvmps_boot_load_initial(boot, entry->path, &spec, &rec, &ld);
        if (err != LV_OK) {
            lv_err normalized = lvmps_boot_err_normalize(err);

            ctx->loaded = i;
            if (out_diag != NULL) {
                if (ld.status != LV_OK) {
                    *out_diag = ld;
                    out_diag->status = normalized;
                } else {
                    (void)lvmps_initial_internal_fail(
                        out_diag, normalized,
                        lvmps_boot_reason_for_err(normalized),
                        "initial material load/init failed");
                }
            }
            return normalized;
        }
        ctx->load_ids[i] = rec.load_id;
        if (ctx->records != NULL && i < ctx->records_cap) {
            ctx->records[i] = rec;
        }
        ctx->loaded = i + 1u;
    }

    /* Resolve every service entry only after all seven materials are loaded. */
    for (i = 0u; i < ctx->loaded; ++i) {
        const lv_initial_material_desc *desc =
            lvmps_initial_internal_desc(ctx->plan->entries[i].id);

        if (desc != NULL && desc->ops_symbol == NULL) {
            continue; /* loadable material without a service entry */
        }
        err = initial_group_resolve_entry(loader, ctx, i, &svc, &ld);
        if (err != LV_OK) {
            if (out_diag != NULL) {
                *out_diag = ld;
            }
            return err;
        }
    }
    err = initial_group_validate_services(&svc, &ld);
    if (err != LV_OK) {
        if (out_diag != NULL) {
            *out_diag = ld;
        }
        return err;
    }

    /* Bootstrap base root: base checkers first, then base types, then seal. */
    lvmps_diag_clear(&ld);
    err = lvmps_boot_err_normalize(svc.base_checkers->install(
        svc.base_checkers->ctx, svc.type_system, &ld));
    if (err != LV_OK) {
        return initial_group_step_fail(out_diag, err, &ld,
                                       "base checkers install failed");
    }
    lvmps_diag_clear(&ld);
    err = lvmps_boot_err_normalize(svc.base_types->install(
        svc.base_types->ctx, svc.type_system, &ld));
    if (err != LV_OK) {
        return initial_group_step_fail(out_diag, err, &ld,
                                       "base types install failed");
    }
    lvmps_diag_clear(&ld);
    err = lvmps_boot_err_normalize(
        svc.type_system->seal(svc.type_system->ctx, &ld));
    if (err != LV_OK) {
        return initial_group_step_fail(out_diag, err, &ld,
                                       "type system seal failed");
    }

    /* Wiring succeeded: open the service bundle. Nothing is published on any
     * failure path above (out_services stays zeroed). */
    memset(ctx->services, 0, sizeof(*ctx->services));
    ctx->services->api_version = LVMPS_INITIAL_API_VERSION;
    ctx->services->struct_size = (uint32_t)sizeof(lv_initial_services);
    ctx->services->meta_loader = svc.meta_loader;
    ctx->services->kernel_auth = svc.kernel_auth;
    ctx->services->type_system = svc.type_system;
    ctx->services->constraint = svc.constraint;
    ctx->services->type_decider = svc.type_decider;
    ctx->services->loaded_count = ctx->loaded;
    ctx->services->reserved = 0u;
    *ctx->out_count = ctx->loaded;
    return LV_OK;
}

/* Failure callback: runs after the boot transaction unloaded every material
 * tracked by this attempt (reverse order). Refresh the caller-visible records
 * to their final post-cleanup state so no record claims ACTIVE, and report how
 * many materials had loaded before the failure. */
static void initial_group_on_failed(void *vctx, lv_plugin_loader *loader)
{
    initial_group_ctx *ctx = (initial_group_ctx *)vctx;
    uint32_t i;

    if (ctx == NULL) {
        return;
    }
    if (ctx->out_count != NULL) {
        *ctx->out_count = ctx->loaded;
    }
    if (ctx->records == NULL) {
        return;
    }
    for (i = 0u; i < ctx->loaded && i < ctx->records_cap; ++i) {
        lv_plugin_load_record rec;

        memset(&rec, 0, sizeof(rec));
        if (loader != NULL &&
            lvmps_plugin_loader_get(loader, ctx->load_ids[i], &rec) == LV_OK) {
            ctx->records[i] = rec;
        } else {
            /* Defensive: the loader always retains a record for a load id it
             * issued; never leave an ACTIVE claim on a failed group. */
            ctx->records[i].state = (uint32_t)LV_PLUGIN_FAILED;
        }
    }
}

lv_err lvmps_boot_load_initial_group(lv_boot *boot, const lv_initial_plan *plan,
                                     lv_initial_services *out_services,
                                     lv_plugin_load_record *out_records,
                                     size_t out_cap, uint32_t *out_count,
                                     lv_diag *out_diag)
{
    initial_group_ctx ctx;
    lv_diag ld;
    lv_err err;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (out_services != NULL) {
        memset(out_services, 0, sizeof(*out_services));
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (boot == NULL || plan == NULL || out_services == NULL ||
        out_count == NULL) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
            "boot, plan or output argument is missing");
    }
    if ((out_records == NULL && out_cap != 0u) ||
        (out_records != NULL && out_cap < (size_t)plan->entry_count)) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
            "out_records/out_cap do not satisfy the precondition");
    }

    memset(&ctx, 0, sizeof(ctx));
    ctx.plan = plan;
    ctx.services = out_services;
    ctx.records = out_records;
    ctx.records_cap = out_records != NULL ? (uint32_t)out_cap : 0u;
    ctx.out_count = out_count;

    memset(&ld, 0, sizeof(ld));
    err = lvmps_boot_internal_group(boot, initial_group_run,
                                    initial_group_on_failed, &ctx, &ld);
    if (err != LV_OK) {
        /* The boot transaction has already unloaded every material loaded by
         * this attempt and marked the attempt FAILED. */
        if (out_services != NULL) {
            memset(out_services, 0, sizeof(*out_services));
        }
        if (out_diag != NULL) {
            if (ld.status != LV_OK) {
                *out_diag = ld;
            } else {
                (void)lvmps_initial_internal_fail(
                    out_diag, err, lvmps_boot_reason_for_err(err),
                    "initial material group load failed");
            }
        }
        return err;
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}
