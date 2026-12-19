/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* C direct user plugins that violate the user ABI are rejected before init:
 * incompatible API version, BUSINESS hook without call entry, wrong expected
 * id and wrong expected version all fail with LV_E_TYPE_MISMATCH, the old
 * record is FAILED (never ACTIVE), init is never invoked and no target is
 * exposed. */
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
    lv_user_plugin_record got;
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_diag diag;
    lv_err e;

    ml_trace_init(&tr, "neg-abi");
    ml_knobs_reset(&tr);
    if (ml_host_init(&h) != 0) {
        return fail("host init");
    }
    lvmps_diag_clear(&diag);

    e = ml_load(&h, "user_plugin_badabi.so", "example.user.badabi", &rec);
    if (e != LV_E_TYPE_MISMATCH || rec.state != LV_PLUGIN_FAILED ||
        rec.load_id == 0u || ml_trace_count(&tr, "init") != 0) {
        return fail("bad ABI was not rejected cleanly");
    }
    e = ml_load(&h, "user_plugin_nocall.so", "example.user.nocall", &rec);
    if (e != LV_E_TYPE_MISMATCH || rec.state != LV_PLUGIN_FAILED ||
        rec.load_id == 0u || ml_trace_count(&tr, "init") != 0) {
        return fail("BUSINESS without call was not rejected cleanly");
    }
    e = ml_load(&h, "user_plugin_demo.so", "example.user.other", &rec);
    if (e != LV_E_TYPE_MISMATCH || rec.state != LV_PLUGIN_FAILED ||
        ml_trace_count(&tr, "init") != 0) {
        return fail("wrong expected id was not rejected cleanly");
    }
    e = ml_load_ver(&h, "user_plugin_demo.so", "example.user.demo", 2u,
                    &rec);
    if (e != LV_E_TYPE_MISMATCH || ml_trace_count(&tr, "init") != 0) {
        return fail("wrong expected version was not rejected cleanly");
    }
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    e = h.ops->get_user(h.ops->ctx, rec.load_id, &got, &diag);
    if (e != LV_OK || got.state != LV_PLUGIN_FAILED) {
        return fail("failed record kept as FAILED (no half-active plugin)");
    }
    e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
    if (e == LV_OK || fn != NULL || ctx != NULL) {
        return fail("failed record exposed a target");
    }
    if (ml_trace_count(&tr, "call") != 0) {
        return fail("rejected plugin was invoked");
    }

    (void)lvmps_meta_loader_service_fini(h.meta);
    h.meta = NULL;
    ml_host_fini(&h, 0);
    ml_trace_done(&tr);
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}
