/* lv-MPS v1.11 M6a.B: outbox administrative paths (backfill, responsibility
 * handover, pending export, record listing and stats).
 *
 *   - backfill validates the whole batch before any change (unknown op /
 *     mismatched target/version/generation => zero change with
 *     outbox.backfill_unknown); consistent duplicates are idempotent;
 *     conflicting evidence keeps the prior state/resolution, sets
 *     CONFLICT_ISOLATED and is reported with outbox.backfill_conflict while
 *     consistent records in the same batch still apply; changed records are
 *     persisted in one atomic journal append.
 *   - handover requires confirmed acceptance evidence, strictly newer control
 *     generation and matching old responsible party; it writes
 *     responsible/handover_ref/RESPONSIBILITY_TRANSFERRED + new execution
 *     generation, leaves state unchanged, persists atomically and makes the
 *     old party lose write rights (enforced in outbox_send.c). It never moves
 *     authorization, resource ownership or kernel bindings.
 *   - export_pending maps unssettled records to lv_pending_item without
 *     mutating or resolving anything (read-only; recovery merges by op id).
 */
#include "internal/outbox/outbox_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_err adm_args(lv_diag *diag, const char *loc)
{
    return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LVMPS_OUTBOX_DETAIL_ARGS, loc);
}

static int state_mask_valid(uint32_t mask)
{
    return (mask & ~0x3FEu) == 0u;
}

static int rec_matches_filter(const lv_outbox_filter *f, const ob_record *rec)
{
    if (f == NULL) {
        return 1;
    }
    if (f->state_mask != 0u &&
        (f->state_mask & (1u << rec->state)) == 0u) {
        return 0;
    }
    if (f->domain_id != 0u && rec->domain.instance != f->domain_id) {
        return 0;
    }
    if (!ob_cell_zero(f->task) && !ob_cell_eq(f->task, rec->task)) {
        return 0;
    }
    if (!ob_op_zero(f->op) && !ob_op_eq(f->op, rec->op)) {
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------- backfill */

static int backfill_apply(ob_record *w, uint32_t res, const ob_ev *ev,
                          lv_mono_time now)
{
    if (w->state == LV_OUTBOX_CONFIRMED) {
        if (res == (uint32_t)LV_RESOLUTION_COMMITTED) {
            return 0; /* consistent duplicate */
        }
        return 2; /* conflict */
    }
    if (w->state == LV_OUTBOX_RESOLVED) {
        if (w->resolution == res) {
            return 0;
        }
        return 2;
    }
    if (w->state == LV_OUTBOX_SENT || w->state == LV_OUTBOX_UNKNOWN ||
        w->state == LV_OUTBOX_PENDING) {
        w->record_generation += 1u;
        w->state = LV_OUTBOX_RESOLVED;
        w->resolution = res;
        w->pending_reason = (uint32_t)LV_OUTBOX_PENDING_NONE;
        w->flags |= (uint32_t)LV_OUTBOX_FLAG_RESOLVED_BY_BACKFILL;
        w->flags &= ~(uint32_t)LV_OUTBOX_FLAG_CONFLICT_ISOLATED;
        w->conflict_isolated = 0u;
        w->send_claim_owner = 0u;
        w->send_claim_id = 0u;
        w->evidence = *ev;
        w->updated_at = now;
        w->last_status = (uint32_t)LV_OK;
        w->last_reason = (uint32_t)LV_REASON_NONE;
        return 1;
    }
    return 2;
}

static void backfill_mark_conflict(ob_record *w, lv_mono_time now)
{
    w->record_generation += 1u;
    w->flags |= (uint32_t)LV_OUTBOX_FLAG_CONFLICT_ISOLATED;
    w->conflict_isolated = 1u;
    w->pending_reason = (uint32_t)LV_OUTBOX_PENDING_CONFLICT;
    w->updated_at = now;
    w->last_status = (uint32_t)LV_E_TYPE_MISMATCH;
    w->last_reason = (uint32_t)LV_REASON_VERSION_MISMATCH;
}

lv_err ob_op_backfill(lv_outbox *ob, const lv_outbox_backfill *records,
                      uint32_t count, lv_outbox_backfill_result *out,
                      lv_diag *diag)
{
    lv_mono_time now;
    ob_record **touched = NULL;
    ob_record *work = NULL;
    uint32_t *entry_idx = NULL;
    int *changed = NULL;
    int *conflicted = NULL;
    uint32_t touched_n = 0u;
    uint32_t i;
    uint32_t accepted = 0u;
    uint32_t idempotent = 0u;
    uint32_t conflicted_n = 0u;
    uint64_t first_conflict = 0u;
    lv_op_id first_conflict_op;
    lv_err err = LV_OK;
    uint64_t *persist_recs = NULL;
    ob_record **persist_ptrs = NULL;
    uint32_t persist_n = 0u;
    uint32_t req_dur = 0u;
    uint64_t seq = 0u;

    memset(&first_conflict_op, 0, sizeof(first_conflict_op));
    if (ob == NULL || out == NULL || (records == NULL && count > 0u)) {
        return adm_args(diag, "outbox.backfill");
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (count == 0u || count > LVMPS_OUTBOX_MAX_RECORDS) {
        return adm_args(diag, "outbox.backfill");
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return adm_args(diag, "outbox.backfill");
    }
    err = ob_now(ob, NULL, &now, diag);
    if (err != LV_OK) {
        goto done;
    }
    touched = (ob_record **)calloc(count, sizeof(*touched));
    work = (ob_record *)calloc(count, sizeof(*work));
    entry_idx = (uint32_t *)calloc(count, sizeof(*entry_idx));
    changed = (int *)calloc(count, sizeof(*changed));
    conflicted = (int *)calloc(count, sizeof(*conflicted));
    if (touched == NULL || work == NULL || entry_idx == NULL ||
        changed == NULL || conflicted == NULL) {
        err = ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.backfill");
        goto done;
    }

    /* Pass 1: validate the whole batch (zero change on any unknown/mismatch). */
    for (i = 0u; i < count; ++i) {
        const lv_outbox_backfill *e = &records[i];
        ob_record *rec = NULL;
        ob_ev ev;
        int j;
        if (e->struct_size != (uint32_t)sizeof(*e) || e->flags != 0u ||
            e->reserved0 != 0u || e->reserved1 != 0u) {
            err = adm_args(diag, "outbox.backfill");
            goto done;
        }
        if (e->resolution != (uint32_t)LV_RESOLUTION_COMMITTED &&
            e->resolution != (uint32_t)LV_RESOLUTION_ROLLED_BACK) {
            err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN,
                          "outbox.backfill");
            goto done;
        }
        if (!ob_str_valid(e->source, 128u) || e->evidence.len == 0u ||
            !ob_ev_from_input(&ev, &e->evidence)) {
            err = adm_args(diag, "outbox.backfill");
            goto done;
        }
        if (e->record_id == 0u && ob_op_zero(e->op)) {
            err = adm_args(diag, "outbox.backfill");
            goto done;
        }
        if (e->record_id != 0u) {
            rec = ob_find_by_id(ob, e->record_id);
            if (rec != NULL && !ob_op_zero(e->op) &&
                !ob_op_eq(rec->op, e->op)) {
                rec = NULL;
            }
        } else {
            rec = ob_find_by_op(ob, e->op);
        }
        if (rec == NULL) {
            err = ob_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN,
                          "outbox.backfill");
            goto done;
        }
        if (e->expected_record_generation != 0u &&
            e->expected_record_generation != rec->record_generation) {
            err = ob_fail(diag, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_BINDING_STALE,
                          LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN,
                          "outbox.backfill");
            goto done;
        }
        if (e->target_ref != NULL && e->target_ref[0] != '\0') {
            if (strcmp(e->target_ref, rec->target_ref) != 0) {
                err = ob_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN,
                              "outbox.backfill");
                goto done;
            }
            if (e->target_ref_hash != 0u &&
                e->target_ref_hash != rec->target_ref_hash) {
                err = ob_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN,
                              "outbox.backfill");
                goto done;
            }
        } else if (e->target_ref_hash != 0u &&
                   e->target_ref_hash != rec->target_ref_hash) {
            err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN,
                          "outbox.backfill");
            goto done;
        }
        if (e->expected_version != 0u &&
            e->expected_version != rec->expected_version) {
            err = ob_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_OUTBOX_DETAIL_BACKFILL_UNKNOWN,
                          "outbox.backfill");
            goto done;
        }
        if (rec->claim_active != 0u) {
            err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          LVMPS_OUTBOX_DETAIL_STATE, "outbox.backfill");
            goto done;
        }
        for (j = 0; j < (int)touched_n; ++j) {
            if (touched[j] == rec) {
                break;
            }
        }
        if (j == (int)touched_n) {
            touched[touched_n] = rec;
            work[touched_n] = *rec;
            touched_n += 1u;
        }
        entry_idx[i] = (uint32_t)j;
    }

    /* Pass 2: apply in order to working copies (duplicates see prior apply). */
    for (i = 0u; i < count; ++i) {
        const lv_outbox_backfill *e = &records[i];
        ob_record *w = &work[entry_idx[i]];
        ob_ev ev;
        int r;
        (void)ob_ev_from_input(&ev, &e->evidence);
        r = backfill_apply(w, e->resolution, &ev, now);
        if (r == 0) {
            idempotent += 1u;
        } else if (r == 1) {
            accepted += 1u;
            changed[entry_idx[i]] = 1;
        } else {
            conflicted_n += 1u;
            conflicted[entry_idx[i]] = 1;
            if (first_conflict == 0u) {
                first_conflict = 1u;
                first_conflict_op = e->op;
            }
            backfill_mark_conflict(w, now);
            changed[entry_idx[i]] = 1;
        }
    }

    if (conflicted_n == 0u) {
        first_conflict_op = (lv_op_id){0u, 0u, 0u};
    }

    /* Gather changed records and persist as one atomic journal append. */
    persist_recs = (uint64_t *)calloc(touched_n, sizeof(*persist_recs));
    persist_ptrs = (ob_record **)calloc(touched_n, sizeof(*persist_ptrs));
    if (persist_recs == NULL || persist_ptrs == NULL) {
        err = ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.backfill");
        goto done;
    }
    for (i = 0u; i < touched_n; ++i) {
        if (changed[i] != 0) {
            persist_ptrs[persist_n] = &work[i];
            if (work[i].required_durability > req_dur) {
                req_dur = work[i].required_durability;
            }
            persist_n += 1u;
        }
    }
    if (persist_n == 0u) {
        /* Pure idempotent duplicates: no state change, no persistence. */
        out->accepted = 0u;
        out->idempotent = idempotent;
        out->conflicted = 0u;
        ob_ok_detail(diag, NULL);
        err = LV_OK;
        goto done;
    }
    err = ob_required_dur(ob, 0u, req_dur, &req_dur, diag);
    if (err != LV_OK) {
        goto done;
    }
    for (i = 0u; i < persist_n; ++i) {
        persist_ptrs[i]->required_durability = req_dur;
    }
    err = ob_persist_batch(ob, persist_ptrs, persist_n, req_dur, &seq, diag);
    if (err != LV_OK) {
        (void)ob_emit_storage_fault(ob, touched[0], diag);
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                      LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.backfill");
        goto done;
    }
    for (i = 0u; i < touched_n; ++i) {
        if (changed[i] != 0) {
            *touched[i] = work[i];
            touched[i]->persisted = 1u;
            touched[i]->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
        }
    }
    ob->stats.backfills += 1u;
    ob->stats.conflicts += conflicted_n;
    out->accepted = accepted;
    out->idempotent = idempotent;
    out->conflicted = conflicted_n;
    if (conflicted_n > 0u) {
        out->flags = (uint32_t)LV_OUTBOX_BACKFILL_FLAG_CONFLICT_ISOLATED;
        out->first_conflict_op = first_conflict_op;
        err = ob_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                      LVMPS_OUTBOX_DETAIL_BACKFILL_CONFLICT,
                      "outbox.backfill");
    } else {
        ob_ok_detail(diag, NULL);
        err = LV_OK;
    }

done:
    free(touched);
    free(work);
    free(entry_idx);
    free(changed);
    free(conflicted);
    free(persist_recs);
    free(persist_ptrs);
    if (out != NULL) {
        ob_diag_copy(&out->diag, diag);
    }
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* ------------------------------------------------------------- handover */

static int rec_in_scope(const ob_record *rec, lv_cell_id scope,
                        uint64_t domain_id)
{
    int in = ob_cell_eq(rec->domain, scope) || ob_cell_eq(rec->task, scope) ||
             ob_cell_eq(rec->instance, scope);
    if (!in) {
        return 0;
    }
    if (domain_id != 0u && rec->domain.instance != domain_id) {
        return 0;
    }
    return 1;
}

static int state_is_unresolved(uint32_t state)
{
    return state == LV_OUTBOX_SENT || state == LV_OUTBOX_UNKNOWN ||
           state == LV_OUTBOX_PENDING;
}

lv_err ob_op_handover(lv_outbox *ob,
                      const lv_outbox_handover_request *r,
                      lv_outbox_handover_result *out, lv_diag *diag)
{
    lv_mono_time now;
    ob_record **sel = NULL;
    uint32_t sel_n = 0u;
    uint32_t eligible = 0u;
    uint32_t i;
    lv_err err = LV_OK;
    ob_ev takeover;
    lv_evidence takeover_view;
    uint32_t req_dur = 0u;
    uint32_t max_req = 0u;
    uint64_t ref;
    ob_record *work = NULL;
    ob_record **work_ptrs = NULL;
    uint64_t seq = 0u;
    uint64_t remaining = 0u;

    if (ob == NULL || r == NULL || out == NULL) {
        return adm_args(diag, "outbox.handover");
    }
    memset(out, 0, sizeof(*out));
    memset(&takeover, 0, sizeof(takeover));
    if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u || !lvmps_cell_id_valid(r->scope) ||
        r->execution_generation == 0u ||
        !ob_str_valid(r->old_responsible, LVMPS_OUTBOX_RESPONSIBLE_MAX) ||
        !ob_str_valid(r->new_responsible, LVMPS_OUTBOX_RESPONSIBLE_MAX) ||
        strcmp(r->old_responsible, r->new_responsible) == 0 ||
        (r->ops == NULL && r->op_count > 0u)) {
        return adm_args(diag, "outbox.handover");
    }
    if (r->new_control_generation <= r->old_control_generation) {
        return ob_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_CONSTRAINT_CHANGED,
                       LVMPS_OUTBOX_DETAIL_HANDOVER_CONTROL,
                       "outbox.handover");
    }
    if (r->takeover_evidence.len > 0u || r->takeover_evidence.kind != 0u ||
        r->takeover_evidence.data != NULL) {
        if (!ob_ev_from_input(&takeover, &r->takeover_evidence) ||
            takeover.len == 0u) {
            return adm_args(diag, "outbox.handover");
        }
    } else if (r->acceptance_ref != NULL && r->acceptance_ref[0] != '\0') {
        size_t n = strlen(r->acceptance_ref);
        if (n == 0u || n > LVMPS_OUTBOX_EVIDENCE_MAX) {
            return adm_args(diag, "outbox.handover");
        }
        takeover.kind = (uint32_t)LV_EVIDENCE_POLICY;
        takeover.version = 1u;
        takeover.len = (uint32_t)n;
        memcpy(takeover.data, r->acceptance_ref, n);
        takeover.digest = lvmps_fnv1a64(takeover.data, n);
    } else {
        return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_OUTBOX_DETAIL_HANDOVER_UNCONFIRMED,
                       "outbox.handover");
    }
    takeover_view = ob_ev_view(&takeover);

    if (pthread_mutex_lock(&ob->lock) != 0) {
        return adm_args(diag, "outbox.handover");
    }
    err = ob_now(ob, &r->now, &now, diag);
    if (err != LV_OK) {
        goto done;
    }
    sel = (ob_record **)calloc(ob->max_records, sizeof(*sel));
    if (sel == NULL) {
        err = ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.handover");
        goto done;
    }
    /* Count eligible unresolved records in scope (for remaining). */
    for (i = 0u; i < ob->record_count; ++i) {
        ob_record *rec = &ob->records[i];
        if (rec_in_scope(rec, r->scope, r->domain_id) &&
            state_is_unresolved(rec->state)) {
            eligible += 1u;
        }
    }
    if (r->ops != NULL && r->op_count > 0u) {
        for (i = 0u; i < r->op_count; ++i) {
            ob_record *rec;
            uint32_t j;
            if (!lvmps_op_id_valid(r->ops[i])) {
                err = adm_args(diag, "outbox.handover");
                goto done;
            }
            for (j = 0u; j < i; ++j) {
                if (ob_op_eq(r->ops[j], r->ops[i])) {
                    err = adm_args(diag, "outbox.handover");
                    goto done;
                }
            }
            rec = ob_find_by_op(ob, r->ops[i]);
            if (rec == NULL ||
                !rec_in_scope(rec, r->scope, r->domain_id)) {
                err = ob_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_OUTBOX_DETAIL_HANDOVER_UNKNOWN_OP,
                              "outbox.handover");
                goto done;
            }
            if (!state_is_unresolved(rec->state)) {
                err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_OUTBOX_DETAIL_HANDOVER_STATE,
                              "outbox.handover");
                goto done;
            }
            if (rec->claim_active != 0u) {
                err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_OUTBOX_DETAIL_HANDOVER_STATE,
                              "outbox.handover");
                goto done;
            }
            if (strcmp(rec->responsible, r->old_responsible) != 0) {
                err = ob_fail(diag, LV_E_OWNER_MISMATCH,
                              LV_REASON_OWNER_MISMATCH,
                              LVMPS_OUTBOX_DETAIL_RESPONSIBILITY,
                              "outbox.handover");
                goto done;
            }
            sel[sel_n++] = rec;
        }
    } else {
        for (i = 0u; i < ob->record_count; ++i) {
            ob_record *rec = &ob->records[i];
            if (!rec_in_scope(rec, r->scope, r->domain_id) ||
                !state_is_unresolved(rec->state)) {
                continue;
            }
            if (strcmp(rec->responsible, r->old_responsible) != 0) {
                continue; /* stays with its responsible; counted remaining */
            }
            if (rec->claim_active != 0u) {
                err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_OUTBOX_DETAIL_HANDOVER_STATE,
                              "outbox.handover");
                goto done;
            }
            sel[sel_n++] = rec;
        }
    }
    if (sel_n == 0u) {
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                      LVMPS_OUTBOX_DETAIL_HANDOVER_STATE, "outbox.handover");
        goto done;
    }
    for (i = 0u; i < sel_n; ++i) {
        if (sel[i]->required_durability > max_req) {
            max_req = sel[i]->required_durability;
        }
    }
    err = ob_required_dur(ob, r->required_durability, max_req, &req_dur, diag);
    if (err != LV_OK) {
        goto done;
    }
    work = (ob_record *)calloc(sel_n, sizeof(*work));
    work_ptrs = (ob_record **)calloc(sel_n, sizeof(*work_ptrs));
    if (work == NULL || work_ptrs == NULL) {
        err = ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.handover");
        goto done;
    }
    ref = ob->next_handover_ref;
    if (ref == 0u) {
        ref = 1u;
    }
    for (i = 0u; i < sel_n; ++i) {
        ob_record *w = &work[i];
        *w = *sel[i];
        w->record_generation += 1u;
        (void)ob_str_copy(w->responsible, sizeof(w->responsible),
                          r->new_responsible);
        w->responsible_hash = ob_hash_str(w->responsible);
        w->handover_ref = ref;
        w->execution_generation = r->execution_generation;
        w->flags |= (uint32_t)LV_OUTBOX_FLAG_RESPONSIBILITY_TRANSFERRED |
                    (uint32_t)LV_OUTBOX_FLAG_HANDOVER_RECORDED;
        w->evidence = takeover;
        w->updated_at = now;
        w->required_durability = req_dur;
        work_ptrs[i] = w;
    }
    err = ob_persist_batch(ob, work_ptrs, sel_n, req_dur, &seq, diag);
    if (err != LV_OK) {
        (void)ob_emit_storage_fault(ob, sel[0], diag);
        err = ob_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                      LVMPS_OUTBOX_DETAIL_STORAGE, "outbox.handover");
        goto done;
    }
    for (i = 0u; i < sel_n; ++i) {
        *sel[i] = work[i];
        sel[i]->persisted = 1u;
        sel[i]->flags &= ~(uint32_t)LV_OUTBOX_FLAG_NOT_PERSISTED;
    }
    ob->next_handover_ref = ref + 1u;
    ob->stats.handovers += 1u;
    remaining = eligible > sel_n ? (uint64_t)(eligible - sel_n) : 0u;
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = (uint32_t)LV_OUTBOX_HANDOVER_FLAG_ACCEPTED |
                 (uint32_t)LV_OUTBOX_HANDOVER_FLAG_OLD_LOST_WRITE;
    out->transferred = sel_n;
    out->remaining = (uint32_t)remaining;
    out->handover_ref = ref;
    out->ledger_sequence = seq;
    out->evidence = takeover_view;
    ob_ok_detail(diag, NULL);
    err = LV_OK;

done:
    free(sel);
    free(work);
    free(work_ptrs);
    if (out != NULL && err != LV_OK) {
        out->struct_size = (uint32_t)sizeof(*out);
        out->remaining = eligible;
    }
    (void)pthread_mutex_unlock(&ob->lock);
    return err;
}

/* ------------------------------------------------------ export_pending */

static uint32_t pending_block_reason(const ob_record *rec)
{
    if (rec->state == LV_OUTBOX_INTENT || rec->state == LV_OUTBOX_ARMED) {
        return (uint32_t)LV_REASON_NOT_READY;
    }
    if (rec->state == LV_OUTBOX_CONFIRMED || rec->state == LV_OUTBOX_RESOLVED ||
        rec->state == LV_OUTBOX_WITHDRAWN || rec->state == LV_OUTBOX_NOT_SENT) {
        return (uint32_t)LV_REASON_NONE;
    }
    if (rec->state == LV_OUTBOX_SENT || rec->state == LV_OUTBOX_UNKNOWN) {
        return (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    }
    switch (rec->pending_reason) {
    case LV_OUTBOX_PENDING_QUERY_UNRESOLVED:
        return (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    case LV_OUTBOX_PENDING_NON_IDEMPOTENT:
        return (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    case LV_OUTBOX_PENDING_CONFLICT:
        return (uint32_t)LV_REASON_FINISH_CONFLICT;
    case LV_OUTBOX_PENDING_ADAPTER_UNAVAILABLE:
        return (uint32_t)LV_REASON_NOT_READY;
    case LV_OUTBOX_PENDING_STORAGE_DEGRADED:
        return (uint32_t)LV_REASON_NOT_READY;
    case LV_OUTBOX_PENDING_RESPONSIBILITY:
        return (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    case LV_OUTBOX_PENDING_EXTERNAL_UNKNOWN:
        return (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    case LV_OUTBOX_PENDING_DEADLINE_EXCEEDED:
        return (uint32_t)LV_REASON_LEASE_EXPIRED;
    default:
        return (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    }
}

static void export_fill_item(const ob_record *rec, lv_pending_item *it)
{
    memset(it, 0, sizeof(*it));
    it->struct_size = (uint32_t)sizeof(*it);
    it->flags = 0u;
    it->op = rec->op;
    it->task = rec->task;
    it->execution_generation = rec->execution_generation;
    it->block_reason = pending_block_reason(rec);
    it->resolution = rec->resolution;
    it->action = (uint32_t)LV_RECOVERY_ACTION_NONE;
    it->scope = rec->target_ref;
    it->resources = rec->adapter_id;
    it->target_ref = rec->target_ref;
    it->expected_version = rec->expected_version;
    it->disposition_ref = rec->disposition_text;
    it->responsible = rec->responsible;
    it->next_responsible = NULL;
    it->deadline =
        rec->deadline_text[0] != '\0' ? rec->deadline_text : NULL;
    it->evidence = ob_ev_view(&rec->evidence);
    it->handover_ref = rec->handover_ref;
}

lv_err ob_op_export_pending(const lv_outbox *ob,
                            const lv_outbox_pending_filter *filter,
                            lv_pending_item *out, uint32_t cap,
                            uint32_t *out_count, lv_diag *diag)
{
    uint32_t mask;
    uint32_t total = 0u;
    uint32_t fill = 0u;
    uint32_t i;
    lv_err err = LV_OK;

    if (ob == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return adm_args(diag, "outbox.export_pending");
    }
    if (filter != NULL) {
        if (filter->struct_size != (uint32_t)sizeof(*filter) ||
            (filter->flags & LV_OUTBOX_PENDING_FILTER_FLAG_RESERVED_MASK) != 0u ||
            filter->reserved != 0u ||
            !state_mask_valid(filter->state_mask) ||
            (!ob_cell_zero(filter->task) &&
             !lvmps_cell_id_valid(filter->task)) ||
            (!ob_op_zero(filter->op) && !lvmps_op_id_valid(filter->op))) {
            return adm_args(diag, "outbox.export_pending");
        }
        mask = filter->state_mask;
        if (mask == 0u) {
            mask = (1u << LV_OUTBOX_SENT) | (1u << LV_OUTBOX_UNKNOWN) |
                   (1u << LV_OUTBOX_PENDING);
            if ((filter->flags &
                 LV_OUTBOX_PENDING_FILTER_FLAG_INCLUDE_UNSENT) != 0u) {
                mask |= (1u << LV_OUTBOX_INTENT) | (1u << LV_OUTBOX_ARMED);
            }
        } else if ((filter->flags &
                    LV_OUTBOX_PENDING_FILTER_FLAG_INCLUDE_UNSENT) != 0u) {
            mask |= (1u << LV_OUTBOX_INTENT) | (1u << LV_OUTBOX_ARMED);
        }
    } else {
        mask = (1u << LV_OUTBOX_SENT) | (1u << LV_OUTBOX_UNKNOWN) |
               (1u << LV_OUTBOX_PENDING);
    }
    if (pthread_mutex_lock((pthread_mutex_t *)&ob->lock) != 0) {
        return adm_args(diag, "outbox.export_pending");
    }
    for (i = 0u; i < ob->record_count; ++i) {
        const ob_record *rec = &ob->records[i];
        if ((mask & (1u << rec->state)) == 0u) {
            continue;
        }
        if (filter != NULL) {
            if (filter->domain_id != 0u &&
                rec->domain.instance != filter->domain_id) {
                continue;
            }
            if (!ob_cell_zero(filter->task) &&
                !ob_cell_eq(filter->task, rec->task)) {
                continue;
            }
            if (!ob_op_zero(filter->op) && !ob_op_eq(filter->op, rec->op)) {
                continue;
            }
        }
        if (fill < cap && out != NULL) {
            export_fill_item(rec, &out[fill]);
            fill += 1u;
        }
        total += 1u;
    }
    (void)pthread_mutex_unlock((pthread_mutex_t *)&ob->lock);
    *out_count = total;
    if (cap < total) {
        err = ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_OUTBOX_DETAIL_CAPACITY,
                      "outbox.export_pending");
    } else {
        ob_ok_detail(diag, NULL);
    }
    return err;
}

/* --------------------------------------------------- record queries etc. */

lv_err ob_op_get_record(const lv_outbox *ob, uint64_t record_id,
                        lv_op_id op, lv_outbox_record *out, lv_diag *diag)
{
    ob_record *rec = NULL;
    lv_err err;
    if (ob == NULL || out == NULL) {
        return adm_args(diag, "outbox.get_record");
    }
    memset(out, 0, sizeof(*out));
    if (pthread_mutex_lock((pthread_mutex_t *)&ob->lock) != 0) {
        return adm_args(diag, "outbox.get_record");
    }
    err = ob_resolve((lv_outbox *)ob, record_id, op, &rec, diag);
    if (err == LV_OK) {
        ob_materialize(rec, out);
        ob_ok_detail(diag, NULL);
    }
    (void)pthread_mutex_unlock((pthread_mutex_t *)&ob->lock);
    return err;
}

lv_err ob_op_list_records(const lv_outbox *ob, const lv_outbox_filter *filter,
                          lv_outbox_record *out, uint32_t cap,
                          uint32_t *out_count, lv_diag *diag)
{
    uint32_t total = 0u;
    uint32_t fill = 0u;
    uint32_t i;
    lv_err err = LV_OK;

    if (ob == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return adm_args(diag, "outbox.list_records");
    }
    if (filter != NULL) {
        if (filter->struct_size != (uint32_t)sizeof(*filter) ||
            filter->flags != 0u || filter->reserved != 0u ||
            !state_mask_valid(filter->state_mask) ||
            (!ob_cell_zero(filter->task) &&
             !lvmps_cell_id_valid(filter->task)) ||
            (!ob_op_zero(filter->op) && !lvmps_op_id_valid(filter->op))) {
            return adm_args(diag, "outbox.list_records");
        }
    }
    if (pthread_mutex_lock((pthread_mutex_t *)&ob->lock) != 0) {
        return adm_args(diag, "outbox.list_records");
    }
    for (i = 0u; i < ob->record_count; ++i) {
        const ob_record *rec = &ob->records[i];
        if (!rec_matches_filter(filter, rec)) {
            continue;
        }
        if (fill < cap && out != NULL) {
            ob_materialize(rec, &out[fill]);
            fill += 1u;
        }
        total += 1u;
    }
    (void)pthread_mutex_unlock((pthread_mutex_t *)&ob->lock);
    *out_count = total;
    if (cap < total) {
        err = ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.list_records");
    } else {
        ob_ok_detail(diag, NULL);
    }
    return err;
}

lv_err ob_op_stats(const lv_outbox *ob, lv_outbox_stats *out, lv_diag *diag)
{
    uint32_t i;
    if (ob == NULL || out == NULL) {
        return adm_args(diag, "outbox.stats");
    }
    if (pthread_mutex_lock((pthread_mutex_t *)&ob->lock) != 0) {
        return adm_args(diag, "outbox.stats");
    }
    memset(out, 0, sizeof(*out));
    *out = ob->stats;
    out->records = ob->record_count;
    memset(out->by_state, 0, sizeof(out->by_state));
    for (i = 0u; i < ob->record_count; ++i) {
        uint32_t st = ob->records[i].state;
        if (st >= 1u && st <= 9u) {
            out->by_state[st] += 1u;
        }
    }
    out->adapters = ob->adapter_count;
    (void)pthread_mutex_unlock((pthread_mutex_t *)&ob->lock);
    ob_ok_detail(diag, NULL);
    return LV_OK;
}
