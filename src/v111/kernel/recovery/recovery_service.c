/* lv-MPS v1.11 M6b.B: recovery orchestration service (kplug.recovery
 * module, D-11: library service; kplug wiring belongs to M3/M6c, no new
 * initial material).
 *
 * Implements include/lvmps/kernel/recovery.h on top of the public store
 * (kernel/store.h), type-system (kernel/type.h + M3 retire extension) and
 * artifact (kernel/artifact.h) contracts. See recovery_internal.h for the
 * owned codecs (ledger LVMPS-RL, retirement LVMPS-RT, snapshot pair walker)
 * and recovery_retirement.c for D-4 tombstone application.
 *
 * All mutations are fail-closed:
 *   - preconditions (old writers fenced, generation monotonic, isolation
 *     evidence) are checked before any state change;
 *   - history/prefix/segment-chain violations, missing authority, invalid or
 *     missing AUTH/MODE/TYPE bindings, registration/artifact mismatches,
 *     normal-migration cache absence and open reconciliation findings prevent
 *     COMPLETE and map to the documented error triple;
 *   - the pending ledger is persisted to the journal at the requested
 *     durability (AT1/AT2 only; AT0 is explicitly non-persistent and is refused
 *     for recovery), and recovery never reports COMPLETE when a resolution was
 *     not persisted;
 *   - recovery never executes/replays an operation, never acquires or grants
 *     authorization (NO_TASK_AUTH_GRANTED is always set), never changes kernel
 *     bindings, never deletes evidence, and never writes a structure commit.
 */
#include "internal/recovery/recovery_internal.h"
#include <lvmps/kernel/fixed_point.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- constants */

#define REC_ITEM_CAP LVMPS_RECOVERY_PENDING_MAX
#define REC_FIND_CAP LVMPS_RECOVERY_LEDGER_FINDINGS_MAX
#define REC_LEDGER_SCAN_PAYLOAD (4u * LVMPS_STORE_LOG_RECORD_MAX)
#define REC_REPORT_REF_MAX 160u

/* --------------------------------------------------------- error helpers */

typedef struct rec_primary {
    int set;
    lv_err err;
    lv_reason reason;
    char detail[128];
    char location[128];
    char component[64];
} rec_primary;

static void primary_set(rec_primary *p, lv_err err, lv_reason reason,
                        const char *detail, const char *location)
{
    if (p->set) {
        return;
    }
    p->set = 1;
    p->err = err;
    p->reason = reason;
    (void)snprintf(p->detail, sizeof(p->detail), "%s",
                   detail == NULL ? "" : detail);
    (void)snprintf(p->location, sizeof(p->location), "%s",
                   location == NULL ? "recovery" : location);
    (void)snprintf(p->component, sizeof(p->component), "%s",
                   LVMPS_RECOVERY_COMPONENT);
}

static void primary_from_diag(rec_primary *p, const lv_diag *d)
{
    if (p->set || d == NULL) {
        return;
    }
    p->set = 1;
    p->err = d->status;
    p->reason = d->reason;
    (void)snprintf(p->detail, sizeof(p->detail), "%s",
                   d->detail == NULL ? "" : d->detail);
    (void)snprintf(p->location, sizeof(p->location), "%s",
                   d->location == NULL ? "recovery" : d->location);
    (void)snprintf(p->component, sizeof(p->component), "%s",
                   d->component == NULL ? LVMPS_RECOVERY_COMPONENT
                                        : d->component);
}

static lv_err primary_emit(const rec_primary *p, lv_diag *diag)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = p->err;
        diag->reason = p->reason;
        diag->component = p->component[0] != '\0' ? p->component
                                                   : LVMPS_RECOVERY_COMPONENT;
        diag->component_version = LVMPS_RECOVERY_PLUGIN_VERSION;
        diag->location = p->location[0] != '\0' ? p->location : "recovery";
        diag->detail = p->detail[0] != '\0' ? p->detail : NULL;
    }
    return p->err;
}

static lv_err rec_args(lv_diag *diag)
{
    return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_RECOVERY_DETAIL_ARGS, "recovery.args");
}

static int cell_eq(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static int op_eq(lv_op_id a, lv_op_id b)
{
    return a.issuance_domain == b.issuance_domain &&
           a.boot_generation == b.boot_generation &&
           a.sequence == b.sequence;
}

static int op_cmp(lv_op_id a, lv_op_id b)
{
    if (a.issuance_domain != b.issuance_domain) {
        return a.issuance_domain < b.issuance_domain ? -1 : 1;
    }
    if (a.boot_generation != b.boot_generation) {
        return a.boot_generation < b.boot_generation ? -1 : 1;
    }
    return a.sequence < b.sequence ? -1 : (a.sequence > b.sequence ? 1 : 0);
}

static int cell_known(lv_cell_id c)
{
    return c.realm == 0u && c.instance == 0u && c.generation == 0u;
}

static int ev_present(const lv_evidence *ev)
{
    if (ev == NULL) {
        return 0;
    }
    return ev->kind != (uint32_t)LV_EVIDENCE_NONE || ev->digest != 0u ||
           ev->len > 0u || ev->data != NULL;
}

static int cpy_str(char *dst, size_t cap, const char *src)
{
    size_t n;
    if (src == NULL) {
        dst[0] = '\0';
        return 1;
    }
    n = strlen(src);
    if (n >= cap) {
        return 0;
    }
    memcpy(dst, src, n + 1u);
    return 1;
}

static int ev_input_valid(const lv_evidence *ev)
{
    if (ev->kind > (uint32_t)LV_EVIDENCE_DISPOSAL || ev->reserved != 0u) {
        return 0;
    }
    if (ev->len > 0u && ev->data == NULL) {
        return 0;
    }
    return 1;
}

static int hex_commit_or_empty(const char *s)
{
    size_t n;
    size_t i;
    if (s == NULL || s[0] == '\0') {
        return 1;
    }
    n = strlen(s);
    if (n != 40u && n != 64u) {
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------ item / finding storage */

static int item_is_closed(const lvmps_recovery_item *it)
{
    return it->resolution == (uint32_t)LV_RESOLUTION_COMMITTED ||
           it->resolution == (uint32_t)LV_RESOLUTION_ROLLED_BACK ||
           it->action == (uint32_t)LV_RECOVERY_ACTION_CONFIRMED ||
           it->action == (uint32_t)LV_RECOVERY_ACTION_NOT_PERFORMED;
}

static int item_equal(const lvmps_recovery_item *a,
                      const lvmps_recovery_item *b)
{
    return op_eq(a->op, b->op) && cell_eq(a->task, b->task) &&
           a->execution_generation == b->execution_generation &&
           a->block_reason == b->block_reason &&
           a->resolution == b->resolution && a->action == b->action &&
           a->expected_version == b->expected_version &&
           a->handover_ref == b->handover_ref &&
           strcmp(a->scope, b->scope) == 0 &&
           strcmp(a->resources, b->resources) == 0 &&
           strcmp(a->target_ref, b->target_ref) == 0 &&
           strcmp(a->disposition_ref, b->disposition_ref) == 0 &&
           strcmp(a->responsible, b->responsible) == 0 &&
           strcmp(a->next_responsible, b->next_responsible) == 0 &&
           strcmp(a->deadline, b->deadline) == 0 &&
           a->evidence_kind == b->evidence_kind &&
           a->evidence_version == b->evidence_version &&
           a->evidence_digest == b->evidence_digest &&
           a->evidence_len == b->evidence_len &&
           (a->evidence_len == 0u ||
            memcmp(a->evidence_data, b->evidence_data, a->evidence_len) == 0);
}

static int item_evidence_equal(const lvmps_recovery_item *a,
                               const lvmps_recovery_item *b)
{
    return a->evidence_kind == b->evidence_kind &&
           a->evidence_version == b->evidence_version &&
           a->evidence_digest == b->evidence_digest &&
           a->evidence_len == b->evidence_len &&
           (a->evidence_len == 0u ||
            memcmp(a->evidence_data, b->evidence_data, a->evidence_len) == 0);
}

static void ev_copy_into(uint32_t *kind, uint32_t *version, uint64_t *digest,
                         uint8_t *data, uint32_t *len, size_t cap,
                         const lv_evidence *src)
{
    size_t n;
    *kind = src->kind;
    *version = src->version;
    *digest = src->digest;
    n = src->len > cap ? cap : src->len;
    if (n > 0u && src->data != NULL) {
        memcpy(data, src->data, n);
    }
    *len = (uint32_t)n;
}

static void ev_fill(uint32_t kind, uint32_t version, uint64_t digest,
                    const uint8_t *data, uint32_t len, lv_evidence *out)
{
    memset(out, 0, sizeof(*out));
    out->kind = kind;
    out->version = version;
    out->digest = digest;
    out->data = len > 0u ? data : NULL;
    out->len = len;
}

static lv_err item_from_input(const lv_pending_item *in, lvmps_recovery_item *it,
                              lv_diag *diag)
{
    if (in->struct_size != (uint32_t)sizeof(*in) || in->flags != 0u ||
        in->reserved != 0u || in->reserved2 != 0u ||
        !lvmps_op_id_valid(in->op) || !ev_input_valid(&in->evidence) ||
        (in->resolution != (uint32_t)LV_RESOLUTION_UNKNOWN &&
         in->resolution != (uint32_t)LV_RESOLUTION_COMMITTED &&
         in->resolution != (uint32_t)LV_RESOLUTION_ROLLED_BACK) ||
        in->action != 0u ||
        (!cell_known(in->task) && !lvmps_cell_id_valid(in->task))) {
        return rec_args(diag);
    }
    memset(it, 0, sizeof(*it));
    it->used = 1u;
    it->origin = LVMPS_RECOVERY_ORIGIN_INPUT;
    it->op = in->op;
    it->task = in->task;
    it->execution_generation = in->execution_generation;
    it->block_reason = in->block_reason;
    it->resolution = in->resolution;
    it->action = 0u;
    it->expected_version = in->expected_version;
    it->handover_ref = in->handover_ref;
    if (!cpy_str(it->scope, sizeof(it->scope), in->scope) ||
        !cpy_str(it->resources, sizeof(it->resources), in->resources) ||
        !cpy_str(it->target_ref, sizeof(it->target_ref), in->target_ref) ||
        !cpy_str(it->disposition_ref, sizeof(it->disposition_ref),
                 in->disposition_ref) ||
        !cpy_str(it->responsible, sizeof(it->responsible), in->responsible) ||
        !cpy_str(it->next_responsible, sizeof(it->next_responsible),
                 in->next_responsible) ||
        !cpy_str(it->deadline, sizeof(it->deadline), in->deadline)) {
        return rec_args(diag);
    }
    ev_copy_into(&it->evidence_kind, &it->evidence_version,
                 &it->evidence_digest, it->evidence_data, &it->evidence_len,
                 sizeof(it->evidence_data), &in->evidence);
    it->closed = item_is_closed(it) ? 1u : 0u;
    it->dirty = 0u;
    return LV_OK;
}

/* Append/replace an item in a work array by op id. Returns 1 on success. */
static int work_put_item(lvmps_recovery_item *work, uint32_t *count,
                         const lvmps_recovery_item *it)
{
    uint32_t i;
    for (i = 0u; i < *count; ++i) {
        if (op_eq(work[i].op, it->op)) {
            work[i] = *it;
            return 1;
        }
    }
    if (*count >= REC_ITEM_CAP) {
        return 0;
    }
    work[*count] = *it;
    *count += 1u;
    return 1;
}

static lv_err finding_from_txn(const lv_recovery_txn_observation *t,
                               lvmps_recovery_finding *f, int *has_finding,
                               lv_diag *diag)
{
    uint32_t fl = t->flags;
    uint32_t case_kind = (uint32_t)LV_RECONCILE_CASE_NONE;
    uint32_t disposition = (uint32_t)LV_RECONCILE_DISPOSITION_NONE;
    int resolved;
    int digest_mismatch = 0;
    int ev_ok;

    *has_finding = 0;
    memset(f, 0, sizeof(*f));
    if (t->struct_size != (uint32_t)sizeof(*t) || t->reserved != 0u ||
        (fl & (uint32_t)LV_RECONCILE_OBS_FLAG_RESERVED_MASK) != 0u ||
        (fl & ((uint32_t)LV_RECONCILE_OBS_FLAG_HAS_INTENT |
               (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_COMMIT |
               (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_RESULT |
               (uint32_t)LV_RECONCILE_OBS_FLAG_REF_MISSING)) == 0u ||
        !ev_input_valid(&t->evidence)) {
        return rec_args(diag);
    }
    resolved = (fl & (uint32_t)LV_RECONCILE_OBS_FLAG_RESOLVED) != 0u;
    ev_ok = ev_present(&t->evidence) &&
            (t->evidence.digest != 0u || t->evidence.len > 0u ||
             t->evidence.kind != (uint32_t)LV_EVIDENCE_NONE);
    if (resolved && !ev_ok) {
        /* "explicitly marked resolved with evidence" - evidence is required. */
        return rec_args(diag);
    }
    if (!cpy_str(f->transaction_id, sizeof(f->transaction_id),
                 t->transaction_id) ||
        !cpy_str(f->intent_ref, sizeof(f->intent_ref), t->intent_ref) ||
        !cpy_str(f->commit_ref, sizeof(f->commit_ref), t->commit_ref) ||
        !cpy_str(f->result_ref, sizeof(f->result_ref), t->result_ref) ||
        !cpy_str(f->write_set_digest, sizeof(f->write_set_digest),
                 t->write_set_digest) ||
        !cpy_str(f->actual_digest, sizeof(f->actual_digest),
                 t->actual_digest) ||
        !cpy_str(f->affected_scope, sizeof(f->affected_scope),
                 t->affected_scope)) {
        return rec_args(diag);
    }
    f->op = t->op;
    if (t->write_set_digest != NULL && t->write_set_digest[0] != '\0' &&
        t->actual_digest != NULL && t->actual_digest[0] != '\0' &&
        strcmp(t->write_set_digest, t->actual_digest) != 0) {
        digest_mismatch = 1;
    }
    /* Classification precedence (verifier-aligned): missing reference blocks
     * writes; a digest mismatch isolates; commit without result records the
     * result; intent without commit verifies the transaction. */
    if ((fl & (uint32_t)LV_RECONCILE_OBS_FLAG_REF_MISSING) != 0u) {
        case_kind = (uint32_t)LV_RECONCILE_CASE_RESULT_REF_MISSING;
        disposition = (uint32_t)LV_RECONCILE_DISPOSITION_BLOCK_WRITES;
    } else if ((fl & (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_COMMIT) != 0u &&
               (fl & (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_RESULT) != 0u &&
               digest_mismatch != 0) {
        case_kind = (uint32_t)LV_RECONCILE_CASE_DIGEST_MISMATCH;
        disposition = (uint32_t)LV_RECONCILE_DISPOSITION_ISOLATE;
    } else if ((fl & (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_COMMIT) != 0u &&
               (fl & (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_RESULT) == 0u) {
        case_kind = (uint32_t)LV_RECONCILE_CASE_COMMIT_WITHOUT_RESULT;
        disposition = (uint32_t)LV_RECONCILE_DISPOSITION_RECORD_RESULT;
    } else if ((fl & (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_INTENT) != 0u &&
               (fl & (uint32_t)LV_RECONCILE_OBS_FLAG_HAS_COMMIT) == 0u) {
        case_kind = (uint32_t)LV_RECONCILE_CASE_INTENT_WITHOUT_COMMIT;
        disposition = (uint32_t)LV_RECONCILE_DISPOSITION_VERIFY_TXN;
    } else {
        /* Consistent observation (intent+commit+result, or commit+result with
         * no intent): no finding. */
        return LV_OK;
    }
    *has_finding = 1;
    f->case_kind = case_kind;
    f->disposition = disposition;
    if (resolved) {
        f->flags = (uint32_t)LV_RECONCILE_FINDING_FLAG_RESOLVED;
    } else {
        f->flags = (uint32_t)LV_RECONCILE_FINDING_FLAG_OPEN;
        if (case_kind == (uint32_t)LV_RECONCILE_CASE_RESULT_REF_MISSING) {
            f->flags |= (uint32_t)LV_RECONCILE_FINDING_FLAG_BLOCKS_WRITES;
        }
        if (case_kind == (uint32_t)LV_RECONCILE_CASE_DIGEST_MISMATCH) {
            f->flags |= (uint32_t)LV_RECONCILE_FINDING_FLAG_ISOLATED;
        }
    }
    if (!resolved) {
        const char *next = "";
        switch (case_kind) {
        case (uint32_t)LV_RECONCILE_CASE_RESULT_REF_MISSING:
            next = "retain dangling reference; block related writes; recover anchor or hand over";
            break;
        case (uint32_t)LV_RECONCILE_CASE_DIGEST_MISMATCH:
            next = "isolate disputed version; compare serialization version/source before roll-forward/compensation";
            break;
        case (uint32_t)LV_RECONCILE_CASE_COMMIT_WITHOUT_RESULT:
            next = "verify ownership/write-set/content and record result; do not re-commit";
            break;
        default:
            next = "verify transaction id against actual change; do not infer non-execution from a missing declaration";
            break;
        }
        (void)cpy_str(f->next_responsible, sizeof(f->next_responsible), next);
    }
    ev_copy_into(&f->evidence_kind, &f->evidence_version, &f->evidence_digest,
                 f->evidence_data, &f->evidence_len, sizeof(f->evidence_data),
                 &t->evidence);
    return LV_OK;
}

/* -------------------------------------------------- ledger load/persist */

static int handle_find_item(const lvmps_recovery_handle *h, lv_op_id op)
{
    uint32_t i;
    for (i = 0u; i < h->item_count; ++i) {
        if (op_eq(h->items[i].op, op)) {
            return (int)i;
        }
    }
    return -1;
}

static lv_err ledger_apply_payload(lvmps_recovery_handle *h, uint32_t type,
                                   const uint8_t *payload, size_t len,
                                   uint64_t *out_seq_hint, lv_diag *diag)
{
    uint64_t run_id;
    uint32_t i;

    (void)payload;
    (void)len;
    if (type == LVMPS_RECOVERY_LEDGER_TYPE_RUN) {
        if (len != 8u) {
            return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                       "ledger.load");
        }
        run_id = 0u;
        for (i = 0u; i < 8u; ++i) {
            run_id |= (uint64_t)payload[i] << (8u * i);
        }
        h->last_run_id = run_id;
        h->finding_count = 0u;
        (void)out_seq_hint;
        return LV_OK;
    }
    if (type == LVMPS_RECOVERY_LEDGER_TYPE_ITEM) {
        lvmps_recovery_item it;
        size_t consumed = 0u;
        lv_err err = lvmps_recovery_item_decode(payload, len, &consumed, &it,
                                                diag);
        if (err != LV_OK) {
            return err;
        }
        if (consumed != len) {
            return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                       "ledger.load");
        }
        it.dirty = 0u;
        if (work_put_item(h->items, &h->item_count, &it) == 0) {
            return lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                       LV_REASON_CAPACITY,
                                       LVMPS_RECOVERY_DETAIL_PENDING,
                                       "ledger.load");
        }
        return LV_OK;
    }
    if (type == LVMPS_RECOVERY_LEDGER_TYPE_BACKFILL ||
        type == LVMPS_RECOVERY_LEDGER_TYPE_TRANSFER) {
        uint64_t count = 0u;
        size_t pos = 0u;
        if (len < 8u) {
            return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                       "ledger.load");
        }
        for (i = 0u; i < 8u; ++i) {
            count |= (uint64_t)payload[i] << (8u * i);
        }
        pos = 8u;
        if (count > REC_ITEM_CAP) {
            return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                       "ledger.load");
        }
        for (i = 0u; i < (uint32_t)count; ++i) {
            lvmps_recovery_item it;
            size_t consumed = 0u;
            lv_err err = lvmps_recovery_item_decode(payload + pos, len - pos,
                                                    &consumed, &it, diag);
            if (err != LV_OK) {
                return err;
            }
            pos += consumed;
            it.dirty = 0u;
            if (work_put_item(h->items, &h->item_count, &it) == 0) {
                return lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                           LV_REASON_CAPACITY,
                                           LVMPS_RECOVERY_DETAIL_PENDING,
                                           "ledger.load");
            }
        }
        if (pos != len) {
            return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                       "ledger.load");
        }
        return LV_OK;
    }
    if (type == LVMPS_RECOVERY_LEDGER_TYPE_FINDING) {
        lvmps_recovery_finding f;
        size_t consumed = 0u;
        lv_err err;
        memset(&f, 0, sizeof(f));
        run_id = 0u;
        err = lvmps_recovery_finding_decode(payload, len, &consumed, &run_id,
                                            &f, diag);
        if (err != LV_OK || consumed != len) {
            return err != LV_OK ? err
                                 : lvmps_recovery_fail(
                                       diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                       "ledger.load");
        }
        if (run_id != h->last_run_id) {
            h->finding_count = 0u;
            h->last_run_id = run_id;
        }
        if (h->finding_count >= REC_FIND_CAP) {
            return lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                       LV_REASON_CAPACITY,
                                       LVMPS_RECOVERY_DETAIL_RECONCILE,
                                       "ledger.load");
        }
        h->findings[h->finding_count++] = f;
        return LV_OK;
    }
    if (type == LVMPS_RECOVERY_LEDGER_TYPE_REPORT) {
        /* Report summaries are audit evidence; state is recomputed on every
         * run. The record itself was integrity-checked by the container. */
        return LV_OK;
    }
    return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                               LV_REASON_TYPE_MISMATCH,
                               LVMPS_STORE_DETAIL_LOG_CORRUPT, "ledger.load");
}

static lv_err ledger_load(lvmps_recovery_handle *h, lv_diag *diag)
{
    lv_log_record *recs = NULL;
    uint8_t *payload_buf = NULL;
    uint64_t from_seq = 1u;
    uint32_t guard = 0u;
    lv_err err = LV_OK;
    const uint32_t batch = 1024u;

    recs = (lv_log_record *)calloc(batch, sizeof(*recs));
    payload_buf = (uint8_t *)malloc(REC_LEDGER_SCAN_PAYLOAD);
    if (recs == NULL || payload_buf == NULL) {
        free(recs);
        free(payload_buf);
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS, "ledger.load");
    }
    for (;;) {
        lv_store_log_scan spec;
        lv_store_log_scan_result sres;
        lv_diag sdiag;
        uint32_t r;

        memset(&spec, 0, sizeof(spec));
        memset(&sres, 0, sizeof(sres));
        memset(&sdiag, 0, sizeof(sdiag));
        memset(recs, 0, (size_t)batch * sizeof(*recs));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.writer_id = h->writer_id;
        spec.from_sequence = from_seq;
        spec.out_records = recs;
        spec.record_cap = batch;
        spec.payload_buf = payload_buf;
        spec.payload_cap = REC_LEDGER_SCAN_PAYLOAD;
        sres.struct_size = (uint32_t)sizeof(sres);
        err = h->cfg.store->scan_log(h->cfg.store_handle, &spec, &sres,
                                     &sdiag);
        if (err != LV_OK) {
            if (diag != NULL) {
                *diag = sdiag;
            }
            break;
        }
        if ((sres.flags & (uint32_t)LV_STORE_LOG_SCAN_FLAG_TORN_TAIL) != 0u) {
            h->ledger_torn = 1u;
        }
        if (sres.records_read == 0u) {
            if ((sres.flags & (uint32_t)LV_STORE_LOG_SCAN_FLAG_HAS_MORE) != 0u) {
                h->ledger_torn = 1u;
            }
            break;
        }
        if (sres.records_read > batch) {
            err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                      LV_REASON_TYPE_MISMATCH,
                                      LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                      "ledger.load");
            break;
        }
        for (r = 0u; r < sres.records_read; ++r) {
            lv_bytes_in raw;
            uint32_t rtype = 0u;
            lv_bytes_in payload;
            if (recs[r].payload.len > REC_LEDGER_SCAN_PAYLOAD) {
                err = lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                          LV_REASON_TYPE_MISMATCH,
                                          LVMPS_STORE_DETAIL_LOG_CORRUPT,
                                          "ledger.load");
                break;
            }
            raw.ptr = recs[r].payload.ptr;
            raw.len = recs[r].payload.len;
            err = lvmps_recovery_ledger_decode(raw, &rtype, &payload, diag);
            if (err != LV_OK) {
                break;
            }
            err = ledger_apply_payload(h, rtype, payload.ptr, payload.len,
                                       NULL, diag);
            if (err != LV_OK) {
                    break;
            }
            if (recs[r].sequence > h->ledger_sequence) {
                h->ledger_sequence = recs[r].sequence;
            }
        }
        if (err != LV_OK) {
            break;
        }
        if ((sres.flags & (uint32_t)LV_STORE_LOG_SCAN_FLAG_HAS_MORE) == 0u ||
            sres.next_sequence == 0u || sres.next_sequence <= from_seq) {
            break;
        }
        from_seq = sres.next_sequence;
        guard += 1u;
        if (guard > 1000000u) {
            h->ledger_torn = 1u;
            break;
        }
    }
    free(recs);
    free(payload_buf);
    return err;
}

static lv_err record_append(lvmps_recovery_handle *h, uint32_t journal_kind,
                            uint32_t rec_type, const uint8_t *payload,
                            size_t payload_len, uint32_t required_durability,
                            uint64_t *out_seq, lv_diag *diag)
{
    uint8_t *rec = NULL;
    size_t rec_len = 0u;
    lv_store_log_append spec;
    lv_store_log_append_result ares;
    lv_diag sdiag;
    lv_err err;

    if (out_seq != NULL) {
        *out_seq = 0u;
    }
    rec = (uint8_t *)malloc(LVMPS_RECOVERY_LEDGER_MAX_BYTES +
                            LVMPS_RECOVERY_LEDGER_HEADER_BYTES);
    if (rec == NULL) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "ledger.append");
    }
    err = lvmps_recovery_ledger_encode(
        rec_type, payload, payload_len, rec,
        LVMPS_RECOVERY_LEDGER_MAX_BYTES + LVMPS_RECOVERY_LEDGER_HEADER_BYTES,
        &rec_len, diag);
    if (err != LV_OK) {
        free(rec);
        return err;
    }
    memset(&spec, 0, sizeof(spec));
    memset(&ares, 0, sizeof(ares));
    memset(&sdiag, 0, sizeof(sdiag));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.writer_id = h->writer_id;
    spec.kind = journal_kind;
    spec.payload.ptr = rec;
    spec.payload.len = rec_len;
    spec.required_durability = required_durability;
    ares.struct_size = (uint32_t)sizeof(ares);
    err = h->cfg.store->append_log(h->cfg.store_handle, &spec, &ares, &sdiag);
    free(rec);
    if (err != LV_OK) {
        if (diag != NULL) {
            *diag = sdiag;
        }
        return err;
    }
    if (ares.outcome != (uint32_t)LV_STORE_OUTCOME_COMPLETED ||
        ares.persisted != 1u ||
        ares.achieved_durability < required_durability ||
        ares.sequence == 0u) {
        if (ares.outcome == (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED) {
            return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                       LV_REASON_NOT_READY,
                                       LVMPS_STORE_DETAIL_SYNC_FAILED,
                                       "ledger.append");
        }
        return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                   LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_STORE_DETAIL_SYNC_UNKNOWN,
                                   "ledger.append");
    }
    if (out_seq != NULL) {
        *out_seq = ares.sequence;
    }
    return LV_OK;
}

static lv_err append_item_record(lvmps_recovery_handle *h,
                                 const lvmps_recovery_item *it,
                                 uint32_t required_durability,
                                 uint64_t *out_seq, lv_diag *diag)
{
    uint8_t buf[LVMPS_RECOVERY_LEDGER_RECORD_MAX];
    size_t len = 0u;
    lv_err err = lvmps_recovery_item_encode(it, buf, sizeof(buf), &len, diag);
    uint32_t kind;
    if (err != LV_OK) {
        return err;
    }
    kind = it->closed != 0u || it->action == (uint32_t)LV_RECOVERY_ACTION_CONFIRMED ||
                   it->action == (uint32_t)LV_RECOVERY_ACTION_NOT_PERFORMED
               ? (uint32_t)LV_LOG_KIND_CLOSEOUT
               : (uint32_t)LV_LOG_KIND_PENDING;
    return record_append(h, kind, LVMPS_RECOVERY_LEDGER_TYPE_ITEM, buf, len,
                         required_durability, out_seq, diag);
}

/* Append a batch of updated items as one journal record (atomic visibility
 * for backfill/transfer). */
static lv_err append_item_batch(lvmps_recovery_handle *h, uint32_t rec_type,
                                const lvmps_recovery_item *items,
                                uint32_t count, uint32_t required_durability,
                                uint64_t *out_seq, lv_diag *diag)
{
    uint8_t *buf = NULL;
    size_t cap = 64u + (size_t)count * (LVMPS_RECOVERY_LEDGER_RECORD_MAX + 8u);
    size_t pos = 8u;
    uint32_t i;
    lv_err err = LV_OK;

    if (cap > LVMPS_RECOVERY_LEDGER_MAX_BYTES) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "ledger.batch");
    }
    buf = (uint8_t *)malloc(cap);
    if (buf == NULL) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "ledger.batch");
    }
    for (i = 0u; i < 8u; ++i) {
        buf[i] = (uint8_t)(((uint64_t)count >> (8u * i)) & 0xffu);
    }
    for (i = 0u; i < count; ++i) {
        size_t n = 0u;
        err = lvmps_recovery_item_encode(&items[i], buf + pos, cap - pos, &n,
                                         diag);
        if (err != LV_OK) {
            free(buf);
            return err;
        }
        pos += n;
    }
    err = record_append(h,
                        rec_type == LVMPS_RECOVERY_LEDGER_TYPE_TRANSFER
                            ? (uint32_t)LV_LOG_KIND_PENDING
                            : (uint32_t)LV_LOG_KIND_CLOSEOUT,
                        rec_type, buf, pos, required_durability, out_seq,
                        diag);
    free(buf);
    return err;
}

/* === PART2 === */
/* ------------------------------------------------ structure / history */

static int structure_repo_path(lvmps_recovery_handle *h, char *out,
                               size_t cap)
{
    lv_store_info info;
    lv_diag d;
    static const char *const suffixes[] = {
        "", "/structure", "/structure.git", "/repo", "/git", "/structure/repo",
        "/.structure", "/structure-repo"
    };
    size_t i;

    out[0] = '\0';
    if (lvmps_store_internal_structure_repo != NULL) {
        memset(&d, 0, sizeof(d));
        if (lvmps_store_internal_structure_repo(h->cfg.store,
                                                h->cfg.store_handle, out, cap,
                                                &d) == LV_OK &&
            out[0] != '\0') {
            return 1;
        }
        out[0] = '\0';
    }
    if (h->cfg.store->info == NULL) {
        return 0;
    }
    memset(&info, 0, sizeof(info));
    memset(&d, 0, sizeof(d));
    info.struct_size = (uint32_t)sizeof(info);
    if (h->cfg.store->info(h->cfg.store_handle, &info, &d) != LV_OK ||
        info.root_path == NULL || info.root_path[0] == '\0') {
        return 0;
    }
    for (i = 0u; i < sizeof(suffixes) / sizeof(suffixes[0]); ++i) {
        lv_diag gd;
        bool is_repo = false;
        int n;
        n = snprintf(out, cap, "%s%s", info.root_path, suffixes[i]);
        if (n < 0 || (size_t)n >= cap) {
            continue;
        }
        memset(&gd, 0, sizeof(gd));
        if (lvmps_git_is_repo(out, &is_repo, &gd) == LV_OK && is_repo) {
            return 1;
        }
        out[0] = '\0';
    }
    return 0;
}

/* --------------------------------------------------------- run context */

struct rec_run_ctx {
    lvmps_recovery_handle *h;
    const lv_recovery_request *req;
    const lv_recovery_anchor *anchor;
    lv_recovery_report *report;
    lv_diag *diag;
    rec_primary primary;
    int any_isolated;
    int any_blocked;
    int any_incomplete;
    int merge_conflict;
    lv_mono_time now;
};
typedef struct rec_run_ctx rec_run_ctx;

/* ------------------------------------------- snapshot load / import */

static lv_err stage_snapshot(rec_run_ctx *c, uint8_t **out_bytes,
                             size_t *out_len,
                             lv_store_type_snapshot_record *out_rec);

/* ------------------------------------------------ bindings / materials */

static uint32_t state_rank(uint32_t s)
{
    switch (s) {
    case (uint32_t)LV_BINDING_STATE_CORRUPT:
        return 4u;
    case (uint32_t)LV_BINDING_STATE_REVOKED:
        return 3u;
    case (uint32_t)LV_BINDING_STATE_EXPIRED:
        return 2u;
    case (uint32_t)LV_BINDING_STATE_ACTIVE:
        return 1u;
    default:
        return 0u;
    }
}

static uint32_t state_merge(uint32_t a, uint32_t b)
{
    return state_rank(b) > state_rank(a) ? b : a;
}

static lv_err list_bindings_kind(rec_run_ctx *c, uint32_t kind,
                                 lv_binding_record **out, uint32_t *out_count,
                                 lv_diag *diag)
{
    uint32_t n = 0u;
    uint32_t tries;
    lv_err err;

    *out = NULL;
    *out_count = 0u;
    err = c->h->cfg.store->list_bindings(c->h->cfg.store_handle, kind,
                                         c->anchor->structure_commit, NULL, 0u,
                                         &n, diag);
    if (err == LV_OK) {
        return LV_OK;
    }
    if (err != LV_E_ARENA_FULL || n == 0u) {
        return err;
    }
    for (tries = 0u; tries < 3u; ++tries) {
        lv_binding_record *recs;
        uint32_t filled = 0u;
        recs = (lv_binding_record *)calloc(n, sizeof(*recs));
        if (recs == NULL) {
            return lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                       LV_REASON_CAPACITY,
                                       LVMPS_RECOVERY_DETAIL_ARGS,
                                       "bindings.list");
        }
        err = c->h->cfg.store->list_bindings(c->h->cfg.store_handle, kind,
                                             c->anchor->structure_commit, recs,
                                             n, &filled, diag);
        if (err == LV_OK) {
            *out = recs;
            *out_count = filled;
            return LV_OK;
        }
        free(recs);
        if (err != LV_E_ARENA_FULL || filled <= n) {
            return err;
        }
        n = filled;
    }
    return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               LVMPS_RECOVERY_DETAIL_ARGS, "bindings.list");
}

/* === PART2A === */
static lv_err stage_history(rec_run_ctx *c)
{
    char repo[2048];
    int have_repo;
    lv_diag gd;
    lv_err err;

    have_repo = structure_repo_path(c->h, repo, sizeof(repo));
    if (have_repo != 0) {
        memset(&gd, 0, sizeof(gd));
        err = lvmps_git_verify_commit(repo, c->anchor->structure_commit, &gd);
        if (err != LV_OK) {
            primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                        LVMPS_RECOVERY_DETAIL_HISTORY, "recovery.history");
            c->any_blocked = 1;
            return LV_E_TYPE_MISMATCH;
        }
    }
    if (c->anchor->previous_commit != NULL &&
        c->anchor->previous_commit[0] != '\0') {
        bool anc = false;
        if (have_repo == 0) {
            primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                        LVMPS_RECOVERY_DETAIL_HISTORY, "recovery.history");
            c->any_blocked = 1;
            return LV_E_TYPE_MISMATCH;
        }
        memset(&gd, 0, sizeof(gd));
        err = lvmps_git_is_ancestor(repo, c->anchor->previous_commit,
                                    c->anchor->structure_commit, &anc, &gd);
        if (err != LV_OK || !anc) {
            primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                        LVMPS_RECOVERY_DETAIL_HISTORY, "recovery.history");
            c->any_blocked = 1;
            return LV_E_TYPE_MISMATCH;
        }
    }
    if (c->anchor->segment_anchor_count > 0u) {
        lv_git_segment_verify_request vreq;
        lv_git_segment_verify_result vres;
        if (have_repo == 0) {
            primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                        LVMPS_RECOVERY_DETAIL_HISTORY, "recovery.history");
            c->any_blocked = 1;
            return LV_E_TYPE_MISMATCH;
        }
        memset(&vreq, 0, sizeof(vreq));
        memset(&vres, 0, sizeof(vres));
        vreq.struct_size = (uint32_t)sizeof(vreq);
        vreq.repo_path = repo;
        vreq.tip_commit = c->anchor->structure_commit;
        vreq.anchors = c->anchor->segment_anchors;
        vreq.anchor_count = c->anchor->segment_anchor_count;
        vres.struct_size = (uint32_t)sizeof(vres);
        memset(&gd, 0, sizeof(gd));
        err = lvmps_git_verify_segment_chain(repo, &vreq, &vres, &gd);
        if (err != LV_OK) {
            primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                        LVMPS_RECOVERY_DETAIL_HISTORY, "recovery.history");
            c->any_blocked = 1;
            return LV_E_TYPE_MISMATCH;
        }
    }
    return LV_OK;
}

static lv_err stage_snapshot(rec_run_ctx *c, uint8_t **out_bytes,
                             size_t *out_len,
                             lv_store_type_snapshot_record *out_rec)
{
    lvmps_recovery_handle *h = c->h;
    lv_store_type_snapshot_get gs;
    lv_store_type_snapshot_record rec;
    lv_bytes_out out;
    lv_diag sd;
    lv_err err;
    uint8_t *buf = NULL;
    uint8_t *exp = NULL;
    size_t auth_len = 0u;
    size_t exp_len = 0u;
    lv_type_snapshot_import opts;
    lv_type_snapshot_import_result ires;
    lv_diag td;
    uint64_t diff = 0u;

    *out_bytes = NULL;
    *out_len = 0u;
    memset(out_rec, 0, sizeof(*out_rec));
    out_rec->struct_size = (uint32_t)sizeof(*out_rec);
    memset(&gs, 0, sizeof(gs));
    gs.struct_size = (uint32_t)sizeof(gs);
    if (c->anchor->type_snapshot_generation != 0u) {
        gs.selector = (uint32_t)LV_STORE_SNAPSHOT_SELECT_GENERATION;
        gs.generation = c->anchor->type_snapshot_generation;
    } else {
        gs.selector = (uint32_t)LV_STORE_SNAPSHOT_SELECT_HASH;
        gs.snapshot_hash = c->anchor->type_snapshot_hash;
    }
    memset(&out, 0, sizeof(out));
    memset(&rec, 0, sizeof(rec));
    memset(&sd, 0, sizeof(sd));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = h->cfg.store->get_type_snapshot(h->cfg.store_handle, &gs, &out,
                                          &rec, &sd);
    if (err == LV_E_ARENA_FULL && out.len > 0u &&
        out.len <= LVMPS_STORE_SNAPSHOT_MAX_BYTES) {
        buf = (uint8_t *)malloc(out.len);
        if (buf == NULL) {
            return lvmps_recovery_fail(c->diag, LV_E_ARENA_FULL,
                                       LV_REASON_CAPACITY,
                                       LVMPS_RECOVERY_DETAIL_AUTHORITY_MISSING,
                                       "recovery.snapshot");
        }
        out.buf = buf;
        out.cap = out.len;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = h->cfg.store->get_type_snapshot(h->cfg.store_handle, &gs, &out,
                                              &rec, &sd);
    }
    if (err != LV_OK) {
        free(buf);
        if (c->diag != NULL) {
            *c->diag = sd;
        }
        if (err == LV_E_STALE_HANDLE) {
            primary_from_diag(&c->primary, &sd);
        } else {
            primary_from_diag(&c->primary, &sd);
        }
        c->any_blocked = 1;
        return err;
    }
    if (out.len == 0u || out.len > LVMPS_STORE_SNAPSHOT_MAX_BYTES) {
        free(buf);
        primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                    "recovery.snapshot");
        c->any_blocked = 1;
        return LV_E_TYPE_MISMATCH;
    }
    if ((c->anchor->type_snapshot_generation != 0u &&
         rec.generation != c->anchor->type_snapshot_generation) ||
        (c->anchor->type_snapshot_hash != 0u &&
         rec.snapshot_hash != c->anchor->type_snapshot_hash)) {
        free(buf);
        primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                    LVMPS_STORE_DETAIL_SNAPSHOT_CONFLICT, "recovery.snapshot");
        c->any_blocked = 1;
        return LV_E_TYPE_MISMATCH;
    }
    c->report->snapshot_generation = rec.generation;
    c->report->snapshot_hash = rec.snapshot_hash;
    *out_rec = rec;
    auth_len = out.len;

    /* 1. VERIFY_ONLY import (no mutation); then apply atomically. */
    memset(&opts, 0, sizeof(opts));
    memset(&ires, 0, sizeof(ires));
    memset(&td, 0, sizeof(td));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.flags = (uint32_t)LV_TYPE_SNAPSHOT_IMPORT_VERIFY_ONLY;
    /* expected_generation preconditions the registry's current generation
     * (0 = unchecked): a rebuilt registry may be fresh or already carry
     * records, so recovery anchors the snapshot by hash only and lets the
     * re-export comparison detect any divergence. */
    opts.expected_generation = 0u;
    opts.expected_snapshot_hash = rec.snapshot_hash;
    ires.struct_size = (uint32_t)sizeof(ires);
    err = h->cfg.type_system->import_snapshot(
        h->cfg.type_system->ctx, (lv_bytes_in){buf, out.len}, &opts, &ires,
        &td);
    if (err != LV_OK) {
        free(buf);
        if (c->diag != NULL) {
            *c->diag = td;
        }
        primary_from_diag(&c->primary, &td);
        c->any_blocked = 1;
        return err;
    }
    memset(&opts, 0, sizeof(opts));
    memset(&ires, 0, sizeof(ires));
    memset(&td, 0, sizeof(td));
    opts.struct_size = (uint32_t)sizeof(opts);
    opts.flags = 0u;
    opts.expected_generation = 0u;
    opts.expected_snapshot_hash = rec.snapshot_hash;
    ires.struct_size = (uint32_t)sizeof(ires);
    err = h->cfg.type_system->import_snapshot(
        h->cfg.type_system->ctx, (lv_bytes_in){buf, out.len}, &opts, &ires,
        &td);
    if (err != LV_OK) {
        free(buf);
        if (c->diag != NULL) {
            *c->diag = td;
        }
        primary_from_diag(&c->primary, &td);
        c->any_blocked = 1;
        return err;
    }

    /* 2. Re-export canonical bytes and compare with the authoritative anchor
     * bytes. Any difference is isolated and reported at the first differing
     * offset; recovery never silently chooses one version. */
    memset(&out, 0, sizeof(out));
    memset(&td, 0, sizeof(td));
    err = h->cfg.type_system->export_snapshot(h->cfg.type_system->ctx, &out,
                                              NULL, &td);
    if (err == LV_E_ARENA_FULL && out.len > 0u &&
        out.len <= LVMPS_STORE_SNAPSHOT_MAX_BYTES) {
        exp = (uint8_t *)malloc(out.len);
        if (exp == NULL) {
            free(buf);
            return lvmps_recovery_fail(c->diag, LV_E_ARENA_FULL,
                                       LV_REASON_CAPACITY,
                                       LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                                       "recovery.snapshot");
        }
        exp_len = out.len;
        out.buf = exp;
        out.cap = exp_len;
        err = h->cfg.type_system->export_snapshot(h->cfg.type_system->ctx,
                                                  &out, NULL, &td);
    }
    if (err != LV_OK) {
        free(buf);
        free(exp);
        if (c->diag != NULL) {
            *c->diag = td;
        }
        primary_from_diag(&c->primary, &td);
        c->any_blocked = 1;
        return err;
    }
    if (lvmps_recovery_bytes_equal(buf, auth_len, exp, out.len, &diff) == 0) {
        c->report->first_diff_kind = (uint32_t)LV_RECOVERY_DIFF_SNAPSHOT;
        c->report->first_diff_offset = diff;
        free(buf);
        free(exp);
        primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                    LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH,
                    "recovery.snapshot");
        c->any_isolated = 1;
        return LV_E_TYPE_MISMATCH;
    }
    free(exp);
    *out_bytes = buf;
    *out_len = auth_len;
    return LV_OK;
}

/* Recover the byte length of a decoded binding checker pin id from its
 * recorded FNV-1a 64 hash. lvmps_binding_decode borrows the id as raw bytes
 * (not NUL-terminated); the type system API takes a C string, so recovery
 * reconstructs a bounded NUL-terminated copy. */
static uint32_t pin_id_len_bounded(const char *id, uint64_t hash)
{
    uint32_t n;
    if (id == NULL || hash == 0u) {
        return 0u;
    }
    for (n = 1u; n <= LVMPS_BINDING_CHECKER_ID_MAX; ++n) {
        if (lvmps_fnv1a64(id, n) == hash) {
            return n;
        }
    }
    return 0u;
}

/* --------------------------------------------------------- bindings stage */

static lv_err stage_bindings(rec_run_ctx *c)
{
    lvmps_recovery_handle *h = c->h;
    lv_recovery_report *rp = c->report;
    lv_binding_record *recs = NULL;
    uint32_t n = 0u;
    uint32_t i;
    lv_err err;
    lv_diag d;

    memset(&c->now, 0, sizeof(c->now));
    if (lvmps_clock_mono(&c->now) != LV_OK) {
        memset(&c->now, 0, sizeof(c->now));
    }
    memset(&d, 0, sizeof(d));

    /* ------------------------------------------------------ AUTH_BINDING */
    err = list_bindings_kind(c, (uint32_t)LV_BINDING_KIND_AUTH_BINDING, &recs,
                             &n, &d);
    if (err != LV_OK) {
        rp->binding_auth_state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                    LVMPS_RECOVERY_DETAIL_AUTH_BINDING, "recovery.auth");
        c->any_blocked = 1;
    } else {
        uint32_t agg = (uint32_t)LV_BINDING_STATE_ACTIVE;
        uint32_t invalid = 0u;
        uint32_t explicit_default = 0u;
        uint32_t user_plugin = 0u;
        if (n == 0u) {
            agg = (uint32_t)LV_BINDING_STATE_ABSENT;
        }
        for (i = 0u; i < n; ++i) {
            lv_binding_validation val;
            lv_diag vd;
            memset(&val, 0, sizeof(val));
            memset(&vd, 0, sizeof(vd));
            val.struct_size = (uint32_t)sizeof(val);
            err = lvmps_binding_validate(&recs[i], &c->now, &val, &vd);
            if (err != LV_OK ||
                (val.state != (uint32_t)LV_BINDING_STATE_ACTIVE &&
                 val.state != (uint32_t)LV_BINDING_STATE_EXPIRED &&
                 val.state != (uint32_t)LV_BINDING_STATE_REVOKED)) {
                agg = state_merge(agg, (uint32_t)LV_BINDING_STATE_CORRUPT);
                invalid += 1u;
                continue;
            }
            if (val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
                agg = state_merge(agg, val.state);
                invalid += 1u;
                continue;
            }
            if (recs[i].u.auth.auth_kind ==
                (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) {
                explicit_default += 1u;
            } else if (recs[i].u.auth.auth_kind ==
                       (uint32_t)LV_BINDING_AUTH_USER_PLUGIN) {
                user_plugin += 1u;
            } else {
                agg = state_merge(agg, (uint32_t)LV_BINDING_STATE_CORRUPT);
                invalid += 1u;
            }
        }
        rp->binding_auth_state = n == 0u ? (uint32_t)LV_BINDING_STATE_ABSENT
                                         : agg;
        rp->auth_explicit_default = explicit_default;
        rp->auth_user_plugin = user_plugin;
        if (explicit_default > 0u) {
            rp->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_AUTH_EXPLICIT_DEFAULT;
        }
        if (user_plugin > 0u) {
            rp->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_AUTH_USER_PLUGIN;
        }
        if (n == 0u || invalid > 0u) {
            primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                        LVMPS_RECOVERY_DETAIL_AUTH_BINDING, "recovery.auth");
            c->any_blocked = 1;
        }
    }
    free(recs);
    recs = NULL;
    n = 0u;

    /* -------------------------------------------------- DISPOSAL_BINDING */
    err = list_bindings_kind(c, (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                             &recs, &n, &d);
    if (err != LV_OK) {
        rp->binding_disposal_state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        rp->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_DEFAULT_DISPOSITION;
    } else {
        uint32_t agg = (uint32_t)LV_BINDING_STATE_ACTIVE;
        uint32_t default_used = 0u;
        if (n == 0u) {
            agg = (uint32_t)LV_BINDING_STATE_ABSENT;
            default_used = 1u;
        }
        for (i = 0u; i < n; ++i) {
            lv_binding_validation val;
            lv_diag vd;
            memset(&val, 0, sizeof(val));
            memset(&vd, 0, sizeof(vd));
            val.struct_size = (uint32_t)sizeof(val);
            err = lvmps_binding_validate(&recs[i], &c->now, &val, &vd);
            if (err != LV_OK ||
                (val.state != (uint32_t)LV_BINDING_STATE_ACTIVE &&
                 val.state != (uint32_t)LV_BINDING_STATE_EXPIRED &&
                 val.state != (uint32_t)LV_BINDING_STATE_REVOKED)) {
                agg = state_merge(agg, (uint32_t)LV_BINDING_STATE_CORRUPT);
                default_used = 1u;
                continue;
            }
            if (val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
                agg = state_merge(agg, val.state);
                default_used = 1u;
            }
        }
        rp->binding_disposal_state =
            n == 0u ? (uint32_t)LV_BINDING_STATE_ABSENT : agg;
        if (default_used != 0u) {
            rp->flags |=
                (uint32_t)LV_RECOVERY_REPORT_FLAG_DEFAULT_DISPOSITION;
        }
    }
    free(recs);
    recs = NULL;
    n = 0u;

    /* -------------------------------------------------------- MODE_GRANT */
    err = list_bindings_kind(c, (uint32_t)LV_BINDING_KIND_MODE_GRANT, &recs,
                             &n, &d);
    if (err != LV_OK) {
        rp->binding_mode_state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        rp->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_MODE_RESTRICTED;
        primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_MODE_VIOLATION,
                    LVMPS_RECOVERY_DETAIL_MODE_INVALID, "recovery.mode");
        c->any_blocked = 1;
    } else {
        uint32_t agg = (uint32_t)LV_BINDING_STATE_ACTIVE;
        uint32_t corrupt = 0u;
        uint32_t restored = 0u;
        if (n == 0u) {
            agg = (uint32_t)LV_BINDING_STATE_ABSENT;
        }
        for (i = 0u; i < n; ++i) {
            lv_binding_validation val;
            lv_diag vd;
            int applicable = 0;
            memset(&val, 0, sizeof(val));
            memset(&vd, 0, sizeof(vd));
            val.struct_size = (uint32_t)sizeof(val);
            err = lvmps_binding_validate(&recs[i], &c->now, &val, &vd);
            if (err != LV_OK ||
                (val.state != (uint32_t)LV_BINDING_STATE_ACTIVE &&
                 val.state != (uint32_t)LV_BINDING_STATE_EXPIRED &&
                 val.state != (uint32_t)LV_BINDING_STATE_REVOKED)) {
                agg = state_merge(agg, (uint32_t)LV_BINDING_STATE_CORRUPT);
                corrupt += 1u;
                continue;
            }
            if (val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
                agg = state_merge(agg, val.state);
                continue;
            }
            if (recs[i].key.scope ==
                (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT) {
                applicable = recs[i].key.realm == 0u ||
                             recs[i].key.realm == c->req->domain.realm;
            } else if (recs[i].key.realm == c->req->domain.realm) {
                if (recs[i].key.scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN) {
                    applicable =
                        recs[i].key.domain == c->req->domain.instance;
                } else if (recs[i].key.scope ==
                           (uint32_t)LV_BINDING_SCOPE_CELL) {
                    applicable = 1;
                }
            }
            if (applicable != 0) {
                restored += 1u;
            }
        }
        rp->binding_mode_state =
            n == 0u ? (uint32_t)LV_BINDING_STATE_ABSENT : agg;
        rp->mode_grants_restored = restored;
        if (restored == 0u) {
            rp->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_MODE_RESTRICTED;
        }
        if (corrupt > 0u) {
            primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_MODE_VIOLATION,
                        LVMPS_RECOVERY_DETAIL_MODE_INVALID, "recovery.mode");
            c->any_blocked = 1;
        }
    }
    free(recs);
    recs = NULL;
    n = 0u;

    /* ----------------------------------------------------- TYPE_BINDING */
    err = list_bindings_kind(c, (uint32_t)LV_BINDING_KIND_TYPE_BINDING, &recs,
                             &n, &d);
    if (err != LV_OK) {
        rp->binding_type_state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                    LVMPS_RECOVERY_DETAIL_TYPE_BINDING, "recovery.type_binding");
        c->any_blocked = 1;
    } else {
        uint32_t agg = (uint32_t)LV_BINDING_STATE_ACTIVE;
        uint32_t invalid = 0u;
        uint32_t verified = 0u;
        if (n == 0u) {
            agg = (uint32_t)LV_BINDING_STATE_ABSENT;
        }
        for (i = 0u; i < n; ++i) {
            lv_binding_validation val;
            lv_diag vd;
            lv_type_pin pin;
            lv_type_record trec;
            lv_diag td;
            uint32_t j;
            int bad = 0;
            memset(&val, 0, sizeof(val));
            memset(&vd, 0, sizeof(vd));
            val.struct_size = (uint32_t)sizeof(val);
            err = lvmps_binding_validate(&recs[i], &c->now, &val, &vd);
            if (err != LV_OK || val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
                agg = state_merge(agg, err != LV_OK
                                           ? (uint32_t)LV_BINDING_STATE_CORRUPT
                                           : val.state);
                invalid += 1u;
                continue;
            }
            memset(&pin, 0, sizeof(pin));
            pin.struct_size = (uint32_t)sizeof(pin);
            pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
            pin.type_id = recs[i].u.type.type_id;
            pin.type_version = recs[i].u.type.type_version;
            pin.content_hash = recs[i].u.type.type_content_hash;
            memset(&trec, 0, sizeof(trec));
            memset(&td, 0, sizeof(td));
            err = h->cfg.type_system->verify_type_pin(
                h->cfg.type_system->ctx, &pin, &trec, &td);
            if (err != LV_OK) {
                invalid += 1u;
                continue;
            }
            for (j = 0u; j < recs[i].u.type.checker_pin_count; ++j) {
                const lv_checker_pin *pi = &recs[i].u.type.checker_pins[j];
                lv_checker_record ck;
                uint32_t idlen = 0u;
                char idbuf[LVMPS_BINDING_CHECKER_ID_MAX + 1u];
                idlen = pin_id_len_bounded(pi->checker_id, pi->checker_id_hash);
                if (pi->checker_id == NULL || idlen == 0u) {
                    bad = 1;
                    break;
                }
                memcpy(idbuf, pi->checker_id, idlen);
                idbuf[idlen] = '\0';
                memset(&ck, 0, sizeof(ck));
                memset(&td, 0, sizeof(td));
                err = h->cfg.type_system->get_checker(
                    h->cfg.type_system->ctx, idbuf,
                    pi->checker_version, &ck, &td);
                if (err != LV_OK || ck.checker_id_hash != pi->checker_id_hash ||
                    ck.checker_version != pi->checker_version ||
                    ck.content_hash != pi->content_hash ||
                    ck.path_class != pi->path_class) {
                    bad = 1;
                    break;
                }
            }
            if (bad != 0) {
                invalid += 1u;
            } else {
                verified += 1u;
            }
        }
        rp->binding_type_state =
            n == 0u ? (uint32_t)LV_BINDING_STATE_ABSENT : agg;
        rp->type_bindings_verified = verified;
        if (n == 0u || invalid > 0u) {
            primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                        LVMPS_RECOVERY_DETAIL_TYPE_BINDING,
                        "recovery.type_binding");
            c->any_blocked = 1;
        }
    }
    free(recs);
    return LV_OK;
}

/* -------------------------------------------------- object read helper */

static lv_err read_obj(lvmps_recovery_handle *h, const char *ns, const char *name,
                       const char *revision, const lv_digest *expected,
                       uint8_t **out_buf, size_t *out_len,
                       lv_store_object_info *info, lv_diag *sd)
{
    lv_store_object_read spec;
    lv_bytes_out out;
    lv_err err;
    uint8_t *buf = NULL;

    *out_buf = NULL;
    *out_len = 0u;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.area = (uint32_t)LV_STORE_AREA_STRUCTURE;
    spec.flags = 0u;
    spec.namespace = ns;
    spec.name = name;
    spec.revision = revision;
    if (expected != NULL) {
        spec.expected_digest = *expected;
    }
    memset(&out, 0, sizeof(out));
    memset(sd, 0, sizeof(*sd));
    memset(info, 0, sizeof(*info));
    info->struct_size = (uint32_t)sizeof(*info);
    err = h->cfg.store->read_object(h->cfg.store_handle, &spec, &out, info, sd);
    if (err == LV_OK) {
        if (out.len > 0u) {
            return lvmps_recovery_fail(sd, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_RECOVERY_DETAIL_ARGS,
                                       "recovery.read");
        }
        return LV_OK;
    }
    if (err != LV_E_ARENA_FULL || out.len == 0u ||
        out.len > LVMPS_STORE_MAX_OBJECT_BYTES) {
        return err;
    }
    buf = (uint8_t *)malloc(out.len);
    if (buf == NULL) {
        return lvmps_recovery_fail(sd, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.read");
    }
    out.buf = buf;
    out.cap = out.len;
    memset(info, 0, sizeof(*info));
    info->struct_size = (uint32_t)sizeof(*info);
    err = h->cfg.store->read_object(h->cfg.store_handle, &spec, &out, info, sd);
    if (err != LV_OK) {
        free(buf);
        return err;
    }
    *out_buf = buf;
    *out_len = out.len;
    return LV_OK;
}

/* --------------------------------------------------- instance stage */

static lv_err stage_instances(rec_run_ctx *c)
{
    lvmps_recovery_handle *h = c->h;
    lv_recovery_report *rp = c->report;
    uint32_t i;

    for (i = 0u; i < c->req->instance_count; ++i) {
        const lv_recovery_instance *in = &c->req->instances[i];
        uint8_t *buf = NULL;
        size_t blen = 0u;
        lv_store_object_info info;
        lv_diag sd;
        lv_err err;
        lv_store_instance_registration reg;
        lv_store_registration_artifact arts[256];
        uint32_t acount = 0u;
        uint32_t dgi;
        int zero_digest = 1;

        if (in->struct_size != (uint32_t)sizeof(*in) || in->flags != 0u ||
            in->reserved != 0u ||
            (in->state != (uint32_t)LV_RECOVERY_INSTANCE_ALIVE &&
             in->state != (uint32_t)LV_RECOVERY_INSTANCE_LOST &&
             in->state != (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE) ||
            !lvmps_cell_id_valid(in->cell) || in->instance_generation == 0u ||
            in->registration_name == NULL ||
            in->registration_name[0] == '\0' ||
            strlen(in->registration_name) > LVMPS_STORE_NAME_MAX ||
            in->image_commit == NULL || in->image_commit[0] == '\0' ||
            !hex_commit_or_empty(in->image_commit) ||
            in->registration_digest.algorithm != LVMPS_DIGEST_SHA256 ||
            in->registration_digest.reserved != 0u ||
            !ev_input_valid(&in->evidence)) {
            return rec_args(c->diag);
        }
        for (dgi = 0u; dgi < LVMPS_DIGEST_BYTES; ++dgi) {
            if (in->registration_digest.bytes[dgi] != 0u) {
                zero_digest = 0;
                break;
            }
        }
        if (zero_digest != 0) {
            return rec_args(c->diag);
        }
        memset(&info, 0, sizeof(info));
        memset(&sd, 0, sizeof(sd));
        err = read_obj(h, "instances", in->registration_name,
                       c->anchor->structure_commit, &in->registration_digest,
                       &buf, &blen, &info, &sd);
        if (err != LV_OK) {
            free(buf);
            if (err == LV_E_STALE_HANDLE) {
                primary_set(&c->primary, LV_E_NOT_READY,
                            LV_REASON_MISSING_COVERAGE,
                            LVMPS_RECOVERY_DETAIL_REGISTRATION_MISSING,
                            "recovery.registration");
            } else if (err == LV_E_TYPE_MISMATCH) {
                primary_set(&c->primary, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_RECOVERY_DETAIL_REGISTRATION_MISMATCH,
                            "recovery.registration");
            } else {
                primary_from_diag(&c->primary, &sd);
            }
            c->any_blocked = 1;
            rp->blocked_instances += 1u;
            continue;
        }
        if (blen < 8u) {
            free(buf);
            primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        LVMPS_RECOVERY_DETAIL_REGISTRATION_MISMATCH,
                        "recovery.registration");
            c->any_blocked = 1;
            rp->blocked_instances += 1u;
            continue;
        }
        memset(&reg, 0, sizeof(reg));
        memset(arts, 0, sizeof(arts));
        err = lvmps_store_registration_decode(
            (lv_bytes_in){buf, blen}, &reg, arts, 256u, &acount, &sd);
        if (err != LV_OK) {
            free(buf);
            primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        LVMPS_RECOVERY_DETAIL_REGISTRATION_MISMATCH,
                        "recovery.registration");
            c->any_blocked = 1;
            rp->blocked_instances += 1u;
            continue;
        }
        if (!cell_eq(reg.cell, in->cell) ||
            reg.instance_generation != in->instance_generation ||
            reg.image_commit == NULL ||
            strcmp(reg.image_commit, in->image_commit) != 0) {
            free(buf);
            primary_set(&c->primary, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                        LVMPS_RECOVERY_DETAIL_REGISTRATION_MISMATCH,
                        "recovery.registration");
            c->any_blocked = 1;
            rp->blocked_instances += 1u;
            continue;
        }
        if (in->state == (uint32_t)LV_RECOVERY_INSTANCE_ALIVE) {
            rp->alive_instances += 1u;
            free(buf);
            continue;
        }
        if (in->state == (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE) {
            rp->unverifiable_instances += 1u;
            rp->blocked_instances += 1u;
            c->any_blocked = 1;
            primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_RECOVERY_DETAIL_PENDING, "recovery.instance");
            free(buf);
            continue;
        }
        /* LOST: verify the pinned ProgramImage artifacts through the artifact
         * service before the instance is reported rebuilt. */
        if (h->cfg.artifacts == NULL ||
            h->cfg.artifacts->verify_image_artifacts == NULL) {
            rp->blocked_instances += 1u;
            c->any_blocked = 1;
            primary_set(&c->primary, LV_E_NOT_READY,
                        LV_REASON_MISSING_COVERAGE,
                        LVMPS_RECOVERY_DETAIL_ARTIFACT_UNAVAILABLE,
                        "recovery.artifacts");
            free(buf);
            continue;
        }
        {
            lv_artifact lv_arts[256];
            lv_program_image img;
            lv_image_artifact_result ires;
            lv_diag ad;
            uint32_t k;
            if (acount > 256u) {
                free(buf);
                return rec_args(c->diag);
            }
            for (k = 0u; k < acount; ++k) {
                lv_arts[k].name = arts[k].name;
                lv_arts[k].digest = arts[k].digest;
            }
            memset(&img, 0, sizeof(img));
            img.repo = reg.image_repo != NULL && reg.image_repo[0] != '\0'
                           ? reg.image_repo
                           : NULL;
            img.commit = reg.image_commit;
            img.image_format = reg.image_format;
            img.abi_major = reg.abi_major;
            img.abi_minor = reg.abi_minor;
            img.abi_patch = reg.abi_patch;
            img.codec_version = reg.codec_version;
            img.type_schema_version = reg.type_schema_version;
            img.artifacts = acount > 0u ? lv_arts : NULL;
            img.artifact_count = acount;
            img.manifest_root =
                reg.manifest_root != NULL && reg.manifest_root[0] != '\0'
                    ? reg.manifest_root
                    : NULL;
            img.compat_manifest =
                reg.compat_manifest != NULL && reg.compat_manifest[0] != '\0'
                    ? reg.compat_manifest
                    : NULL;
            /* Dev images require signature_ref == NULL; the registration codec
             * carries it as an empty string when absent. */
            img.signature_ref =
                reg.signature_ref != NULL && reg.signature_ref[0] != '\0'
                    ? reg.signature_ref
                    : NULL;
            img.flags = reg.image_flags;
            memset(&ires, 0, sizeof(ires));
            memset(&ad, 0, sizeof(ad));
            ires.struct_size = (uint32_t)sizeof(ires);
            err = h->cfg.artifacts->verify_image_artifacts(
                h->cfg.artifacts->ctx, &img, &ires, &ad);
            if (err != LV_OK || ires.missing != 0u || ires.mismatched != 0u ||
                (uint64_t)ires.matched + ires.missing + ires.mismatched !=
                    (uint64_t)acount) {
                primary_set(&c->primary, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_RECOVERY_DETAIL_ARTIFACT_MISMATCH,
                            "recovery.artifacts");
                c->any_blocked = 1;
                rp->blocked_instances += 1u;
                free(buf);
                continue;
            }
        }
        rp->rebuilt_instances += 1u;
        free(buf);
    }
    return LV_OK;
}

/* --------------------------------------------------- material stage */

static lv_err stage_materials(rec_run_ctx *c)
{
    lvmps_recovery_handle *h = c->h;
    lv_recovery_report *rp = c->report;
    uint32_t i;
    int normal = c->req->mode == (uint32_t)LV_RECOVERY_MODE_NORMAL_MIGRATION;

    if (normal != 0 && c->req->material_count == 0u) {
        primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                    LVMPS_RECOVERY_DETAIL_CACHE_REQUIRED, "recovery.materials");
        c->any_blocked = 1;
    }
    for (i = 0u; i < c->req->material_count; ++i) {
        const lv_recovery_material *m = &c->req->materials[i];
        lv_bytes_out out;
        lv_cache_info ci;
        lv_diag sd;
        lv_err err;
        uint8_t *cached = NULL;

        if (m->struct_size != (uint32_t)sizeof(*m) || m->flags != 0u ||
            m->reserved != 0u || m->reserved2 != 0u ||
            m->key.struct_size != (uint32_t)sizeof(m->key) ||
            m->key.flags != 0u || m->key.reserved != 0u ||
            m->key.representation_version != LVMPS_CACHE_REPRESENTATION_V1 ||
            m->key.type_id == 0u || m->key.type_version == 0u ||
            m->rebuilt_bytes.len > LVMPS_STORE_CACHE_PAYLOAD_MAX ||
            (m->rebuilt_bytes.len > 0u && m->rebuilt_bytes.ptr == NULL)) {
            return rec_args(c->diag);
        }
        rp->material_checked += 1u;
        memset(&out, 0, sizeof(out));
        memset(&ci, 0, sizeof(ci));
        memset(&sd, 0, sizeof(sd));
        ci.struct_size = (uint32_t)sizeof(ci);
        err = h->cfg.store->cache_get(h->cfg.store_handle, &m->key, &out, &ci,
                                      &sd);
        if (err == LV_E_ARENA_FULL && out.len > 0u &&
            out.len <= LVMPS_STORE_CACHE_PAYLOAD_MAX) {
            cached = (uint8_t *)malloc(out.len);
            if (cached == NULL) {
                return lvmps_recovery_fail(c->diag, LV_E_ARENA_FULL,
                                           LV_REASON_CAPACITY,
                                           LVMPS_RECOVERY_DETAIL_CACHE_REQUIRED,
                                           "recovery.materials");
            }
            out.buf = cached;
            out.cap = out.len;
            memset(&ci, 0, sizeof(ci));
            ci.struct_size = (uint32_t)sizeof(ci);
            err = h->cfg.store->cache_get(h->cfg.store_handle, &m->key, &out,
                                          &ci, &sd);
        }
        if (err != LV_OK) {
            free(cached);
            if (err == LV_E_NOT_READY && sd.detail != NULL &&
                strcmp(sd.detail, LVMPS_STORE_DETAIL_CACHE_MISSING) == 0) {
                rp->cache_missing += 1u;
                if (normal != 0) {
                    primary_set(&c->primary, LV_E_NOT_READY,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_RECOVERY_DETAIL_CACHE_REQUIRED,
                                "recovery.materials");
                    c->any_blocked = 1;
                }
                continue;
            }
            if (err == LV_E_TYPE_MISMATCH) {
                rp->cache_mismatched += 1u;
                if (rp->first_diff_kind == (uint32_t)LV_RECOVERY_DIFF_NONE) {
                    rp->first_diff_kind = (uint32_t)LV_RECOVERY_DIFF_CACHE;
                    rp->first_diff_offset = 0u;
                }
                primary_set(&c->primary, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            LVMPS_RECOVERY_DETAIL_CACHE_MISMATCH,
                            "recovery.materials");
                c->any_isolated = 1;
                continue;
            }
            primary_from_diag(&c->primary, &sd);
            c->any_blocked = 1;
            return err;
        }
        rp->cache_checked += 1u;
        {
            uint64_t diff = 0u;
            if (lvmps_recovery_bytes_equal(cached, out.len,
                                           m->rebuilt_bytes.ptr,
                                           m->rebuilt_bytes.len, &diff) != 0) {
                rp->cache_matched += 1u;
                rp->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_CACHE_CHECKED;
            } else {
                rp->cache_mismatched += 1u;
                rp->material_mismatched += 1u;
                if (rp->first_diff_kind ==
                    (uint32_t)LV_RECOVERY_DIFF_NONE) {
                    rp->first_diff_kind = (uint32_t)LV_RECOVERY_DIFF_MATERIAL;
                    rp->first_diff_offset = diff;
                }
                primary_set(&c->primary, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH,
                            normal != 0
                                ? LVMPS_RECOVERY_DETAIL_CACHE_MISMATCH
                                : LVMPS_RECOVERY_DETAIL_MATERIAL_MISMATCH,
                            "recovery.materials");
                c->any_isolated = 1;
            }
        }
        free(cached);
    }
    return LV_OK;
}

/* ------------------------------------------------------ pending stage */

static void item_to_public(const lvmps_recovery_item *it, lv_pending_item *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->op = it->op;
    out->task = it->task;
    out->execution_generation = it->execution_generation;
    out->block_reason = it->block_reason;
    out->resolution = it->resolution;
    out->action = it->action;
    out->reserved = 0u;
    out->scope = it->scope;
    out->resources = it->resources;
    out->target_ref = it->target_ref;
    out->expected_version = it->expected_version;
    out->disposition_ref = it->disposition_ref;
    out->responsible = it->responsible;
    out->next_responsible = it->next_responsible;
    out->deadline = it->deadline;
    ev_fill(it->evidence_kind, it->evidence_version, it->evidence_digest,
            it->evidence_data, it->evidence_len, &out->evidence);
    out->handover_ref = it->handover_ref;
    out->reserved2 = 0u;
}

static void finding_to_public(const lvmps_recovery_finding *f,
                              lv_reconcile_finding *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->case_kind = f->case_kind;
    out->disposition = f->disposition;
    out->flags = f->flags;
    out->op = f->op;
    out->transaction_id = f->transaction_id;
    out->intent_ref = f->intent_ref;
    out->commit_ref = f->commit_ref;
    out->result_ref = f->result_ref;
    out->write_set_digest = f->write_set_digest;
    out->actual_digest = f->actual_digest;
    out->affected_scope = f->affected_scope;
    out->next_responsible = f->next_responsible;
    ev_fill(f->evidence_kind, f->evidence_version, f->evidence_digest,
            f->evidence_data, f->evidence_len, &out->evidence);
}

static int pending_merge_conflict(const lvmps_recovery_item *led,
                                  const lvmps_recovery_item *in)
{
    if (!cell_eq(led->task, in->task) ||
        led->execution_generation != in->execution_generation ||
        led->block_reason != in->block_reason ||
        led->expected_version != in->expected_version ||
        strcmp(led->target_ref, in->target_ref) != 0 ||
        strcmp(led->scope, in->scope) != 0 ||
        strcmp(led->disposition_ref, in->disposition_ref) != 0) {
        return 1;
    }
    if (led->closed != 0u) {
        if (in->resolution == (uint32_t)LV_RESOLUTION_UNKNOWN) {
            return 0;
        }
        if (led->resolution != in->resolution) {
            return 1;
        }
        if (led->resolution != (uint32_t)LV_RESOLUTION_UNKNOWN &&
            !item_evidence_equal(led, in)) {
            return 1;
        }
        return 0;
    }
    if (in->resolution != (uint32_t)LV_RESOLUTION_UNKNOWN) {
        return 0;
    }
    if (strcmp(led->resources, in->resources) != 0 ||
        strcmp(led->deadline, in->deadline) != 0 ||
        !item_evidence_equal(led, in)) {
        return 1;
    }
    return 0;
}

static int probe_less(const lvmps_recovery_item *a, const lvmps_recovery_item *b)
{
    return op_cmp(a->op, b->op) < 0;
}

static void work_sort(lvmps_recovery_item *work, uint32_t n)
{
    uint32_t i;
    uint32_t j;
    for (i = 1u; i < n; ++i) {
        lvmps_recovery_item key = work[i];
        j = i;
        while (j > 0u && probe_less(&key, &work[j - 1u])) {
            work[j] = work[j - 1u];
            j -= 1u;
        }
        work[j] = key;
    }
}

static lv_err merge_pending(rec_run_ctx *c, lvmps_recovery_item *work,
                            uint32_t *wn, lv_diag *diag)
{
    uint32_t i;
    uint32_t j;
    for (i = 0u; i < c->req->pending_count; ++i) {
        lvmps_recovery_item it;
        lv_err err = item_from_input(&c->req->pending[i], &it, diag);
        int found = -1;
        if (err != LV_OK) {
            return err;
        }
        for (j = 0u; j < *wn; ++j) {
            if (op_eq(work[j].op, it.op)) {
                found = (int)j;
                break;
            }
        }
        if (found < 0) {
            if (*wn >= REC_ITEM_CAP) {
                return lvmps_recovery_fail(
                    diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                    LVMPS_RECOVERY_DETAIL_PENDING, "recovery.pending");
            }
            work[*wn] = it;
            *wn += 1u;
        } else if (pending_merge_conflict(&work[found], &it) != 0) {
            c->merge_conflict += 1;
        }
    }
    work_sort(work, *wn);
    return LV_OK;
}

static void set_next(lvmps_recovery_item *it, lv_recovery_action action,
                     const char *next)
{
    it->action = (uint32_t)action;
    (void)cpy_str(it->next_responsible, sizeof(it->next_responsible), next);
}

static lv_err stage_probes(rec_run_ctx *c, lvmps_recovery_item *work,
                           uint32_t wn, lv_diag *diag)
{
    uint32_t i;
    (void)diag;
    for (i = 0u; i < wn; ++i) {
        lvmps_recovery_item *it = &work[i];
        uint32_t p;
        int got_definitive = 0;
        int got_unavailable = 0;
        char evbuf[32];

        if (it->used == 0u) {
            continue;
        }
        if (item_is_closed(it) != 0) {
            it->closed = 1u;
            continue;
        }
        it->action = (uint32_t)LV_RECOVERY_ACTION_NONE;
        it->next_responsible[0] = '\0';
        it->closed = 0u;
        evbuf[0] = '\0';
        if (it->expected_version != 0u) {
            (void)snprintf(evbuf, sizeof(evbuf), "%llu",
                           (unsigned long long)it->expected_version);
        }
        for (p = 0u; p < c->req->probe_count; ++p) {
            const lv_recovery_probe *pr = &c->req->probes[p];
            lv_recovery_probe_request preq;
            lv_recovery_probe_result pres;
            lv_err err;

            memset(&preq, 0, sizeof(preq));
            memset(&pres, 0, sizeof(pres));
            preq.struct_size = (uint32_t)sizeof(preq);
            preq.op = it->op;
            preq.task = it->task;
            preq.execution_generation = it->execution_generation;
            preq.resource_ref =
                it->target_ref[0] != '\0' ? it->target_ref : NULL;
            preq.expected_version = evbuf[0] != '\0' ? evbuf : NULL;
            preq.query_basis =
                it->disposition_ref[0] != '\0' ? it->disposition_ref : NULL;
            pres.struct_size = (uint32_t)sizeof(pres);
            err = pr->probe(pr->ctx, &preq, &pres);
            if (err == LV_OK) {
                if (pres.outcome == (uint32_t)LV_PROBE_COMPLETED) {
                    it->resolution = (uint32_t)LV_RESOLUTION_COMMITTED;
                    set_next(it, LV_RECOVERY_ACTION_CONFIRMED, "");
                    if (ev_present(&pres.evidence) != 0) {
                        ev_copy_into(&it->evidence_kind,
                                     &it->evidence_version,
                                     &it->evidence_digest,
                                     it->evidence_data, &it->evidence_len,
                                     sizeof(it->evidence_data),
                                     &pres.evidence);
                    }
                    it->closed = 1u;
                    got_definitive = 1;
                    break;
                }
                if (pres.outcome == (uint32_t)LV_PROBE_NOT_HAPPENED) {
                    set_next(it, LV_RECOVERY_ACTION_NOT_PERFORMED, "");
                    if (ev_present(&pres.evidence) != 0) {
                        ev_copy_into(&it->evidence_kind,
                                     &it->evidence_version,
                                     &it->evidence_digest,
                                     it->evidence_data, &it->evidence_len,
                                     sizeof(it->evidence_data),
                                     &pres.evidence);
                    }
                    it->closed = 1u;
                    got_definitive = 1;
                    break;
                }
                if (pres.outcome == (uint32_t)LV_PROBE_PARTIAL) {
                    set_next(it, LV_RECOVERY_ACTION_AWAIT_EVIDENCE,
                             "external resource owner / query evidence (partial completion; not a pass)");
                    if (ev_present(&pres.evidence) != 0) {
                        ev_copy_into(&it->evidence_kind,
                                     &it->evidence_version,
                                     &it->evidence_digest,
                                     it->evidence_data, &it->evidence_len,
                                     sizeof(it->evidence_data),
                                     &pres.evidence);
                    }
                    got_definitive = 1;
                    break;
                }
                if (pres.outcome == (uint32_t)LV_PROBE_INDETERMINATE) {
                    set_next(it, LV_RECOVERY_ACTION_AWAIT_EVIDENCE,
                             "external resource owner / evidence provider (indeterminate)");
                    if (ev_present(&pres.evidence) != 0) {
                        ev_copy_into(&it->evidence_kind,
                                     &it->evidence_version,
                                     &it->evidence_digest,
                                     it->evidence_data, &it->evidence_len,
                                     sizeof(it->evidence_data),
                                     &pres.evidence);
                    }
                    got_definitive = 1;
                    break;
                }
                got_unavailable = 1;
                continue;
            }
            if (err == LV_E_OUT_OF_SCOPE && pres.diag.detail != NULL &&
                strcmp(pres.diag.detail,
                       LVMPS_RECOVERY_DETAIL_PROBE_NOT_HANDLED) == 0) {
                continue;
            }
            got_unavailable = 1;
        }
        if (got_definitive != 0 || it->closed != 0u) {
            continue;
        }
        if (c->req->probe_count > 0u) {
            set_next(it, LV_RECOVERY_ACTION_AWAIT_EVIDENCE,
                     got_unavailable != 0
                         ? "external resource owner / evidence provider (evidence temporarily unavailable)"
                         : "external resource owner / evidence provider (no probe handled; evidence temporarily unavailable)");
            it->closed = 0u;
            continue;
        }
        if (strncmp(it->disposition_ref, "idempotent:", 11u) == 0 &&
            it->disposition_ref[11] != '\0') {
            set_next(it, LV_RECOVERY_ACTION_REPLAY_REAUTH,
                     "authorized replay within the recorded idempotency scope after NEW authorization (recovery never replays)");
        } else {
            set_next(it, LV_RECOVERY_ACTION_SKIP_PENDING,
                     "external handover / operator review (skipped, NOT completed)");
        }
        it->closed = 0u;
    }
    return LV_OK;
}

/* ----------------------------------------------------- reconcile stage */

static lv_err stage_reconcile(rec_run_ctx *c, lvmps_recovery_finding *work,
                              uint32_t *wn, lv_diag *diag)
{
    uint32_t i;
    for (i = 0u; i < c->req->txn_count; ++i) {
        lvmps_recovery_finding f;
        int has = 0;
        lv_err err = finding_from_txn(&c->req->txns[i], &f, &has, diag);
        if (err != LV_OK) {
            return err;
        }
        if (has == 0) {
            continue;
        }
        if (*wn >= REC_FIND_CAP) {
            return lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                       LV_REASON_CAPACITY,
                                       LVMPS_RECOVERY_DETAIL_RECONCILE,
                                       "recovery.reconcile");
        }
        work[*wn] = f;
        *wn += 1u;
        c->report->reconcile_findings += 1u;
        switch (f.case_kind) {
        case (uint32_t)LV_RECONCILE_CASE_INTENT_WITHOUT_COMMIT:
            c->report->reconcile_intent_without_commit += 1u;
            break;
        case (uint32_t)LV_RECONCILE_CASE_COMMIT_WITHOUT_RESULT:
            c->report->reconcile_commit_without_result += 1u;
            break;
        case (uint32_t)LV_RECONCILE_CASE_RESULT_REF_MISSING:
            c->report->reconcile_ref_missing += 1u;
            break;
        case (uint32_t)LV_RECONCILE_CASE_DIGEST_MISMATCH:
            c->report->reconcile_digest_mismatch += 1u;
            break;
        default:
            break;
        }
        if ((f.flags & (uint32_t)LV_RECONCILE_FINDING_FLAG_OPEN) != 0u) {
            c->report->reconcile_open += 1u;
            primary_set(&c->primary, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                        LVMPS_RECOVERY_DETAIL_RECONCILE, "recovery.reconcile");
            if (f.case_kind ==
                (uint32_t)LV_RECONCILE_CASE_RESULT_REF_MISSING) {
                c->any_blocked = 1;
            } else if (f.case_kind ==
                       (uint32_t)LV_RECONCILE_CASE_DIGEST_MISMATCH) {
                c->any_isolated = 1;
            } else {
                c->any_incomplete = 1;
            }
        }
    }
    return LV_OK;
}

/* --------------------------------------------------- report / counts */

static void report_reset(lv_recovery_report *rp)
{
    memset(rp, 0, sizeof(*rp));
    rp->struct_size = (uint32_t)sizeof(*rp);
    rp->flags = (uint32_t)LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED;
}

static void fill_structure_commit(lv_recovery_report *rp,
                                  const lv_recovery_anchor *anchor)
{
    if (anchor == NULL || anchor->structure_commit == NULL) {
        rp->structure_commit.hex[0] = '\0';
        return;
    }
    (void)snprintf(rp->structure_commit.hex,
                   sizeof(rp->structure_commit.hex), "%s",
                   anchor->structure_commit);
}

static void report_counts(const lvmps_recovery_item *items, uint32_t n,
                          uint32_t *confirmed, uint32_t *pending,
                          uint32_t *skipped, uint32_t *residual,
                          uint32_t *refused, int merge_conflict)
{
    uint32_t i;
    uint32_t cf = 0u;
    uint32_t pd = 0u;
    uint32_t sk = 0u;
    uint32_t rs = 0u;
    uint32_t rf = 0u;
    for (i = 0u; i < n; ++i) {
        const lvmps_recovery_item *it = &items[i];
        if (it->used == 0u) {
            continue;
        }
        if (item_is_closed(it) != 0) {
            cf += 1u;
            continue;
        }
        pd += 1u;
        if (it->action == (uint32_t)LV_RECOVERY_ACTION_SKIP_PENDING) {
            sk += 1u;
        }
        if (it->handover_ref != 0u ||
            it->action == (uint32_t)LV_RECOVERY_ACTION_HANDOVER) {
            rs += 1u;
        }
        if (it->action == (uint32_t)LV_RECOVERY_ACTION_BLOCKED) {
            rf += 1u;
        }
    }
    rs += (uint32_t)merge_conflict;
    *confirmed = cf;
    *pending = pd;
    *skipped = sk;
    *residual = rs;
    *refused = rf;
}

static const char *next_responsible_for(const rec_primary *p, uint32_t state,
                                        uint32_t skipped, uint32_t residual)
{
    if (state == (uint32_t)LV_RECOVERY_COMPLETE) {
        return "none";
    }
    if (state == (uint32_t)LV_RECOVERY_ISOLATED) {
        return "operator / domain owner (resolve disputed material; never choose silently)";
    }
    if (state == (uint32_t)LV_RECOVERY_BLOCKED) {
        if (p->set) {
            if (strcmp(p->detail, LVMPS_RECOVERY_DETAIL_WRITERS_NOT_ISOLATED) == 0) {
                return "control/meta host (fence old writers and provide isolation evidence)";
            }
            if (strcmp(p->detail, LVMPS_RECOVERY_DETAIL_AUTH_BINDING) == 0) {
                return "domain owner / authorization binding owner";
            }
            if (strcmp(p->detail, LVMPS_RECOVERY_DETAIL_MODE_INVALID) == 0) {
                return "domain owner / mode grant owner";
            }
            if (strcmp(p->detail, LVMPS_RECOVERY_DETAIL_TYPE_BINDING) == 0) {
                return "type/checker owner / domain owner";
            }
            if (strcmp(p->detail, LVMPS_RECOVERY_DETAIL_REGISTRATION_MISSING) == 0 ||
                strcmp(p->detail, LVMPS_RECOVERY_DETAIL_REGISTRATION_MISMATCH) == 0) {
                return "instance owner / structure registration";
            }
            if (strcmp(p->detail, LVMPS_RECOVERY_DETAIL_ARTIFACT_UNAVAILABLE) == 0 ||
                strcmp(p->detail, LVMPS_RECOVERY_DETAIL_ARTIFACT_MISMATCH) == 0) {
                return "artifact / release supply";
            }
            if (strcmp(p->detail, LVMPS_RECOVERY_DETAIL_CACHE_REQUIRED) == 0) {
                return "type/checker rebuild path / domain owner";
            }
            if (strcmp(p->detail, LVMPS_RECOVERY_DETAIL_HISTORY) == 0) {
                return "structure git owner";
            }
            if (strcmp(p->detail, LVMPS_STORE_DETAIL_DURABILITY) == 0) {
                return "storage operator";
            }
            if (strcmp(p->detail, LVMPS_STORE_DETAIL_SYNC_UNKNOWN) == 0 ||
                strcmp(p->detail, LVMPS_STORE_DETAIL_SYNC_FAILED) == 0 ||
                strcmp(p->detail, LVMPS_RECOVERY_DETAIL_PENDING) == 0) {
                return "operator (blocked/pending responsibility; not complete)";
            }
        }
        return "operator (blocked)";
    }
    if (skipped > 0u) {
        return "external resource owner / operator (skipped items remain unresolved)";
    }
    if (residual > 0u) {
        return "new responsible party / operator (residual pending responsibility)";
    }
    return "external resource provider / operator (resolve pending or reconciliation findings)";
}

struct lv_recovery {
    lvmps_recovery_handle h;
};

static lv_err early_finish(rec_run_ctx *c, uint32_t state, const char *next)
{
    uint32_t cf = 0u;
    uint32_t pd = 0u;
    uint32_t sk = 0u;
    uint32_t rs = 0u;
    uint32_t rf = 0u;

    report_counts(c->h->items, c->h->item_count, &cf, &pd, &sk, &rs, &rf, 0);
    c->report->state = state;
    c->report->confirmed = cf;
    c->report->pending = pd;
    c->report->skipped = sk;
    c->report->residual = rs;
    c->report->refused =
        (state == (uint32_t)LV_RECOVERY_BLOCKED ||
         state == (uint32_t)LV_RECOVERY_ISOLATED)
            ? pd
            : rf;
    fill_structure_commit(c->report, c->anchor);
    c->report->next_responsible = next;
    if (c->primary.set) {
        (void)primary_emit(&c->primary, c->diag);
        return c->primary.err;
    }
    return lvmps_recovery_fail(c->diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               LVMPS_RECOVERY_DETAIL_PENDING,
                               "recovery.early");
}

static lv_err run_locked(lv_recovery *recovery, const lv_recovery_request *request,
                         lv_recovery_report *report, lv_diag *diag)
{
    lvmps_recovery_handle *h = &recovery->h;
    rec_run_ctx c;
    lv_err err = LV_OK;
    uint8_t *snap = NULL;
    size_t snap_len = 0u;
    lv_store_type_snapshot_record srec;
    lvmps_recovery_pair_list pairs;
    uint32_t pairs_applied = 0u;
    lvmps_recovery_item *work = NULL;
    uint32_t wn = 0u;
    lvmps_recovery_finding *wfind = NULL;
    uint32_t wfn = 0u;
    uint32_t i;
    uint32_t confirmed = 0u;
    uint32_t pending = 0u;
    uint32_t skipped = 0u;
    uint32_t residual = 0u;
    uint32_t refused = 0u;
    uint32_t state;
    uint64_t run_id;
    uint64_t last_seq = 0u;
    uint64_t seq = 0u;
    uint64_t report_digest = 0u;
    int persist_failed = 0;
    lv_diag persist_diag;
    lv_diag tmp_diag;
    uint8_t runbuf[8];
    size_t runlen = 0u;

    if (recovery == NULL || request == NULL || report == NULL) {
        return rec_args(diag);
    }
    if (report->struct_size != 0u &&
        report->struct_size != (uint32_t)sizeof(*report)) {
        report->ledger_writer_id = recovery->h.writer_id;
        return rec_args(diag);
    }
    report_reset(report);
    report->ledger_writer_id = h->writer_id;
    memset(&c, 0, sizeof(c));
    memset(&pairs, 0, sizeof(pairs));
    memset(&srec, 0, sizeof(srec));
    memset(&persist_diag, 0, sizeof(persist_diag));
    memset(&tmp_diag, 0, sizeof(tmp_diag));
    c.h = h;
    c.req = request;
    c.anchor = request->anchor;
    c.report = report;
    c.diag = diag;

    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        request->reserved2 != 0u || request->reserved3 != 0u ||
        request->reserved4 != 0u || request->reserved5 != 0u ||
        request->reserved6 != 0u || request->reserved7 != 0u ||
        (request->mode != (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD &&
         request->mode != (uint32_t)LV_RECOVERY_MODE_NORMAL_MIGRATION) ||
        !lvmps_cell_id_valid(request->domain) ||
        request->execution_generation == 0u || request->anchor == NULL ||
        request->anchor->struct_size != (uint32_t)sizeof(*request->anchor) ||
        request->anchor->flags != 0u || request->anchor->reserved != 0u ||
        request->anchor->structure_commit == NULL ||
        request->anchor->structure_commit[0] == '\0' ||
        !hex_commit_or_empty(request->anchor->structure_commit) ||
        !hex_commit_or_empty(request->anchor->previous_commit) ||
        (request->anchor->type_snapshot_generation == 0u &&
         request->anchor->type_snapshot_hash == 0u) ||
        (request->anchor->segment_anchor_count > 0u &&
         request->anchor->segment_anchors == NULL) ||
        request->instance_count > LVMPS_RECOVERY_INSTANCE_MAX ||
        (request->instance_count > 0u && request->instances == NULL) ||
        request->pending_count > LVMPS_RECOVERY_PENDING_MAX ||
        (request->pending_count > 0u && request->pending == NULL) ||
        request->material_count > LVMPS_RECOVERY_MATERIAL_MAX ||
        (request->material_count > 0u && request->materials == NULL) ||
        request->probe_count > LVMPS_RECOVERY_PROBE_MAX ||
        (request->probe_count > 0u && request->probes == NULL) ||
        request->txn_count > REC_FIND_CAP ||
        (request->txn_count > 0u && request->txns == NULL) ||
        !ev_input_valid(&request->isolation_evidence)) {
        report->state = (uint32_t)LV_RECOVERY_BLOCKED;
        report->next_responsible = "caller";
        if (request->anchor != NULL) {
            fill_structure_commit(report, request->anchor);
        }
        return rec_args(diag);
    }
    for (i = 0u; i < request->probe_count; ++i) {
        const lv_recovery_probe *pr = &request->probes[i];
        if (pr->struct_size != (uint32_t)sizeof(*pr) || pr->flags != 0u ||
            pr->reserved != 0u || pr->reserved2 != 0u || pr->probe == NULL) {
            report->state = (uint32_t)LV_RECOVERY_BLOCKED;
            report->next_responsible = "caller";
            fill_structure_commit(report, request->anchor);
            return rec_args(diag);
        }
    }
    fill_structure_commit(report, request->anchor);
    if (request->required_durability != (uint32_t)LV_AT1_ATOMIC_REPLACE &&
        request->required_durability != (uint32_t)LV_AT2_MULTI_FILE) {
        primary_set(&c.primary, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                    LVMPS_STORE_DETAIL_DURABILITY, "recovery.durability");
        return early_finish(&c, (uint32_t)LV_RECOVERY_BLOCKED,
                            "storage operator (AT1/AT2 required; AT0/AT3+ refused)");
    }

    if (request->new_control_generation <= request->old_control_generation ||
        !((request->isolation_ref != NULL &&
           request->isolation_ref[0] != '\0') ||
          request->isolation_evidence.len > 0u)) {
        primary_set(&c.primary, LV_E_NOT_READY, LV_REASON_NOT_READY,
                    LVMPS_RECOVERY_DETAIL_WRITERS_NOT_ISOLATED,
                    "recovery.precondition");
        return early_finish(
            &c, (uint32_t)LV_RECOVERY_BLOCKED,
            "control/meta host (fence old writers and provide isolation evidence)");
    }
    if (h->ledger_torn != 0u) {
        primary_set(&c.primary, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                    LVMPS_RECOVERY_DETAIL_PENDING, "recovery.ledger");
        return early_finish(
            &c, (uint32_t)LV_RECOVERY_BLOCKED,
            "operator (ledger has a torn tail; reopen with recovery scan before trusting it)");
    }

    h->finding_count = 0u;
    err = stage_history(&c);
    if (err != LV_OK) {
        return early_finish(
            &c, (uint32_t)LV_RECOVERY_BLOCKED,
            next_responsible_for(&c.primary, (uint32_t)LV_RECOVERY_BLOCKED, 0u,
                                 0u));
    }
    err = stage_snapshot(&c, &snap, &snap_len, &srec);
    if (err != LV_OK) {
        free(snap);
        return early_finish(
            &c,
            c.any_isolated != 0 ? (uint32_t)LV_RECOVERY_ISOLATED
                                : (uint32_t)LV_RECOVERY_BLOCKED,
            next_responsible_for(
                &c.primary,
                c.any_isolated != 0 ? (uint32_t)LV_RECOVERY_ISOLATED
                                    : (uint32_t)LV_RECOVERY_BLOCKED,
                0u, 0u));
    }
    err = lvmps_recovery_snapshot_pairs((lv_bytes_in){snap, snap_len}, &pairs,
                                        diag);
    if (err == LV_OK) {
        err = lvmps_recovery_apply_retirements(h, request->anchor, &pairs,
                                               request->domain, &pairs_applied,
                                               diag);
    }
    lvmps_recovery_pairs_free(&pairs);
    free(snap);
    snap = NULL;
    if (err != LV_OK) {
        primary_from_diag(&c.primary, diag);
        c.any_blocked = 1;
        return early_finish(
            &c, (uint32_t)LV_RECOVERY_BLOCKED,
            next_responsible_for(&c.primary, (uint32_t)LV_RECOVERY_BLOCKED, 0u,
                                 0u));
    }

    (void)stage_bindings(&c);
    err = stage_instances(&c);
    if (err != LV_OK) {
        if (!c.primary.set) {
            primary_from_diag(&c.primary, diag);
        }
        return early_finish(
            &c, (uint32_t)LV_RECOVERY_BLOCKED,
            next_responsible_for(&c.primary, (uint32_t)LV_RECOVERY_BLOCKED, 0u,
                                 0u));
    }
    err = stage_materials(&c);
    if (err != LV_OK) {
        if (!c.primary.set) {
            primary_from_diag(&c.primary, diag);
        }
        return early_finish(
            &c,
            c.any_isolated != 0 ? (uint32_t)LV_RECOVERY_ISOLATED
                                : (uint32_t)LV_RECOVERY_BLOCKED,
            next_responsible_for(
                &c.primary,
                c.any_isolated != 0 ? (uint32_t)LV_RECOVERY_ISOLATED
                                    : (uint32_t)LV_RECOVERY_BLOCKED,
                0u, 0u));
    }

    work = (lvmps_recovery_item *)calloc(REC_ITEM_CAP, sizeof(*work));
    wfind = (lvmps_recovery_finding *)calloc(REC_FIND_CAP, sizeof(*wfind));
    if (work == NULL || wfind == NULL) {
        free(work);
        free(wfind);
        primary_set(&c.primary, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                    LVMPS_RECOVERY_DETAIL_PENDING, "recovery.work");
        return early_finish(&c, (uint32_t)LV_RECOVERY_BLOCKED,
                            "operator (capacity)");
    }
    if (h->item_count > 0u) {
        memcpy(work, h->items, (size_t)h->item_count * sizeof(*work));
    }
    wn = h->item_count;
    err = merge_pending(&c, work, &wn, diag);
    if (err == LV_OK) {
        err = stage_probes(&c, work, wn, diag);
    }
    if (err == LV_OK) {
        err = stage_reconcile(&c, wfind, &wfn, diag);
    }
    if (err != LV_OK) {
        if (!c.primary.set) {
            primary_from_diag(&c.primary, diag);
        }
        free(work);
        free(wfind);
        return early_finish(
            &c, (uint32_t)LV_RECOVERY_BLOCKED,
            next_responsible_for(&c.primary, (uint32_t)LV_RECOVERY_BLOCKED, 0u,
                                 0u));
    }

    report_counts(work, wn, &confirmed, &pending, &skipped, &residual,
                  &refused, c.merge_conflict);
    if (c.any_isolated != 0) {
        state = (uint32_t)LV_RECOVERY_ISOLATED;
    } else if (c.any_blocked != 0) {
        state = (uint32_t)LV_RECOVERY_BLOCKED;
    } else if (pending > 0u || c.merge_conflict > 0 ||
               report->reconcile_open > 0u) {
        state = (uint32_t)LV_RECOVERY_INCOMPLETE;
    } else {
        state = (uint32_t)LV_RECOVERY_COMPLETE;
    }
    if (state == (uint32_t)LV_RECOVERY_BLOCKED ||
        state == (uint32_t)LV_RECOVERY_ISOLATED) {
        for (i = 0u; i < wn; ++i) {
            lvmps_recovery_item *it = &work[i];
            if (it->used == 0u || item_is_closed(it) != 0) {
                continue;
            }
            if (it->action == (uint32_t)LV_RECOVERY_ACTION_NONE ||
                it->action == (uint32_t)LV_RECOVERY_ACTION_AWAIT_EVIDENCE ||
                it->action == (uint32_t)LV_RECOVERY_ACTION_REPLAY_REAUTH ||
                it->action == (uint32_t)LV_RECOVERY_ACTION_COMPENSATE) {
                set_next(it, LV_RECOVERY_ACTION_BLOCKED,
                         "blocked by recovery authority/binding/instance/material findings");
            }
        }
        report_counts(work, wn, &confirmed, &pending, &skipped, &residual,
                      &refused, c.merge_conflict);
    }
    report->state = state;
    report->confirmed = confirmed;
    report->pending = pending;
    report->residual = residual;
    report->skipped = skipped;
    report->refused = refused;
    if (skipped > 0u) {
        report->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_SKIPPED_NOT_DONE;
    }
    report->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED;

    run_id = ++h->run_counter;
    if (run_id == 0u) {
        run_id = ++h->run_counter;
    }
    h->last_run_id = run_id;
    memset(&tmp_diag, 0, sizeof(tmp_diag));
    (void)lvmps_recovery_run_payload(run_id, runbuf, sizeof(runbuf), &runlen,
                                     &tmp_diag);
    err = record_append(h, (uint32_t)LV_LOG_KIND_OBSERVATION,
                        LVMPS_RECOVERY_LEDGER_TYPE_RUN, runbuf, runlen,
                        request->required_durability, &seq, &persist_diag);
    if (err == LV_OK) {
        last_seq = seq;
        for (i = 0u; i < wn && err == LV_OK; ++i) {
            int oi = handle_find_item(h, work[i].op);
            if (work[i].used == 0u) {
                continue;
            }
            if (oi >= 0 && item_equal(&h->items[oi], &work[i]) != 0) {
                continue;
            }
            err = append_item_record(h, &work[i], request->required_durability,
                                     &seq, &persist_diag);
            if (err == LV_OK) {
                last_seq = seq;
            }
        }
    }
    if (err == LV_OK) {
        uint8_t fbuf[4096];
        for (i = 0u; i < wfn && err == LV_OK; ++i) {
            size_t flen = 0u;
            err = lvmps_recovery_finding_encode(&wfind[i], run_id, fbuf,
                                                sizeof(fbuf), &flen,
                                                &persist_diag);
            if (err != LV_OK) {
                break;
            }
            err = record_append(h, (uint32_t)LV_LOG_KIND_RECONCILE,
                                LVMPS_RECOVERY_LEDGER_TYPE_FINDING, fbuf, flen,
                                request->required_durability, &seq,
                                &persist_diag);
            if (err == LV_OK) {
                last_seq = seq;
            }
        }
    }
    if (err != LV_OK) {
        persist_failed = 1;
    }
    report->ledger_sequence = last_seq;
    if (persist_failed == 0) {
        uint8_t *rbuf = (uint8_t *)malloc(4096u);
        size_t rlen = 0u;
        if (rbuf == NULL) {
            persist_failed = 1;
            lvmps_recovery_fail(&persist_diag, LV_E_ARENA_FULL,
                                LV_REASON_CAPACITY,
                                LVMPS_RECOVERY_DETAIL_ARGS, "report.persist");
        } else {
            err = lvmps_recovery_report_encode(report, run_id, rbuf, 4096u,
                                               &rlen, &persist_diag);
            if (err == LV_OK) {
                report_digest = lvmps_fnv1a64(rbuf, rlen);
                err = record_append(h, (uint32_t)LV_LOG_KIND_OBSERVATION,
                                    LVMPS_RECOVERY_LEDGER_TYPE_REPORT, rbuf,
                                    rlen, request->required_durability, &seq,
                                    &persist_diag);
            }
            free(rbuf);
            if (err == LV_OK) {
                report->ledger_sequence = seq;
                (void)snprintf(h->report_ref, sizeof(h->report_ref),
                               "LVMPS-RL:%llu:%llu",
                               (unsigned long long)h->writer_id,
                               (unsigned long long)seq);
                memset(&report->evidence, 0, sizeof(report->evidence));
                report->evidence.kind = (uint32_t)LV_EVIDENCE_NONE;
                report->evidence.version = 1u;
                report->evidence.digest = report_digest;
                report->evidence.data = (const uint8_t *)h->report_ref;
                report->evidence.len = strlen(h->report_ref);
            } else {
                persist_failed = 1;
            }
        }
    }

    memcpy(h->findings, wfind, (size_t)wfn * sizeof(*wfind));
    h->finding_count = wfn;
    h->last_run_id = run_id;
    if (persist_failed == 0) {
        if (h->items != NULL) {
            memcpy(h->items, work, (size_t)wn * sizeof(*work));
        }
        h->item_count = wn;
        h->ledger_sequence = report->ledger_sequence;
    } else {
        if (last_seq > h->ledger_sequence) {
            h->ledger_sequence = last_seq;
        }
    }
    free(work);
    free(wfind);

    if (persist_failed != 0) {
        if (state == (uint32_t)LV_RECOVERY_COMPLETE) {
            report->state = (uint32_t)LV_RECOVERY_BLOCKED;
            report->next_responsible =
                "storage operator (ledger/report not persisted at required durability; not complete)";
            primary_from_diag(&c.primary, &persist_diag);
            return primary_emit(&c.primary, diag);
        }
        report->next_responsible = next_responsible_for(
            &c.primary, state, skipped, residual);
        if (c.primary.set) {
            return primary_emit(&c.primary, diag);
        }
    }
    if (state == (uint32_t)LV_RECOVERY_COMPLETE) {
        report->next_responsible = "none";
        report->flags |= (uint32_t)LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED;
        return LV_OK;
    }
    report->next_responsible = next_responsible_for(&c.primary, state, skipped,
                                                    residual);
    if (state == (uint32_t)LV_RECOVERY_BLOCKED ||
        state == (uint32_t)LV_RECOVERY_ISOLATED) {
        if (c.primary.set) {
            return primary_emit(&c.primary, diag);
        }
        return lvmps_recovery_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_RECOVERY_DETAIL_PENDING,
                                   "recovery.blocked");
    }
    if (c.primary.set) {
        return primary_emit(&c.primary, diag);
    }
    if (report->reconcile_open > 0u) {
        return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                   LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_RECOVERY_DETAIL_RECONCILE,
                                   "recovery.reconcile");
    }
    if (skipped > 0u && skipped == pending) {
        return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                   LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_RECOVERY_DETAIL_SKIPPED,
                                   "recovery.pending");
    }
    if (residual > 0u && skipped == 0u && report->reconcile_open == 0u &&
        pending == 0u) {
        return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                   LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_RECOVERY_DETAIL_RESIDUAL,
                                   "recovery.pending");
    }
    return lvmps_recovery_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                               LVMPS_RECOVERY_DETAIL_PENDING,
                               "recovery.pending");
}

/* --------------------------------------------------------- backfill */

static uint64_t rec_fnvu(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i;
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static int backfill_ev_matches(const lvmps_recovery_item *it,
                               const lv_recovery_backfill *r)
{
    size_t n = r->evidence.len > LVMPS_RECOVERY_EVIDENCE_MAX
                   ? LVMPS_RECOVERY_EVIDENCE_MAX
                   : r->evidence.len;
    if (it->evidence_kind != r->evidence.kind ||
        it->evidence_version != r->evidence.version ||
        it->evidence_digest != r->evidence.digest ||
        it->evidence_len != (uint32_t)n) {
        return 0;
    }
    if (n > 0u && memcmp(it->evidence_data, r->evidence.data, n) != 0) {
        return 0;
    }
    return 1;
}

static lv_err backfill_locked(lv_recovery *recovery,
                              const lv_recovery_backfill *records,
                              uint32_t count, lv_recovery_backfill_result *result,
                              lv_diag *diag)
{
    lvmps_recovery_handle *h;
    lvmps_recovery_item *work = NULL;
    lvmps_recovery_item *changed = NULL;
    uint32_t changed_n = 0u;
    uint32_t i;
    uint32_t accepted = 0u;
    uint32_t idempotent = 0u;
    uint32_t conflicted = 0u;
    lv_op_id first_conflict;
    uint64_t seq = 0u;
    lv_err err = LV_OK;

    memset(&first_conflict, 0, sizeof(first_conflict));
    if (recovery == NULL || records == NULL || result == NULL) {
        return rec_args(diag);
    }
    h = &recovery->h;
    if (result->struct_size != 0u &&
        result->struct_size != (uint32_t)sizeof(*result)) {
        return rec_args(diag);
    }
    memset(result, 0, sizeof(*result));
    result->struct_size = (uint32_t)sizeof(*result);
    if (count == 0u || count > LVMPS_RECOVERY_BACKFILL_MAX) {
        return rec_args(diag);
    }
    if (h->ledger_torn != 0u) {
        return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                   LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_RECOVERY_DETAIL_PENDING,
                                   "recovery.backfill");
    }
    for (i = 0u; i < count; ++i) {
        const lv_recovery_backfill *r = &records[i];
        int idx;
        if (r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
            r->reserved != 0u || r->reserved2 != 0u ||
            !lvmps_op_id_valid(r->op) ||
            (!cell_known(r->task) && !lvmps_cell_id_valid(r->task)) ||
            (r->resolution != (uint32_t)LV_RESOLUTION_COMMITTED &&
             r->resolution != (uint32_t)LV_RESOLUTION_ROLLED_BACK) ||
            r->source == NULL || r->source[0] == '\0' ||
            strlen(r->source) > 256u ||
            !ev_input_valid(&r->evidence) ||
            (r->target_ref != NULL &&
             strlen(r->target_ref) > LVMPS_RECOVERY_ITEM_REF_MAX)) {
            return rec_args(diag);
        }
        idx = handle_find_item(h, r->op);
        if (idx < 0 || !cell_eq(h->items[idx].task, r->task) ||
            h->items[idx].execution_generation != r->execution_generation) {
            return lvmps_recovery_fail(diag, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_MISSING_COVERAGE,
                                       LVMPS_RECOVERY_DETAIL_BACKFILL_UNKNOWN,
                                       "recovery.backfill");
        }
        if (h->items[idx].target_ref[0] != '\0' &&
            (r->target_ref == NULL ||
             strcmp(r->target_ref, h->items[idx].target_ref) != 0)) {
            return lvmps_recovery_fail(diag, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_MISSING_COVERAGE,
                                       LVMPS_RECOVERY_DETAIL_BACKFILL_UNKNOWN,
                                       "recovery.backfill");
        }
        if (h->items[idx].expected_version != 0u &&
            r->expected_version != h->items[idx].expected_version) {
            return lvmps_recovery_fail(diag, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_MISSING_COVERAGE,
                                       LVMPS_RECOVERY_DETAIL_BACKFILL_UNKNOWN,
                                       "recovery.backfill");
        }
    }
    work = (lvmps_recovery_item *)calloc(REC_ITEM_CAP, sizeof(*work));
    changed = (lvmps_recovery_item *)calloc(count, sizeof(*changed));
    if (work == NULL || changed == NULL) {
        free(work);
        free(changed);
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.backfill");
    }
    if (h->item_count > 0u) {
        memcpy(work, h->items, (size_t)h->item_count * sizeof(*work));
    }
    for (i = 0u; i < count; ++i) {
        const lv_recovery_backfill *r = &records[i];
        int idx = handle_find_item(h, r->op);
        lvmps_recovery_item *it = &work[idx];
        if (item_is_closed(it) == 0) {
            it->resolution = r->resolution;
            it->action = r->resolution == (uint32_t)LV_RESOLUTION_COMMITTED
                             ? (uint32_t)LV_RECOVERY_ACTION_CONFIRMED
                             : (uint32_t)LV_RECOVERY_ACTION_NONE;
            if (ev_present(&r->evidence) != 0) {
                ev_copy_into(&it->evidence_kind, &it->evidence_version,
                             &it->evidence_digest, it->evidence_data,
                             &it->evidence_len, sizeof(it->evidence_data),
                             &r->evidence);
            }
            it->next_responsible[0] = '\0';
            it->closed = 1u;
            it->dirty = 1u;
            changed[changed_n++] = *it;
            accepted += 1u;
        } else {
            int same = it->resolution == r->resolution &&
                       (ev_present(&r->evidence) == 0 ||
                        backfill_ev_matches(it, r));
            if (same != 0) {
                idempotent += 1u;
            } else {
                conflicted += 1u;
                if (first_conflict.issuance_domain == 0u) {
                    first_conflict = r->op;
                }
            }
        }
    }
    if (accepted > 0u) {
        err = append_item_batch(h, LVMPS_RECOVERY_LEDGER_TYPE_BACKFILL, changed,
                                accepted, (uint32_t)LV_AT1_ATOMIC_REPLACE, &seq,
                                diag);
        if (err != LV_OK) {
            free(work);
            free(changed);
            memset(result, 0, sizeof(*result));
            result->struct_size = (uint32_t)sizeof(*result);
            return err;
        }
        if (h->items != NULL) {
            memcpy(h->items, work, (size_t)h->item_count * sizeof(*work));
        }
        if (seq > h->ledger_sequence) {
            h->ledger_sequence = seq;
        }
    }
    free(work);
    free(changed);
    result->accepted = accepted;
    result->idempotent = idempotent;
    result->conflicted = conflicted;
    result->first_conflict_op = first_conflict;
    if (conflicted > 0u) {
        result->flags |=
            (uint32_t)LV_RECOVERY_BACKFILL_FLAG_CONFLICT_ISOLATED;
        return lvmps_recovery_fail(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_VERSION_MISMATCH,
                                   LVMPS_RECOVERY_DETAIL_BACKFILL_CONFLICT,
                                   "recovery.backfill");
    }
    return LV_OK;
}

/* ---------------------------------------------------------- transfer */

static lv_err transfer_locked(lv_recovery *recovery,
                              const lv_recovery_transfer *request,
                              lv_recovery_transfer_result *result,
                              lv_diag *diag)
{
    lvmps_recovery_handle *h;
    uint32_t *targets = NULL;
    lvmps_recovery_item *batch = NULL;
    uint32_t target_n = 0u;
    uint32_t i;
    uint64_t handover_ref = UINT64_C(14695981039346656037);
    uint64_t seq = 0u;
    uint32_t remaining = 0u;
    lv_err err;

    if (recovery == NULL || request == NULL || result == NULL) {
        return rec_args(diag);
    }
    h = &recovery->h;
    if (result->struct_size != 0u &&
        result->struct_size != (uint32_t)sizeof(*result)) {
        return rec_args(diag);
    }
    memset(result, 0, sizeof(*result));
    result->struct_size = (uint32_t)sizeof(*result);
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        request->reserved2 != 0u || !lvmps_cell_id_valid(request->scope) ||
        request->old_responsible == NULL ||
        request->old_responsible[0] == '\0' ||
        strlen(request->old_responsible) > LVMPS_RECOVERY_ITEM_RESP_MAX ||
        request->new_responsible == NULL ||
        request->new_responsible[0] == '\0' ||
        strlen(request->new_responsible) > LVMPS_RECOVERY_ITEM_RESP_MAX ||
        (request->acceptance_ref != NULL &&
         strlen(request->acceptance_ref) > 256u) ||
        !ev_input_valid(&request->takeover_evidence) ||
        request->op_count > LVMPS_RECOVERY_PENDING_MAX ||
        (request->op_count > 0u && request->ops == NULL) ||
        (request->required_durability != (uint32_t)LV_AT1_ATOMIC_REPLACE &&
         request->required_durability != (uint32_t)LV_AT2_MULTI_FILE)) {
        return rec_args(diag);
    }
    if (h->ledger_torn != 0u) {
        return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                   LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_RECOVERY_DETAIL_PENDING,
                                   "recovery.transfer");
    }
    if (request->new_control_generation <= request->old_control_generation) {
        return lvmps_recovery_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_RECOVERY_DETAIL_HANDOVER,
                                   "recovery.transfer");
    }
    if (!((request->acceptance_ref != NULL &&
           request->acceptance_ref[0] != '\0') ||
          request->takeover_evidence.len > 0u)) {
        return lvmps_recovery_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_RECOVERY_DETAIL_HANDOVER_UNCONFIRMED,
                                   "recovery.transfer");
    }
    targets = (uint32_t *)calloc(REC_ITEM_CAP, sizeof(*targets));
    if (targets == NULL) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.transfer");
    }
    if (request->op_count > 0u) {
        for (i = 0u; i < request->op_count; ++i) {
            uint32_t j;
            int idx;
            for (j = 0u; j < i; ++j) {
                if (op_eq(request->ops[j], request->ops[i])) {
                    free(targets);
                    return rec_args(diag);
                }
            }
            idx = handle_find_item(h, request->ops[i]);
            if (idx < 0 || item_is_closed(&h->items[idx]) != 0 ||
                !cell_eq(h->items[idx].task, request->scope) ||
                h->items[idx].execution_generation !=
                    request->execution_generation) {
                free(targets);
                return lvmps_recovery_fail(
                    diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                    LVMPS_RECOVERY_DETAIL_HANDOVER_UNKNOWN_OP,
                    "recovery.transfer");
            }
            targets[target_n++] = (uint32_t)idx;
        }
    } else {
        for (i = 0u; i < h->item_count; ++i) {
            if (item_is_closed(&h->items[i]) != 0) {
                continue;
            }
            if (!cell_eq(h->items[i].task, request->scope) ||
                h->items[i].execution_generation !=
                    request->execution_generation) {
                continue;
            }
            targets[target_n++] = i;
        }
        if (target_n == 0u) {
            free(targets);
            return lvmps_recovery_fail(diag, LV_E_NOT_READY,
                                       LV_REASON_NOT_READY,
                                       LVMPS_RECOVERY_DETAIL_HANDOVER,
                                       "recovery.transfer");
        }
    }
    handover_ref = rec_fnvu(handover_ref, &request->scope,
                            sizeof(request->scope));
    handover_ref = rec_fnvu(handover_ref, &request->execution_generation,
                            sizeof(request->execution_generation));
    handover_ref = rec_fnvu(handover_ref, &request->old_control_generation,
                            sizeof(request->old_control_generation));
    handover_ref = rec_fnvu(handover_ref, &request->new_control_generation,
                            sizeof(request->new_control_generation));
    handover_ref = rec_fnvu(handover_ref, request->old_responsible,
                            strlen(request->old_responsible));
    handover_ref = rec_fnvu(handover_ref, request->new_responsible,
                            strlen(request->new_responsible));
    if (request->acceptance_ref != NULL) {
        handover_ref = rec_fnvu(handover_ref, request->acceptance_ref,
                                strlen(request->acceptance_ref));
    }
    handover_ref = rec_fnvu(handover_ref, &request->takeover_evidence.kind,
                            sizeof(request->takeover_evidence.kind));
    handover_ref = rec_fnvu(handover_ref, &request->takeover_evidence.version,
                            sizeof(request->takeover_evidence.version));
    handover_ref = rec_fnvu(handover_ref, &request->takeover_evidence.digest,
                            sizeof(request->takeover_evidence.digest));
    if (request->takeover_evidence.len > 0u) {
        handover_ref = rec_fnvu(handover_ref,
                                request->takeover_evidence.data,
                                request->takeover_evidence.len);
    }
    for (i = 0u; i < target_n; ++i) {
        handover_ref = rec_fnvu(handover_ref, &h->items[targets[i]].op,
                                sizeof(lv_op_id));
    }
    if (handover_ref == 0u) {
        handover_ref = 1u;
    }
    batch = (lvmps_recovery_item *)calloc(target_n == 0u ? 1u : target_n,
                                          sizeof(*batch));
    if (batch == NULL) {
        free(targets);
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.transfer");
    }
    for (i = 0u; i < target_n; ++i) {
        lvmps_recovery_item *it = &h->items[targets[i]];
        batch[i] = *it;
        (void)cpy_str(batch[i].responsible, sizeof(batch[i].responsible),
                      request->new_responsible);
        (void)cpy_str(batch[i].next_responsible,
                      sizeof(batch[i].next_responsible),
                      request->new_responsible);
        batch[i].handover_ref = handover_ref;
    }
    err = append_item_batch(h, LVMPS_RECOVERY_LEDGER_TYPE_TRANSFER, batch,
                            target_n, request->required_durability, &seq,
                            diag);
    if (err != LV_OK) {
        free(batch);
        free(targets);
        memset(result, 0, sizeof(*result));
        result->struct_size = (uint32_t)sizeof(*result);
        return err;
    }
    for (i = 0u; i < target_n; ++i) {
        h->items[targets[i]] = batch[i];
    }
    if (seq > h->ledger_sequence) {
        h->ledger_sequence = seq;
    }
    for (i = 0u; i < h->item_count; ++i) {
        uint32_t j;
        int is_target = 0;
        if (item_is_closed(&h->items[i]) != 0 ||
            !cell_eq(h->items[i].task, request->scope) ||
            h->items[i].execution_generation !=
                request->execution_generation) {
            continue;
        }
        for (j = 0u; j < target_n; ++j) {
            if (targets[j] == i) {
                is_target = 1;
                break;
            }
        }
        if (is_target == 0) {
            remaining += 1u;
        }
    }
    result->flags = (uint32_t)LV_RECOVERY_TRANSFER_FLAG_ACCEPTED |
                    (uint32_t)LV_RECOVERY_TRANSFER_FLAG_OLD_LOST_WRITE;
    result->transferred = target_n;
    result->remaining = remaining;
    result->handover_ref = handover_ref;
    result->ledger_sequence = seq;
    if (ev_present(&request->takeover_evidence) != 0) {
        uint32_t evk = 0u;
        uint32_t evv = 0u;
        uint64_t evd = 0u;
        ev_copy_into(&evk, &evv, &evd, h->handover_evidence,
                     &h->handover_evidence_len, sizeof(h->handover_evidence),
                     &request->takeover_evidence);
        memset(&result->evidence, 0, sizeof(result->evidence));
        result->evidence.kind = evk;
        result->evidence.version = evv;
        result->evidence.digest = evd;
        result->evidence.data = h->handover_evidence_len > 0u
                                    ? h->handover_evidence
                                    : NULL;
        result->evidence.len = h->handover_evidence_len;
    } else {
        uint64_t dg = lvmps_fnv1a64(request->acceptance_ref,
                                    strlen(request->acceptance_ref));
        memset(&result->evidence, 0, sizeof(result->evidence));
        result->evidence.kind = (uint32_t)LV_EVIDENCE_NONE;
        result->evidence.version = 1u;
        result->evidence.digest = dg;
    }
    free(batch);
    free(targets);
    return LV_OK;
}

/* ------------------------------------------------------------- list */

static lv_err list_pending_locked(lv_recovery *recovery, lv_pending_item *out,
                                  uint32_t cap, uint32_t *out_count,
                                  lv_diag *diag)
{
    lvmps_recovery_handle *h;
    uint32_t total;
    uint32_t i;
    uint32_t n;

    if (recovery == NULL || out_count == NULL) {
        return rec_args(diag);
    }
    h = &recovery->h;
    total = h->item_count;
    *out_count = total;
    if (out == NULL && cap > 0u) {
        return rec_args(diag);
    }
    if (cap == 0u || out == NULL) {
        if (total == 0u) {
            return LV_OK;
        }
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_PENDING,
                                   "recovery.list");
    }
    n = total < cap ? total : cap;
    if (n > 0u) {
        uint32_t *idx = (uint32_t *)malloc((size_t)total * sizeof(*idx));
        if (idx == NULL) {
            return lvmps_recovery_fail(diag, LV_E_ARENA_FULL,
                                       LV_REASON_CAPACITY,
                                       LVMPS_RECOVERY_DETAIL_PENDING,
                                       "recovery.list");
        }
        for (i = 0u; i < total; ++i) {
            idx[i] = i;
        }
        for (i = 1u; i < total; ++i) {
            uint32_t key = idx[i];
            uint32_t j = i;
            while (j > 0u &&
                   op_cmp(h->items[idx[j - 1u]].op,
                          h->items[key].op) > 0) {
                idx[j] = idx[j - 1u];
                j -= 1u;
            }
            idx[j] = key;
        }
        for (i = 0u; i < n; ++i) {
            item_to_public(&h->items[idx[i]], &out[i]);
        }
        free(idx);
    }
    if (cap < total) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_PENDING,
                                   "recovery.list");
    }
    return LV_OK;
}

static lv_err list_reconcile_locked(lv_recovery *recovery,
                                    lv_reconcile_finding *out, uint32_t cap,
                                    uint32_t *out_count, lv_diag *diag)
{
    lvmps_recovery_handle *h;
    uint32_t total;
    uint32_t i;
    uint32_t n;

    if (recovery == NULL || out_count == NULL) {
        return rec_args(diag);
    }
    h = &recovery->h;
    total = h->finding_count;
    *out_count = total;
    if (out == NULL && cap > 0u) {
        return rec_args(diag);
    }
    if (cap == 0u || out == NULL) {
        if (total == 0u) {
            return LV_OK;
        }
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_RECONCILE,
                                   "recovery.list");
    }
    n = total < cap ? total : cap;
    for (i = 0u; i < n; ++i) {
        finding_to_public(&h->findings[i], &out[i]);
    }
    if (cap < total) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_RECONCILE,
                                   "recovery.list");
    }
    return LV_OK;
}

/* ------------------------------------------------------- open / close */

static lv_err open_locked(const lv_recovery_config *cfg, lv_recovery **out,
                          lv_diag *diag)
{
    lv_recovery *r;
    lvmps_recovery_handle *h;
    lv_err err;

    if (cfg == NULL || out == NULL) {
        return rec_args(diag);
    }
    *out = NULL;
    if (cfg->struct_size != (uint32_t)sizeof(*cfg) || cfg->flags != 0u ||
        cfg->reserved != 0u || cfg->reserved2 != 0u || cfg->store == NULL ||
        cfg->store_handle == NULL || cfg->type_system == NULL ||
        (cfg->recovery_id != NULL &&
         strlen(cfg->recovery_id) > LVMPS_RECOVERY_RECOVERY_ID_MAX)) {
        return rec_args(diag);
    }
    if (cfg->store->api_version != LVMPS_STORE_API_VERSION ||
        cfg->store->struct_size < (uint32_t)sizeof(lv_store_ops) ||
        cfg->store->read_object == NULL ||
        cfg->store->get_type_snapshot == NULL ||
        cfg->store->list_bindings == NULL || cfg->store->cache_get == NULL ||
        cfg->store->append_log == NULL || cfg->store->scan_log == NULL) {
        return rec_args(diag);
    }
    if (cfg->type_system->api_version < 2u ||
        cfg->type_system->struct_size <
            (uint32_t)sizeof(lv_type_system_ops) ||
        cfg->type_system->import_snapshot == NULL ||
        cfg->type_system->export_snapshot == NULL ||
        cfg->type_system->verify_type_pin == NULL ||
        cfg->type_system->get_checker == NULL) {
        return rec_args(diag);
    }
    if (cfg->artifacts != NULL &&
        (cfg->artifacts->api_version != LVMPS_ARTIFACT_API_VERSION ||
         cfg->artifacts->struct_size < (uint32_t)sizeof(lv_artifact_ops) ||
         cfg->artifacts->verify_image_artifacts == NULL)) {
        return rec_args(diag);
    }
    r = (lv_recovery *)calloc(1, sizeof(*r));
    if (r == NULL) {
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.open");
    }
    h = &r->h;
    h->cfg = *cfg;
    if (cfg->recovery_id != NULL) {
        (void)snprintf(h->recovery_id, sizeof(h->recovery_id), "%s",
                       cfg->recovery_id);
    }
    if (h->recovery_id[0] != '\0') {
        h->writer_id = lvmps_fnv1a64(h->recovery_id, strlen(h->recovery_id));
        if (h->writer_id == 0u) {
            h->writer_id = LVMPS_RECOVERY_DEFAULT_WRITER_ID;
        }
    } else {
        h->writer_id = LVMPS_RECOVERY_DEFAULT_WRITER_ID;
    }
    if (pthread_mutex_init(&h->lock, NULL) != 0) {
        free(r);
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.open");
    }
    h->items = (lvmps_recovery_item *)calloc(REC_ITEM_CAP, sizeof(*h->items));
    h->findings = (lvmps_recovery_finding *)calloc(REC_FIND_CAP,
                                                   sizeof(*h->findings));
    if (h->items == NULL || h->findings == NULL) {
        free(h->items);
        free(h->findings);
        (void)pthread_mutex_destroy(&h->lock);
        free(r);
        return lvmps_recovery_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.open");
    }
    err = ledger_load(h, diag);
    if (err != LV_OK) {
        free(h->items);
        free(h->findings);
        (void)pthread_mutex_destroy(&h->lock);
        free(r);
        return err;
    }
    *out = r;
    return LV_OK;
}

static lv_err close_locked(lv_recovery *recovery, lv_diag *diag)
{
    lvmps_recovery_handle *h;
    if (recovery == NULL) {
        return rec_args(diag);
    }
    h = &recovery->h;
    free(h->items);
    h->items = NULL;
    free(h->findings);
    h->findings = NULL;
    (void)pthread_mutex_destroy(&h->lock);
    free(recovery);
    return LV_OK;
}

/* ------------------------------------------------------ ops wrappers */

static lv_err op_open(void *ctx, const lv_recovery_config *cfg,
                      lv_recovery **out, lv_diag *diag)
{
    (void)ctx;
    return open_locked(cfg, out, diag);
}

static lv_err op_close(lv_recovery *recovery, lv_diag *diag)
{
    return close_locked(recovery, diag);
}

static lv_err op_run(lv_recovery *recovery,
                     const lv_recovery_request *request,
                     lv_recovery_report *report, lv_diag *diag)
{
    lv_err err;
    if (recovery == NULL) {
        return rec_args(diag);
    }
    if (pthread_mutex_lock(&recovery->h.lock) != 0) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.run");
    }
    err = run_locked(recovery, request, report, diag);
    (void)pthread_mutex_unlock(&recovery->h.lock);
    return err;
}

static lv_err op_backfill(lv_recovery *recovery,
                          const lv_recovery_backfill *records, uint32_t count,
                          lv_recovery_backfill_result *result, lv_diag *diag)
{
    lv_err err;
    if (recovery == NULL) {
        return rec_args(diag);
    }
    if (pthread_mutex_lock(&recovery->h.lock) != 0) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.backfill");
    }
    err = backfill_locked(recovery, records, count, result, diag);
    (void)pthread_mutex_unlock(&recovery->h.lock);
    return err;
}

static lv_err op_transfer(lv_recovery *recovery,
                          const lv_recovery_transfer *request,
                          lv_recovery_transfer_result *result, lv_diag *diag)
{
    lv_err err;
    if (recovery == NULL) {
        return rec_args(diag);
    }
    if (pthread_mutex_lock(&recovery->h.lock) != 0) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.transfer");
    }
    err = transfer_locked(recovery, request, result, diag);
    (void)pthread_mutex_unlock(&recovery->h.lock);
    return err;
}

static lv_err op_list_pending(lv_recovery *recovery,
                              lv_pending_item *out, uint32_t cap,
                              uint32_t *out_count, lv_diag *diag)
{
    lv_err err;
    if (recovery == NULL) {
        return rec_args(diag);
    }
    if (pthread_mutex_lock(&recovery->h.lock) != 0) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.list");
    }
    err = list_pending_locked(recovery, out, cap, out_count, diag);
    (void)pthread_mutex_unlock(&recovery->h.lock);
    return err;
}

static lv_err op_list_reconcile(lv_recovery *recovery,
                                lv_reconcile_finding *out, uint32_t cap,
                                uint32_t *out_count, lv_diag *diag)
{
    lv_err err;
    if (recovery == NULL) {
        return rec_args(diag);
    }
    if (pthread_mutex_lock(&recovery->h.lock) != 0) {
        return lvmps_recovery_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_RECOVERY_DETAIL_ARGS,
                                   "recovery.list");
    }
    err = list_reconcile_locked(recovery, out, cap, out_count, diag);
    (void)pthread_mutex_unlock(&recovery->h.lock);
    return err;
}

static const lv_recovery_ops g_recovery_ops = {
    .api_version = LVMPS_RECOVERY_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_recovery_ops),
    .ctx = NULL,
    .open = op_open,
    .close = op_close,
    .run = op_run,
    .backfill = op_backfill,
    .transfer = op_transfer,
    .list_pending = op_list_pending,
    .list_reconcile = op_list_reconcile
};

const lv_recovery_ops *lvmps_recovery_ops_v1(void)
{
    return &g_recovery_ops;
}

lv_err lvmps_recovery_service_create(const lv_recovery_config *cfg,
                                     lv_recovery **out, lv_diag *diag)
{
    return open_locked(cfg, out, diag);
}
