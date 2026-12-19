/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* A user plugin that claims a kernel-material-looking identity in the
 * reserved kplug.* namespace is rejected with LV_E_TYPE_MISMATCH before init:
 * a name confers no kernel role or authority, and the user loader never treats
 * it as kernel material. */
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
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_diag diag;
    lv_err e;

    ml_trace_init(&tr, "neg-kernel-id");
    ml_knobs_reset(&tr);
    if (ml_host_init(&h) != 0) {
        return fail("host init");
    }
    lvmps_diag_clear(&diag);
    e = ml_load(&h, "user_plugin_kernel_claim.so", "kplug.privileged", &rec);
    if (e != LV_E_TYPE_MISMATCH || rec.state != LV_PLUGIN_FAILED ||
        rec.load_id == 0u || ml_trace_count(&tr, "init") != 0 ||
        ml_trace_count(&tr, "call") != 0) {
        return fail("kernel-namespace claim was not rejected cleanly");
    }
    e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
    if (e == LV_OK || fn != NULL) {
        return fail("kernel-claiming user record exposed a target");
    }
    /* It also cannot borrow a kernel id via expected_id on a real demo. */
    e = ml_load(&h, "user_plugin_demo.so", "kplug.privileged", &rec);
    if (e != LV_E_TYPE_MISMATCH || ml_trace_count(&tr, "init") != 0) {
        return fail("expected kernel id not rejected");
    }

    (void)lvmps_meta_loader_service_fini(h.meta);
    h.meta = NULL;
    ml_host_fini(&h, 0);
    ml_trace_done(&tr);
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}
