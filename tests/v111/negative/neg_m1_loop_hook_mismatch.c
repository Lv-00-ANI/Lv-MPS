/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* Hook mask and exported hook symbols must match exactly: a CHECKER-hook
 * plugin without lvmps_checker_v1 and a BUSINESS plugin that silently exports
 * lvmps_checker_v1 are both rejected with LV_E_TYPE_MISMATCH before init. */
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
    lv_diag diag;
    lv_err e;

    ml_trace_init(&tr, "neg-hooks");
    ml_knobs_reset(&tr);
    if (ml_host_init(&h) != 0) {
        return fail("host init");
    }
    lvmps_diag_clear(&diag);
    e = ml_load(&h, "user_plugin_hookmismatch.so",
                "example.user.hookmismatch", &rec);
    if (e != LV_E_TYPE_MISMATCH || rec.state != LV_PLUGIN_FAILED ||
        ml_trace_count(&tr, "init") != 0) {
        return fail("declared hook without symbol not rejected cleanly");
    }
    e = ml_load(&h, "user_plugin_extra_checker.so",
                "example.user.extrachecker", &rec);
    if (e != LV_E_TYPE_MISMATCH || rec.state != LV_PLUGIN_FAILED ||
        ml_trace_count(&tr, "init") != 0) {
        return fail("extra hook symbol without mask bit not rejected cleanly");
    }
    if (ml_trace_count(&tr, "call") != 0) {
        return fail("rejected hook plugins were invoked");
    }

    (void)lvmps_meta_loader_service_fini(h.meta);
    h.meta = NULL;
    ml_host_fini(&h, 0);
    ml_trace_done(&tr);
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}
