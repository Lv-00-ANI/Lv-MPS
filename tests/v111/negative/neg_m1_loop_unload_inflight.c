/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* Unloading a user plugin while a governed target call is in flight is
 * refused with LV_E_DRAINING: the record stays ACTIVE, the in-flight call
 * completes under the gate and settles, and only after it settles does an
 * unload succeed. The refused unload had zero effect (no fini early, no
 * half-unloaded state). */
#include "unit/m1_loop_common.h"

typedef struct neg_inflight_arg {
    ml_host *h;
    uint64_t load_id;
    lv_cell_id task;
    lv_err err;
    lv_finish_report rep;
} neg_inflight_arg;

static void *neg_inflight_worker(void *p)
{
    neg_inflight_arg *a = (neg_inflight_arg *)p;

    a->err = ml_invoke(a->h, a->load_id, a->task, &a->rep);
    return NULL;
}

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
    lv_cell_id task;
    pthread_t th;
    neg_inflight_arg arg;
    lv_diag diag;
    struct timespec pause;
    lv_err e;

    ml_trace_init(&tr, "neg-inflight");
    ml_knobs_reset(&tr);
    if (ml_host_init(&h) != 0) {
        return fail("host init");
    }
    lvmps_diag_clear(&diag);
    e = ml_load(&h, "user_plugin_demo.so", "example.user.demo", &rec);
    if (e != LV_OK || ml_make_task(&h, &task) != LV_OK) {
        return fail("setup plugin/task");
    }
    (void)setenv("LVMPS_DEMO_CALL_SLEEP_MS", "300", 1);
    memset(&arg, 0, sizeof(arg));
    arg.h = &h;
    arg.load_id = rec.load_id;
    arg.task = task;
    if (pthread_create(&th, NULL, neg_inflight_worker, &arg) != 0) {
        return fail("worker start");
    }
    pause.tv_sec = 0;
    pause.tv_nsec = 80L * 1000000L;
    (void)nanosleep(&pause, NULL);
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    if (e != LV_E_DRAINING) {
        return fail("unload during in-flight call was not refused");
    }
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    if (h.ops->get_user(h.ops->ctx, rec.load_id, &got, &diag) != LV_OK ||
        got.state != LV_PLUGIN_ACTIVE || ml_trace_count(&tr, "fini") != 0) {
        return fail("refused unload changed plugin state");
    }
    if (pthread_join(th, NULL) != 0) {
        return fail("worker join");
    }
    (void)unsetenv("LVMPS_DEMO_CALL_SLEEP_MS");
    if (arg.err != LV_OK || arg.rep.outcome != (uint32_t)LV_FINISH_PERFORMED ||
        ml_trace_count(&tr, "call") != 1 ||
        ml_trace_count(&tr, "fini") != 0) {
        return fail("in-flight call did not settle cleanly");
    }
    e = h.ops->unload_user(h.ops->ctx, rec.load_id, &diag);
    if (e != LV_OK || ml_trace_count(&tr, "fini") != 1) {
        return fail("unload after settlement failed");
    }
    (void)lvmps_meta_loader_service_fini(h.meta);
    h.meta = NULL;
    ml_host_fini(&h, 0);
    ml_trace_done(&tr);
    (void)printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
    return 1;
}
