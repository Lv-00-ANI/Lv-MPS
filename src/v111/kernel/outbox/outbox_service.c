/* lv-MPS v1.11 M6a.B: outbox kernel service core (kplug.outbox).
 *
 * Implements include/lvmps/kernel/outbox.h: open/close + journal recovery,
 * submit (allowed external effects / authorized fault reports only; blocked
 * attempts never enter), persist, arm (single send right claim), withdraw,
 * record queries, stats and the ops table. Send/query/retry/compensate live in
 * outbox_send.c; backfill/handover/export_pending/list live in
 * outbox_admin.c; adapter registration lives in outbox_adapters.c; canonical
 * codecs live in outbox_codec.c.
 *
 * Fail-closed rules:
 *   - intent/state transitions are persisted to the store journal (payloads
 *     too large to fit one journal record are published as ARTIFACT_DEV
 *     objects, never git) before the transition is reported durable;
 *     persisted=0 + NOT_PERSISTED records are never sent/armed until persist
 *     succeeds.
 *   - AT0 is never an outbox durability: required durability must be AT1/AT2
 *     and achievable by the open store (outbox.durability_insufficient).
 *   - blocked/unauthorized attempts are rejected with zero record and only a
 *     fault fact (phase BLOCKED, default containment recorded).
 *   - storage/audit failures are explicit (outbox.not_persisted/storage,
 *     outbox.fault_unrecorded, LV_DIAG_FLAG_FAULT_UNRECORDED); records are
 *     retained and never silently dropped or reported complete.
 */
#include "internal/outbox/outbox_internal.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------- diagnostics */

lv_err ob_fail(lv_diag *diag, lv_err err, lv_reason reason,
               const char *detail, const char *location)
{
    if (diag != NULL) {
        uint32_t keep = diag->flags;
        diag->status = err;
        diag->reason = reason;
        diag->budget_kind = 0u;
        diag->flags = keep & (uint32_t)~LV_DIAG_FLAG_RESERVED_MASK;
        diag->component = LVMPS_OUTBOX_COMPONENT;
        diag->component_version = LVMPS_OUTBOX_COMPONENT_VERSION;
        diag->line = 0u;
        diag->detail = detail;
        diag->location = location == NULL ? "outbox" : location;
    }
    return err;
}

void ob_ok_detail(lv_diag *diag, const char *detail)
{
    if (diag != NULL) {
        uint32_t keep = diag->flags;
        diag->status = LV_OK;
        diag->reason = (uint32_t)LV_REASON_NONE;
        diag->budget_kind = 0u;
        diag->flags = keep & (uint32_t)~LV_DIAG_FLAG_RESERVED_MASK;
        diag->component = LVMPS_OUTBOX_COMPONENT;
        diag->component_version = LVMPS_OUTBOX_COMPONENT_VERSION;
        diag->line = 0u;
        diag->detail = detail;
        diag->location = "outbox";
    }
}

void ob_diag_flag(lv_diag *diag, uint32_t flag)
{
    if (diag != NULL) {
        diag->flags = (diag->flags & (uint32_t)~LV_DIAG_FLAG_RESERVED_MASK) | flag;
    }
}

void ob_diag_copy(lv_diag *dst, const lv_diag *src)
{
    if (dst != NULL && src != NULL) {
        *dst = *src;
    }
}

static lv_err ob_args(lv_diag *diag, const char *location)
{
    return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LVMPS_OUTBOX_DETAIL_ARGS, location);
}

static lv_err ob_capacity(lv_diag *diag, const char *location)
{
    return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                   LVMPS_OUTBOX_DETAIL_CAPACITY, location);
}

/* --------------------------------------------------------------- time */

lv_err ob_now(const lv_outbox *ob, const lv_mono_time *req_now,
              lv_mono_time *out, lv_diag *diag)
{
    lv_mono_time t;
    if (ob == NULL || out == NULL) {
        return ob_args(diag, "outbox.now");
    }
    if (req_now != NULL && req_now->boot_generation != 0u) {
        *out = *req_now;
        return LV_OK;
    }
    memset(&t, 0, sizeof(t));
    if (ob->clock == NULL || ob->clock(ob->clock_ctx, &t) != LV_OK ||
        t.boot_generation == 0u) {
        return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_OUTBOX_DETAIL_ARGS, "outbox.now");
    }
    *out = t;
    return LV_OK;
}

int ob_deadline_state(lv_mono_time now, lv_mono_time deadline, lv_diag *diag)
{
    if (deadline.ns == 0u && deadline.boot_generation == 0u) {
        return 0;
    }
    if (now.boot_generation != deadline.boot_generation ||
        now.boot_generation == 0u) {
        (void)ob_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                      LVMPS_OUTBOX_DETAIL_DEADLINE_EXPIRED, "outbox.deadline");
        return -1;
    }
    return now.ns >= deadline.ns ? 1 : 0;
}

lv_err ob_required_dur(lv_outbox *ob, uint32_t requested, uint32_t fallback,
                       uint32_t *out, lv_diag *diag)
{
    uint32_t req = requested;

    if (req == 0u) {
        req = fallback;
    }
    if (req == 0u && ob != NULL) {
        req = ob->default_required_durability;
    }
    if (ob == NULL || out == NULL) {
        return ob_args(diag, "outbox.durability");
    }
    if ((req != (uint32_t)LV_AT1_ATOMIC_REPLACE &&
         req != (uint32_t)LV_AT2_MULTI_FILE) ||
        ob->store_effective_durability < req) {
        return ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_OUTBOX_DETAIL_DURABILITY, "outbox.durability");
    }
    *out = req;
    return LV_OK;
}

/* ------------------------------------------------------------ records */

ob_record *ob_find_by_id(lv_outbox *ob, uint64_t record_id)
{
    uint32_t i;
    if (record_id == 0u) {
        return NULL;
    }
    for (i = 0u; i < ob->record_count; ++i) {
        if (ob->records[i].record_id == record_id) {
            return &ob->records[i];
        }
    }
    return NULL;
}

ob_record *ob_find_by_op(lv_outbox *ob, lv_op_id op)
{
    uint32_t i;
    if (!lvmps_op_id_valid(op)) {
        return NULL;
    }
    for (i = 0u; i < ob->record_count; ++i) {
        if (ob_op_eq(ob->records[i].op, op)) {
            return &ob->records[i];
        }
    }
    return NULL;
}

lv_err ob_resolve(lv_outbox *ob, uint64_t record_id, lv_op_id op,
                  ob_record **out, lv_diag *diag)
{
    ob_record *rec = NULL;
    if (ob == NULL || out == NULL) {
        return ob_args(diag, "outbox.resolve");
    }
    *out = NULL;
    if (record_id != 0u) {
        rec = ob_find_by_id(ob, record_id);
        if (rec != NULL && !ob_op_zero(op) && !ob_op_eq(rec->op, op)) {
            rec = NULL;
        }
    } else if (!ob_op_zero(op)) {
        rec = ob_find_by_op(ob, op);
    } else {
        return ob_args(diag, "outbox.resolve");
    }
    if (rec == NULL) {
        return ob_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_OUTBOX_DETAIL_UNKNOWN, "outbox.resolve");
    }
    *out = rec;
    return LV_OK;
}

lv_err ob_check_expected(const ob_record *rec, uint64_t expected,
                         lv_diag *diag)
{
    if (expected != 0u && rec->record_generation != expected) {
        return ob_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE,
                       LVMPS_OUTBOX_DETAIL_STATE, "outbox.generation");
    }
    return LV_OK;
}

void ob_materialize(const ob_record *rec, lv_outbox_record *dst)
{
    if (rec == NULL || dst == NULL) {
        return;
    }
    memset(dst, 0, sizeof(*dst));
    dst->struct_size = (uint32_t)sizeof(*dst);
    dst->flags = rec->flags;
    dst->state = rec->state;
    dst->pending_reason = rec->pending_reason;
    dst->idempotent = rec->idempotent;
    dst->queryable = rec->queryable;
    dst->send_attempted = rec->send_attempted;
    dst->record_id = rec->record_id;
    dst->record_generation = rec->record_generation;
    dst->op = rec->op;
    dst->contribution_id = rec->contribution_id;
    dst->fault_id = rec->fault_id;
    dst->domain = rec->domain;
    dst->task = rec->task;
    dst->instance = rec->instance;
    dst->execution_generation = rec->execution_generation;
    dst->target_ref = rec->target_ref;
    dst->target_ref_hash = rec->target_ref_hash;
    dst->target_generation = rec->target_generation;
    dst->expected_version = rec->expected_version;
    dst->payload.ptr = rec->payload;
    dst->payload.len = rec->payload_len;
    dst->payload_digest = rec->payload_digest;
    dst->payload_len = rec->payload_len;
    dst->payload_codec = rec->payload_codec;
    dst->input_version = rec->input_version;
    dst->idempotency_scope = rec->idem_scope;
    dst->idempotency_scope_hash = rec->idem_scope_hash;
    dst->dedup_key = rec->dedup_key;
    dst->dedup_key_hash = rec->dedup_key_hash;
    dst->disposal_ref = rec->disposal_ref;
    dst->compensation_ref = rec->compensation_ref;
    dst->auth_ref = rec->auth_ref;
    dst->responsible = rec->responsible;
    dst->responsible_hash = rec->responsible_hash;
    dst->handover_ref = rec->handover_ref;
    dst->adapter_id = rec->adapter_id;
    dst->adapter_id_hash = rec->adapter_id_hash;
    dst->adapter_version = rec->adapter_version;
    dst->adapter_caps = rec->adapter_caps;
    dst->resolution = rec->resolution;
    dst->attempts = rec->attempts;
    dst->max_attempts = rec->max_attempts;
    dst->conflict_isolated = rec->conflict_isolated;
    dst->send_claim_owner = rec->send_claim_owner;
    dst->send_claim_id = rec->send_claim_id;
    dst->external_ref = rec->external_ref[0] != '\0' ? rec->external_ref : NULL;
    dst->external_ref_hash = rec->external_ref_hash;
    dst->receipt = ob_ev_view(&rec->receipt);
    dst->evidence = ob_ev_view(&rec->evidence);
    dst->last_status = (lv_err)rec->last_status;
    dst->last_reason = (lv_reason)rec->last_reason;
    dst->next_retry_at = rec->next_retry_at;
    dst->deadline = rec->deadline;
    dst->response_deadline = rec->response_deadline;
    dst->created_at = rec->created_at;
    dst->updated_at = rec->updated_at;
    dst->required_durability = rec->required_durability;
    dst->achieved_durability = rec->achieved_durability;
    dst->persisted = rec->persisted;
    dst->record_digest = rec->record_digest;
}

/* --------------------------------------------------------- durability */

static int payload_object_publish(lv_outbox *ob, const ob_record *rec,
                                  uint32_t req_dur)
{
    char name[96];
    lv_store_object_spec spec;
    lv_store_write_result wr;
    lv_diag d;
    lv_err err;

    if (rec->payload_offloaded == 0u) {
        return 1;
    }
    ob_payload_object_name(rec, name, sizeof(name));
    memset(&spec, 0, sizeof(spec));
    memset(&wr, 0, sizeof(wr));
    memset(&d, 0, sizeof(d));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.area = (uint32_t)LV_STORE_AREA_ARTIFACT_DEV;
    spec.namespace = "outbox";
    spec.name = name;
    spec.data.ptr = rec->payload;
    spec.data.len = rec->payload_len;
    spec.required_durability = req_dur;
    spec.expected_size = rec->payload_len;
    wr.struct_size = (uint32_t)sizeof(wr);
    err = ob->store->publish_object(ob->store_handle, &spec, &wr, &d);
    if (err != LV_OK || wr.outcome != (uint32_t)LV_STORE_OUTCOME_COMPLETED ||
        wr.persisted == 0u || wr.achieved_durability < req_dur) {
        return 0;
    }
    return 1;
}

static uint32_t journal_kind_for_state(uint32_t state)
{
    switch (state) {
    case LV_OUTBOX_INTENT:
        return (uint32_t)LV_LOG_KIND_INTENT;
    case LV_OUTBOX_PENDING:
        return (uint32_t)LV_LOG_KIND_PENDING;
    case LV_OUTBOX_CONFIRMED:
    case LV_OUTBOX_RESOLVED:
    case LV_OUTBOX_WITHDRAWN:
        return (uint32_t)LV_LOG_KIND_CLOSEOUT;
    default:
        return (uint32_t)LV_LOG_KIND_OBSERVATION;
    }
}

static lv_err journal_append_batch(lv_outbox *ob, ob_record *const *recs,
                                   uint32_t count, uint32_t req_dur,
                                   uint32_t kind, uint64_t *out_sequence,
                                   lv_diag *diag)
{
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_store_log_append ap;
    lv_store_log_append_result ar;
    lv_diag d;
    lv_err err;
    uint32_t i;

    for (i = 0u; i < count; ++i) {
        recs[i]->record_digest = ob_record_canonical_digest(recs[i]);
        if (recs[i]->record_digest == 0u) {
            return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.persist");
        }
    }
    for (i = 0u; i < count; ++i) {
        if (!payload_object_publish(ob, recs[i], req_dur)) {
            for (i = 0u; i < count; ++i) {
                recs[i]->persisted = 0u;
                recs[i]->achieved_durability = 0u;
                recs[i]->flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
            }
            return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_OUTBOX_DETAIL_NOT_PERSISTED, "outbox.persist");
        }
    }
    err = ob_journal_encode(recs, count, &buf, &len, diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&ap, 0, sizeof(ap));
    memset(&ar, 0, sizeof(ar));
    memset(&d, 0, sizeof(d));
    ap.struct_size = (uint32_t)sizeof(ap);
    ap.writer_id = ob->writer_id;
    ap.kind = kind;
    ap.op = recs[0]->op;
    ap.subject = recs[0]->domain;
    ap.payload.ptr = buf;
    ap.payload.len = len;
    ap.required_durability = req_dur;
    ar.struct_size = (uint32_t)sizeof(ar);
    err = ob->store->append_log(ob->store_handle, &ap, &ar, &d);
    free(buf);
    if (err == LV_OK && ar.outcome == (uint32_t)LV_STORE_OUTCOME_COMPLETED &&
        ar.persisted != 0u && ar.achieved_durability >= req_dur) {
        for (i = 0u; i < count; ++i) {
            recs[i]->persisted = 1u;
            recs[i]->achieved_durability = ar.achieved_durability;
            recs[i]->required_durability = req_dur;
            recs[i]->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        }
        if (out_sequence != NULL) {
            *out_sequence = ar.sequence;
        }
        return LV_OK;
    }
    for (i = 0u; i < count; ++i) {
        recs[i]->persisted = 0u;
        recs[i]->achieved_durability = 0u;
        recs[i]->flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
    }
    return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   LVMPS_OUTBOX_DETAIL_NOT_PERSISTED, "outbox.persist");
}

lv_err ob_persist_record(lv_outbox *ob, ob_record *rec, uint32_t req_dur,
                         lv_diag *diag)
{
    ob_record *one[1];
    one[0] = rec;
    return journal_append_batch(ob, one, 1u, req_dur,
                                journal_kind_for_state(rec->state), NULL, diag);
}

lv_err ob_persist_batch(lv_outbox *ob, ob_record *const *recs, uint32_t count,
                        uint32_t req_dur, uint64_t *out_sequence, lv_diag *diag)
{
    if (count == 0u || recs == NULL) {
        return ob_args(diag, "outbox.persist");
    }
    return journal_append_batch(ob, recs, count, req_dur,
                                (uint32_t)LV_LOG_KIND_RECONCILE, out_sequence,
                                diag);
}

/* --------------------------------------------------------- fault facts */

static uint32_t fault_default_action(const lv_outbox *ob, uint32_t category,
                                     uint32_t mode, uint32_t phase,
                                     uint32_t fallback)
{
    uint32_t action = fallback;
    lv_diag d;
    if (ob->faults == NULL || ob->faults->default_action == NULL) {
        return fallback;
    }
    memset(&d, 0, sizeof(d));
    if (ob->faults->default_action(ob->faults_handle, category, mode, phase,
                                   &action, &d) == LV_OK &&
        action >= (uint32_t)LV_FAULT_ACTION_BLOCK &&
        action <= (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED) {
        return action;
    }
    return fallback;
}

static lv_err fault_emit_raw(lv_outbox *ob, lv_fault_fact *fact,
                             const char *detail, lv_diag *diag)
{
    lv_fault_fact out;
    lv_diag d;
    lv_err err;

    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    if (ob->faults == NULL || ob->faults->emit == NULL) {
        ob->stats.fault_unrecorded += 1u;
        ob_diag_flag(diag, LV_DIAG_FLAG_FAULT_UNRECORDED);
        return LV_E_NOT_READY;
    }
    fact->struct_size = (uint32_t)sizeof(*fact);
    fact->record_version = LVMPS_FAULT_RECORD_VERSION_M6A;
    fact->detail = detail;
    err = ob->faults->emit(ob->faults_handle, fact, &out, &d);
    if (err != LV_OK || out.fault_id == 0u) {
        ob->stats.fault_unrecorded += 1u;
        ob_diag_flag(diag, LV_DIAG_FLAG_FAULT_UNRECORDED);
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

static void fault_fill_common(lv_outbox *ob, lv_fault_fact *fact,
                              lv_cell_id subject, lv_cell_id domain,
                              lv_cell_id task, lv_op_id op,
                              uint64_t contribution_id, uint64_t fault_id,
                              uint64_t auth_ref, uint64_t disposal_ref,
                              uint64_t outbox_ref, lv_mono_time response_deadline,
                              uint32_t phase, uint32_t category, uint32_t reason,
                              lv_evidence ev, uint32_t fallback_used,
                              uint32_t fallback_action)
{
    uint32_t action;

    memset(fact, 0, sizeof(*fact));
    fact->struct_size = (uint32_t)sizeof(*fact);
    fact->record_version = LVMPS_FAULT_RECORD_VERSION_M6A;
    fact->mode = (uint32_t)LV_MODE_RESTRICTED;
    fact->phase = phase;
    fact->reason = reason;
    fact->category = category;
    if (phase == (uint32_t)LV_FAULT_PHASE_BLOCKED) {
        fact->effect_state = (uint32_t)LV_FAULT_EFFECT_NO;
    } else if (phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN) {
        fact->effect_state = (uint32_t)LV_FAULT_EFFECT_UNKNOWN;
    } else {
        fact->effect_state = (uint32_t)LV_FAULT_EFFECT_OCCURRED;
    }
    action = fault_default_action(ob, category, fact->mode, phase,
                                  fallback_action);
    fact->default_action = action;
    fact->actual_action = action;
    fact->fallback_used = fallback_used;
    if (fallback_used != 0u) {
        fact->flags |= (uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED;
    }
    fact->subject = subject;
    fact->domain = domain;
    fact->task = task;
    fact->op = op;
    fact->effect_ref = contribution_id;
    fact->fault_id = 0u;
    fact->auth_ref = auth_ref;
    fact->disposal_ref = disposal_ref;
    fact->outbox_ref = outbox_ref;
    fact->affected_outbox = outbox_ref != 0u ? 1u : 0u;
    fact->affected_pending = outbox_ref != 0u ? 1u : 0u;
    fact->response_deadline = response_deadline;
    (void)fault_id;
    if (ev.kind <= (uint32_t)LV_EVIDENCE_DISPOSAL && ev.len <= 256u &&
        (ev.len == 0u || ev.data != NULL)) {
        fact->evidence = ev;
    }
}

lv_err ob_emit_fault_rec(lv_outbox *ob, const ob_record *rec, uint32_t phase,
                         uint32_t category, uint32_t reason, lv_evidence ev,
                         const char *detail, uint32_t fallback_used,
                         lv_diag *diag)
{
    lv_fault_fact fact;
    uint32_t fallback_action = (phase == (uint32_t)LV_FAULT_PHASE_BLOCKED)
                                   ? (uint32_t)LV_FAULT_ACTION_BLOCK
                                   : (uint32_t)LV_FAULT_ACTION_PENDING;

    fault_fill_common(ob, &fact, rec->domain, rec->domain, rec->task, rec->op,
                      rec->contribution_id, rec->fault_id, rec->auth_ref,
                      rec->disposal_ref, rec->record_id, rec->response_deadline,
                      phase, category, reason, ev, fallback_used,
                      fallback_action);
    return fault_emit_raw(ob, &fact, detail, diag);
}

lv_err ob_emit_fault_blocked(lv_outbox *ob,
                             const lv_outbox_submit_request *req,
                             uint32_t category, uint32_t reason,
                             const char *detail, lv_diag *diag)
{
    lv_fault_fact fact;
    lv_evidence ev;

    memset(&ev, 0, sizeof(ev));
    fault_fill_common(ob, &fact, req->domain, req->domain, req->task, req->op,
                      req->contribution_id, req->fault_id, req->auth_ref,
                      req->disposal_ref, 0u, req->response_deadline,
                      (uint32_t)LV_FAULT_PHASE_BLOCKED, category, reason, ev,
                      0u, (uint32_t)LV_FAULT_ACTION_BLOCK);
    return fault_emit_raw(ob, &fact, detail, diag);
}

lv_err ob_fault_audit_external(lv_outbox *ob, const ob_record *rec,
                               uint32_t report_state, uint32_t kind,
                               lv_evidence ev, const char *detail,
                               lv_diag *diag)
{
    lv_fault_audit_record audit;
    lv_fault_audit_record out;
    lv_diag d;
    lv_err err;

    if (ob->faults == NULL || ob->faults->append_audit == NULL) {
        ob->stats.fault_unrecorded += 1u;
        ob_diag_flag(diag, LV_DIAG_FLAG_FAULT_UNRECORDED);
        return LV_E_NOT_READY;
    }
    memset(&audit, 0, sizeof(audit));
    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    audit.struct_size = (uint32_t)sizeof(audit);
    audit.kind = kind;
    audit.action = (uint32_t)LV_FAULT_ACTION_NONE;
    audit.outcome = 0u;
    audit.fault_id = rec->fault_id;
    audit.report_state = report_state;
    audit.outbox_ref = rec->record_id;
    audit.report_op = 0u;
    audit.op = rec->op;
    audit.subject = rec->domain;
    if (ev.kind <= (uint32_t)LV_EVIDENCE_DISPOSAL && ev.len <= 256u &&
        (ev.len == 0u || ev.data != NULL)) {
        audit.evidence = ev;
    }
    audit.source = "kplug.outbox";
    audit.detail = detail;
    err = ob->faults->append_audit(ob->faults_handle, &audit, &out, &d);
    if (err != LV_OK) {
        ob->stats.fault_unrecorded += 1u;
        ob_diag_flag(diag, LV_DIAG_FLAG_FAULT_UNRECORDED);
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

/* ----------------------------------------------------- journal recovery */

static void record_release_payload(ob_record *rec)
{
    if (rec->payload != NULL) {
        free(rec->payload);
        rec->payload = NULL;
    }
}

static lv_err load_payload_object(lv_outbox *ob, ob_record *rec,
                                  lv_diag *diag)
{
    char name[96];
    lv_store_object_read rd;
    lv_store_object_info info;
    lv_bytes_out out;
    lv_diag d;
    lv_err err;

    ob_payload_object_name(rec, name, sizeof(name));
    memset(&rd, 0, sizeof(rd));
    memset(&info, 0, sizeof(info));
    memset(&out, 0, sizeof(out));
    memset(&d, 0, sizeof(d));
    rd.struct_size = (uint32_t)sizeof(rd);
    rd.area = (uint32_t)LV_STORE_AREA_ARTIFACT_DEV;
    rd.namespace = "outbox";
    rd.name = name;
    info.struct_size = (uint32_t)sizeof(info);
    err = ob->store->read_object(ob->store_handle, &rd, &out, &info, &d);
    if (err != LV_E_ARENA_FULL || out.len == 0u) {
        return ob_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.load");
    }
    if (out.len != (size_t)rec->payload_len) {
        return ob_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.load");
    }
    out.buf = (uint8_t *)malloc(out.len);
    if (out.buf == NULL) {
        return ob_capacity(diag, "outbox.load");
    }
    out.cap = out.len;
    out.len = 0u;
    err = ob->store->read_object(ob->store_handle, &rd, &out, &info, &d);
    if (err != LV_OK || out.len != (size_t)rec->payload_len ||
        lvmps_fnv1a64(out.buf, out.len) != rec->payload_digest) {
        free(out.buf);
        return ob_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.load");
    }
    rec->payload = out.buf;
    return LV_OK;
}

static lv_err upsert_loaded_record(lv_outbox *ob, ob_record *incoming,
                                   lv_diag *diag)
{
    ob_record *existing = ob_find_by_op(ob, incoming->op);

    if (existing != NULL) {
        if (existing->record_id != incoming->record_id) {
            return ob_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.load");
        }
        if (incoming->record_generation < existing->record_generation) {
            return LV_OK;
        }
        if (incoming->record_generation == existing->record_generation) {
            if (incoming->record_digest != existing->record_digest) {
                return ob_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.load");
            }
            return LV_OK;
        }
        record_release_payload(existing);
        *existing = *incoming;
        incoming->payload = NULL;
        existing->in_use = 1u;
        existing->claim_active = 0u;
        ob_fill_text(existing);
        return LV_OK;
    }
    if (ob->record_count >= ob->max_records) {
        return ob_capacity(diag, "outbox.load");
    }
    ob->records[ob->record_count] = *incoming;
    incoming->payload = NULL;
    ob->records[ob->record_count].in_use = 1u;
    ob->records[ob->record_count].claim_active = 0u;
    ob_fill_text(&ob->records[ob->record_count]);
    ob->record_count += 1u;
    return LV_OK;
}

static lv_err outbox_load_locked(lv_outbox *ob, lv_diag *diag)
{
    uint8_t *pbuf;
    uint64_t from = 0u;
    lv_err err = LV_OK;
    uint32_t i;

    pbuf = (uint8_t *)malloc(LVMPS_STORE_LOG_RECORD_MAX);
    if (pbuf == NULL) {
        return ob_capacity(diag, "outbox.open");
    }
    for (;;) {
        lv_log_record lr;
        lv_store_log_scan sc;
        lv_store_log_scan_result sr;
        lv_diag d;
        lv_bytes_in payload;

        memset(&lr, 0, sizeof(lr));
        memset(&sc, 0, sizeof(sc));
        memset(&sr, 0, sizeof(sr));
        memset(&d, 0, sizeof(d));
        sc.struct_size = (uint32_t)sizeof(sc);
        sc.writer_id = ob->writer_id;
        sc.from_sequence = from;
        sc.out_records = &lr;
        sc.record_cap = 1u;
        sc.payload_buf = pbuf;
        sc.payload_cap = LVMPS_STORE_LOG_RECORD_MAX;
        sr.struct_size = (uint32_t)sizeof(sr);
        err = ob->store->scan_log(ob->store_handle, &sc, &sr, &d);
        if (err != LV_OK) {
            err = (d.status == LV_E_TYPE_MISMATCH)
                      ? ob_fail(diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.open")
                      : ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.open");
            break;
        }
        if (sr.records_read == 1u) {
            ob_record *recs = NULL;
            uint32_t n = 0u;
            uint32_t j;
            payload.ptr = lr.payload.ptr;
            payload.len = lr.payload.len;
            err = ob_journal_decode(payload, &recs, &n,
                                    LVMPS_OUTBOX_JOURNAL_MAX_COUNT, diag);
            if (err != LV_OK) {
                break;
            }
            for (j = 0u; j < n; ++j) {
                if (recs[j].payload_offloaded != 0u) {
                    err = load_payload_object(ob, &recs[j], diag);
                    if (err != LV_OK) {
                        break;
                    }
                }
                err = upsert_loaded_record(ob, &recs[j], diag);
                if (err != LV_OK) {
                    break;
                }
            }
            for (j = 0u; j < n; ++j) {
                record_release_payload(&recs[j]);
            }
            free(recs);
            if (err != LV_OK) {
                break;
            }
        }
        if ((sr.flags & LV_STORE_LOG_SCAN_FLAG_HAS_MORE) != 0u) {
            if (sr.next_writer_id != 0u && sr.next_writer_id != ob->writer_id) {
                break;
            }
            from = sr.next_sequence;
            continue;
        }
        break;
    }
    free(pbuf);
    if (err != LV_OK) {
        return err;
    }
    /* Deterministic order by record_id (insertion order preserved). */
    for (i = 0u; i < ob->record_count; ++i) {
        uint32_t k = i;
        uint32_t j;
        for (j = i + 1u; j < ob->record_count; ++j) {
            if (ob->records[j].record_id < ob->records[k].record_id) {
                k = j;
            }
        }
        if (k != i) {
            ob_record tmp = ob->records[i];
            ob->records[i] = ob->records[k];
            ob->records[k] = tmp;
        }
    }
    ob->next_record_id = 1u;
    ob->next_handover_ref = 1u;
    for (i = 0u; i < ob->record_count; ++i) {
        if (ob->records[i].record_id >= ob->next_record_id) {
            ob->next_record_id = ob->records[i].record_id + 1u;
        }
        if (ob->records[i].handover_ref >= ob->next_handover_ref) {
            ob->next_handover_ref = ob->records[i].handover_ref + 1u;
        }
        ob->records[i].claim_active = 0u;
    }
    if (ob->next_record_id == 0u) {
        ob->next_record_id = 1u;
    }
    if (ob->next_handover_ref == 0u) {
        ob->next_handover_ref = 1u;
    }
    return LV_OK;
}

/* ------------------------------------------------------------ open/close */

static lv_err op_open(void *ctx, const lv_outbox_config *cfg,
                      lv_outbox **out, lv_diag *diag)
{
    lv_outbox *ob;
    lv_store_info info;
    lv_diag d;
    lv_err err;
    uint32_t def_dur;

    (void)ctx;
    if (out == NULL) {
        return ob_args(diag, "outbox.open");
    }
    *out = NULL;
    if (cfg == NULL || out == NULL) {
        return ob_args(diag, "outbox.open");
    }
    if (cfg->struct_size != (uint32_t)sizeof(*cfg) || cfg->flags != 0u ||
        cfg->arena == NULL || cfg->store == NULL || cfg->store_handle == NULL ||
        cfg->faults == NULL || cfg->faults_handle == NULL ||
        cfg->writer_id == 0u || cfg->clock == NULL ||
        cfg->max_records < 1u || cfg->max_records > LVMPS_OUTBOX_MAX_RECORDS ||
        cfg->max_adapters < 1u ||
        cfg->max_adapters > LVMPS_OUTBOX_MAX_ADAPTERS ||
        cfg->reserved != 0u || cfg->reserved2 != 0u) {
        return ob_args(diag, "outbox.open");
    }
    def_dur = cfg->default_required_durability == 0u
                  ? (uint32_t)LV_AT1_ATOMIC_REPLACE
                  : cfg->default_required_durability;
    if (def_dur != (uint32_t)LV_AT1_ATOMIC_REPLACE &&
        def_dur != (uint32_t)LV_AT2_MULTI_FILE) {
        return ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_OUTBOX_DETAIL_DURABILITY, "outbox.open");
    }
    ob = (lv_outbox *)calloc(1u, sizeof(*ob));
    if (ob == NULL) {
        return ob_capacity(diag, "outbox.open");
    }
    if (pthread_mutex_init(&ob->lock, NULL) != 0) {
        free(ob);
        return ob_args(diag, "outbox.open");
    }
    ob->cfg = *cfg;
    ob->arena = cfg->arena;
    ob->store = cfg->store;
    ob->store_handle = cfg->store_handle;
    ob->faults = cfg->faults;
    ob->faults_handle = cfg->faults_handle;
    ob->retire = cfg->retire;
    ob->writer_id = cfg->writer_id;
    ob->max_records = cfg->max_records;
    ob->max_adapters = cfg->max_adapters;
    ob->default_required_durability = def_dur;
    ob->clock = cfg->clock;
    ob->clock_ctx = cfg->clock_ctx;
    ob->records = (ob_record *)calloc(cfg->max_records, sizeof(ob_record));
    ob->adapters = (ob_adapter *)calloc(cfg->max_adapters, sizeof(ob_adapter));
    if (ob->records == NULL || ob->adapters == NULL) {
        free(ob->records);
        free(ob->adapters);
        (void)pthread_mutex_destroy(&ob->lock);
        free(ob);
        return ob_capacity(diag, "outbox.open");
    }
    ob->next_record_id = 1u;
    ob->next_handover_ref = 1u;
    memset(&info, 0, sizeof(info));
    memset(&d, 0, sizeof(d));
    info.struct_size = (uint32_t)sizeof(info);
    err = ob->store->info(ob->store_handle, &info, &d);
    if (err != LV_OK) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                      LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.open");
        goto fail;
    }
    ob->store_effective_durability = info.effective_durability;
    err = outbox_load_locked(ob, diag);
    if (err != LV_OK) {
        goto fail;
    }
    ob->ops.api_version = LVMPS_OUTBOX_API_VERSION;
    ob->ops.struct_size = (uint32_t)sizeof(ob->ops);
    ob->ops.ctx = ob;
    *out = ob;
    ob_ok_detail(diag, NULL);
    return LV_OK;

fail:
    if (ob->records != NULL) {
        uint32_t i;
        for (i = 0u; i < ob->record_count; ++i) {
            record_release_payload(&ob->records[i]);
        }
    }
    free(ob->records);
    free(ob->adapters);
    (void)pthread_mutex_destroy(&ob->lock);
    free(ob);
    return err;
}

static lv_err op_close(lv_outbox *ob, lv_diag *diag)
{
    uint32_t i;
    if (ob == NULL) {
        return ob_args(diag, "outbox.close");
    }
    if (pthread_mutex_lock(&ob->lock) == 0) {
        for (i = 0u; i < ob->record_count; ++i) {
            record_release_payload(&ob->records[i]);
        }
        ob->record_count = 0u;
        (void)pthread_mutex_unlock(&ob->lock);
    }
    (void)pthread_mutex_destroy(&ob->lock);
    free(ob->records);
    free(ob->adapters);
    free(ob);
    ob_ok_detail(diag, NULL);
    return LV_OK;
}

/* --------------------------------------------------------------- submit */

static int submit_validate_structural(const lv_outbox_submit_request *r,
                                      lv_mono_time *now)
{
    if (r->struct_size != (uint32_t)sizeof(*r) ||
        (r->flags & LV_OUTBOX_SUBMIT_FLAG_RESERVED_MASK) != 0u ||
        r->reserved0 != 0u || r->reserved1 != 0u || r->reserved2 != 0u ||
        !lvmps_op_id_valid(r->op) ||
        !lvmps_cell_id_valid(r->domain) ||
        !lvmps_cell_id_valid(r->instance) ||
        (!ob_cell_zero(r->task) && !lvmps_cell_id_valid(r->task)) ||
        r->execution_generation == 0u ||
        !ob_str_valid(r->target_ref, LVMPS_OUTBOX_TARGET_REF_MAX) ||
        r->payload.len > LVMPS_OUTBOX_PAYLOAD_MAX ||
        (r->payload.len > 0u && r->payload.ptr == NULL) ||
        r->idempotent > 1u || r->queryable > 1u ||
        r->max_attempts < 1u ||
        !ob_str_valid(r->adapter_id, LVMPS_OUTBOX_ADAPTER_ID_MAX) ||
        r->adapter_version == 0u ||
        !ob_str_valid(r->responsible, LVMPS_OUTBOX_RESPONSIBLE_MAX) ||
        r->now.boot_generation == 0u) {
        return 0;
    }
    if (r->adapter_id_hash != 0u &&
        r->adapter_id_hash != ob_hash_str(r->adapter_id)) {
        return 0;
    }
    if (r->idempotent != 0u) {
        if (!ob_str_valid(r->idempotency_scope, LVMPS_OUTBOX_SCOPE_MAX) ||
            !ob_str_valid(r->dedup_key, LVMPS_OUTBOX_DEDUP_MAX)) {
            return 0;
        }
    } else if ((r->idempotency_scope != NULL &&
                r->idempotency_scope[0] != '\0') ||
               (r->dedup_key != NULL && r->dedup_key[0] != '\0')) {
        return 0;
    }
    *now = r->now;
    return 1;
}

lv_err ob_op_submit(lv_outbox *ob, const lv_outbox_submit_request *r,
                    lv_outbox_record *out, lv_diag *diag);

static void submit_fill_from_request(ob_record *rec,
                                     const lv_outbox_submit_request *r,
                                     lv_mono_time now, uint32_t req_dur,
                                     uint64_t pre_content_hash)
{
    uint32_t static_flags = 0u;

    memset(rec, 0, sizeof(*rec));
    if ((r->flags & LV_OUTBOX_SUBMIT_FLAG_FAULT_REPORT) != 0u) {
        static_flags |= (uint32_t)LV_OUTBOX_FLAG_FAULT_REPORT;
    }
    if ((r->flags & LV_OUTBOX_SUBMIT_FLAG_COMPENSATION) != 0u) {
        static_flags |= (uint32_t)LV_OUTBOX_FLAG_COMPENSATION;
    }
    if (r->idempotent != 0u) {
        static_flags |= (uint32_t)LV_OUTBOX_FLAG_IDEMPOTENT;
    }
    if (r->queryable != 0u) {
        static_flags |= (uint32_t)LV_OUTBOX_FLAG_QUERYABLE;
    }
    rec->flags = static_flags;
    rec->state = LV_OUTBOX_INTENT;
    rec->pending_reason = LV_OUTBOX_PENDING_NONE;
    rec->idempotent = r->idempotent;
    rec->queryable = r->queryable;
    rec->send_attempted = 0u;
    rec->op = r->op;
    rec->contribution_id = r->contribution_id;
    rec->fault_id = r->fault_id;
    rec->domain = r->domain;
    rec->task = r->task;
    rec->instance = r->instance;
    rec->execution_generation = r->execution_generation;
    (void)ob_str_copy(rec->target_ref, sizeof(rec->target_ref), r->target_ref);
    rec->target_ref_hash = ob_hash_str(rec->target_ref);
    rec->target_generation = r->target_generation;
    rec->expected_version = r->expected_version;
    rec->payload_len = (uint32_t)r->payload.len;
    rec->payload_codec = r->payload_codec;
    rec->payload_offloaded =
        rec->payload_len > LVMPS_OUTBOX_INLINE_PAYLOAD_MAX ? 1u : 0u;
    rec->input_version = r->input_version;
    if (r->idempotent != 0u) {
        (void)ob_str_copy(rec->idem_scope, sizeof(rec->idem_scope),
                          r->idempotency_scope);
        (void)ob_str_copy(rec->dedup_key, sizeof(rec->dedup_key),
                          r->dedup_key);
    }
    rec->idem_scope_hash = ob_hash_str(rec->idem_scope);
    rec->dedup_key_hash = ob_hash_str(rec->dedup_key);
    rec->disposal_ref = r->disposal_ref;
    rec->compensation_ref = r->compensation_ref;
    rec->auth_ref = r->auth_ref;
    (void)ob_str_copy(rec->responsible, sizeof(rec->responsible),
                      r->responsible);
    rec->responsible_hash = ob_hash_str(rec->responsible);
    (void)ob_str_copy(rec->adapter_id, sizeof(rec->adapter_id),
                      r->adapter_id);
    rec->adapter_id_hash = ob_hash_str(rec->adapter_id);
    rec->adapter_version = r->adapter_version;
    rec->adapter_caps = 0u;
    rec->resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
    rec->attempts = 0u;
    rec->max_attempts = r->max_attempts;
    rec->created_at = now;
    rec->updated_at = now;
    rec->deadline = r->deadline;
    rec->response_deadline = r->response_deadline;
    rec->required_durability = req_dur;
    rec->content_hash = pre_content_hash;
    ob_fill_text(rec);
}

lv_err ob_op_submit(lv_outbox *ob, const lv_outbox_submit_request *r,
                    lv_outbox_record *out, lv_diag *diag)
{
    lv_mono_time now;
    uint32_t req_dur = 0u;
    ob_record candidate;
    ob_record *existing;
    ob_record *rec;
    lv_err err;
    uint32_t submit_flags;
    int fault_report;
    int allowed;
    uint64_t content_hash;

    if (ob == NULL || r == NULL || out == NULL) {
        return ob_args(diag, "outbox.submit");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return ob_args(diag, "outbox.submit");
    }
    memset(out, 0, sizeof(*out));
    memset(&candidate, 0, sizeof(candidate));
    if (!submit_validate_structural(r, &now)) {
        err = ob_args(diag, "outbox.submit");
        goto done;
    }
    submit_flags = r->flags;
    fault_report = (submit_flags & LV_OUTBOX_SUBMIT_FLAG_FAULT_REPORT) != 0u;
    allowed = (submit_flags & LV_OUTBOX_SUBMIT_FLAG_ALLOWED_EFFECT) != 0u;

    /* 1. Blocked attempt: reject with zero record, fault fact only. */
    if ((submit_flags & LV_OUTBOX_SUBMIT_FLAG_BLOCKED_ATTEMPT) != 0u) {
        ob_emit_fault_blocked(ob, r, (uint32_t)LV_FAULT_CAT_CONSTRAINT,
                              (uint32_t)LV_REASON_OUT_OF_SCOPE,
                              LVMPS_OUTBOX_DETAIL_BLOCKED_NOT_ALLOWED, diag);
        err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                      LVMPS_OUTBOX_DETAIL_BLOCKED_NOT_ALLOWED, "outbox.submit");
        goto done;
    }
    /* 2. Only an allowed external effect or an authorized fault report enters.
     * Blocked/out-of-scope attempts never create a record. */
    if (fault_report) {
        lv_fault_fact fact;
        lv_diag fd;
        if (r->contribution_id != 0u || r->fault_id == 0u || allowed) {
            ob_emit_fault_blocked(ob, r, (uint32_t)LV_FAULT_CAT_CONSTRAINT,
                                  (uint32_t)LV_REASON_OUT_OF_SCOPE,
                                  LVMPS_OUTBOX_DETAIL_NOT_ALLOWED, diag);
            err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_OUTBOX_DETAIL_NOT_ALLOWED, "outbox.submit");
            goto done;
        }
        memset(&fact, 0, sizeof(fact));
        memset(&fd, 0, sizeof(fd));
        if (ob->faults->find_fact == NULL ||
            ob->faults->find_fact(ob->faults_handle, r->fault_id, &fact,
                                  &fd) != LV_OK) {
            err = ob_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          LVMPS_OUTBOX_DETAIL_FAULT_UNKNOWN, "outbox.submit");
            goto done;
        }
    } else {
        if (!allowed || r->contribution_id == 0u || r->fault_id != 0u) {
            ob_emit_fault_blocked(ob, r, (uint32_t)LV_FAULT_CAT_CONSTRAINT,
                                  (uint32_t)LV_REASON_OUT_OF_SCOPE,
                                  LVMPS_OUTBOX_DETAIL_NOT_ALLOWED, diag);
            err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_OUTBOX_DETAIL_NOT_ALLOWED, "outbox.submit");
            goto done;
        }
    }
    if (r->auth_ref == 0u) {
        ob_emit_fault_blocked(ob, r, (uint32_t)LV_FAULT_CAT_AUTH_DENY,
                              (uint32_t)LV_REASON_AUTH_DENIED,
                              LVMPS_OUTBOX_DETAIL_NOT_AUTHORIZED, diag);
        err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                      LVMPS_OUTBOX_DETAIL_NOT_AUTHORIZED, "outbox.submit");
        goto done;
    }
    if ((submit_flags & LV_OUTBOX_SUBMIT_FLAG_COMPENSATION) != 0u && !allowed) {
        err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                      LVMPS_OUTBOX_DETAIL_NOT_ALLOWED, "outbox.submit");
        goto done;
    }
    /* 3. Durability (AT1/AT2 only, achievable by the store). */
    err = ob_required_dur(ob, r->required_durability, 0u, &req_dur, diag);
    if (err != LV_OK) {
        goto done;
    }
    {
        lv_evidence ev0;
        ob_ev evtmp;
        (void)ev0;
        if (!ob_ev_from_input(&evtmp, &r->evidence)) {
            err = ob_args(diag, "outbox.submit");
            goto done;
        }
    }
    /* 4. Same op + same canonical content is idempotent; different content is
     * an op conflict (never overwrite/replay). */
    submit_fill_from_request(&candidate, r, now, req_dur, 0u);
    candidate.payload = NULL;
    content_hash = ob_content_digest(&candidate);
    candidate.content_hash = content_hash;
    existing = ob_find_by_op(ob, r->op);
    if (existing != NULL) {
        if (existing->content_hash == content_hash) {
            ob_materialize(existing, out);
            ob->stats.idempotent_submits += 1u;
            ob_ok_detail(diag, LVMPS_OUTBOX_DETAIL_IDEMPOTENT);
            err = LV_OK;
        } else {
            err = ob_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_OUTBOX_DETAIL_OP_CONFLICT, "outbox.submit");
        }
        goto done;
    }
    if (ob->record_count >= ob->max_records) {
        err = ob_capacity(diag, "outbox.submit");
        goto done;
    }
    /* 5. New record: copy payload, allocate stable record_id, persist intent. */
    rec = &ob->records[ob->record_count];
    *rec = candidate;
    if (rec->payload_len > 0u) {
        rec->payload = (uint8_t *)malloc(rec->payload_len);
        if (rec->payload == NULL) {
            err = ob_capacity(diag, "outbox.submit");
            goto done;
        }
        memcpy(rec->payload, r->payload.ptr, rec->payload_len);
        rec->payload_digest = lvmps_fnv1a64(rec->payload, rec->payload_len);
    } else {
        rec->payload = NULL;
        rec->payload_digest = 0u;
    }
    rec->record_id = ob->next_record_id;
    rec->record_generation = 1u;
    rec->in_use = 1u;
    rec->claim_active = 0u;
    (void)ob_ev_from_input(&rec->evidence, &r->evidence);
    {
        ob_adapter *ad = ob_find_adapter_ptr(ob, rec->adapter_id_hash,
                                            rec->adapter_version);
        if (ad != NULL) {
            rec->adapter_caps = ad->caps;
        }
    }
    ob_fill_text(rec);
    ob->record_count += 1u;
    ob->next_record_id += 1u;
    ob->stats.submitted += 1u;

    err = ob_persist_record(ob, rec, req_dur, diag);
    if (err != LV_OK) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_NOT_PERSISTED, "outbox.submit");
        ob_materialize(rec, out);
        goto done;
    }
    if (fault_report) {
        lv_evidence ev;
        lv_err aerr;
        memset(&ev, 0, sizeof(ev));
        ev = ob_ev_view(&rec->evidence);
        aerr = ob_fault_audit_external(ob, rec,
                                       (uint32_t)LV_FAULT_REPORT_EXTERNAL_QUEUED,
                                       (uint32_t)LV_FAULT_AUDIT_EXTERNAL_QUEUED,
                                       ev, "outbox.external_queued", diag);
        if (aerr != LV_OK) {
            ob_materialize(rec, out);
            err = ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                          LVMPS_OUTBOX_DETAIL_FAULT_UNRECORDED,
                          "outbox.submit");
            goto done;
        }
    }
    ob_materialize(rec, out);
    ob_ok_detail(diag, NULL);
    err = LV_OK;

done:
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* --------------------------------------------------------------- persist */

static lv_err op_persist(lv_outbox *ob, const lv_outbox_persist_request *r,
                         lv_outbox_record *out, lv_diag *diag)
{
    ob_record *rec = NULL;
    lv_mono_time now;
    uint32_t req_dur = 0u;
    ob_record tmp;
    lv_err err;

    if (ob == NULL || r == NULL || out == NULL) {
        return ob_args(diag, "outbox.persist");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return ob_args(diag, "outbox.persist");
    }
    memset(out, 0, sizeof(*out));
    if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u || r->reserved2 != 0u) {
        err = ob_args(diag, "outbox.persist");
        goto done;
    }
    err = ob_now(ob, &r->now, &now, diag);
    if (err != LV_OK) {
        goto done;
    }
    {
        ob_ev evtmp;
        if (!ob_ev_from_input(&evtmp, &r->evidence)) {
            err = ob_args(diag, "outbox.persist");
            goto done;
        }
    }
    err = ob_resolve(ob, r->record_id, r->op, &rec, diag);
    if (err != LV_OK) {
        goto done;
    }
    err = ob_check_expected(rec, r->expected_record_generation, diag);
    if (err != LV_OK) {
        ob_materialize(rec, out);
        goto done;
    }
    err = ob_required_dur(ob, r->required_durability, rec->required_durability,
                          &req_dur, diag);
    if (err != LV_OK) {
        ob_materialize(rec, out);
        goto done;
    }
    if (rec->persisted != 0u && rec->required_durability == req_dur &&
        rec->achieved_durability >= req_dur) {
        ob_materialize(rec, out);
        ob_ok_detail(diag, NULL);
        err = LV_OK;
        goto done;
    }
    tmp = *rec;
    tmp.record_generation = rec->record_generation + 1u;
    tmp.updated_at = now;
    tmp.required_durability = req_dur;
    err = ob_persist_record(ob, &tmp, req_dur, diag);
    if (err != LV_OK) {
        if (rec->persisted != 0u) {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                          LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.persist");
        } else {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          LVMPS_OUTBOX_DETAIL_NOT_PERSISTED, "outbox.persist");
        }
        ob_materialize(rec, out);
        goto done;
    }
    *rec = tmp;
    rec->persisted = 1u;
    rec->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
    ob_materialize(rec, out);
    ob_ok_detail(diag, NULL);
    err = LV_OK;

done:
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* ------------------------------------------------------------------- arm */

static lv_err op_arm(lv_outbox *ob, const lv_outbox_arm_request *r,
                     lv_outbox_record *out, lv_diag *diag)
{
    ob_record *rec = NULL;
    lv_mono_time now;
    uint32_t req_dur = 0u;
    ob_record tmp;
    lv_err err;

    if (ob == NULL || r == NULL || out == NULL) {
        return ob_args(diag, "outbox.arm");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return ob_args(diag, "outbox.arm");
    }
    memset(out, 0, sizeof(*out));
    if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u || r->reserved2 != 0u ||
        r->execution_generation == 0u) {
        err = ob_args(diag, "outbox.arm");
        goto done;
    }
    {
        ob_ev evtmp;
        if (!ob_ev_from_input(&evtmp, &r->evidence)) {
            err = ob_args(diag, "outbox.arm");
            goto done;
        }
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
        ob_materialize(rec, out);
        goto done;
    }
    /* Single send right: a claim held by another execution generation is
     * reported as outbox.send_claimed (OWNER_MISMATCH), including when the
     * record has already been moved to ARMED by that other generation. */
    if (rec->claim_active != 0u) {
        err = ob_fail(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                      LVMPS_OUTBOX_DETAIL_SEND_CLAIMED, "outbox.arm");
        ob_materialize(rec, out);
        goto done;
    }
    if (rec->send_claim_id != 0u &&
        rec->send_claim_owner != r->execution_generation) {
        err = ob_fail(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                      LVMPS_OUTBOX_DETAIL_SEND_CLAIMED, "outbox.arm");
        ob_materialize(rec, out);
        goto done;
    }
    if (rec->state != LV_OUTBOX_INTENT && rec->state != LV_OUTBOX_NOT_SENT) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_STATE, "outbox.arm");
        ob_materialize(rec, out);
        goto done;
    }
    if (rec->persisted == 0u ||
        (rec->flags & (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED) != 0u) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_NOT_PERSISTED, "outbox.arm");
        ob_materialize(rec, out);
        goto done;
    }
    err = ob_required_dur(ob, r->required_durability, rec->required_durability,
                          &req_dur, diag);
    if (err != LV_OK) {
        ob_materialize(rec, out);
        goto done;
    }
    tmp = *rec;
    tmp.record_generation = rec->record_generation + 1u;
    tmp.state = LV_OUTBOX_ARMED;
    tmp.pending_reason = LV_OUTBOX_PENDING_NONE;
    tmp.send_claim_owner = r->execution_generation;
    tmp.send_claim_id = tmp.record_generation;
    tmp.updated_at = now;
    tmp.required_durability = req_dur;
    if (r->evidence.kind != 0u || r->evidence.len > 0u) {
        (void)ob_ev_from_input(&tmp.evidence, &r->evidence);
    }
    err = ob_persist_record(ob, &tmp, req_dur, diag);
    if (err != LV_OK) {
        rec->persisted = 0u;
        rec->achieved_durability = 0u;
        rec->flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                      LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.arm");
        ob_materialize(rec, out);
        goto done;
    }
    *rec = tmp;
    rec->persisted = 1u;
    rec->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
    ob->stats.armed += 1u;
    ob_materialize(rec, out);
    ob_ok_detail(diag, NULL);
    err = LV_OK;

done:
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* -------------------------------------------------------------- withdraw */

static lv_err op_withdraw(lv_outbox *ob, const lv_outbox_withdraw_request *r,
                          lv_outbox_record *out, lv_diag *diag)
{
    ob_record *rec = NULL;
    lv_mono_time now;
    uint32_t req_dur = 0u;
    ob_record tmp;
    lv_err err;

    if (ob == NULL || r == NULL || out == NULL) {
        return ob_args(diag, "outbox.withdraw");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return ob_args(diag, "outbox.withdraw");
    }
    memset(out, 0, sizeof(*out));
    if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u || r->reserved2 != 0u ||
        r->requester_id_hash == 0u) {
        err = ob_args(diag, "outbox.withdraw");
        goto done;
    }
    {
        ob_ev evtmp;
        if (!ob_ev_from_input(&evtmp, &r->evidence)) {
            err = ob_args(diag, "outbox.withdraw");
            goto done;
        }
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
        ob_materialize(rec, out);
        goto done;
    }
    if ((rec->flags & (uint32_t)LV_OUTBOX_FLAG_RESPONSIBILITY_TRANSFERRED) != 0u ||
        rec->handover_ref != 0u) {
        if (r->requester_id_hash != rec->responsible_hash) {
            err = ob_fail(diag, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                          LVMPS_OUTBOX_DETAIL_NOT_RESPONSIBLE,
                          "outbox.withdraw");
            ob_materialize(rec, out);
            goto done;
        }
    }
    if (rec->state == LV_OUTBOX_WITHDRAWN) {
        ob_materialize(rec, out);
        ob_ok_detail(diag, LVMPS_OUTBOX_DETAIL_IDEMPOTENT);
        err = LV_OK;
        goto done;
    }
    if (rec->state == LV_OUTBOX_SENT || rec->state == LV_OUTBOX_UNKNOWN ||
        rec->state == LV_OUTBOX_PENDING ||
        rec->state == LV_OUTBOX_CONFIRMED ||
        rec->state == LV_OUTBOX_RESOLVED) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_WITHDRAW_AFTER_SEND,
                      "outbox.withdraw");
        ob_materialize(rec, out);
        goto done;
    }
    if (rec->state != LV_OUTBOX_INTENT && rec->state != LV_OUTBOX_ARMED &&
        rec->state != LV_OUTBOX_NOT_SENT) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_STATE, "outbox.withdraw");
        ob_materialize(rec, out);
        goto done;
    }
    err = ob_required_dur(ob, r->required_durability, rec->required_durability,
                          &req_dur, diag);
    if (err != LV_OK) {
        ob_materialize(rec, out);
        goto done;
    }
    tmp = *rec;
    tmp.record_generation = rec->record_generation + 1u;
    tmp.state = LV_OUTBOX_WITHDRAWN;
    tmp.pending_reason = LV_OUTBOX_PENDING_NONE;
    tmp.send_claim_owner = 0u;
    tmp.send_claim_id = 0u;
    tmp.updated_at = now;
    tmp.required_durability = req_dur;
    if (r->evidence.kind != 0u || r->evidence.len > 0u) {
        (void)ob_ev_from_input(&tmp.evidence, &r->evidence);
    }
    err = ob_persist_record(ob, &tmp, req_dur, diag);
    if (err != LV_OK) {
        rec->persisted = 0u;
        rec->achieved_durability = 0u;
        rec->flags |= (uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                      LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.withdraw");
        ob_materialize(rec, out);
        goto done;
    }
    *rec = tmp;
    rec->persisted = 1u;
    rec->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
    ob->stats.withdrawn += 1u;
    ob_materialize(rec, out);
    ob_ok_detail(diag, NULL);
    err = LV_OK;

done:
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* ------------------------------------------------------------- ops table */

static const lv_outbox_ops g_outbox_ops = {
    .api_version = LVMPS_OUTBOX_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_outbox_ops),
    .ctx = NULL,
    .open = op_open,
    .close = op_close,
    .register_adapter = ob_register_adapter,
    .unregister_adapter = ob_unregister_adapter,
    .list_adapters = ob_list_adapters,
    .submit = ob_op_submit,
    .persist = op_persist,
    .arm = op_arm,
    .send = ob_op_send,
    .query = ob_op_query,
    .retry = ob_op_retry,
    .compensate = ob_op_compensate,
    .withdraw = op_withdraw,
    .backfill = ob_op_backfill,
    .handover = ob_op_handover,
    .export_pending = ob_op_export_pending,
    .get_record = ob_op_get_record,
    .list_records = ob_op_list_records,
    .stats = ob_op_stats
};

const lv_outbox_ops *lvmps_outbox_ops_v1(void)
{
    return &g_outbox_ops;
}
