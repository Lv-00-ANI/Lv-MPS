/* lv-MPS v1.11 M6a.B: outbox send, query, retry and compensation paths.
 *
 * Implements the D13 12.3 retry table and the outbox.h state machine:
 *   - send() persists SENT BEFORE invoking the adapter outside all locks;
 *     result persistence failure never reports completion (UNKNOWN/persisted=0);
 *   - query() is read-only; COMPLETED/NOT_HAPPENED require explicit evidence;
 *     PARTIAL/INDETERMINATE/EVIDENCE_UNAVAILABLE/timeout stay pending;
 *   - retry() applies the 2x2 queryable/idempotent policy: queryable records
 *     query first (query failure never allows replay); not-queryable records
 *     replay only when idempotent with valid scope+dedup key and NEW auth_ref;
 *     terminal records are idempotent no-ops; expired/exhausted refusals never
 *     send; blind retries are refused with outbox.blind_retry_disallowed;
 *   - compensate() is a forward external action for an applied effect
 *     (CONFIRMED or RESOLVED COMMITTED); verified compensation becomes
 *     RESOLVED(ROLLED_BACK) = happened and compensated, never "not happened".
 * Adapter callbacks run outside the outbox lock and never decide state; all
 * evidence/outcome enums and identities are validated by the host.
 */
#include "internal/outbox/outbox_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- utilities */

static lv_err snd_args(lv_diag *diag, const char *loc)
{
    return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LVMPS_OUTBOX_DETAIL_ARGS, loc);
}

static lv_err snd_storage(lv_diag *diag, const char *loc)
{
    return ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                   LVMPS_OUTBOX_DETAIL_STORAGE, loc);
}

static lv_err snd_not_persisted(lv_diag *diag, const char *loc)
{
    return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   LVMPS_OUTBOX_DETAIL_NOT_PERSISTED, loc);
}

static lv_err snd_deadline(lv_diag *diag, const char *loc)
{
    return ob_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                   LVMPS_OUTBOX_DETAIL_DEADLINE_EXPIRED, loc);
}

lv_err ob_emit_storage_fault(lv_outbox *ob, const ob_record *rec,
                             lv_diag *diag)
{
    lv_evidence ev;
    memset(&ev, 0, sizeof(ev));
    return ob_emit_fault_rec(ob, rec, (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                             (uint32_t)LV_FAULT_CAT_STORAGE_DEGRADED,
                             (uint32_t)LV_REASON_UNKNOWN_OUTCOME, ev,
                             LVMPS_OUTBOX_DETAIL_STORAGE, 1u, diag);
}

static lv_err emit_adapter_fault(lv_outbox *ob, const ob_record *rec,
                                 lv_diag *diag)
{
    lv_evidence ev;
    memset(&ev, 0, sizeof(ev));
    return ob_emit_fault_rec(ob, rec, (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                             (uint32_t)LV_FAULT_CAT_OUTBOX_UNAVAILABLE,
                             (uint32_t)LV_REASON_UNKNOWN_OUTCOME, ev,
                             LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED, 1u, diag);
}

static void clear_attempt_flags(ob_record *rec)
{
    rec->flags &= ~(uint32_t)(LV_OUTBOX_FLAG_RECEIPT_VERIFIED |
                              LV_OUTBOX_FLAG_EXTERNAL_ACCEPTED |
                              LV_OUTBOX_FLAG_EXTERNAL_EXECUTED |
                              LV_OUTBOX_FLAG_QUERY_PROVEN_NOT_HAPPENED |
                              LV_OUTBOX_FLAG_DEADLINE_EXCEEDED |
                              LV_OUTBOX_FLAG_CONFLICT_ISOLATED |
                              LV_OUTBOX_FLAG_RESOLVED_BY_BACKFILL |
                              LV_OUTBOX_FLAG_RESOLVED_BY_QUERY |
                              LV_OUTBOX_FLAG_RESOLVED_BY_COMPENSATION);
    rec->conflict_isolated = 0u;
}

static void clear_external(ob_record *rec)
{
    rec->external_ref[0] = '\0';
    rec->external_ref_hash = 0u;
    memset(&rec->receipt, 0, sizeof(rec->receipt));
}

/* Run the configured clock after an adapter call; fall back to the request
 * time if the clock is unavailable or crossed a boot generation. */
static lv_mono_time post_call_now(const lv_outbox *ob, lv_mono_time fallback)
{
    lv_mono_time t;
    memset(&t, 0, sizeof(t));
    if (ob->clock != NULL && ob->clock(ob->clock_ctx, &t) == LV_OK &&
        t.boot_generation == fallback.boot_generation &&
        t.boot_generation != 0u) {
        return t;
    }
    return fallback;
}

/* ---------------------------------------------------------- send path */

lv_err ob_send_armed(lv_outbox *ob, ob_record *rec, uint64_t exec_gen,
                     uint64_t claim_id, lv_mono_time now,
                     lv_mono_time deadline, uint32_t budget_steps,
                     uint32_t req_dur, const lv_evidence *req_ev,
                     lv_outbox_send_result *out, lv_diag *diag)
{
    ob_adapter *ad = NULL;
    ob_record tmp;
    lv_err err;
    lv_outbox_adapter_send_request sreq;
    lv_outbox_adapter_send_result sres;
    lv_evidence call_ev;
    lv_mono_time rd;
    lv_mono_time now2;
    ob_ev ev_in;
    uint32_t adapter_outcome = 0u;
    uint32_t result_flags = 0u;
    uint32_t new_state;
    uint32_t new_pending;
    uint32_t new_resolution;
    uint32_t new_flags;
    uint32_t new_result_flags = 0u;
    const char *err_detail = NULL;
    lv_reason err_reason = LV_REASON_NONE;
    lv_err ret_err = LV_OK;
    int valid;
    int timeout = 0;
    int outcome;
    ob_ev rc_dec;
    ob_ev cv_dec;
    int rc_valid = 0;
    int ev_valid = 0;
    int ext_ok = 1;
    ob_ev new_receipt;
    ob_ev new_evidence;
    char new_ext_ref[LVMPS_OUTBOX_EXTERNAL_REF_MAX + 1u];
    uint64_t new_ext_hash = 0u;
    int persist_ok;
    uint64_t before_gen;

    memset(out, 0, sizeof(*out));
    memset(&sres, 0, sizeof(sres));
    memset(&new_receipt, 0, sizeof(new_receipt));
    memset(&new_evidence, 0, sizeof(new_evidence));
    new_ext_ref[0] = '\0';

    if (rec->state != LV_OUTBOX_ARMED) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_STATE, "outbox.send");
        return err;
    }
    if (rec->send_claim_owner != exec_gen || rec->send_claim_id != claim_id ||
        claim_id == 0u) {
        return ob_fail(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                       LVMPS_OUTBOX_DETAIL_SEND_CLAIMED, "outbox.send");
    }
    if (rec->persisted == 0u ||
        (rec->flags & (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED) != 0u) {
        return snd_not_persisted(diag, "outbox.send");
    }
    if (rec->attempts >= rec->max_attempts) {
        return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_OUTBOX_DETAIL_RETRY_EXHAUSTED, "outbox.send");
    }

    /* Overall deadline / per-attempt response bound before any send. */
    rd = rec->response_deadline;
    if (deadline.ns != 0u || deadline.boot_generation != 0u) {
        int dst = ob_deadline_state(now, deadline, diag);
        if (dst != 0) {
            tmp = *rec;
            tmp.record_generation = rec->record_generation + 1u;
            tmp.state = LV_OUTBOX_PENDING;
            tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_DEADLINE_EXCEEDED;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_DEADLINE_EXCEEDED;
            tmp.flags &= ~(uint32_t)LV_OUTBOX_FLAG_RECEIPT_VERIFIED;
            tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
            tmp.send_claim_owner = 0u;
            tmp.send_claim_id = 0u;
            tmp.updated_at = now;
            tmp.last_status = (uint32_t)LV_E_LEASE_EXPIRED;
            tmp.last_reason = (uint32_t)LV_REASON_LEASE_EXPIRED;
            err = ob_persist_record(ob, &tmp, req_dur, diag);
            if (err != LV_OK) {
                tmp.persisted = 0u;
                tmp.achieved_durability = 0u;
                tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            }
            *rec = tmp;
            rec->claim_active = 0u;
            if (err == LV_OK) {
                ob->stats.pending += 1u;
            }
            (void)snd_deadline(diag, "outbox.send");
            out->flags = (uint32_t)LV_OUTBOX_SEND_FLAG_DEADLINE_EXPIRED |
                         (uint32_t)LV_OUTBOX_SEND_FLAG_PENDING;
            if (err != LV_OK) {
                out->flags |= (uint32_t)LV_OUTBOX_SEND_FLAG_PERSIST_FAILED;
            }
            ob_materialize(rec, &out->record);
            ob_diag_copy(&out->diag, diag);
            return LV_E_LEASE_EXPIRED;
        }
    }
    if (rd.ns != 0u || rd.boot_generation != 0u) {
        if (ob_deadline_state(now, rd, diag) != 0) {
            tmp = *rec;
            tmp.record_generation = rec->record_generation + 1u;
            tmp.state = LV_OUTBOX_PENDING;
            tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_DEADLINE_EXCEEDED;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_DEADLINE_EXCEEDED;
            tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
            tmp.send_claim_owner = 0u;
            tmp.send_claim_id = 0u;
            tmp.updated_at = now;
            tmp.last_status = (uint32_t)LV_E_LEASE_EXPIRED;
            tmp.last_reason = (uint32_t)LV_REASON_LEASE_EXPIRED;
            err = ob_persist_record(ob, &tmp, req_dur, diag);
            if (err != LV_OK) {
                tmp.persisted = 0u;
                tmp.achieved_durability = 0u;
                tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            }
            *rec = tmp;
            rec->claim_active = 0u;
            if (err == LV_OK) {
                ob->stats.pending += 1u;
            }
            (void)snd_deadline(diag, "outbox.send");
            out->flags = (uint32_t)LV_OUTBOX_SEND_FLAG_DEADLINE_EXPIRED |
                         (uint32_t)LV_OUTBOX_SEND_FLAG_PENDING;
            if (err != LV_OK) {
                out->flags |= (uint32_t)LV_OUTBOX_SEND_FLAG_PERSIST_FAILED;
            }
            ob_materialize(rec, &out->record);
            ob_diag_copy(&out->diag, diag);
            return LV_E_LEASE_EXPIRED;
        }
    }

    /* Resolve the adapter BEFORE persisting SENT: an unavailable/mismatched
     * adapter is a known pre-send failure with no external effect. */
    ad = ob_find_adapter_ptr(ob, rec->adapter_id_hash, rec->adapter_version);
    if (ad == NULL || ad->ops == NULL || ad->ops->id == NULL ||
        ad->ops->send == NULL || strcmp(ad->id, rec->adapter_id) != 0 ||
        ad->id_hash != rec->adapter_id_hash ||
        ad->version != rec->adapter_version ||
        (ad->caps & LV_OUTBOX_ADAPTER_CAP_SEND) == 0u) {
        const char *det = ad == NULL ? LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE
                                     : LVMPS_OUTBOX_DETAIL_ADAPTER_MISMATCH;
        tmp = *rec;
        tmp.record_generation = rec->record_generation + 1u;
        tmp.state = LV_OUTBOX_PENDING;
        tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_ADAPTER_UNAVAILABLE;
        tmp.send_claim_owner = 0u;
        tmp.send_claim_id = 0u;
        tmp.updated_at = now;
        tmp.last_status = (uint32_t)LV_E_NOT_READY;
        tmp.last_reason = (uint32_t)LV_REASON_NOT_READY;
        err = ob_persist_record(ob, &tmp, req_dur, diag);
        if (err != LV_OK) {
            tmp.persisted = 0u;
            tmp.achieved_durability = 0u;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            *rec = tmp;
            rec->claim_active = 0u;
            (void)ob_emit_storage_fault(ob, rec, diag);
            (void)snd_storage(diag, "outbox.send");
            out->flags = (uint32_t)LV_OUTBOX_SEND_FLAG_ADAPTER_UNAVAILABLE |
                         (uint32_t)LV_OUTBOX_SEND_FLAG_PENDING |
                         (uint32_t)LV_OUTBOX_SEND_FLAG_PERSIST_FAILED;
            ob_materialize(rec, &out->record);
            ob_diag_copy(&out->diag, diag);
            return LV_E_NOT_READY;
        }
        *rec = tmp;
        rec->claim_active = 0u;
        ob->stats.pending += 1u;
        (void)emit_adapter_fault(ob, rec, diag);
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, det,
                      "outbox.send");
        out->flags = (uint32_t)LV_OUTBOX_SEND_FLAG_ADAPTER_UNAVAILABLE |
                     (uint32_t)LV_OUTBOX_SEND_FLAG_PENDING;
        ob_materialize(rec, &out->record);
        ob_diag_copy(&out->diag, diag);
        return err;
    }

    /* Persist SENT BEFORE invoking the adapter (crash mid-send is visible as
     * SENT/unknown, never as an unsent intent). */
    tmp = *rec;
    tmp.record_generation = rec->record_generation + 1u;
    clear_attempt_flags(&tmp);
    clear_external(&tmp);
    tmp.state = LV_OUTBOX_SENT;
    tmp.pending_reason = LV_OUTBOX_PENDING_NONE;
    tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_SEND_ATTEMPTED;
    tmp.send_attempted = 1u;
    tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
    tmp.attempts = rec->attempts + 1u;
    tmp.adapter_caps = ad->caps;
    tmp.updated_at = now;
    tmp.last_status = (uint32_t)LV_OK;
    tmp.last_reason = (uint32_t)LV_REASON_NONE;
    err = ob_persist_record(ob, &tmp, req_dur, diag);
    if (err != LV_OK) {
        rec->persisted = 0u;
        rec->achieved_durability = 0u;
        rec->flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        (void)ob_emit_storage_fault(ob, rec, diag);
        (void)snd_storage(diag, "outbox.send");
        out->flags = (uint32_t)LV_OUTBOX_SEND_FLAG_PERSIST_FAILED;
        ob_materialize(rec, &out->record);
        ob_diag_copy(&out->diag, diag);
        return LV_E_NOT_READY;
    }
    *rec = tmp;
    rec->persisted = 1u;
    rec->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
    rec->claim_active = 1u;
    before_gen = rec->record_generation;

    /* Build the adapter call (all borrowed for the call only). */
    memset(&sreq, 0, sizeof(sreq));
    if (req_ev != NULL && (req_ev->kind != 0u || req_ev->len > 0u)) {
        memset(&ev_in, 0, sizeof(ev_in));
        (void)ob_ev_from_input(&ev_in, req_ev);
        call_ev = ob_ev_view(&ev_in);
    } else {
        call_ev = ob_ev_view(&rec->evidence);
    }
    sreq.struct_size = (uint32_t)sizeof(sreq);
    sreq.op = rec->op;
    sreq.outbox_record_id = rec->record_id;
    sreq.contribution_id = rec->contribution_id;
    sreq.fault_id = rec->fault_id;
    sreq.execution_generation = rec->execution_generation;
    sreq.target_ref = rec->target_ref;
    sreq.target_ref_hash = rec->target_ref_hash;
    sreq.target_generation = rec->target_generation;
    sreq.expected_version = rec->expected_version;
    sreq.payload.ptr = rec->payload;
    sreq.payload.len = rec->payload_len;
    sreq.payload_codec = rec->payload_codec;
    sreq.input_version = rec->input_version;
    sreq.idempotency_scope = rec->idempotent != 0u ? rec->idem_scope : NULL;
    sreq.idempotency_scope_hash =
        rec->idempotent != 0u ? rec->idem_scope_hash : 0u;
    sreq.dedup_key = rec->idempotent != 0u ? rec->dedup_key : NULL;
    sreq.dedup_key_hash = rec->idempotent != 0u ? rec->dedup_key_hash : 0u;
    sreq.idempotent = rec->idempotent;
    sreq.queryable = rec->queryable;
    sreq.deadline = rd.ns != 0u || rd.boot_generation != 0u ? rd : deadline;
    sreq.now = now;
    sreq.attempts = rec->attempts;
    sreq.budget_steps = budget_steps == 0u ? 1u : budget_steps;
    sreq.evidence = call_ev;
    memset(&sres, 0, sizeof(sres));
    sres.struct_size = (uint32_t)sizeof(sres);

    if (ob->stats.sends != UINT64_MAX) {
        ob->stats.sends += 1u;
    }
    (void)pthread_mutex_unlock(&ob->lock);
    (void)ad->ops->send(ad->ops->ctx, &sreq, &sres);
    (void)pthread_mutex_lock(&ob->lock);

    /* Defensive: the record must still be our in-flight SENT snapshot. */
    if (rec->state != LV_OUTBOX_SENT || !rec->claim_active ||
        rec->record_generation != before_gen ||
        rec->send_claim_owner != exec_gen || rec->send_claim_id != claim_id) {
        return ob_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE,
                       LVMPS_OUTBOX_DETAIL_STATE, "outbox.send");
    }
    now2 = post_call_now(ob, now);

    valid = sres.struct_size == (uint32_t)sizeof(sres) &&
            (sres.flags & (uint32_t)(~0x7Fu)) == 0u &&
            sres.outcome <= (uint32_t)LV_OUTBOX_SEND_FAILED &&
            sres.outcome != (uint32_t)LV_OUTBOX_SEND_NONE;
    if (valid) {
        adapter_outcome = sres.outcome;
    }
    if (rd.ns != 0u || rd.boot_generation != 0u) {
        if (now2.boot_generation != rd.boot_generation ||
            now2.ns >= rd.ns) {
            timeout = 1;
        }
    }
    new_flags = rec->flags;
    new_pending = (uint32_t)LV_OUTBOX_PENDING_NONE;
    new_resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
    new_state = LV_OUTBOX_UNKNOWN;
    new_receipt = rec->receipt;
    new_evidence = rec->evidence;
    new_ext_ref[0] = '\0';
    new_ext_hash = 0u;

    if (timeout) {
        new_state = LV_OUTBOX_UNKNOWN;
        new_flags |= (uint32_t)LV_OUTBOX_FLAG_DEADLINE_EXCEEDED;
        err_detail = LVMPS_OUTBOX_DETAIL_ADAPTER_TIMEOUT;
        err_reason = LV_REASON_UNKNOWN_OUTCOME;
        ret_err = LV_E_NOT_READY;
    } else if (!valid) {
        new_state = LV_OUTBOX_UNKNOWN;
        err_detail = LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED;
        err_reason = LV_REASON_UNKNOWN_OUTCOME;
        ret_err = LV_E_NOT_READY;
    } else {
        int status_ok = sres.status == LV_OK;
        uint32_t sf = sres.flags;
        int partial = (sf & (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_PARTIAL) != 0u;
        int no_effect =
            (sf & (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_NO_EFFECT_GUARANTEED) != 0u;
        int verified = (sf & (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED) != 0u;
        outcome = (int)sres.outcome;
        memset(&rc_dec, 0, sizeof(rc_dec));
        memset(&cv_dec, 0, sizeof(cv_dec));
        rc_valid = ob_ev_from_input(&rc_dec, &sres.receipt);
        ev_valid = 1;
        ext_ok = 1;
        if (sres.external_ref != NULL && sres.external_ref[0] != '\0') {
            if (!ob_str_valid(sres.external_ref, LVMPS_OUTBOX_EXTERNAL_REF_MAX)) {
                ext_ok = 0;
            }
        }
        if (!rc_valid || !ev_valid || !ext_ok) {
            new_state = LV_OUTBOX_UNKNOWN;
            err_detail = LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED;
            err_reason = LV_REASON_UNKNOWN_OUTCOME;
            ret_err = LV_E_NOT_READY;
        } else if (!status_ok &&
                   !(no_effect &&
                     (outcome == (int)LV_OUTBOX_SEND_NOT_CONNECTED ||
                      outcome == (int)LV_OUTBOX_SEND_NOT_SENT ||
                      outcome == (int)LV_OUTBOX_SEND_FAILED))) {
            new_state = LV_OUTBOX_UNKNOWN;
            err_detail = LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED;
            err_reason = LV_REASON_UNKNOWN_OUTCOME;
            ret_err = LV_E_NOT_READY;
        } else if (outcome == (int)LV_OUTBOX_SEND_NOT_CONNECTED ||
                   outcome == (int)LV_OUTBOX_SEND_NOT_SENT) {
            new_state = LV_OUTBOX_NOT_SENT;
            new_flags &= ~(uint32_t)LV_OUTBOX_FLAG_RECEIPT_VERIFIED;
            err_detail = NULL;
            ret_err = LV_OK;
        } else if (outcome == (int)LV_OUTBOX_SEND_FAILED) {
            if (no_effect) {
                new_state = LV_OUTBOX_NOT_SENT;
                err_detail = NULL;
                ret_err = LV_OK;
            } else {
                new_state = LV_OUTBOX_UNKNOWN;
                err_detail = LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED;
                err_reason = LV_REASON_UNKNOWN_OUTCOME;
                ret_err = LV_E_NOT_READY;
            }
        } else if (outcome == (int)LV_OUTBOX_SEND_ACCEPTED) {
            new_state = partial ? LV_OUTBOX_UNKNOWN : LV_OUTBOX_SENT;
            if (partial) {
                err_detail = LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED;
                err_reason = LV_REASON_UNKNOWN_OUTCOME;
                ret_err = LV_E_NOT_READY;
            } else {
                new_flags |= (uint32_t)LV_OUTBOX_FLAG_EXTERNAL_ACCEPTED;
                err_detail = NULL;
                ret_err = LV_OK;
            }
        } else if (outcome == (int)LV_OUTBOX_SEND_EXECUTED) {
            if (partial) {
                new_state = LV_OUTBOX_UNKNOWN;
                err_detail = LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED;
                err_reason = LV_REASON_UNKNOWN_OUTCOME;
                ret_err = LV_E_NOT_READY;
            } else if (verified && rc_valid && rc_dec.len > 0u) {
                new_state = LV_OUTBOX_CONFIRMED;
                new_flags |= (uint32_t)LV_OUTBOX_FLAG_RECEIPT_VERIFIED |
                             (uint32_t)LV_OUTBOX_FLAG_EXTERNAL_EXECUTED;
                new_resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
                new_receipt = rc_dec;
                err_detail = NULL;
                ret_err = LV_OK;
            } else {
                new_state = LV_OUTBOX_SENT;
                new_flags |= (uint32_t)LV_OUTBOX_FLAG_EXTERNAL_EXECUTED;
                err_detail = NULL;
                ret_err = LV_OK;
            }
        } else {
            new_state = LV_OUTBOX_UNKNOWN;
            err_detail = LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED;
            err_reason = LV_REASON_UNKNOWN_OUTCOME;
            ret_err = LV_E_NOT_READY;
        }
        if (valid) {
            new_receipt = rc_valid ? rc_dec : rec->receipt;
            if (ev_valid && !ob_ev_empty(&cv_dec)) {
                new_evidence = cv_dec;
            }
            if (ext_ok && sres.external_ref != NULL &&
                sres.external_ref[0] != '\0' &&
                (new_state == LV_OUTBOX_SENT ||
                 new_state == LV_OUTBOX_CONFIRMED ||
                 new_state == LV_OUTBOX_UNKNOWN)) {
                (void)ob_str_copy(new_ext_ref, sizeof(new_ext_ref),
                                  sres.external_ref);
                new_ext_hash = ob_hash_str(new_ext_ref);
            }
        }
    }
    if (new_state == LV_OUTBOX_UNKNOWN) {
        new_pending = (uint32_t)LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN;
    } else if (new_state == LV_OUTBOX_PENDING) {
        new_pending = (uint32_t)LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN;
    }

    /* Commit the send result. Persistence failure => UNKNOWN/persisted=0,
     * never CONFIRMED/SENT-reported-complete. */
    tmp = *rec;
    tmp.record_generation = rec->record_generation + 1u;
    tmp.state = new_state;
    tmp.pending_reason = new_pending;
    tmp.resolution = new_resolution;
    tmp.flags = new_flags;
    tmp.receipt = new_receipt;
    tmp.evidence = new_evidence;
    if (new_ext_ref[0] != '\0') {
        (void)ob_str_copy(tmp.external_ref, sizeof(tmp.external_ref),
                          new_ext_ref);
        tmp.external_ref_hash = new_ext_hash;
    }
    tmp.send_claim_owner = 0u;
    tmp.send_claim_id = 0u;
    tmp.updated_at = now2;
    tmp.last_status = (uint32_t)ret_err;
    tmp.last_reason = (uint32_t)err_reason;
    persist_ok = 1;
    err = ob_persist_record(ob, &tmp, req_dur, diag);
    if (err != LV_OK) {
        persist_ok = 0;
        tmp.state = LV_OUTBOX_UNKNOWN;
        tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_STORAGE_DEGRADED;
        tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
        tmp.flags &= ~(uint32_t)(LV_OUTBOX_FLAG_RECEIPT_VERIFIED |
                                 LV_OUTBOX_FLAG_QUERY_PROVEN_NOT_HAPPENED |
                                 LV_OUTBOX_FLAG_RESOLVED_BY_BACKFILL |
                                 LV_OUTBOX_FLAG_RESOLVED_BY_QUERY |
                                 LV_OUTBOX_FLAG_RESOLVED_BY_COMPENSATION);
        tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED |
                     (uint32_t)LV_OUTBOX_FLAG_SEND_ATTEMPTED;
        tmp.persisted = 0u;
        tmp.achieved_durability = 0u;
        tmp.record_digest = ob_record_canonical_digest(&tmp);
        tmp.last_status = (uint32_t)LV_E_NOT_READY;
        tmp.last_reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
        ret_err = LV_E_NOT_READY;
        err_reason = LV_REASON_UNKNOWN_OUTCOME;
        err_detail = LVMPS_OUTBOX_DETAIL_STORAGE;
    }
    *rec = tmp;
    rec->claim_active = 0u;
    rec->persisted = persist_ok ? 1u : 0u;
    if (!persist_ok) {
        (void)ob_emit_storage_fault(ob, rec, diag);
        (void)snd_storage(diag, "outbox.send");
    }

    /* Result flags describe the outcome actually recorded. */
    if (!persist_ok) {
        new_result_flags = (uint32_t)LV_OUTBOX_SEND_FLAG_UNKNOWN |
                           (uint32_t)LV_OUTBOX_SEND_FLAG_PERSIST_FAILED;
    } else {
        switch (rec->state) {
        case LV_OUTBOX_CONFIRMED:
            new_result_flags = (uint32_t)LV_OUTBOX_SEND_FLAG_CONFIRMED;
            break;
        case LV_OUTBOX_SENT:
            new_result_flags = (uint32_t)LV_OUTBOX_SEND_FLAG_SENT;
            if ((rec->flags & (uint32_t)LV_OUTBOX_FLAG_EXTERNAL_ACCEPTED) != 0u) {
                new_result_flags |= (uint32_t)LV_OUTBOX_SEND_FLAG_ACCEPTED;
            }
            break;
        case LV_OUTBOX_NOT_SENT:
            new_result_flags = (uint32_t)LV_OUTBOX_SEND_FLAG_NOT_SENT;
            break;
        default:
            new_result_flags = (uint32_t)LV_OUTBOX_SEND_FLAG_UNKNOWN;
            break;
        }
    }
    if (timeout && persist_ok &&
        rec->state == LV_OUTBOX_UNKNOWN) {
        new_result_flags |= (uint32_t)LV_OUTBOX_SEND_FLAG_DEADLINE_EXPIRED;
    }
    result_flags = new_result_flags;

    if (persist_ok) {
        if (rec->state == LV_OUTBOX_CONFIRMED) {
            ob->stats.confirmed += 1u;
        } else if (rec->state == LV_OUTBOX_UNKNOWN) {
            ob->stats.unknown += 1u;
        } else if (rec->state == LV_OUTBOX_NOT_SENT) {
            ob->stats.not_sent += 1u;
        }
        if (rec->state == LV_OUTBOX_UNKNOWN && !timeout &&
            err_detail != NULL) {
            (void)emit_adapter_fault(ob, rec, diag);
        }
        if ((rec->flags & (uint32_t)LV_OUTBOX_FLAG_FAULT_REPORT) != 0u &&
            rec->fault_id != 0u) {
            uint32_t rstate = 0u;
            uint32_t kind = (uint32_t)LV_FAULT_AUDIT_EXTERNAL_RESULT;
            if (rec->state == LV_OUTBOX_CONFIRMED) {
                rstate = (uint32_t)LV_FAULT_REPORT_EXTERNAL_CONFIRMED;
            } else if (rec->state == LV_OUTBOX_NOT_SENT) {
                rstate = (uint32_t)LV_FAULT_REPORT_EXTERNAL_FAILED;
            } else if (rec->state == LV_OUTBOX_UNKNOWN) {
                rstate = (uint32_t)LV_FAULT_REPORT_EXTERNAL_UNKNOWN;
            }
            if (rstate != 0u) {
                lv_evidence aev = ob_ev_view(&rec->evidence);
                lv_err aerr = ob_fault_audit_external(ob, rec, rstate, kind,
                                                      aev,
                                                      "outbox.external_result",
                                                      diag);
                if (aerr != LV_OK && ret_err == LV_OK) {
                    ret_err = ob_fail(diag, LV_E_ARENA_FULL,
                                      LV_REASON_CAPACITY,
                                      LVMPS_OUTBOX_DETAIL_FAULT_UNRECORDED,
                                      "outbox.send");
                    ob_diag_flag(diag, LV_DIAG_FLAG_FAULT_UNRECORDED);
                }
            }
        }
    }

    if (ret_err != LV_OK) {
        if (diag->status == LV_OK || diag->detail == NULL ||
            diag->detail != err_detail) {
            ret_err = ob_fail(diag, ret_err == LV_E_ARENA_FULL
                                          ? LV_E_ARENA_FULL
                                          : LV_E_NOT_READY,
                              ret_err == LV_E_ARENA_FULL ? LV_REASON_CAPACITY
                                                         : err_reason,
                              err_detail, "outbox.send");
        }
    } else {
        ob_ok_detail(diag, NULL);
    }
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = result_flags;
    out->adapter_outcome = adapter_outcome;
    ob_materialize(rec, &out->record);
    out->evidence = (rec->state == LV_OUTBOX_CONFIRMED)
                        ? ob_ev_view(&rec->receipt)
                        : ob_ev_view(&rec->evidence);
    ob_diag_copy(&out->diag, diag);
    return ret_err;
}

lv_err ob_op_send(lv_outbox *ob, const lv_outbox_send_request *r,
                  lv_outbox_send_result *out, lv_diag *diag)
{
    ob_record *rec = NULL;
    lv_mono_time now;
    lv_mono_time deadline;
    uint32_t req_dur = 0u;
    ob_ev evtmp;
    lv_err err;

    if (ob == NULL || r == NULL || out == NULL) {
        return snd_args(diag, "outbox.send");
    }
    memset(out, 0, sizeof(*out));
    if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u || r->execution_generation == 0u ||
        r->send_claim_id == 0u) {
        return snd_args(diag, "outbox.send");
    }
    if (!ob_ev_from_input(&evtmp, &r->evidence)) {
        return snd_args(diag, "outbox.send");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return snd_args(diag, "outbox.send");
    }
    err = ob_now(ob, &r->now, &now, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_resolve(ob, r->record_id, r->op, &rec, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_check_expected(rec, r->expected_record_generation, diag);
    if (err != LV_OK) {
        ob_materialize(rec, &out->record);
        goto done;
    }
    err = ob_required_dur(ob, r->required_durability, rec->required_durability,
                          &req_dur, diag);
    if (err != LV_OK) {
        ob_materialize(rec, &out->record);
        goto done;
    }
    deadline = r->deadline.ns != 0u || r->deadline.boot_generation != 0u
                   ? r->deadline
                   : rec->deadline;
    err = ob_send_armed(ob, rec, r->execution_generation, r->send_claim_id,
                        now, deadline, r->budget_steps, req_dur, &r->evidence,
                        out, diag);
    ob_diag_copy(&out->diag, diag);

done:
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* ---------------------------------------------------------- query path */

static lv_err query_persist_pending(lv_outbox *ob, ob_record *rec,
                                    lv_mono_time now, uint32_t req_dur,
                                    uint32_t pending_reason, lv_diag *diag,
                                    int *out_persisted)
{
    ob_record tmp;
    lv_err err;
    if (out_persisted != NULL) {
        *out_persisted = 1;
    }
    tmp = *rec;
    tmp.record_generation = rec->record_generation + 1u;
    if (tmp.state == LV_OUTBOX_SENT || tmp.state == LV_OUTBOX_UNKNOWN ||
        tmp.state == LV_OUTBOX_NOT_SENT) {
        tmp.state = LV_OUTBOX_PENDING;
        tmp.pending_reason = pending_reason;
    } else if (tmp.state == LV_OUTBOX_PENDING &&
               tmp.pending_reason == (uint32_t)LV_OUTBOX_PENDING_NONE) {
        tmp.pending_reason = pending_reason;
    }
    tmp.send_claim_owner = 0u;
    tmp.send_claim_id = 0u;
    tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
    tmp.updated_at = now;
    tmp.last_status = (uint32_t)LV_E_NOT_READY;
    tmp.last_reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    err = ob_persist_record(ob, &tmp, req_dur, diag);
    if (err != LV_OK) {
        tmp.persisted = 0u;
        tmp.achieved_durability = 0u;
        tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        if (out_persisted != NULL) {
            *out_persisted = 0;
        }
    }
    *rec = tmp;
    rec->claim_active = 0u;
    return err;
}

lv_err ob_query_record(lv_outbox *ob, ob_record *rec, lv_mono_time now,
                       lv_mono_time deadline, uint32_t budget_steps,
                       uint32_t req_dur, const lv_evidence *req_ev,
                       lv_outbox_query_result *out, lv_diag *diag)
{
    ob_adapter *ad;
    lv_outbox_adapter_query_request qreq;
    lv_outbox_adapter_query_result qres;
    lv_evidence call_ev;
    ob_ev ev_in;
    lv_mono_time rd;
    lv_mono_time now2;
    ob_record tmp;
    ob_ev qev;
    uint32_t outcome = 0u;
    int valid;
    int q_ev_ok = 0;
    int timeout = 0;
    int persisted = 1;
    lv_err err;
    uint32_t new_state;
    uint32_t new_flags;
    uint32_t new_resolution;
    lv_err ret_err = LV_OK;
    uint32_t result_flags = 0u;
    char q_ext_ref[LVMPS_OUTBOX_EXTERNAL_REF_MAX + 1u];
    uint64_t q_ext_hash = 0u;

    memset(out, 0, sizeof(*out));
    memset(&qres, 0, sizeof(qres));
    memset(&qev, 0, sizeof(qev));
    q_ext_ref[0] = '\0';

    if (rec->state != LV_OUTBOX_SENT && rec->state != LV_OUTBOX_UNKNOWN &&
        rec->state != LV_OUTBOX_PENDING) {
        return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_OUTBOX_DETAIL_STATE, "outbox.query");
    }
    if (rec->claim_active != 0u) {
        return ob_fail(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                       LVMPS_OUTBOX_DETAIL_SEND_CLAIMED, "outbox.query");
    }
    if (rec->resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
        (rec->flags & (uint32_t)LV_OUTBOX_FLAG_COMPENSATION) != 0u) {
        /* Compensation-pending record: querying the original effect cannot
         * resolve the compensation; keep it pending. */
        return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_OUTBOX_DETAIL_STATE, "outbox.query");
    }
    rd = rec->response_deadline;
    if (rec->queryable == 0u) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_QUERY_UNAVAILABLE, "outbox.query");
        out->flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_UNAVAILABLE;
        goto finish_nochange;
    }
    ad = ob_find_adapter_ptr(ob, rec->adapter_id_hash, rec->adapter_version);
    if (ad == NULL || !ob_adapter_can_query(ad) || ad->ops == NULL ||
        ad->ops->query == NULL || strcmp(ad->id, rec->adapter_id) != 0) {
        (void)query_persist_pending(
            ob, rec, now, req_dur, (uint32_t)LV_OUTBOX_PENDING_QUERY_UNRESOLVED,
            diag, &persisted);
        (void)emit_adapter_fault(ob, rec, diag);
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_QUERY_UNAVAILABLE, "outbox.query");
        out->outcome = (uint32_t)LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE;
        out->flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_UNAVAILABLE;
        if (!persisted) {
            out->flags |= (uint32_t)LV_OUTBOX_QUERY_FLAG_STILL_PENDING;
            err = LV_E_NOT_READY;
            (void)snd_storage(diag, "outbox.query");
        }
        goto finish;
    }

    memset(&qreq, 0, sizeof(qreq));
    if (req_ev != NULL && (req_ev->kind != 0u || req_ev->len > 0u)) {
        memset(&ev_in, 0, sizeof(ev_in));
        (void)ob_ev_from_input(&ev_in, req_ev);
        call_ev = ob_ev_view(&ev_in);
    } else {
        call_ev = ob_ev_view(&rec->evidence);
    }
    qreq.struct_size = (uint32_t)sizeof(qreq);
    qreq.op = rec->op;
    qreq.outbox_record_id = rec->record_id;
    qreq.target_ref = rec->target_ref;
    qreq.target_ref_hash = rec->target_ref_hash;
    qreq.target_generation = rec->target_generation;
    qreq.expected_version = rec->expected_version;
    qreq.idempotency_scope = rec->idempotent != 0u ? rec->idem_scope : NULL;
    qreq.idempotency_scope_hash =
        rec->idempotent != 0u ? rec->idem_scope_hash : 0u;
    qreq.dedup_key = rec->idempotent != 0u ? rec->dedup_key : NULL;
    qreq.dedup_key_hash = rec->idempotent != 0u ? rec->dedup_key_hash : 0u;
    qreq.deadline = rd.ns != 0u || rd.boot_generation != 0u ? rd : deadline;
    qreq.now = now;
    qreq.budget_steps = budget_steps == 0u ? 1u : budget_steps;
    qreq.evidence = call_ev;
    ob->stats.queries += 1u;

    (void)pthread_mutex_unlock(&ob->lock);
    (void)ad->ops->query(ad->ops->ctx, &qreq, &qres);
    (void)pthread_mutex_lock(&ob->lock);
    now2 = post_call_now(ob, now);

    valid = qres.struct_size == (uint32_t)sizeof(qres) &&
            (qres.flags & (uint32_t)(~3u)) == 0u &&
            qres.outcome >= (uint32_t)LV_OUTBOX_QUERY_NOT_HAPPENED &&
            qres.outcome <= (uint32_t)LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE;
    if (valid) {
        outcome = qres.outcome;
        if ((qres.flags & (uint32_t)LV_OUTBOX_QUERY_RESULT_FLAG_EVIDENCE) != 0u) {
            lv_evidence tmp_ev = qres.evidence;
            q_ev_ok = ob_ev_from_input(&qev, &tmp_ev) && qev.len > 0u;
        }
        if (qres.external_ref != NULL && qres.external_ref[0] != '\0' &&
            ob_str_valid(qres.external_ref, LVMPS_OUTBOX_EXTERNAL_REF_MAX)) {
            (void)ob_str_copy(q_ext_ref, sizeof(q_ext_ref),
                              qres.external_ref);
            q_ext_hash = ob_hash_str(q_ext_ref);
        }
    }
    if (rd.ns != 0u || rd.boot_generation != 0u) {
        if (now2.boot_generation != rd.boot_generation || now2.ns >= rd.ns) {
            timeout = 1;
        }
    }
    new_state = rec->state;
    new_flags = rec->flags;
    new_resolution = rec->resolution;

    if (timeout) {
        (void)query_persist_pending(
            ob, rec, now2, req_dur,
            (uint32_t)LV_OUTBOX_PENDING_QUERY_UNRESOLVED, diag, &persisted);
        (void)emit_adapter_fault(ob, rec, diag);
        ret_err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED, "outbox.query");
        result_flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_QUERYED |
                       (uint32_t)LV_OUTBOX_QUERY_FLAG_STILL_PENDING;
        outcome = (uint32_t)LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE;
        if (!persisted) {
            result_flags |= (uint32_t)LV_OUTBOX_QUERY_FLAG_UNAVAILABLE;
            (void)snd_storage(diag, "outbox.query");
        }
        goto finish;
    }
    if (!valid || qres.status != LV_OK) {
        if (valid && (outcome == (uint32_t)LV_OUTBOX_QUERY_PARTIAL ||
                      outcome == (uint32_t)LV_OUTBOX_QUERY_INDETERMINATE ||
                      outcome == (uint32_t)LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE)) {
            /* Valid inconclusive answer from an available adapter: not a
             * fault, evidence unavailable/unresolved, never NOT_HAPPENED. */
            (void)query_persist_pending(
                ob, rec, now2, req_dur,
                (uint32_t)LV_OUTBOX_PENDING_QUERY_UNRESOLVED, diag,
                &persisted);
            ret_err = ob_fail(diag, LV_E_NOT_READY,
                              LV_REASON_UNKNOWN_OUTCOME,
                              LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED,
                              "outbox.query");
            result_flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_QUERYED |
                           (uint32_t)LV_OUTBOX_QUERY_FLAG_STILL_PENDING;
            if (outcome == (uint32_t)LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE) {
                result_flags |= (uint32_t)LV_OUTBOX_QUERY_FLAG_UNAVAILABLE;
            }
            if (!persisted) {
                (void)snd_storage(diag, "outbox.query");
            }
            goto finish;
        }
        /* Callback failure/invalid result: adapter fault, stay pending. */
        (void)query_persist_pending(
            ob, rec, now2, req_dur,
            (uint32_t)LV_OUTBOX_PENDING_QUERY_UNRESOLVED, diag, &persisted);
        (void)emit_adapter_fault(ob, rec, diag);
        ret_err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED, "outbox.query");
        result_flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_QUERYED |
                       (uint32_t)LV_OUTBOX_QUERY_FLAG_STILL_PENDING;
        if (!persisted) {
            result_flags |= (uint32_t)LV_OUTBOX_QUERY_FLAG_UNAVAILABLE;
            (void)snd_storage(diag, "outbox.query");
        }
        outcome = (uint32_t)LV_OUTBOX_QUERY_INDETERMINATE;
        goto finish;
    }
    /* Valid, status OK answer. */
    if (outcome == (uint32_t)LV_OUTBOX_QUERY_COMPLETED && q_ev_ok) {
        new_state = LV_OUTBOX_CONFIRMED;
        new_resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        new_flags &= ~(uint32_t)(LV_OUTBOX_FLAG_EXTERNAL_ACCEPTED |
                                 LV_OUTBOX_FLAG_CONFLICT_ISOLATED);
        new_flags |= (uint32_t)LV_OUTBOX_FLAG_RESOLVED_BY_QUERY |
                     (uint32_t)LV_OUTBOX_FLAG_EXTERNAL_EXECUTED;
        result_flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_QUERYED |
                       (uint32_t)LV_OUTBOX_QUERY_FLAG_CONFIRMED;
        ret_err = LV_OK;
    } else if (outcome == (uint32_t)LV_OUTBOX_QUERY_NOT_HAPPENED && q_ev_ok) {
        new_state = LV_OUTBOX_NOT_SENT;
        new_resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
        new_flags &= ~(uint32_t)(LV_OUTBOX_FLAG_RECEIPT_VERIFIED |
                                 LV_OUTBOX_FLAG_EXTERNAL_ACCEPTED |
                                 LV_OUTBOX_FLAG_EXTERNAL_EXECUTED |
                                 LV_OUTBOX_FLAG_CONFLICT_ISOLATED);
        new_flags |= (uint32_t)LV_OUTBOX_FLAG_QUERY_PROVEN_NOT_HAPPENED |
                     (uint32_t)LV_OUTBOX_FLAG_RESOLVED_BY_QUERY;
        result_flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_QUERYED |
                       (uint32_t)LV_OUTBOX_QUERY_FLAG_PROVEN_NOT_HAPPENED;
        ret_err = LV_OK;
    } else if ((outcome == (uint32_t)LV_OUTBOX_QUERY_COMPLETED ||
                outcome == (uint32_t)LV_OUTBOX_QUERY_NOT_HAPPENED) &&
               !q_ev_ok) {
        /* Decisive outcome without evidence is not decisive: stay pending. */
        (void)query_persist_pending(
            ob, rec, now2, req_dur,
            (uint32_t)LV_OUTBOX_PENDING_QUERY_UNRESOLVED, diag, &persisted);
        (void)emit_adapter_fault(ob, rec, diag);
        ret_err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED, "outbox.query");
        result_flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_QUERYED |
                       (uint32_t)LV_OUTBOX_QUERY_FLAG_STILL_PENDING;
        if (!persisted) {
            (void)snd_storage(diag, "outbox.query");
        }
        goto finish;
    } else {
        (void)query_persist_pending(
            ob, rec, now2, req_dur,
            (uint32_t)LV_OUTBOX_PENDING_QUERY_UNRESOLVED, diag, &persisted);
        ret_err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED, "outbox.query");
        result_flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_QUERYED |
                       (uint32_t)LV_OUTBOX_QUERY_FLAG_STILL_PENDING;
        if (!persisted) {
            (void)snd_storage(diag, "outbox.query");
        }
        goto finish;
    }
    if (ret_err == LV_OK) {
        tmp = *rec;
        tmp.record_generation = rec->record_generation + 1u;
        tmp.state = new_state;
        tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_NONE;
        tmp.resolution = new_resolution;
        tmp.flags = new_flags;
        tmp.evidence = qev;
        if (q_ext_ref[0] != '\0') {
            (void)ob_str_copy(tmp.external_ref, sizeof(tmp.external_ref),
                              q_ext_ref);
            tmp.external_ref_hash = q_ext_hash;
        }
        tmp.send_claim_owner = 0u;
        tmp.send_claim_id = 0u;
        tmp.updated_at = now2;
        tmp.last_status = (uint32_t)LV_OK;
        tmp.last_reason = (uint32_t)LV_REASON_NONE;
        err = ob_persist_record(ob, &tmp, req_dur, diag);
        if (err != LV_OK) {
            /* Resolution not durable: do not claim it; keep pending. */
            tmp = *rec;
            tmp.record_generation = rec->record_generation + 1u;
            tmp.state = LV_OUTBOX_PENDING;
            tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_STORAGE_DEGRADED;
            tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
            tmp.flags &= ~(uint32_t)(LV_OUTBOX_FLAG_RECEIPT_VERIFIED |
                                     LV_OUTBOX_FLAG_QUERY_PROVEN_NOT_HAPPENED |
                                     LV_OUTBOX_FLAG_RESOLVED_BY_QUERY);
            tmp.evidence = qev;
            tmp.send_claim_owner = 0u;
            tmp.send_claim_id = 0u;
            tmp.updated_at = now2;
            tmp.persisted = 0u;
            tmp.achieved_durability = 0u;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            tmp.record_digest = ob_record_canonical_digest(&tmp);
            tmp.last_status = (uint32_t)LV_E_NOT_READY;
            tmp.last_reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
            *rec = tmp;
            rec->claim_active = 0u;
            (void)ob_emit_storage_fault(ob, rec, diag);
            ret_err = ob_fail(diag, LV_E_NOT_READY,
                              LV_REASON_UNKNOWN_OUTCOME,
                              LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.query");
            result_flags = (uint32_t)LV_OUTBOX_QUERY_FLAG_STILL_PENDING;
            if (outcome == (uint32_t)LV_OUTBOX_QUERY_COMPLETED) {
                result_flags |= (uint32_t)LV_OUTBOX_QUERY_FLAG_UNAVAILABLE;
            }
            goto finish;
        }
        *rec = tmp;
        rec->persisted = 1u;
        rec->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        rec->claim_active = 0u;
        if (new_state == LV_OUTBOX_CONFIRMED) {
            ob->stats.confirmed += 1u;
        } else if (new_state == LV_OUTBOX_NOT_SENT) {
            ob->stats.not_sent += 1u;
        }
        if ((rec->flags & (uint32_t)LV_OUTBOX_FLAG_FAULT_REPORT) != 0u &&
            rec->fault_id != 0u) {
            uint32_t rstate = new_state == LV_OUTBOX_CONFIRMED
                                  ? (uint32_t)LV_FAULT_REPORT_EXTERNAL_CONFIRMED
                                  : (uint32_t)LV_FAULT_REPORT_EXTERNAL_FAILED;
            lv_evidence aev = ob_ev_view(&rec->evidence);
            lv_err aerr = ob_fault_audit_external(
                ob, rec, rstate, (uint32_t)LV_FAULT_AUDIT_EXTERNAL_RESULT, aev,
                "outbox.external_result", diag);
            if (aerr != LV_OK) {
                ret_err = ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                  LVMPS_OUTBOX_DETAIL_FAULT_UNRECORDED,
                                  "outbox.query");
                ob_diag_flag(diag, LV_DIAG_FLAG_FAULT_UNRECORDED);
            }
        }
        ob_ok_detail(diag, NULL);
    }

finish:
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = result_flags;
    out->outcome = outcome;
    ob_materialize(rec, &out->record);
    out->evidence = ob_ev_view(&rec->evidence);
    ob_diag_copy(&out->diag, diag);
    return ret_err;

finish_nochange:
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = result_flags;
    out->outcome = outcome;
    ob_materialize(rec, &out->record);
    out->evidence = ob_ev_view(&rec->evidence);
    ob_diag_copy(&out->diag, diag);
    return err;
}

lv_err ob_op_query(lv_outbox *ob, const lv_outbox_query_request *r,
                   lv_outbox_query_result *out, lv_diag *diag)
{
    ob_record *rec = NULL;
    lv_mono_time now;
    lv_mono_time deadline;
    uint32_t req_dur = 0u;
    ob_ev evtmp;
    lv_err err;

    if (ob == NULL || r == NULL || out == NULL) {
        return snd_args(diag, "outbox.query");
    }
    memset(out, 0, sizeof(*out));
    if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u) {
        return snd_args(diag, "outbox.query");
    }
    if (!ob_ev_from_input(&evtmp, &r->evidence)) {
        return snd_args(diag, "outbox.query");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return snd_args(diag, "outbox.query");
    }
    err = ob_now(ob, &r->now, &now, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_resolve(ob, r->record_id, r->op, &rec, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_check_expected(rec, r->expected_record_generation, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_required_dur(ob, r->required_durability, rec->required_durability,
                          &req_dur, diag);
    if (err != LV_OK) {
        goto done;
    }
    deadline = r->deadline.ns != 0u || r->deadline.boot_generation != 0u
                   ? r->deadline
                   : rec->deadline;
    err = ob_query_record(ob, rec, now, deadline, r->budget_steps, req_dur,
                          &r->evidence, out, diag);
    ob_diag_copy(&out->diag, diag);

done:
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* ---------------------------------------------------------- retry path */

static lv_err retry_replay(lv_outbox *ob, ob_record *rec, uint64_t exec_gen,
                           uint64_t auth_ref, lv_mono_time now,
                           lv_mono_time deadline, uint32_t budget_steps,
                           uint32_t req_dur, const lv_evidence *req_ev,
                           uint32_t extra_flags,
                           lv_outbox_retry_result *out, lv_diag *diag)
{
    ob_record tmp;
    lv_err err;
    uint32_t attempts_before;
    uint32_t new_claim;
    lv_outbox_send_result sres;

    attempts_before = rec->attempts;
    tmp = *rec;
    new_claim = rec->record_generation + 1u;
    tmp.record_generation = new_claim;
    tmp.state = LV_OUTBOX_ARMED;
    tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_NONE;
    clear_attempt_flags(&tmp);
    clear_external(&tmp);
    tmp.auth_ref = auth_ref;
    tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
    tmp.send_claim_owner = exec_gen;
    tmp.send_claim_id = new_claim;
    tmp.updated_at = now;
    tmp.last_status = (uint32_t)LV_OK;
    tmp.last_reason = (uint32_t)LV_REASON_NONE;
    if (req_ev != NULL && (req_ev->kind != 0u || req_ev->len > 0u)) {
        (void)ob_ev_from_input(&tmp.evidence, req_ev);
    }
    err = ob_persist_record(ob, &tmp, req_dur, diag);
    if (err != LV_OK) {
        rec->persisted = 0u;
        rec->achieved_durability = 0u;
        rec->flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        (void)ob_emit_storage_fault(ob, rec, diag);
        (void)snd_storage(diag, "outbox.retry");
        out->flags = extra_flags | (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED;
        out->record = (lv_outbox_record){0};
        ob_materialize(rec, &out->record);
        ob_diag_copy(&out->diag, diag);
        return LV_E_NOT_READY;
    }
    *rec = tmp;
    rec->persisted = 1u;
    rec->claim_active = 0u;
    memset(&sres, 0, sizeof(sres));
    err = ob_send_armed(ob, rec, exec_gen, new_claim, now, deadline,
                        budget_steps, req_dur, req_ev, &sres, diag);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = extra_flags;
    if (rec->attempts > attempts_before) {
        out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_REPLAYED;
    }
    if (sres.flags & (uint32_t)LV_OUTBOX_SEND_FLAG_DEADLINE_EXPIRED) {
        out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_DEADLINE_EXPIRED;
    }
    if (sres.flags & (uint32_t)LV_OUTBOX_SEND_FLAG_ADAPTER_UNAVAILABLE) {
        out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED;
    }
    out->adapter_outcome = sres.adapter_outcome;
    out->record = sres.record;
    out->evidence = sres.evidence;
    out->diag = sres.diag;
    return err;
}

lv_err ob_op_retry(lv_outbox *ob, const lv_outbox_retry_request *r,
                   lv_outbox_retry_result *out, lv_diag *diag)
{
    ob_record *rec = NULL;
    lv_mono_time now;
    lv_mono_time deadline;
    uint32_t req_dur = 0u;
    ob_ev evtmp;
    lv_err err;
    int transferred;

    if (ob == NULL || r == NULL || out == NULL) {
        return snd_args(diag, "outbox.retry");
    }
    memset(out, 0, sizeof(*out));
    if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u || r->execution_generation == 0u) {
        return snd_args(diag, "outbox.retry");
    }
    if (!ob_ev_from_input(&evtmp, &r->evidence)) {
        return snd_args(diag, "outbox.retry");
    }
    if (r->auth_ref == 0u) {
        return ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_OUTBOX_DETAIL_NOT_AUTHORIZED, "outbox.retry");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return snd_args(diag, "outbox.retry");
    }
    err = ob_now(ob, &r->now, &now, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_resolve(ob, r->record_id, r->op, &rec, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_check_expected(rec, r->expected_record_generation, diag);
    if (err != LV_OK) {
        goto done_fill;
    }
    err = ob_required_dur(ob, r->required_durability, rec->required_durability,
                          &req_dur, diag);
    if (err != LV_OK) {
        goto done_fill;
    }
    deadline = r->deadline.ns != 0u || r->deadline.boot_generation != 0u
                   ? r->deadline
                   : rec->deadline;
    out->struct_size = (uint32_t)sizeof(*out);
    transferred =
        (rec->flags & (uint32_t)LV_OUTBOX_FLAG_RESPONSIBILITY_TRANSFERRED) != 0u ||
        rec->handover_ref != 0u;

    if (rec->state == LV_OUTBOX_CONFIRMED || rec->state == LV_OUTBOX_RESOLVED ||
        rec->state == LV_OUTBOX_WITHDRAWN) {
        out->flags = (uint32_t)LV_OUTBOX_RETRY_FLAG_ALREADY_SETTLED;
        goto done_fill;
    }
    if (rec->state == LV_OUTBOX_INTENT || rec->state == LV_OUTBOX_ARMED) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_STATE, "outbox.retry");
        goto done_fill;
    }
    if (transferred) {
        if (r->requester_id_hash == 0u ||
            r->requester_id_hash != rec->responsible_hash ||
            r->execution_generation != rec->execution_generation) {
            ob->stats.retry_refusals += 1u;
            err = ob_fail(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                          LVMPS_OUTBOX_DETAIL_NOT_RESPONSIBLE, "outbox.retry");
            out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED;
            goto done_fill;
        }
    }
    if (rec->claim_active != 0u) {
        err = ob_fail(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                      LVMPS_OUTBOX_DETAIL_SEND_CLAIMED, "outbox.retry");
        goto done_fill;
    }
    ob->stats.retries += 1u;

    /* Deadline: expiry never resolves and never sends. */
    if (deadline.ns != 0u || deadline.boot_generation != 0u) {
        int dst = ob_deadline_state(now, deadline, diag);
        if (dst != 0) {
            ob_record tmp;
            int persisted = 1;
            tmp = *rec;
            if (tmp.state != LV_OUTBOX_PENDING ||
                tmp.pending_reason !=
                    (uint32_t)LV_OUTBOX_PENDING_DEADLINE_EXCEEDED) {
                tmp.record_generation = rec->record_generation + 1u;
            }
            tmp.state = LV_OUTBOX_PENDING;
            tmp.pending_reason =
                (uint32_t)LV_OUTBOX_PENDING_DEADLINE_EXCEEDED;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_DEADLINE_EXCEEDED;
            tmp.flags &= ~(uint32_t)LV_OUTBOX_FLAG_RECEIPT_VERIFIED;
            tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
            tmp.send_claim_owner = 0u;
            tmp.send_claim_id = 0u;
            tmp.updated_at = now;
            tmp.last_status = (uint32_t)LV_E_LEASE_EXPIRED;
            tmp.last_reason = (uint32_t)LV_REASON_LEASE_EXPIRED;
            if (tmp.record_generation != rec->record_generation ||
                tmp.state != rec->state ||
                tmp.pending_reason != rec->pending_reason) {
                lv_err perr = ob_persist_record(ob, &tmp, req_dur, diag);
                if (perr != LV_OK) {
                    persisted = 0;
                    tmp.persisted = 0u;
                    tmp.achieved_durability = 0u;
                    tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
                } else {
                    *rec = tmp;
                    ob->stats.pending += 1u;
                }
            }
            ob->stats.retry_refusals += 1u;
            (void)persisted;
            err = ob_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                          LVMPS_OUTBOX_DETAIL_DEADLINE_EXPIRED,
                          "outbox.retry");
            out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED |
                          (uint32_t)LV_OUTBOX_RETRY_FLAG_DEADLINE_EXPIRED;
            goto done_fill;
        }
    }
    if (rec->attempts >= rec->max_attempts) {
        ob->stats.retry_refusals += 1u;
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_RETRY_EXHAUSTED, "outbox.retry");
        out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED |
                      (uint32_t)LV_OUTBOX_RETRY_FLAG_ATTEMPTS_EXHAUSTED;
        goto done_fill;
    }
    if (rec->state == LV_OUTBOX_PENDING &&
        rec->resolution == (uint32_t)LV_RESOLUTION_COMMITTED) {
        /* Compensation-pending record: never replay the original effect. */
        ob->stats.retry_refusals += 1u;
        err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                      LVMPS_OUTBOX_DETAIL_BLIND_RETRY, "outbox.retry");
        out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED;
        goto done_fill;
    }

    /* Known no-effect states: replay directly after new authorization. */
    if (rec->state == LV_OUTBOX_NOT_SENT ||
        (rec->state == LV_OUTBOX_PENDING &&
         rec->pending_reason ==
             (uint32_t)LV_OUTBOX_PENDING_ADAPTER_UNAVAILABLE &&
         rec->send_attempted == 0u)) {
        err = retry_replay(ob, rec, r->execution_generation, r->auth_ref, now,
                           deadline, r->budget_steps, req_dur, &r->evidence,
                           0u, out, diag);
        ob_diag_copy(&out->diag, diag);
        goto done;
    }

    /* Unresolved after a send attempt: query first when queryable. */
    if (rec->queryable != 0u) {
        ob_adapter *ad = ob_find_adapter_ptr(ob, rec->adapter_id_hash,
                                            rec->adapter_version);
        if (ad == NULL || !ob_adapter_can_query(ad) ||
            ad->ops == NULL || ad->ops->query == NULL ||
            strcmp(ad->id, rec->adapter_id) != 0) {
            int persisted = 1;
            (void)query_persist_pending(
                ob, rec, now, req_dur,
                (uint32_t)LV_OUTBOX_PENDING_QUERY_UNRESOLVED, diag,
                &persisted);
            (void)emit_adapter_fault(ob, rec, diag);
            ob->stats.retry_refusals += 1u;
            err = ob_fail(diag, LV_E_NOT_READY,
                          persisted ? LV_REASON_NOT_READY
                                    : LV_REASON_UNKNOWN_OUTCOME,
                          persisted ? LVMPS_OUTBOX_DETAIL_QUERY_UNAVAILABLE
                                    : LVMPS_OUTBOX_DETAIL_STORAGE,
                          "outbox.retry");
            out->flags = (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED;
            if (persisted) {
                out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_QUERYED;
            }
            goto done_fill;
        }
        {
            lv_outbox_query_result qres;
            memset(&qres, 0, sizeof(qres));
            err = ob_query_record(ob, rec, now, deadline, r->budget_steps,
                                  req_dur, &r->evidence, &qres, diag);
            out->query_outcome = qres.outcome;
            if (qres.flags & (uint32_t)LV_OUTBOX_QUERY_FLAG_QUERYED) {
                out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_QUERYED;
            }
            if (err == LV_OK && rec->state == LV_OUTBOX_CONFIRMED) {
                out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_RESOLVED;
                out->record = qres.record;
                out->evidence = qres.evidence;
                out->diag = qres.diag;
                ob_diag_copy(&out->diag, diag);
                err = LV_OK;
                goto done_fill;
            }
            if (err == LV_OK && rec->state == LV_OUTBOX_NOT_SENT) {
                /* Query proved not happened: replay with new auth. */
                err = retry_replay(ob, rec, r->execution_generation,
                                   r->auth_ref, now, deadline,
                                   r->budget_steps, req_dur, &r->evidence,
                                   (uint32_t)LV_OUTBOX_RETRY_FLAG_QUERYED, out,
                                   diag);
                out->query_outcome = qres.outcome;
                ob_diag_copy(&out->diag, diag);
                goto done;
            }
            /* Query failed/unresolved: no replay; record stays pending. */
            ob->stats.retry_refusals += 1u;
            out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED;
            out->record = qres.record;
            out->evidence = qres.evidence;
            out->diag = qres.diag;
            if (err == LV_OK) {
                err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_OUTBOX_DETAIL_QUERY_UNRESOLVED,
                              "outbox.retry");
            }
            ob_diag_copy(&out->diag, diag);
            goto done_fill;
        }
    }
    /* Not queryable: idempotent + valid scope/dedup => scoped replay;
     * otherwise default skip pending (blind retry disallowed). */
    if (rec->idempotent != 0u && rec->idem_scope[0] != '\0' &&
        rec->dedup_key[0] != '\0') {
        err = retry_replay(ob, rec, r->execution_generation, r->auth_ref, now,
                           deadline, r->budget_steps, req_dur, &r->evidence,
                           0u, out, diag);
        ob_diag_copy(&out->diag, diag);
        goto done;
    }
    {
        ob_record tmp;
        int persisted = 1;
        tmp = *rec;
        tmp.record_generation = rec->record_generation + 1u;
        tmp.state = LV_OUTBOX_PENDING;
        tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_NON_IDEMPOTENT;
        tmp.send_claim_owner = 0u;
        tmp.send_claim_id = 0u;
        tmp.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
        tmp.updated_at = now;
        tmp.last_status = (uint32_t)LV_E_OUT_OF_SCOPE;
        tmp.last_reason = (uint32_t)LV_REASON_OUT_OF_SCOPE;
        if (ob_persist_record(ob, &tmp, req_dur, diag) != LV_OK) {
            persisted = 0;
            tmp.persisted = 0u;
            tmp.achieved_durability = 0u;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        }
        *rec = tmp;
        rec->claim_active = 0u;
        if (persisted) {
            ob->stats.pending += 1u;
        }
        ob->stats.retry_refusals += 1u;
        err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                      LVMPS_OUTBOX_DETAIL_BLIND_RETRY, "outbox.retry");
        out->flags |= (uint32_t)LV_OUTBOX_RETRY_FLAG_REFUSED;
        goto done_fill;
    }

done_fill:
    ob_materialize(rec, &out->record);
    ob_diag_copy(&out->diag, diag);

done:
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* ----------------------------------------------------- compensate path */

static void comp_emit_unknown_fault(lv_outbox *ob, const ob_record *rec,
                                    lv_diag *diag)
{
    lv_evidence ev;
    memset(&ev, 0, sizeof(ev));
    (void)ob_emit_fault_rec(ob, rec, (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                            (uint32_t)LV_FAULT_CAT_OUTBOX_UNAVAILABLE,
                            (uint32_t)LV_REASON_UNKNOWN_OUTCOME, ev,
                            LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED, 1u, diag);
}

lv_err ob_op_compensate(lv_outbox *ob,
                        const lv_outbox_compensate_request *r,
                        lv_outbox_compensate_result *out, lv_diag *diag)
{
    ob_record *rec = NULL;
    lv_mono_time now;
    lv_mono_time deadline;
    lv_mono_time rd;
    lv_mono_time now2;
    uint32_t req_dur = 0u;
    ob_ev evtmp;
    lv_err err;
    ob_adapter *ad;
    lv_outbox_adapter_compensate_request creq;
    lv_outbox_adapter_compensate_result cres;
    lv_evidence call_ev;
    ob_record tmp;
    uint32_t result_flags = 0u;
    uint32_t adapter_outcome = 0u;
    int valid;
    int timeout = 0;
    int persisted = 1;
    ob_ev cev;
    int cev_ok = 0;
    char c_ext_ref[LVMPS_OUTBOX_EXTERNAL_REF_MAX + 1u];
    uint64_t c_ext_hash = 0u;

    if (ob == NULL || r == NULL || out == NULL) {
        return snd_args(diag, "outbox.compensate");
    }
    memset(out, 0, sizeof(*out));
    memset(&cres, 0, sizeof(cres));
    memset(&cev, 0, sizeof(cev));
    c_ext_ref[0] = '\0';
    if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u || r->execution_generation == 0u ||
        r->requester_id_hash == 0u) {
        return snd_args(diag, "outbox.compensate");
    }
    if (!ob_ev_from_input(&evtmp, &r->evidence)) {
        return snd_args(diag, "outbox.compensate");
    }
    if (r->auth_ref == 0u) {
        return ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_OUTBOX_DETAIL_NOT_AUTHORIZED,
                       "outbox.compensate");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return snd_args(diag, "outbox.compensate");
    }
    err = ob_now(ob, &r->now, &now, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_resolve(ob, r->record_id, r->op, &rec, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_check_expected(rec, r->expected_record_generation, diag);
    if (err != LV_OK) {
        goto done_fill;
    }
    err = ob_required_dur(ob, r->required_durability, rec->required_durability,
                          &req_dur, diag);
    if (err != LV_OK) {
        goto done_fill;
    }
    deadline = r->deadline.ns != 0u || r->deadline.boot_generation != 0u
                   ? r->deadline
                   : rec->deadline;
    out->struct_size = (uint32_t)sizeof(*out);

    if (rec->state == LV_OUTBOX_PENDING &&
        rec->resolution == (uint32_t)LV_RESOLUTION_COMMITTED &&
        (rec->flags & (uint32_t)LV_OUTBOX_FLAG_COMPENSATION) != 0u) {
        err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                      LVMPS_OUTBOX_DETAIL_BLIND_RETRY,
                      "outbox.compensate");
        out->flags = 0u;
        goto done_fill;
    }
    if (!(rec->state == LV_OUTBOX_CONFIRMED ||
          (rec->state == LV_OUTBOX_RESOLVED &&
           rec->resolution == (uint32_t)LV_RESOLUTION_COMMITTED))) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_COMPENSATE_NOT_APPLIED,
                      "outbox.compensate");
        out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_NOT_APPLIED;
        goto done_fill;
    }
    if ((rec->flags & (uint32_t)LV_OUTBOX_FLAG_RESPONSIBILITY_TRANSFERRED) != 0u ||
        rec->handover_ref != 0u) {
        if (r->requester_id_hash != rec->responsible_hash) {
            err = ob_fail(diag, LV_E_OWNER_MISMATCH,
                          LV_REASON_OWNER_MISMATCH,
                          LVMPS_OUTBOX_DETAIL_NOT_RESPONSIBLE,
                          "outbox.compensate");
            out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_NOT_RESPONSIBLE;
            goto done_fill;
        }
    }
    if (rec->claim_active != 0u) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_STATE, "outbox.compensate");
        goto done_fill;
    }

    rd = rec->response_deadline;
    if ((deadline.ns != 0u || deadline.boot_generation != 0u) &&
        ob_deadline_state(now, deadline, diag) != 0) {
        /* Expired compensation deadline: original effect remains confirmed
         * but compensation responsibility stays pending. */
        tmp = *rec;
        tmp.record_generation = rec->record_generation + 1u;
        tmp.state = LV_OUTBOX_PENDING;
        tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_DEADLINE_EXCEEDED;
        tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_COMPENSATION |
                     (uint32_t)LV_OUTBOX_FLAG_DEADLINE_EXCEEDED;
        tmp.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        tmp.updated_at = now;
        tmp.last_status = (uint32_t)LV_E_LEASE_EXPIRED;
        tmp.last_reason = (uint32_t)LV_REASON_LEASE_EXPIRED;
        if (ob_persist_record(ob, &tmp, req_dur, diag) != LV_OK) {
            tmp.persisted = 0u;
            tmp.achieved_durability = 0u;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            persisted = 0;
            (void)ob_emit_storage_fault(ob, &tmp, diag);
        }
        *rec = tmp;
        if (persisted) {
            ob->stats.pending += 1u;
        }
        err = snd_deadline(diag, "outbox.compensate");
        out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_FAILED;
        if (!persisted) {
            out->flags |= (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_PERSIST_FAILED;
        }
        goto done_fill;
    }
    if (rd.ns != 0u || rd.boot_generation != 0u) {
        if (ob_deadline_state(now, rd, diag) != 0) {
            tmp = *rec;
            tmp.record_generation = rec->record_generation + 1u;
            tmp.state = LV_OUTBOX_PENDING;
            tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_DEADLINE_EXCEEDED;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_COMPENSATION |
                         (uint32_t)LV_OUTBOX_FLAG_DEADLINE_EXCEEDED;
            tmp.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
            tmp.updated_at = now;
            tmp.last_status = (uint32_t)LV_E_LEASE_EXPIRED;
            tmp.last_reason = (uint32_t)LV_REASON_LEASE_EXPIRED;
            if (ob_persist_record(ob, &tmp, req_dur, diag) != LV_OK) {
                tmp.persisted = 0u;
                tmp.achieved_durability = 0u;
                tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
                persisted = 0;
                (void)ob_emit_storage_fault(ob, &tmp, diag);
            }
            *rec = tmp;
            if (persisted) {
                ob->stats.pending += 1u;
            }
            err = snd_deadline(diag, "outbox.compensate");
            out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_FAILED;
            if (!persisted) {
                out->flags |= (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_PERSIST_FAILED;
            }
            goto done_fill;
        }
    }

    ad = ob_find_adapter_ptr(ob, rec->adapter_id_hash, rec->adapter_version);
    if (ad == NULL || ad->ops == NULL || ad->ops->compensate == NULL ||
        strcmp(ad->id, rec->adapter_id) != 0 ||
        (ad->caps & LV_OUTBOX_ADAPTER_CAP_COMPENSATE) == 0u) {
        tmp = *rec;
        tmp.record_generation = rec->record_generation + 1u;
        tmp.state = LV_OUTBOX_PENDING;
        tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_ADAPTER_UNAVAILABLE;
        tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_COMPENSATION;
        tmp.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        tmp.updated_at = now;
        tmp.last_status = (uint32_t)LV_E_NOT_READY;
        tmp.last_reason = (uint32_t)LV_REASON_NOT_READY;
        if (ob_persist_record(ob, &tmp, req_dur, diag) != LV_OK) {
            tmp.persisted = 0u;
            tmp.achieved_durability = 0u;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            persisted = 0;
            (void)ob_emit_storage_fault(ob, &tmp, diag);
        }
        *rec = tmp;
        if (persisted) {
            ob->stats.pending += 1u;
            (void)ob_emit_fault_rec(ob, rec, (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                                    (uint32_t)LV_FAULT_CAT_OUTBOX_UNAVAILABLE,
                                    (uint32_t)LV_REASON_NOT_READY,
                                    (lv_evidence){0},
                                    LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE,
                                    1u, diag);
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE,
                          "outbox.compensate");
        } else {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.compensate");
        }
        out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_UNKNOWN;
        if (!persisted) {
            out->flags |= (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_PERSIST_FAILED;
        }
        goto done_fill;
    }

    memset(&creq, 0, sizeof(creq));
    if (r->evidence.kind != 0u || r->evidence.len > 0u) {
        memset(&evtmp, 0, sizeof(evtmp));
        (void)ob_ev_from_input(&evtmp, &r->evidence);
        call_ev = ob_ev_view(&evtmp);
    } else {
        call_ev = ob_ev_view(&rec->evidence);
    }
    creq.struct_size = (uint32_t)sizeof(creq);
    creq.op = rec->op;
    creq.outbox_record_id = rec->record_id;
    creq.contribution_id = rec->contribution_id;
    creq.target_ref = rec->target_ref;
    creq.target_ref_hash = rec->target_ref_hash;
    creq.target_generation = rec->target_generation;
    creq.expected_version = rec->expected_version;
    creq.compensation_params.ptr = NULL;
    creq.compensation_params.len = 0u;
    creq.compensation_codec = 0u;
    creq.idempotency_scope = rec->idempotent != 0u ? rec->idem_scope : NULL;
    creq.idempotency_scope_hash =
        rec->idempotent != 0u ? rec->idem_scope_hash : 0u;
    creq.dedup_key = rec->idempotent != 0u ? rec->dedup_key : NULL;
    creq.dedup_key_hash = rec->idempotent != 0u ? rec->dedup_key_hash : 0u;
    creq.deadline = rd.ns != 0u || rd.boot_generation != 0u ? rd : deadline;
    creq.now = now;
    creq.budget_steps = r->budget_steps == 0u ? 1u : r->budget_steps;
    creq.evidence = call_ev;
    ob->stats.compensations += 1u;

    (void)pthread_mutex_unlock(&ob->lock);
    (void)ad->ops->compensate(ad->ops->ctx, &creq, &cres);
    (void)pthread_mutex_lock(&ob->lock);
    now2 = post_call_now(ob, now);

    valid = cres.struct_size == (uint32_t)sizeof(cres) &&
            (cres.flags & (uint32_t)(~0x1Fu)) == 0u &&
            cres.outcome >= (uint32_t)LV_OUTBOX_COMPENSATE_COMPENSATED &&
            cres.outcome <= (uint32_t)LV_OUTBOX_COMPENSATE_REFUSED;
    if (valid) {
        adapter_outcome = cres.outcome;
        if ((cres.flags & (uint32_t)LV_OUTBOX_COMPENSATE_RESULT_FLAG_VERIFIED) != 0u) {
            if (ob_ev_from_input(&cev, &cres.evidence)) {
                cev_ok = 1;
            } else {
                cev_ok = 0;
                valid = 0;
            }
        }
        if (cres.external_ref != NULL && cres.external_ref[0] != '\0') {
            if (ob_str_valid(cres.external_ref, LVMPS_OUTBOX_EXTERNAL_REF_MAX)) {
                (void)ob_str_copy(c_ext_ref, sizeof(c_ext_ref),
                                  cres.external_ref);
                c_ext_hash = ob_hash_str(c_ext_ref);
            } else {
                valid = 0;
            }
        }
    }
    if (rd.ns != 0u || rd.boot_generation != 0u) {
        if (now2.boot_generation != rd.boot_generation || now2.ns >= rd.ns) {
            timeout = 1;
        }
    }
    if (timeout || !valid || cres.status != LV_OK) {
        /* Unknown/failed compensation: original effect stays committed;
         * compensation responsibility becomes pending (never resolved). */
        tmp = *rec;
        tmp.record_generation = rec->record_generation + 1u;
        tmp.state = LV_OUTBOX_PENDING;
        tmp.pending_reason = timeout
                                 ? (uint32_t)LV_OUTBOX_PENDING_DEADLINE_EXCEEDED
                                 : (uint32_t)LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN;
        tmp.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_COMPENSATION;
        if (timeout) {
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_DEADLINE_EXCEEDED;
        }
        if (valid && cev_ok) {
            tmp.evidence = cev;
        }
        if (c_ext_ref[0] != '\0' && tmp.external_ref[0] == '\0') {
            (void)ob_str_copy(tmp.external_ref, sizeof(tmp.external_ref),
                              c_ext_ref);
            tmp.external_ref_hash = c_ext_hash;
        }
        tmp.updated_at = now2;
        tmp.last_status = (uint32_t)LV_E_NOT_READY;
        tmp.last_reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
        if (ob_persist_record(ob, &tmp, req_dur, diag) != LV_OK) {
            tmp.persisted = 0u;
            tmp.achieved_durability = 0u;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            persisted = 0;
            (void)ob_emit_storage_fault(ob, &tmp, diag);
        }
        *rec = tmp;
        if (persisted) {
            ob->stats.pending += 1u;
            comp_emit_unknown_fault(ob, rec, diag);
        }
        if (timeout) {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_ADAPTER_TIMEOUT,
                          "outbox.compensate");
        } else if (!persisted) {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.compensate");
        } else {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED,
                          "outbox.compensate");
        }
        out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_UNKNOWN;
        if (!persisted) {
            out->flags |= (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_PERSIST_FAILED;
        }
        goto done_fill;
    }

    /* Valid status-OK result. */
    {
        uint32_t cf = cres.flags;
        int verified =
            (cf & (uint32_t)LV_OUTBOX_COMPENSATE_RESULT_FLAG_VERIFIED) != 0u;
        int residual =
            (cf & (uint32_t)LV_OUTBOX_COMPENSATE_RESULT_FLAG_RESIDUAL) != 0u;
        int no_change =
            (cf & (uint32_t)LV_OUTBOX_COMPENSATE_RESULT_FLAG_NO_CHANGE) != 0u;
        if (cres.outcome == (uint32_t)LV_OUTBOX_COMPENSATE_COMPENSATED &&
            verified && !residual) {
            /* Verified compensation: happened and compensated. */
            tmp = *rec;
            tmp.record_generation = rec->record_generation + 1u;
            tmp.state = LV_OUTBOX_RESOLVED;
            tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_NONE;
            tmp.resolution = (uint32_t)LV_RESOLUTION_ROLLED_BACK;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_COMPENSATION |
                         (uint32_t)LV_OUTBOX_FLAG_RESOLVED_BY_COMPENSATION;
            tmp.flags &= ~(uint32_t)LV_OUTBOX_FLAG_CONFLICT_ISOLATED;
            tmp.conflict_isolated = 0u;
            if (cev_ok) {
                tmp.evidence = cev;
            }
            if (c_ext_ref[0] != '\0' && tmp.external_ref[0] == '\0') {
                (void)ob_str_copy(tmp.external_ref, sizeof(tmp.external_ref),
                                  c_ext_ref);
                tmp.external_ref_hash = c_ext_hash;
            }
            tmp.updated_at = now2;
            tmp.last_status = (uint32_t)LV_OK;
            tmp.last_reason = (uint32_t)LV_REASON_NONE;
            if (ob_persist_record(ob, &tmp, req_dur, diag) != LV_OK) {
                tmp.state = LV_OUTBOX_PENDING;
                tmp.pending_reason =
                    (uint32_t)LV_OUTBOX_PENDING_STORAGE_DEGRADED;
                tmp.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
                tmp.flags &= ~(uint32_t)LV_OUTBOX_FLAG_RESOLVED_BY_COMPENSATION;
                tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
                tmp.persisted = 0u;
                tmp.achieved_durability = 0u;
                tmp.record_digest = ob_record_canonical_digest(&tmp);
                *rec = tmp;
                (void)ob_emit_storage_fault(ob, rec, diag);
                err = ob_fail(diag, LV_E_NOT_READY,
                              LV_REASON_UNKNOWN_OUTCOME,
                              LVMPS_OUTBOX_DETAIL_STORAGE,
                              "outbox.compensate");
                out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_UNKNOWN |
                             (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_PERSIST_FAILED;
                goto done_fill;
            }
            *rec = tmp;
            rec->persisted = 1u;
            rec->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            ob->stats.resolved += 1u;
            result_flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_COMPENSATED;
            err = LV_OK;
            ob_ok_detail(diag, NULL);
            out->flags = result_flags;
            out->evidence = ob_ev_view(&rec->evidence);
            goto done_fill;
        }
        if (cres.outcome == (uint32_t)LV_OUTBOX_COMPENSATE_NOT_APPLICABLE ||
            cres.outcome == (uint32_t)LV_OUTBOX_COMPENSATE_REFUSED) {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          LVMPS_OUTBOX_DETAIL_COMPENSATE_NOT_APPLIED,
                          "outbox.compensate");
            out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_NOT_APPLIED;
            goto done_fill;
        }
        if (cres.outcome == (uint32_t)LV_OUTBOX_COMPENSATE_FAILED &&
            no_change && !verified) {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED,
                          "outbox.compensate");
            out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_FAILED;
            goto done_fill;
        }
        /* Everything else (UNKNOWN, FAILED without NO_CHANGE, COMPENSATED
         * without VERIFIED, residual, partial) is unknown/pending. */
        tmp = *rec;
        tmp.record_generation = rec->record_generation + 1u;
        tmp.state = LV_OUTBOX_PENDING;
        tmp.pending_reason = (uint32_t)LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN;
        tmp.resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
        tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_COMPENSATION;
        if (cev_ok) {
            tmp.evidence = cev;
        }
        if (c_ext_ref[0] != '\0' && tmp.external_ref[0] == '\0') {
            (void)ob_str_copy(tmp.external_ref, sizeof(tmp.external_ref),
                              c_ext_ref);
            tmp.external_ref_hash = c_ext_hash;
        }
        tmp.updated_at = now2;
        tmp.last_status = (uint32_t)LV_E_NOT_READY;
        tmp.last_reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
        if (ob_persist_record(ob, &tmp, req_dur, diag) != LV_OK) {
            tmp.persisted = 0u;
            tmp.achieved_durability = 0u;
            tmp.flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            persisted = 0;
            (void)ob_emit_storage_fault(ob, &tmp, diag);
        }
        *rec = tmp;
        if (persisted) {
            ob->stats.pending += 1u;
            comp_emit_unknown_fault(ob, rec, diag);
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_ADAPTER_FAILED,
                          "outbox.compensate");
        } else {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.compensate");
        }
        out->flags = (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_UNKNOWN;
        if (!persisted) {
            out->flags |= (uint32_t)LV_OUTBOX_COMPENSATE_FLAG_PERSIST_FAILED;
        }
        goto done_fill;
    }

done_fill:
    out->struct_size = (uint32_t)sizeof(*out);
    out->adapter_outcome = adapter_outcome;
    ob_materialize(rec, &out->record);
    if (out->evidence.len == 0u && out->evidence.data == NULL) {
        out->evidence = ob_ev_view(&rec->evidence);
    }
    ob_diag_copy(&out->diag, diag);

done:
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}
