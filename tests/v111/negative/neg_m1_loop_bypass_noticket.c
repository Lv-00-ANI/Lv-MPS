/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Invoking the loaded user plugin target callback without an admission ticket
 * (a bypass attempt) is rejected before any plugin code runs: the callback
 * fails closed with LV_E_OUT_OF_SCOPE, the report is UNKNOWN (never
 * PERFORMED), the plugin call count stays zero and a BYPASS fault fact is
 * recorded. */
#include "unit/m1_loop_common.h"

static int fail(const char *msg)
{
    (void)fprintf(stderr, "FAIL: %s\n", msg);
    return 2;
}

int main(void)
{
    ml_host h;
    ml_trace tr;
    lv_user_plugin_record rec;
    lv_cell_id task;
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_handle target;
    lv_handle_spec hspec;
    lv_gate_request req;
    lv_finish_report rep;
    lv_fault_record fr;
    lv_mono_time now;
    lv_diag diag;
    lv_err e;
    uint32_t f_before;

    ml_trace_init(&tr, "neg-bypass");
    ml_knobs_reset(&tr);
    if (ml_host_init(&h) != 0) {
        return fail("host init");
    }
    lvmps_diag_clear(&diag);
    e = ml_load(&h, "user_plugin_demo.so", "example.user.demo", &rec);
    if (e != LV_OK || ml_trace_count(&tr, "init") != 1) {
        return fail("load demo");
    }
    if (ml_make_task(&h, &task) != LV_OK) {
        return fail("task");
    }
    e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
    if (e != LV_OK || fn == NULL || ctx == NULL) {
        return fail("get_target");
    }
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = task;
    hspec.type = ML_TAG;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    if (lvmps_handle_issue(h.handles, &hspec, &target) != LV_OK) {
        return fail("issue target");
    }
    memset(&req, 0, sizeof(req));
    if (lvmps_gate_op_id(h.gate, &req.op) != LV_OK ||
        lvmps_clock_mono(&now) != LV_OK) {
        return fail("setup request op");
    }
    req.actor = task;
    req.target = target;
    req.target_type = ML_TAG;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.effect_kind = (uint32_t)LV_EFFECT_NONE;
    req.deadline.ns = now.ns + 60000000000ull;
    req.deadline.boot_generation = now.boot_generation;

    f_before = ml_fault_count(&h);
    memset(&rep, 0, sizeof(rep));
    e = fn(ctx, NULL, &req, &rep);
    ml_fault_last(&h, &fr);
    if (e != LV_E_OUT_OF_SCOPE ||
        rep.outcome != (uint32_t)LV_FINISH_UNKNOWN ||
        rep.target_status != LV_E_OUT_OF_SCOPE ||
        ml_trace_count(&tr, "call") != 0 ||
        ml_fault_count(&h) != f_before + 1u ||
        fr.phase != (uint32_t)LV_FAULT_PHASE_BYPASS ||
        fr.actual_disposition != (uint32_t)LV_FAULT_DISPOSITION_TERMINATE) {
        return fail("bypass without ticket not rejected fail-closed");
    }

    (void)h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    (void)lvmps_meta_loader_service_fini(h.meta);
    h.meta = NULL;
    ml_host_fini(&h, 0);
    ml_trace_done(&tr);
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}
