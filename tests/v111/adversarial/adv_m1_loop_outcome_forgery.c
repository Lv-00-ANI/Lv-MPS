/* M1.D adversarial: target-callback outcome/authorization forgery.
 *
 * Preconditions: a real meta loader + gate + a governed C user plugin.
 * Invariants tested (no counterexample found -> exit 0):
 *   - explicit outcomes NONE/invalid/UNKNOWN and call errors never become
 *     PERFORMED; UNKNOWN outcomes append UNKNOWN-phase fault facts and release
 *     the in-flight reservation without reporting completion;
 *   - a ticket that does not match the request (null, zero, or a tampered
 *     admitted ticket) never reaches plugin code; the attempt is recorded as a
 *     BYPASS fault and fails closed;
 *   - a stale callback context (obtained before unload) cannot reach a plugin
 *     after unload or after the record slot is reused by a new load.
 */
#include "unit/m1_loop_common.h"

static int g_fail = 0;
static int g_checks = 0;

#define ACHECK(cond, ...) \
    do { \
        g_checks += 1; \
        if (!(cond)) { \
            g_fail += 1; \
            (void)fprintf(stderr, "ADV FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__); \
            (void)fprintf(stderr, "\n"); \
        } \
    } while (0)

static lv_err build_request(ml_host *h, lv_cell_id task, lv_handle *out_target,
                            lv_gate_request *out_req)
{
    lv_handle_spec hspec;
    lv_mono_time now;
    lv_err e;

    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = task;
    hspec.type = ML_TAG;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    e = lvmps_handle_issue(h->handles, &hspec, out_target);
    if (e != LV_OK) {
        return e;
    }
    memset(out_req, 0, sizeof(*out_req));
    e = lvmps_gate_op_id(h->gate, &out_req->op);
    if (e != LV_OK) {
        return e;
    }
    e = lvmps_clock_mono(&now);
    if (e != LV_OK) {
        return e;
    }
    out_req->actor = task;
    out_req->target = *out_target;
    out_req->target_type = ML_TAG;
    out_req->mode = (uint32_t)LV_MODE_RESTRICTED;
    out_req->effect_kind = (uint32_t)LV_EFFECT_NONE;
    out_req->deadline.ns = now.ns + 60000000000ull;
    out_req->deadline.boot_generation = now.boot_generation;
    out_req->versions.view_epoch = 1u;
    out_req->versions.service_gen = 1u;
    out_req->versions.binding_gen = 1u;
    out_req->versions.task_gen = 1u;
    out_req->versions.type_version = 1u;
    out_req->versions.auth_version = 1u;
    out_req->versions.constraint_version = 1u;
    return LV_OK;
}

int main(void)
{
    ml_host h;
    ml_trace tr;
    lv_user_plugin_record rec;
    lv_user_plugin_record rec2;
    lv_cell_id task;
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_handle target;
    lv_gate_request req;
    lv_finish_report rep;
    lv_ticket ticket;
    lv_ticket tampered;
    lv_fault_record fr;
    lv_diag diag;
    lv_gate_stats st;
    uint32_t f_before;
    int calls_before;
    int i;
    lv_err e;

    ml_trace_init(&tr, "adv-outcome");
    ml_knobs_reset(&tr);
    if (ml_host_init(&h) != 0) {
        return 2;
    }
    lvmps_diag_clear(&diag);
    e = ml_load(&h, "user_plugin_demo.so", "example.user.demo", &rec);
    ACHECK(e == LV_OK, "load demo: %s", lvmps_err_name(e));
    if (e != LV_OK) {
        ml_host_fini(&h, 0);
        return 2;
    }
    ACHECK(ml_make_task(&h, &task) == LV_OK, "task");

    /* --- explicit outcomes never collapse to PERFORMED ------------------- */
    {
        const char *kinds[4] = {"none", "invalid", "unknown", "error"};
        for (i = 0; i < 4; ++i) {
            int calls;
            f_before = ml_fault_count(&h);
            calls = ml_trace_count(&tr, "call");
            if (strcmp(kinds[i], "error") == 0) {
                (void)setenv("LVMPS_DEMO_CALL_STATUS", "error", 1);
                (void)unsetenv("LVMPS_DEMO_CALL_OUTCOME");
            } else {
                (void)unsetenv("LVMPS_DEMO_CALL_STATUS");
                (void)setenv("LVMPS_DEMO_CALL_OUTCOME", kinds[i], 1);
            }
            e = ml_invoke(&h, rec.load_id, task, &rep);
            ml_fault_last(&h, &fr);
            ACHECK(rep.outcome == (uint32_t)LV_FINISH_UNKNOWN &&
                  rep.outcome != (uint32_t)LV_FINISH_PERFORMED &&
                  rep.outcome != (uint32_t)LV_FINISH_PARTIAL &&
                  ml_trace_count(&tr, "call") == calls + 1 &&
                  ml_fault_count(&h) == f_before + 1u &&
                  fr.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                  "outcome %s: e=%s outcome=%u faults=%u->%u phase=%u",
                  kinds[i], lvmps_err_name(e), rep.outcome, f_before,
                  ml_fault_count(&h), fr.phase);
            if (strcmp(kinds[i], "error") == 0) {
                ACHECK(e == LV_E_INTERNAL &&
                      rep.target_status == LV_E_INTERNAL,
                      "error outcome maps non-OK status: e=%s status=%s",
                      lvmps_err_name(e), lvmps_err_name(rep.target_status));
            } else {
                ACHECK(e == LV_OK, "outcome %s settles: e=%s", kinds[i],
                      lvmps_err_name(e));
            }
            memset(&st, 0, sizeof(st));
            (void)lvmps_gate_stats(h.gate, &st);
            ACHECK(st.in_flight == 0u && st.reserved_units == 0u,
                  "reservation released after %s: in_flight=%llu",
                  kinds[i], (unsigned long long)st.in_flight);
        }
        ml_knobs_reset(&tr);
    }

    /* --- ticket/request binding: bypass and tampered admitted ticket ----- */
    e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
    ACHECK(e == LV_OK && fn != NULL && ctx != NULL, "get_target");
    e = build_request(&h, task, &target, &req);
    ACHECK(e == LV_OK, "build request");
    calls_before = ml_trace_count(&tr, "call");

    /* tampered admitted ticket: valid admission, mutated ticket cell. */
    memset(&ticket, 0, sizeof(ticket));
    e = lvmps_gate_admit(h.gate, &req, &ticket, &diag);
    ACHECK(e == LV_OK && ticket.ticket_id != 0u, "admit for tamper test: %s",
          lvmps_err_name(e));
    tampered = ticket;
    tampered.cell.instance += 1u;
    f_before = ml_fault_count(&h);
    memset(&rep, 0, sizeof(rep));
    e = fn(ctx, &tampered, &req, &rep);
    ml_fault_last(&h, &fr);
    ACHECK(e == LV_E_OUT_OF_SCOPE &&
          rep.outcome == (uint32_t)LV_FINISH_UNKNOWN &&
          ml_trace_count(&tr, "call") == calls_before &&
          ml_fault_count(&h) == f_before + 1u &&
          fr.phase == (uint32_t)LV_FAULT_PHASE_BYPASS,
          "tampered ticket bypass: e=%s calls=%d phase=%u",
          lvmps_err_name(e), ml_trace_count(&tr, "call"), fr.phase);
    /* The original admitted ticket can still be settled without the target. */
    {
        lv_finish_report settle;
        memset(&settle, 0, sizeof(settle));
        settle.outcome = (uint32_t)LV_FINISH_NOT_PERFORMED;
        settle.target_status = LV_OK;
        lvmps_diag_clear(&diag);
        e = lvmps_gate_finish(h.gate, &ticket, &settle, &diag);
        ACHECK(e == LV_OK, "settle admitted ticket without target: %s",
              lvmps_err_name(e));
    }
    /* Null ticket with a valid request: bypass, no call. */
    f_before = ml_fault_count(&h);
    memset(&rep, 0, sizeof(rep));
    e = fn(ctx, NULL, &req, &rep);
    ACHECK(e == LV_E_OUT_OF_SCOPE &&
          ml_trace_count(&tr, "call") == calls_before &&
          ml_fault_count(&h) == f_before + 1u,
          "null ticket bypass: e=%s calls=%d", lvmps_err_name(e),
          ml_trace_count(&tr, "call"));

    /* --- stale callback context across unload and slot reuse ------------- */
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    ACHECK(e == LV_OK, "unload old plugin: %s", lvmps_err_name(e));
    calls_before = ml_trace_count(&tr, "call");
    memset(&rep, 0, sizeof(rep));
    e = fn(ctx, &ticket, &req, &rep);
    ACHECK(e == LV_E_STALE_HANDLE &&
          rep.outcome == (uint32_t)LV_FINISH_UNKNOWN &&
          ml_trace_count(&tr, "call") == calls_before,
          "stale ctx after unload fails closed: e=%s calls=%d",
          lvmps_err_name(e), ml_trace_count(&tr, "call"));

    e = ml_load(&h, "user_plugin_demo.so", "example.user.demo", &rec2);
    ACHECK(e == LV_OK && rec2.load_id != rec.load_id,
          "reload into same slot: e=%s", lvmps_err_name(e));
    if (e == LV_OK) {
        /* An old callback context must not reach the new plugin even when
         * the gate admits a matching ticket for the new request. Record slots
         * are retained (not reused), so the stale context resolves to its
         * retained UNLOADED record; the callback also binds ctx->load_id, so
         * a future slot-reclaiming implementation would still fail closed. */
        lv_handle target2;
        lv_gate_request req2;
        lv_ticket ticket2;
        lv_finish_report settle2;
        int calls2 = ml_trace_count(&tr, "call");
        ACHECK(build_request(&h, task, &target2, &req2) == LV_OK,
              "second request");
        memset(&ticket2, 0, sizeof(ticket2));
        e = lvmps_gate_admit(h.gate, &req2, &ticket2, &diag);
        ACHECK(e == LV_OK, "admit second request: %s", lvmps_err_name(e));
        memset(&rep, 0, sizeof(rep));
        e = fn(ctx, &ticket2, &req2, &rep);
        ACHECK(e == LV_E_STALE_HANDLE &&
              rep.outcome == (uint32_t)LV_FINISH_UNKNOWN &&
              ml_trace_count(&tr, "call") == calls2,
              "old ctx cannot reach the new plugin: e=%s calls=%d->%d",
              lvmps_err_name(e), calls2, ml_trace_count(&tr, "call"));
        memset(&settle2, 0, sizeof(settle2));
        settle2.outcome = (uint32_t)LV_FINISH_NOT_PERFORMED;
        settle2.target_status = LV_OK;
        lvmps_diag_clear(&diag);
        ACHECK(lvmps_gate_finish(h.gate, &ticket2, &settle2, &diag) == LV_OK,
              "settle second ticket: %s", lvmps_err_name(e));
        /* The new plugin itself is still reachable through its own target. */
        e = ml_invoke(&h, rec2.load_id, task, &rep);
        ACHECK(e == LV_OK &&
              rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
              ml_trace_count(&tr, "call") == calls2 + 1,
              "new plugin governed call: e=%s calls=%d", lvmps_err_name(e),
              ml_trace_count(&tr, "call"));
        (void)h.ops->unload_user(h.ops->ctx, rec2.load_id, &diag);
    }

    (void)lvmps_meta_loader_service_fini(h.meta);
    h.meta = NULL;
    ml_host_fini(&h, 0);
    ml_trace_done(&tr);
    (void)printf("adv_m1_loop_outcome_forgery: checks=%d failed=%d\n", g_checks,
                 g_fail);
    return g_fail == 0 ? 0 : 1;
}
