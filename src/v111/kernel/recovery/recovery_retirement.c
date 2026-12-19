/* lv-MPS v1.11 M6b.B: apply structure-layer retirement records after snapshot
 * import (lead ruling D-4, 2026-12-19).
 *
 * The M2 type snapshot format is unchanged and carries no tombstone. A
 * retirement is a versioned structure-layer record (magic "LVMPS-RT", format
 * 1) stored at namespace "retirement":
 *   type/<type_id:016x>/<type_version:016x>
 *   checker/<checker_id_hash:016x>/<checker_version:08x>
 * Recovery reads the records as of the anchor commit (never head), applies
 * them AFTER snapshot import/re-export through the real type-system retire
 * extension (lvmps_type_plugin_retire_ops) so the retired (id, version) cannot
 * be re-registered, re-pinned, viewed or resurrected by a later snapshot, and
 * fails closed when the snapshot contradicts the retirement record:
 *   - snapshot still marks a retired type version current -> fail closed
 *     (would resurrect it as current);
 *   - retired pair absent from the snapshot -> fail closed (tombstone cannot
 *     be applied; a later registration could resurrect it);
 *   - retire extension missing or refuses -> fail closed.
 * Recovery is not performing a live retirement request: the persisted record
 * is the authority, and no in-memory live-reference holds exist in the freshly
 * fenced control generation, so an internal zero-hold guard is supplied to the
 * retire extension. The retire extension's own refusals for kernel material /
 * unknown / current are still respected and mapped to a fail-closed error.
 */
#include "internal/recovery/recovery_internal.h"
#include "internal/type/type_internal.h"

#include <stdlib.h>
#include <string.h>

static lv_err retire_zero_guard_query(void *ctx, const lv_retire_target *target,
                                      lv_retire_query *out, lv_diag *diag)
{
    (void)ctx;
    (void)target;
    if (out == NULL) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.guard");
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return LV_OK;
}

static lv_err apply_one(lvmps_recovery_handle *h,
                        const lv_recovery_anchor *anchor,
                        const lvmps_recovery_pair *pair,
                        const lvmps_recovery_retirement *rec,
                        const lv_type_retire_ops *rops, lv_cell_id actor,
                        lv_diag *diag)
{
    lv_retire_guard_ops guard;
    lv_type_retire_request req;
    lv_type_retire_report rep;
    lv_diag rdiag;
    lv_err err;
    static int guard_ctx = 0;

    (void)h;
    (void)anchor;
    (void)pair;
    memset(&guard, 0, sizeof(guard));
    guard.api_version = LVMPS_RETIRE_API_VERSION;
    guard.struct_size = (uint32_t)sizeof(guard);
    guard.ctx = &guard_ctx;
    guard.query = retire_zero_guard_query;

    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.op.issuance_domain = actor.realm != 0u ? actor.realm : 1u;
    req.op.boot_generation = lvmps_boot_generation();
    req.op.sequence = rec->generation != 0u ? rec->generation : 1u;
    if (req.op.boot_generation == 0u) {
        req.op.boot_generation = 1u;
    }
    req.actor = actor;
    req.guard = &guard;
    req.evidence = rec->evidence;
    if (rec->evidence.len > 0u) {
        req.evidence.data = rec->evidence_buf;
    } else {
        req.evidence.data = NULL;
    }
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    memset(&rdiag, 0, sizeof(rdiag));

    if (rec->kind == LVMPS_RECOVERY_RETIREMENT_KIND_TYPE) {
        req.kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
        req.type_pin.struct_size = (uint32_t)sizeof(req.type_pin);
        req.type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
        req.type_pin.type_id = rec->type_id;
        req.type_pin.type_version = rec->type_version;
        req.type_pin.content_hash = rec->type_content_hash;
        err = rops->retire_type(rops->ctx, &req, &rep, &rdiag);
    } else {
        req.kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
        req.checker_id = rec->checker_id;
        req.checker_id_hash = rec->checker_id_hash;
        req.checker_version = rec->checker_version;
        err = rops->retire_checker(rops->ctx, &req, &rep, &rdiag);
    }
    if (err == LV_OK && rep.tombstone == 1u &&
        (rep.outcome == (uint32_t)LV_RETIRE_OUTCOME_RETIRED ||
         rep.outcome == (uint32_t)LV_RETIRE_OUTCOME_ALREADY_RETIRED)) {
        return LV_OK;
    }
    /* Any refusal is a fail-closed conflict between the structure retirement
     * record and the snapshot/type system. */
    if (rdiag.reason == (lv_reason)LV_REASON_TYPE_MISMATCH) {
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.apply");
    }
    return lvmps_recovery_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                               LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                               "retirement.apply");
}

lv_err lvmps_recovery_apply_retirements(lvmps_recovery_handle *h,
                                        const lv_recovery_anchor *anchor,
                                        const lvmps_recovery_pair_list *pairs,
                                        lv_cell_id actor,
                                        uint32_t *out_applied,
                                        lv_diag *diag)
{
    const lv_type_retire_ops *rops;
    uint32_t i;
    uint32_t pass;
    uint32_t applied = 0u;

    if (out_applied != NULL) {
        *out_applied = 0u;
    }
    if (h == NULL || anchor == NULL || pairs == NULL || out_applied == NULL ||
        h->cfg.type_system == NULL || h->cfg.store == NULL ||
        h->cfg.store_handle == NULL) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "retirement.apply");
    }
    if (pairs->count == 0u) {
        return LV_OK;
    }
    rops = lvmps_type_plugin_retire_ops(h->cfg.type_system->ctx);
    if (rops == NULL || rops->api_version != LVMPS_RETIRE_API_VERSION ||
        rops->struct_size < (uint32_t)sizeof(lv_type_retire_ops) ||
        rops->retire_type == NULL || rops->retire_checker == NULL) {
        return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                   "retirement.apply");
    }
    for (pass = 0u; pass < 2u; ++pass) {
    for (i = 0u; i < pairs->count; ++i) {
        const lvmps_recovery_pair *pair = &pairs->pairs[i];
        lvmps_recovery_retirement rec;
        if ((pass == 0u && pair->kind != LVMPS_RECOVERY_RETIREMENT_KIND_TYPE) ||
            (pass == 1u && pair->kind != LVMPS_RECOVERY_RETIREMENT_KIND_CHECKER)) {
            continue;
        }
        lvmps_recovery_retirement probe;
        char name[128];
        uint8_t *bytes = NULL;
        lv_bytes_out out;
        lv_store_object_read spec;
        lv_store_object_info info;
        lv_diag sdiag;
        lv_err err;

        memset(&probe, 0, sizeof(probe));
        probe.kind = pair->kind;
        probe.type_id = pair->type_id;
        probe.type_version = pair->type_version;
        probe.checker_id_hash = pair->checker_id_hash;
        probe.checker_version = pair->checker_version;
        name[0] = '\0';
        lvmps_recovery_retirement_path(&probe, name, sizeof(name));
        if (name[0] == '\0') {
            return lvmps_recovery_fail(diag, LV_E_INTERNAL,
                                       LV_REASON_INTERNAL,
                                       LVMPS_RECOVERY_DETAIL_ARGS,
                                       "retirement.apply");
        }
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.area = (uint32_t)LV_STORE_AREA_STRUCTURE;
        spec.namespace = LVMPS_RECOVERY_RETIREMENT_PATH_NS;
        spec.name = name;
        spec.revision = anchor->structure_commit;
        memset(&out, 0, sizeof(out));
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        memset(&sdiag, 0, sizeof(sdiag));
        err = h->cfg.store->read_object(h->cfg.store_handle, &spec, &out,
                                        &info, &sdiag);
        if (err == LV_E_ARENA_FULL && out.len > 0u &&
            out.len <= LVMPS_RECOVERY_RETIREMENT_MAX_BYTES) {
            bytes = (uint8_t *)malloc(out.len);
            if (bytes == NULL) {
                return lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                           LV_REASON_CAPACITY,
                                           LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                           "retirement.apply");
            }
            out.buf = bytes;
            out.cap = out.len;
            memset(&info, 0, sizeof(info));
            info.struct_size = (uint32_t)sizeof(info);
            err = h->cfg.store->read_object(h->cfg.store_handle, &spec, &out,
                                            &info, &sdiag);
        }
        if (err != LV_OK) {
            free(bytes);
            /* Missing object: no retirement record at the anchor for this
             * pair. Never turns a missing record into a retirement. */
            if (err == LV_E_STALE_HANDLE ||
                (sdiag.detail != NULL &&
                 strcmp(sdiag.detail, LVMPS_STORE_DETAIL_OBJECT_MISSING) == 0)) {
                continue;
            }
            if (diag != NULL) {
                *diag = sdiag;
            }
            return err;
        }
        if (out.len > LVMPS_RECOVERY_RETIREMENT_MAX_BYTES || out.len == 0u) {
            free(bytes);
            return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                       "retirement.apply");
        }
        memset(&rec, 0, sizeof(rec));
        {
            lv_bytes_in bin;
            bin.ptr = out.buf;
            bin.len = out.len;
            err = lvmps_recovery_retirement_decode(bin, &rec, diag);
        }
        free(bytes);
        if (err != LV_OK) {
            return err;
        }
        /* The record must describe exactly the pair whose path we probed. */
        if (rec.kind != pair->kind ||
            (rec.kind == LVMPS_RECOVERY_RETIREMENT_KIND_TYPE &&
             (rec.type_id != pair->type_id ||
              rec.type_version != pair->type_version)) ||
            (rec.kind == LVMPS_RECOVERY_RETIREMENT_KIND_CHECKER &&
             (rec.checker_id_hash != pair->checker_id_hash ||
              rec.checker_version != pair->checker_version))) {
            return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                       "retirement.apply");
        }
        /* A snapshot that still presents a retired type version as current
         * would resurrect it: fail closed, never silently choose a side. */
        if (rec.kind == LVMPS_RECOVERY_RETIREMENT_KIND_TYPE &&
            pair->registered != 0u) {
            return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                                       "retirement.current");
        }
        err = apply_one(h, anchor, pair, &rec, rops, actor, diag);
        if (err != LV_OK) {
            return err;
        }
        applied += 1u;
    }
    }
    *out_applied = applied;
    return LV_OK;
}
