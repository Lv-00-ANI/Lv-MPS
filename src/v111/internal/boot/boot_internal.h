/* lv-MPS v1.11 internal boot helpers (NOT public ABI).
 *
 * Shared by the boot lane implementation files only:
 *   src/v111/boot/plugin_loader.c (kernel C plugin loader)
 *   src/v111/boot/boot.c          (Stage-0 boot attempt)
 *   src/v111/boot/image.c         (ProgramImage validation)
 *   src/v111/boot/git_cli.c       (read-only git supply primitive)
 *
 * This header is included through the relative path
 * "../internal/boot/boot_internal.h" and must never be included by a
 * public header or by user plugin ABI code.
 */
#ifndef LVMPS_INTERNAL_BOOT_H
#define LVMPS_INTERNAL_BOOT_H

#include <lvmps/common.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/plugin.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* Component identifiers used in lv_diag.component (static strings). */
#define LVMPS_BOOT_COMPONENT_STAGE0 "stage0"
#define LVMPS_BOOT_COMPONENT_LOADER "kplug.loader"
#define LVMPS_BOOT_COMPONENT_GIT "git.cli"
#define LVMPS_BOOT_COMPONENT_VERSION 1u

/* True iff err is a member of the closed lv_err set (D13 Appendix B.1). An
 * unknown numeric value is never a success. */
static inline bool lvmps_boot_err_is_closed(lv_err err)
{
    switch (err) {
    case LV_OK:
    case LV_E_STALE_HANDLE:
    case LV_E_TYPE_MISMATCH:
    case LV_E_OWNER_MISMATCH:
    case LV_E_OUT_OF_SCOPE:
    case LV_E_UNJUDGED:
    case LV_E_CONSTRAINT_CHANGED:
    case LV_E_LEASE_EXPIRED:
    case LV_E_NOT_READY:
    case LV_E_DRAINING:
    case LV_E_DESTROYED:
    case LV_E_POOL_GONE:
    case LV_E_POOL_EPOCH:
    case LV_E_POOL_FULL:
    case LV_E_NOT_POOLABLE:
    case LV_E_DEPTH_EXCEEDED:
    case LV_E_ARENA_FULL:
    case LV_E_INTERNAL:
        return true;
    default:
        return false;
    }
}

/* Normalize a callback return value: preserve known closed-set codes, map
 * anything else (including an unknown numeric value) to LV_E_INTERNAL so a
 * plugin can never signal success with an undefined code. */
static inline lv_err lvmps_boot_err_normalize(lv_err err)
{
    if (err == LV_OK) {
        return LV_OK;
    }
    return lvmps_boot_err_is_closed(err) ? err : LV_E_INTERNAL;
}

/* Default diagnostic reason for an error code (used when an interface only
 * returns lv_err, e.g. plugin init/fini). */
static inline lv_reason lvmps_boot_reason_for_err(lv_err err)
{
    switch (err) {
    case LV_OK:
        return LV_REASON_NONE;
    case LV_E_STALE_HANDLE:
        return LV_REASON_HANDLE_STALE;
    case LV_E_TYPE_MISMATCH:
        return LV_REASON_TYPE_MISMATCH;
    case LV_E_OWNER_MISMATCH:
        return LV_REASON_OWNER_MISMATCH;
    case LV_E_OUT_OF_SCOPE:
        return LV_REASON_OUT_OF_SCOPE;
    case LV_E_UNJUDGED:
        return LV_REASON_UNDECIDABLE;
    case LV_E_CONSTRAINT_CHANGED:
        return LV_REASON_CONSTRAINT_CHANGED;
    case LV_E_LEASE_EXPIRED:
        return LV_REASON_LEASE_EXPIRED;
    case LV_E_NOT_READY:
        return LV_REASON_NOT_READY;
    case LV_E_DRAINING:
        return LV_REASON_NOT_READY;
    case LV_E_DESTROYED:
        return LV_REASON_NOT_READY;
    case LV_E_POOL_FULL:
        return LV_REASON_CAPACITY;
    case LV_E_ARENA_FULL:
        return LV_REASON_CAPACITY;
    case LV_E_DEPTH_EXCEEDED:
        return LV_REASON_DEPTH_EXCEEDED;
    case LV_E_INTERNAL:
    default:
        return LV_REASON_INTERNAL;
    }
}

/* Initialize out_diag and record a precise failure. Returns err. */
static inline lv_err lvmps_boot_diag_fail(lv_diag *out_diag, const char *component,
                                          lv_err err, lv_reason reason,
                                          const char *detail)
{
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
        out_diag->status = err;
        out_diag->reason = reason;
        out_diag->budget_kind = LV_BUDGET_NONE;
        out_diag->flags = 0;
        out_diag->component_version = LVMPS_BOOT_COMPONENT_VERSION;
        out_diag->component = component;
        out_diag->detail = detail;
        out_diag->location = NULL;
    }
    return err;
}

static inline bool lvmps_boot_cell_id_is_zero(const lv_cell_id *id)
{
    return id->realm == 0u && id->instance == 0u && id->generation == 0u;
}

/* A relative artifact/path name must be non-empty, must not start with '/'
 * and must not contain a ".." component. "." and "a..b" are ordinary names.
 * Backslash is an ordinary character on Linux. */
static inline bool lvmps_boot_relative_path_ok(const char *path)
{
    const char *p;
    if (path == NULL || path[0] == '\0' || path[0] == '/') {
        return false;
    }
    p = path;
    while (*p != '\0') {
        const char *seg = p;
        while (*p != '\0' && *p != '/') {
            p += 1;
        }
        if ((size_t)(p - seg) == 2u && seg[0] == '.' && seg[1] == '.') {
            return false;
        }
        if (*p == '/') {
            p += 1;
        }
    }
    return true;
}

/* ProgramImage validation shared by boot select (base) and verify (A0). */
lv_err lvmps_boot_image_check_base(const lv_program_image *image,
                                   const char *trusted_commit,
                                   lv_diag *out_diag);
lv_err lvmps_boot_image_check_artifacts(const lv_program_image *image,
                                        lv_diag *out_diag);

/* M1 initial-material group transaction (internal; NOT public ABI).
 *
 * Used by the initial-material group loader (src/v111/initial) so that one
 * group load is atomic with respect to the boot state machine:
 *   - the boot attempt lock (recursive) is held for the whole callback, so a
 *     concurrent commit/abort/load/status on another thread cannot interleave;
 *   - the callback runs only when the attempt is in STAGING (after
 *     verify_image); it receives the loader and the selected ProgramImage;
 *   - the callback may call the public boot operations on the same thread
 *     (the recursive lock makes load_initial/status re-entrant safely);
 *   - on callback success LV_OK is returned with the attempt still in STAGING
 *     and every tracked initial plugin left loaded;
 *   - on callback failure the attempt becomes FAILED: all initial plugins
 *     tracked by this attempt are unloaded in reverse order (best effort; an
 *     entry whose fini fails stays tracked so lvmps_boot_abort can retry the
 *     cleanup), last_error/reason come from the callback diagnostic, and the
 *     callback's error is returned with its diagnostic copied to out_diag;
 *   - when a failure callback (on_failed, may be NULL) is provided it runs
 *     after that cleanup while the boot lock is still held, so the group
 *     loader can report the final post-cleanup load records; it must not call
 *     back into the boot API and must not fail.
 * Preconditions (invalid argument -> LV_E_INTERNAL, stage != STAGING ->
 * LV_E_NOT_READY) are checked before the callback and change no state. */
typedef lv_err (*lvmps_boot_internal_group_fn)(void *ctx, lv_boot *boot,
                                               lv_plugin_loader *loader,
                                               const lv_program_image *image,
                                               lv_diag *out_diag);
typedef void (*lvmps_boot_internal_group_fail_fn)(void *ctx,
                                                  lv_plugin_loader *loader);

lv_err lvmps_boot_internal_group(lv_boot *boot,
                                 lvmps_boot_internal_group_fn fn,
                                 lvmps_boot_internal_group_fail_fn on_failed,
                                 void *ctx, lv_diag *out_diag);

#endif /* LVMPS_INTERNAL_BOOT_H */
