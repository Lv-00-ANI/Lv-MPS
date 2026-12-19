/* M1.D adversarial: concurrent user-plugin lifecycle and spoofed hook ids.
 *
 * Invariants tested (no counterexample found -> exit 0):
 *   - spoofed plugins (kernel-looking id, missing/extra hook symbols, bad ABI)
 *     never become ACTIVE, never run init and never expose a target;
 *   - with 4 concurrent threads repeatedly loading, invoking and unloading the
 *     same user plugin id, at most one load succeeds at a time (duplicates are
 *     rejected), every successful load is initialised and finalised exactly
 *     once, every governed call executes once, and no unload is lost;
 *   - after all threads finish, no user plugin remains active (service fini
 *     succeeds) and no fault was recorded for the allowed operations.
 */
#include "unit/m1_loop_common.h"

#define ADV_THREADS 4u
#define ADV_TARGET_PER_THREAD 5u
#define ADV_MAX_ATTEMPTS 500u

typedef struct adv_worker_arg {
    ml_host *h;
    lv_cell_id task;
    uint32_t successes;
    uint32_t errors;
    uint32_t attempts;
} adv_worker_arg;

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

static void adv_sleep_ms(long ms)
{
    struct timespec ts;

    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    (void)nanosleep(&ts, NULL);
}

static void *adv_worker(void *p)
{
    adv_worker_arg *a = (adv_worker_arg *)p;

    while (a->attempts < ADV_MAX_ATTEMPTS &&
           a->successes < ADV_TARGET_PER_THREAD) {
        lv_user_plugin_record rec;
        lv_finish_report rep;
        lv_err e;
        int unloaded = 0;
        uint32_t k;

        a->attempts += 1u;
        e = ml_load(a->h, "user_plugin_demo.so", "example.user.demo", &rec);
        if (e == LV_E_TYPE_MISMATCH) {
            adv_sleep_ms(2);
            continue;
        }
        if (e != LV_OK) {
            a->errors += 1u;
            adv_sleep_ms(2);
            continue;
        }
        e = ml_invoke(a->h, rec.load_id, a->task, &rep);
        if (e != LV_OK || rep.outcome != (uint32_t)LV_FINISH_PERFORMED) {
            a->errors += 1u;
        }
        for (k = 0u; k < 200u; ++k) {
            e = a->h->ops->unload_user(a->h->ops->ctx, rec.load_id, NULL);
            if (e == LV_OK) {
                unloaded = 1;
                break;
            }
            if (e != LV_E_DRAINING) {
                break;
            }
            adv_sleep_ms(1);
        }
        if (unloaded) {
            a->successes += 1u;
        } else {
            a->errors += 1u;
        }
    }
    return NULL;
}

int main(void)
{
    ml_host h;
    ml_trace tr;
    lv_cell_id task;
    pthread_t threads[ADV_THREADS];
    adv_worker_arg args[ADV_THREADS];
    uint32_t total_success = 0u;
    uint32_t total_errors = 0u;
    uint32_t total_attempts = 0u;
    uint32_t i;
    lv_err e;
    uint32_t count = 0u;

    ml_trace_init(&tr, "adv-conc");
    ml_knobs_reset(&tr);
    if (ml_host_init(&h) != 0) {
        return 2;
    }
    ACHECK(ml_make_task(&h, &task) == LV_OK, "task");

    /* --- spoofed plugins are rejected before init and expose nothing ----- */
    {
        const char *files[4] = {"user_plugin_kernel_claim.so",
                                "user_plugin_hookmismatch.so",
                                "user_plugin_extra_checker.so",
                                "user_plugin_badabi.so"};
        const char *ids[4] = {"kplug.privileged", "example.user.hookmismatch",
                              "example.user.extrachecker",
                              "example.user.badabi"};
        for (i = 0u; i < 4u; ++i) {
            lv_user_plugin_record rec;
            lv_gate_target_fn fn = NULL;
            void *ctx = NULL;
            lv_diag diag;
            e = ml_load(&h, files[i], ids[i], &rec);
            ACHECK(e == LV_E_TYPE_MISMATCH &&
                  rec.state == LV_PLUGIN_FAILED &&
                  ml_trace_count(&tr, "init") == 0,
                  "spoof %s rejected before init: e=%s state=%u",
                  files[i], lvmps_err_name(e), rec.state);
            lvmps_diag_clear(&diag);
            e = h.ops->get_target(h.ops->ctx, rec.load_id, &fn, &ctx, &diag);
            ACHECK(e != LV_OK && fn == NULL,
                  "spoof %s has no target: %s", files[i], lvmps_err_name(e));
        }
    }

    /* --- concurrent load/invoke/unload of the same id -------------------- */
    memset(args, 0, sizeof(args));
    for (i = 0u; i < ADV_THREADS; ++i) {
        args[i].h = &h;
        args[i].task = task;
        if (pthread_create(&threads[i], NULL, adv_worker, &args[i]) != 0) {
            ACHECK(0, "thread %u create failed", i);
            return 2;
        }
    }
    for (i = 0u; i < ADV_THREADS; ++i) {
        (void)pthread_join(threads[i], NULL);
        total_success += args[i].successes;
        total_errors += args[i].errors;
        total_attempts += args[i].attempts;
    }
    ACHECK(total_success == ADV_THREADS * ADV_TARGET_PER_THREAD,
          "all target load/invoke/unload cycles completed: %u/%u (attempts=%u errors=%u)",
          total_success, ADV_THREADS * ADV_TARGET_PER_THREAD, total_attempts,
          total_errors);
    ACHECK(total_errors == 0u, "no lifecycle errors: %u (attempts=%u)",
          total_errors, total_attempts);
    ACHECK(ml_trace_count(&tr, "init") == (int)total_success,
          "init once per successful load: init=%d success=%u",
          ml_trace_count(&tr, "init"), total_success);
    ACHECK(ml_trace_count(&tr, "fini") == (int)total_success,
          "fini once per successful unload: fini=%d success=%u",
          ml_trace_count(&tr, "fini"), total_success);
    ACHECK(ml_trace_count(&tr, "call") == (int)total_success,
          "one governed call per cycle: calls=%d success=%u",
          ml_trace_count(&tr, "call"), total_success);
    ACHECK(ml_fault_count(&h) == 0u,
          "no fault for allowed operations: faults=%u", ml_fault_count(&h));
    e = h.ops->count_user(h.ops->ctx, &count, NULL);
    ACHECK(e == LV_OK && count >= total_success && count <= 128u,
          "record count bounded: e=%s count=%u", lvmps_err_name(e), count);
    e = lvmps_meta_loader_service_fini(h.meta);
    ACHECK(e == LV_OK, "no active plugin remains: fini=%s", lvmps_err_name(e));
    h.meta = NULL;
    ml_host_fini(&h, 0);
    ml_trace_done(&tr);
    (void)printf("adv_m1_loop_concurrent_lifecycle: checks=%d failed=%d "
                 "success=%u attempts=%u\n",
                 g_checks, g_fail, total_success, total_attempts);
    return g_fail == 0 ? 0 : 1;
}
