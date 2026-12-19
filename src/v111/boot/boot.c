/* lv-MPS v1.11 Stage-0 boot attempt (M0 skeleton).
 *
 * Implements kernel/boot.h: create -> SELECTED; select -> VERIFYING;
 * verify_image -> STAGING (sets A0 only); load_initial in STAGING; commit ->
 * CHECKED -> COMMITTED -> ACTIVE; abort before COMMITTED -> ABORTED.
 *
 * M0 scope:
 *   - the selected ProgramImage must be pinned to the operator's trusted
 *     commit; dev images are forced unsigned and release images need a
 *     signature reference, but no signature is verified here;
 *   - verify_image records A0 (loadable) only; A1-A3 are neither run nor set
 *     and must not be claimed until M6c;
 *   - initial material is loaded from the verified image through the kernel
 *     loader (kernel role only) and tracked by load id; failed load_initial
 *     marks the attempt FAILED and unloads previously loaded initial plugins
 *     (best effort, retryable through abort);
 *   - abort cleans up loaded initial plugins; if cleanup fails the attempt is
 *     still moved to ABORTED and abort can be called again to retry cleanup;
 *   - after COMMITTED the attempt cannot be aborted (M6c roll-forward/rollback
 *     produces new generations);
 *   - boot operations are serialized by an internal mutex. The loader still
 *     invokes plugin init/fini without its own lock; no public boot callback
 *     is reachable from a plugin environment.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#include "../internal/boot/boot_internal.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct boot_initial_entry {
    uint64_t load_id;
    struct boot_initial_entry *next;
} boot_initial_entry;

struct lv_boot {
    lv_boot_config cfg;
    char *trusted_commit;
    pthread_mutex_t lock;
    lv_boot_attempt attempt;
    lv_program_image image;
    bool has_image;
    boot_initial_entry *initial_head;
    uint32_t initial_loaded;
};

static void boot_touch_locked(lv_boot *boot)
{
    lv_mono_time now;
    if (lvmps_clock_mono(&now) == LV_OK) {
        boot->attempt.updated_at = now;
    }
}

/* Unload all tracked initial plugins in LIFO order. Nodes that unload
 * successfully are unlinked; failed ones stay so a later abort can retry.
 * Returns the first cleanup error (LV_OK if all were cleaned). */
static lv_err boot_cleanup_initial_locked(lv_boot *boot)
{
    boot_initial_entry **pp = &boot->initial_head;
    lv_err first_err = LV_OK;

    while (*pp != NULL) {
        boot_initial_entry *entry = *pp;
        lv_diag ud;
        lv_err uerr;

        lvmps_diag_clear(&ud);
        uerr = lvmps_plugin_loader_unload(boot->cfg.loader, entry->load_id,
                                          &ud);
        if (uerr == LV_OK) {
            *pp = entry->next;
            if (boot->initial_loaded > 0u) {
                boot->initial_loaded -= 1u;
            }
        } else {
            if (first_err == LV_OK) {
                first_err = uerr;
            }
            pp = &entry->next;
        }
    }
    return first_err;
}

/* Drop entries whose plugin is no longer ACTIVE in the loader (e.g. unloaded
 * externally after load_initial). Commit then only counts genuinely active
 * initial plugins. */
static void boot_prune_inactive_locked(lv_boot *boot)
{
    boot_initial_entry **pp = &boot->initial_head;

    while (*pp != NULL) {
        boot_initial_entry *entry = *pp;
        lv_plugin_load_record rec;
        lv_err gerr = lvmps_plugin_loader_get(boot->cfg.loader, entry->load_id,
                                              &rec);
        if (gerr == LV_OK && rec.state == (uint32_t)LV_PLUGIN_ACTIVE) {
            pp = &entry->next;
        } else {
            *pp = entry->next;
            if (boot->initial_loaded > 0u) {
                boot->initial_loaded -= 1u;
            }
        }
    }
}

/* M1 initial-material group transaction (internal; see boot_internal.h).
 * Holds the (recursive) attempt lock for the whole callback so one group load
 * is atomic with respect to concurrent boot operations. On callback failure
 * the attempt becomes FAILED and every tracked initial plugin is unloaded in
 * reverse order; entries whose fini fails remain tracked for abort retry. */
lv_err lvmps_boot_internal_group(lv_boot *boot, lvmps_boot_internal_group_fn fn,
                                 lvmps_boot_internal_group_fail_fn on_failed,
                                 void *ctx, lv_diag *out_diag)
{
    lv_diag ld;
    lv_err err;
    lv_reason reason;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (boot == NULL || fn == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "boot or group callback argument is missing");
    }
    pthread_mutex_lock(&boot->lock);
    if (boot->attempt.stage != (uint32_t)LV_BOOT_STAGING) {
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "initial group load is only allowed in the STAGING stage");
    }
    lvmps_diag_clear(&ld);
    err = fn(ctx, boot, boot->cfg.loader, &boot->image, &ld);
    if (err == LV_OK) {
        boot->attempt.last_error = LV_OK;
        boot->attempt.reason = (uint32_t)LV_REASON_NONE;
        boot_touch_locked(boot);
        pthread_mutex_unlock(&boot->lock);
        return LV_OK;
    }

    /* Callback failed: clean up in reverse order, fail closed, never ACTIVE.
     * Cleanup is idempotent when the callback already failed inside
     * load_initial (which cleans and marks FAILED itself). */
    (void)boot_cleanup_initial_locked(boot);
    reason = (ld.reason != LV_REASON_NONE) ? ld.reason
                                          : lvmps_boot_reason_for_err(err);
    boot->attempt.stage = (uint32_t)LV_BOOT_FAILED;
    boot->attempt.last_error = err;
    boot->attempt.reason = (uint32_t)reason;
    boot_touch_locked(boot);
    if (on_failed != NULL) {
        on_failed(ctx, boot->cfg.loader);
    }
    pthread_mutex_unlock(&boot->lock);
    if (out_diag != NULL) {
        if (ld.status != LV_OK) {
            *out_diag = ld;
        } else {
            (void)lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                       err, reason,
                                       "initial material group load failed");
        }
    }
    return err;
}

lv_err lvmps_boot_create(const lv_boot_config *cfg, lv_boot **out)
{
    lv_boot *boot = NULL;
    void *mem = NULL;
    char *commit_copy = NULL;
    size_t commit_len;
    lv_mono_time now;
    lv_err err;

    if (out != NULL) {
        *out = NULL;
    }
    if (cfg == NULL || out == NULL || cfg->arena == NULL ||
        cfg->cells == NULL || cfg->handles == NULL || cfg->loader == NULL ||
        cfg->mechanisms == NULL || cfg->trusted_commit == NULL ||
        cfg->trusted_commit[0] == '\0' || cfg->issuance_domain == 0u ||
        cfg->flags != 0u) {
        return LV_E_INTERNAL;
    }
    if (cfg->mechanisms->api_version != LVMPS_MECHANISM_API_VERSION) {
        return LV_E_TYPE_MISMATCH;
    }
    if (cfg->mechanisms->struct_size < sizeof(lv_mechanism_table)) {
        return LV_E_INTERNAL;
    }

    err = lvmps_arena_alloc(cfg->arena, sizeof(*boot), 8u, &mem);
    if (err != LV_OK) {
        return err;
    }
    boot = (lv_boot *)mem;
    memset(boot, 0, sizeof(*boot));

    commit_len = strlen(cfg->trusted_commit);
    if (commit_len == (size_t)-1) {
        return LV_E_INTERNAL;
    }
    mem = NULL;
    err = lvmps_arena_alloc(cfg->arena, commit_len + 1u, 1u, &mem);
    if (err != LV_OK) {
        return err;
    }
    commit_copy = (char *)mem;
    memcpy(commit_copy, cfg->trusted_commit, commit_len + 1u);

    /* Recursive mutex: the M1 initial-material group transaction
     * (lvmps_boot_internal_group) holds the boot lock across the whole group
     * load, and its callback calls public boot operations (load_initial) on
     * the same thread. Public single-operation lock behaviour is unchanged. */
    {
        pthread_mutexattr_t mattr;
        if (pthread_mutexattr_init(&mattr) != 0) {
            return LV_E_INTERNAL;
        }
        if (pthread_mutexattr_settype(&mattr, PTHREAD_MUTEX_RECURSIVE) != 0) {
            (void)pthread_mutexattr_destroy(&mattr);
            return LV_E_INTERNAL;
        }
        if (pthread_mutex_init(&boot->lock, &mattr) != 0) {
            (void)pthread_mutexattr_destroy(&mattr);
            return LV_E_INTERNAL;
        }
        (void)pthread_mutexattr_destroy(&mattr);
    }
    boot->cfg = *cfg;
    boot->cfg.trusted_commit = commit_copy;
    boot->trusted_commit = commit_copy;
    boot->initial_head = NULL;
    boot->initial_loaded = 0u;
    boot->has_image = false;
    memset(&boot->image, 0, sizeof(boot->image));
    memset(&boot->attempt, 0, sizeof(boot->attempt));

    if (lvmps_clock_mono(&now) != LV_OK) {
        return LV_E_INTERNAL;
    }
    boot->attempt.stage = (uint32_t)LV_BOOT_SELECTED;
    boot->attempt.last_error = LV_OK;
    boot->attempt.reason = (uint32_t)LV_REASON_NONE;
    boot->attempt.checks_passed = 0u;
    boot->attempt.checks_failed = 0u;
    boot->attempt.flags = 0u;
    boot->attempt.image_commit = NULL;
    boot->attempt.old_image_commit = NULL;
    boot->attempt.rules_ref = NULL;
    boot->attempt.kernel_auth_ref = NULL;
    boot->attempt.started_at = now;
    boot->attempt.updated_at = now;

    *out = boot;
    return LV_OK;
}

lv_err lvmps_boot_select(lv_boot *boot, const lv_program_image *image,
                         lv_diag *out_diag)
{
    lv_diag ld;
    lv_err err;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (boot == NULL || image == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "boot or image argument is missing");
    }
    pthread_mutex_lock(&boot->lock);
    if (boot->attempt.stage != (uint32_t)LV_BOOT_SELECTED) {
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "select is only allowed in the SELECTED stage");
    }
    lvmps_diag_clear(&ld);
    err = lvmps_boot_image_check_base(image, boot->trusted_commit, &ld);
    if (err != LV_OK) {
        boot->has_image = false;
        boot->attempt.stage = (uint32_t)LV_BOOT_REJECTED;
        boot->attempt.last_error = err;
        boot->attempt.reason = (uint32_t)ld.reason;
        boot->attempt.image_commit = image->commit;
        boot_touch_locked(boot);
        if (out_diag != NULL) {
            *out_diag = ld;
        }
        pthread_mutex_unlock(&boot->lock);
        return err;
    }
    boot->image = *image;
    boot->has_image = true;
    boot->attempt.image_commit = image->commit;
    boot->attempt.stage = (uint32_t)LV_BOOT_VERIFYING;
    boot->attempt.last_error = LV_OK;
    boot->attempt.reason = (uint32_t)LV_REASON_NONE;
    boot->attempt.checks_passed = 0u;
    boot->attempt.checks_failed = 0u;
    boot->attempt.flags = 0u;
    memset(&boot->attempt.evidence, 0, sizeof(boot->attempt.evidence));
    boot_touch_locked(boot);
    pthread_mutex_unlock(&boot->lock);
    return LV_OK;
}

lv_err lvmps_boot_verify_image(lv_boot *boot, lv_diag *out_diag)
{
    lv_diag ld;
    lv_err err;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (boot == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "boot argument is missing");
    }
    pthread_mutex_lock(&boot->lock);
    if (boot->attempt.stage != (uint32_t)LV_BOOT_VERIFYING) {
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "verify_image is only allowed in the VERIFYING stage");
    }
    lvmps_diag_clear(&ld);
    err = lvmps_boot_image_check_base(&boot->image, boot->trusted_commit, &ld);
    if (err == LV_OK) {
        err = lvmps_boot_image_check_artifacts(&boot->image, &ld);
    }
    if (err != LV_OK) {
        boot->attempt.stage = (uint32_t)LV_BOOT_REJECTED;
        boot->attempt.last_error = err;
        boot->attempt.reason = (uint32_t)ld.reason;
        boot->attempt.checks_failed |= LV_BOOT_CHECK_A0;
        boot_touch_locked(boot);
        if (out_diag != NULL) {
            *out_diag = ld;
        }
        pthread_mutex_unlock(&boot->lock);
        return err;
    }
    boot->attempt.stage = (uint32_t)LV_BOOT_STAGING;
    boot->attempt.last_error = LV_OK;
    boot->attempt.reason = (uint32_t)LV_REASON_NONE;
    boot->attempt.checks_passed = (boot->attempt.checks_passed & ~LV_BOOT_CHECK_MASK) |
                                  LV_BOOT_CHECK_A0;
    boot->attempt.checks_failed &= ~LV_BOOT_CHECK_MASK;
    boot_touch_locked(boot);
    pthread_mutex_unlock(&boot->lock);
    return LV_OK;
}

lv_err lvmps_boot_load_initial(lv_boot *boot, const char *path,
                               const lv_plugin_load_spec *spec,
                               lv_plugin_load_record *out_record,
                               lv_diag *out_diag)
{
    lv_plugin_load_record rec;
    lv_diag ld;
    lv_err err;
    void *node_mem = NULL;

    if (out_record != NULL) {
        memset(out_record, 0, sizeof(*out_record));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (boot == NULL || path == NULL || path[0] == '\0' || spec == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "boot, path or spec argument is missing");
    }
    lvmps_diag_clear(&ld);
    memset(&rec, 0, sizeof(rec));
    pthread_mutex_lock(&boot->lock);
    if (boot->attempt.stage != (uint32_t)LV_BOOT_STAGING) {
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "load_initial is only allowed in the STAGING stage");
    }
    if (spec->role != (uint32_t)LV_PLUGIN_ROLE_KERNEL) {
        (void)boot_cleanup_initial_locked(boot);
        boot->attempt.stage = (uint32_t)LV_BOOT_FAILED;
        boot->attempt.last_error = LV_E_OUT_OF_SCOPE;
        boot->attempt.reason = (uint32_t)LV_REASON_OUT_OF_SCOPE;
        boot_touch_locked(boot);
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    "initial material must be a kernel-role plugin");
    }

    /* Reserve the tracking node before loading so a successful load can never
     * be lost to arena exhaustion. */
    err = lvmps_arena_alloc(boot->cfg.arena, sizeof(boot_initial_entry), 8u,
                            &node_mem);
    if (err != LV_OK) {
        (void)boot_cleanup_initial_locked(boot);
        boot->attempt.stage = (uint32_t)LV_BOOT_FAILED;
        boot->attempt.last_error = LV_E_ARENA_FULL;
        boot->attempt.reason = (uint32_t)LV_REASON_CAPACITY;
        boot_touch_locked(boot);
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                    "boot arena cannot record another initial plugin");
    }

    err = lvmps_plugin_loader_load(boot->cfg.loader, path, spec, &rec, &ld);
    if (err != LV_OK) {
        (void)boot_cleanup_initial_locked(boot);
        boot->attempt.stage = (uint32_t)LV_BOOT_FAILED;
        boot->attempt.last_error = err;
        boot->attempt.reason = (uint32_t)ld.reason;
        boot_touch_locked(boot);
        if (out_record != NULL) {
            *out_record = rec;
        }
        if (out_diag != NULL) {
            *out_diag = ld;
        }
        pthread_mutex_unlock(&boot->lock);
        return err;
    }

    {
        boot_initial_entry *entry = (boot_initial_entry *)node_mem;
        entry->load_id = rec.load_id;
        entry->next = boot->initial_head;
        boot->initial_head = entry;
        boot->initial_loaded += 1u;
    }
    boot->attempt.last_error = LV_OK;
    boot->attempt.reason = (uint32_t)LV_REASON_NONE;
    boot_touch_locked(boot);
    if (out_record != NULL) {
        *out_record = rec;
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    pthread_mutex_unlock(&boot->lock);
    return LV_OK;
}

lv_err lvmps_boot_commit(lv_boot *boot, lv_diag *out_diag)
{
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (boot == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "boot argument is missing");
    }
    pthread_mutex_lock(&boot->lock);
    if (boot->attempt.stage != (uint32_t)LV_BOOT_STAGING) {
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "commit is only allowed in the STAGING stage");
    }
    boot_prune_inactive_locked(boot);
    if (boot->initial_loaded == 0u || boot->initial_head == NULL) {
        boot->attempt.stage = (uint32_t)LV_BOOT_FAILED;
        boot->attempt.last_error = LV_E_NOT_READY;
        boot->attempt.reason = (uint32_t)LV_REASON_NOT_READY;
        boot_touch_locked(boot);
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "commit requires at least one active initial plugin");
    }
    if ((boot->attempt.checks_passed & LV_BOOT_CHECK_A0) == 0u ||
        (boot->attempt.checks_failed & LV_BOOT_CHECK_A0) != 0u) {
        boot->attempt.stage = (uint32_t)LV_BOOT_FAILED;
        boot->attempt.last_error = LV_E_NOT_READY;
        boot->attempt.reason = (uint32_t)LV_REASON_MISSING_COVERAGE;
        boot_touch_locked(boot);
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                                    "commit requires a verified A0 check");
    }

    boot->attempt.stage = (uint32_t)LV_BOOT_CHECKED;
    boot_touch_locked(boot);
    boot->attempt.stage = (uint32_t)LV_BOOT_COMMITTED;
    boot_touch_locked(boot);
    boot->attempt.stage = (uint32_t)LV_BOOT_ACTIVE;
    boot->attempt.last_error = LV_OK;
    boot->attempt.reason = (uint32_t)LV_REASON_NONE;
    boot_touch_locked(boot);
    pthread_mutex_unlock(&boot->lock);
    return LV_OK;
}

lv_err lvmps_boot_abort(lv_boot *boot, lv_diag *out_diag)
{
    lv_err cleanup_err = LV_OK;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (boot == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "boot argument is missing");
    }
    pthread_mutex_lock(&boot->lock);
    switch (boot->attempt.stage) {
    case LV_BOOT_COMMITTED:
    case LV_BOOT_ACTIVE:
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "boot attempt is already committed; abort is not allowed");
    case LV_BOOT_ABORTED:
        cleanup_err = boot_cleanup_initial_locked(boot);
        if (cleanup_err != LV_OK) {
            boot->attempt.last_error = cleanup_err;
            boot->attempt.reason = (uint32_t)lvmps_boot_reason_for_err(cleanup_err);
            boot_touch_locked(boot);
            pthread_mutex_unlock(&boot->lock);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                        cleanup_err,
                                        lvmps_boot_reason_for_err(cleanup_err),
                                        "abort cleanup failed; abort can be retried");
        }
        boot_touch_locked(boot);
        pthread_mutex_unlock(&boot->lock);
        return LV_OK;
    case LV_BOOT_SELECTED:
    case LV_BOOT_VERIFYING:
    case LV_BOOT_STAGING:
    case LV_BOOT_CHECKED:
    case LV_BOOT_REJECTED:
    case LV_BOOT_FAILED:
        cleanup_err = boot_cleanup_initial_locked(boot);
        boot->attempt.stage = (uint32_t)LV_BOOT_ABORTED;
        if (cleanup_err != LV_OK) {
            boot->attempt.last_error = cleanup_err;
            boot->attempt.reason = (uint32_t)lvmps_boot_reason_for_err(cleanup_err);
        }
        boot_touch_locked(boot);
        pthread_mutex_unlock(&boot->lock);
        if (cleanup_err != LV_OK) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                        cleanup_err,
                                        lvmps_boot_reason_for_err(cleanup_err),
                                        "initial material cleanup failed; abort can be retried");
        }
        return LV_OK;
    default:
        pthread_mutex_unlock(&boot->lock);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "boot attempt has an unknown stage");
    }
}

lv_err lvmps_boot_status(const lv_boot *boot, lv_boot_attempt *out)
{
    if (boot == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    pthread_mutex_lock((pthread_mutex_t *)&boot->lock);
    *out = boot->attempt;
    pthread_mutex_unlock((pthread_mutex_t *)&boot->lock);
    return LV_OK;
}
