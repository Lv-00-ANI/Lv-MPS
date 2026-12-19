/* lv-MPS v1.11 example: C direct business user plugin (M1).
 *
 * A real user plugin using only the public user ABI (lvmps/plugin/plugin.h);
 * no translation bridge and no exemption: the meta loader loads it under a
 * kernel plugin plugin, and every governed effect still passes the invocation
 * gate under the task's type/constraint/authorization bindings. Loading this
 * plugin grants no authority. The plugin receives no mechanism table, no kernel
 * pointers and no kernel addresses; its governed call entry (desc.call) is
 * reached only through the gate target callback obtained from
 * lv_meta_loader_ops.get_target().
 *
 * Behaviour: each governed call counts one execution and reports the explicit
 * outcome LV_USER_OUTCOME_PERFORMED. If the caller supplies an output buffer
 * (call->out.cap > 0) it writes "ok:<count>\n"; a short buffer returns
 * LV_E_ARENA_FULL with out.len = required and outcome NOT_PERFORMED (never a
 * partial success). The M1 gate adapter passes empty args/out slices.
 *
 * Demonstration/test knobs (environment variables; they never confer trust,
 * authority or isolation and are not part of the plugin ABI):
 *   LVMPS_DEMO_TRACE=<path>          append "init"/"fini"/"call" trace lines
 *   LVMPS_DEMO_INIT_FAIL=1           init fails after allocating state (fini
 *                                    is still invoked by the loader)
 *   LVMPS_DEMO_FINI_FAIL=1           fini fails without freeing state so the
 *                                    loader's retry can succeed
 *   LVMPS_DEMO_CALL_OUTCOME=<kind>   performed (default) | not_performed |
 *                                    partial | unknown | none | invalid
 *   LVMPS_DEMO_CALL_STATUS=error     call returns LV_E_INTERNAL with an
 *                                    explicit UNKNOWN outcome
 *   LVMPS_DEMO_CALL_SLEEP_MS=<n>     delay inside the call (in-flight unload
 *                                    tests)
 *
 * Build: -fPIC -shared -Iinclude (no host library linked). ASCII-only.
 */
#define _POSIX_C_SOURCE 200809L

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/plugin/plugin.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t demo_fnv1a64(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 0xcbf29ce484222325ull;
    size_t i;

    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static void demo_trace(const char *fmt, ...)
{
    const char *path = getenv("LVMPS_DEMO_TRACE");
    char buf[256];
    va_list ap;
    FILE *f;

    if (path == NULL || path[0] == '\0') {
        return;
    }
    va_start(ap, fmt);
    (void)vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    f = fopen(path, "a");
    if (f != NULL) {
        (void)fprintf(f, "%s\n", buf);
        (void)fclose(f);
    }
}

typedef struct demo_state {
    uint32_t calls;
} demo_state;

static lv_err demo_init(const lv_user_plugin_env *env, void **instance_state)
{
    demo_state *st;

    demo_trace("init");
    if (env == NULL || instance_state == NULL ||
        env->api_version != LVMPS_USER_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(lv_user_plugin_env) ||
        !lvmps_cell_id_valid(env->cell) || env->arena == NULL ||
        env->plugin_id == NULL || env->plugin_id[0] == '\0' ||
        env->plugin_id_hash !=
            demo_fnv1a64(env->plugin_id, strlen(env->plugin_id)) ||
        env->plugin_version == 0u) {
        demo_trace("init-bad-env");
        return LV_E_TYPE_MISMATCH;
    }
    st = (demo_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    *instance_state = st;
    if (getenv("LVMPS_DEMO_INIT_FAIL") != NULL) {
        demo_trace("init-fail");
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static lv_err demo_fini(void *instance_state)
{
    demo_trace("fini");
    if (instance_state == NULL) {
        return LV_OK;
    }
    if (getenv("LVMPS_DEMO_FINI_FAIL") != NULL) {
        /* Do not free: the loader keeps the instance state for a retry. */
        demo_trace("fini-fail");
        return LV_E_INTERNAL;
    }
    free(instance_state);
    return LV_OK;
}

static lv_err demo_call(void *instance_state, const lv_user_call *call,
                        lv_user_call_result *out)
{
    demo_state *st = (demo_state *)instance_state;
    const char *sleep_s;
    const char *outcome_s;
    const char *status_s;
    char msg[32];
    size_t need;

    if (call == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    demo_trace("call");
    if (st != NULL) {
        st->calls += 1u;
    }

    sleep_s = getenv("LVMPS_DEMO_CALL_SLEEP_MS");
    if (sleep_s != NULL && sleep_s[0] != '\0') {
        long ms = strtol(sleep_s, NULL, 10);
        if (ms > 0) {
            struct timespec ts;
            ts.tv_sec = (time_t)(ms / 1000);
            ts.tv_nsec = (long)(ms % 1000) * 1000000L;
            while (nanosleep(&ts, &ts) != 0) {
                /* retry remaining time on EINTR */
            }
        }
    }

    status_s = getenv("LVMPS_DEMO_CALL_STATUS");
    if (status_s != NULL && strcmp(status_s, "error") == 0) {
        demo_trace("call-fail");
        out->outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
        out->status = LV_E_INTERNAL;
        out->reason = (uint32_t)LV_REASON_INTERNAL;
        return LV_E_INTERNAL;
    }

    outcome_s = getenv("LVMPS_DEMO_CALL_OUTCOME");
    if (outcome_s == NULL || strcmp(outcome_s, "performed") == 0) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_PERFORMED;
        out->reason = (uint32_t)LV_REASON_NONE;
    } else if (strcmp(outcome_s, "not_performed") == 0) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
        out->reason = (uint32_t)LV_REASON_NONE;
    } else if (strcmp(outcome_s, "partial") == 0) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_PARTIAL;
        out->reason = (uint32_t)LV_REASON_NONE;
    } else if (strcmp(outcome_s, "unknown") == 0) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
        out->reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
    } else if (strcmp(outcome_s, "none") == 0) {
        out->outcome = (uint32_t)LV_USER_OUTCOME_NONE;
        out->reason = (uint32_t)LV_REASON_NONE;
    } else if (strcmp(outcome_s, "invalid") == 0) {
        out->outcome = 99u;
        out->reason = (uint32_t)LV_REASON_NONE;
    } else {
        /* Unknown knob value: fail closed with an explicit unknown outcome. */
        out->outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
        out->reason = (uint32_t)LV_REASON_INTERNAL;
    }
    out->status = LV_OK;

    /* Optional output: empty out slice means "no output requested" in M1.
     * A requested but too-small buffer fails explicitly; out.len carries the
     * required size. The frozen ABI passes the call as const, so the required
     * size is written through the caller-owned out slice. */
    (void)snprintf(msg, sizeof(msg), "ok:%lu\n",
                   (unsigned long)(st != NULL ? st->calls : 0u));
    need = strlen(msg);
    if (call->out.buf != NULL || call->out.cap != 0u) {
        lv_bytes_out *outb = (lv_bytes_out *)&call->out;
        if (call->out.buf == NULL || call->out.cap < need) {
            outb->len = need;
            out->status = LV_E_ARENA_FULL;
            out->reason = (uint32_t)LV_REASON_CAPACITY;
            if (out->outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED ||
                out->outcome == (uint32_t)LV_USER_OUTCOME_PARTIAL) {
                out->outcome = (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
            }
            return LV_E_ARENA_FULL;
        }
        memcpy(call->out.buf, msg, need);
        outb->len = need;
    }
    return LV_OK;
}

static const lv_user_plugin_desc g_desc = {
    .api_version = LVMPS_USER_PLUGIN_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_user_plugin_desc),
    .hooks = (uint32_t)LV_PLUGIN_HOOK_BUSINESS,
    .version = 1u,
    .flags = 0u,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .reserved = 0u,
    .plugin_id = "example.user.demo",
    .plugin_id_hash = 0u, /* filled in lvmps_user_plugin_v1() */
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved2 = 0u,
    .language = "c",
    .build_id = "m1-loop-demo-v1",
    .init = demo_init,
    .fini = demo_fini,
    .call = demo_call
};

const lv_user_plugin_desc *lvmps_user_plugin_v1(void)
{
    static lv_user_plugin_desc d;
    static int ready = 0;

    if (!ready) {
        d = g_desc;
        d.plugin_id_hash = demo_fnv1a64(d.plugin_id, strlen(d.plugin_id));
        ready = 1;
    }
    return &d;
}
