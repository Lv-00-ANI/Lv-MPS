/* adv_plugin_error_code_passthrough.c -- B8v falsification: external return code handling
 *
 * Claim under attack (B8-a D-6 / report row "错误码闭集"): the plugin is external code;
 * a return value inside the closed set of spec 14.7 is passed through unchanged, a value
 * outside the closed set is normalised to E_INTERNAL, and the lifecycle transitions are
 * the same for both classes: failing init -> FAILED, failing fini -> FAILED, failing call
 * -> state unchanged (READY).
 *
 * Independent enumeration: all 16 values of the closed set x 3 callbacks, plus 16
 * out-of-set values x 3 callbacks, with the expected code/state computed by this file.
 * No source file is consulted for the list; the list is the spec 14.7 enumeration minus
 * the two codes deleted by the closing batch (22 / 50, audit/spec-gaps.md G79), which are
 * now out-of-set values and must be normalised to E_INTERNAL.
 */
#include "plugin/plugin.h"

#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_bad;

#define ADV(cond)                                                              \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: %s\n", __FILE__,      \
                          __LINE__, #cond);                                    \
            ++g_bad;                                                           \
        }                                                                      \
    } while (0)

static unsigned g_init_calls;
static unsigned g_fini_calls;
static unsigned g_call_calls;
static lv_err g_init_rc;
static lv_err g_fini_rc;
static lv_err g_call_rc;

static lv_err cb_init(lv_plugin_ctx *ctx) { (void)ctx; ++g_init_calls; return g_init_rc; }
static lv_err cb_fini(lv_plugin_ctx *ctx) { (void)ctx; ++g_fini_calls; return g_fini_rc; }
static lv_err cb_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    ++g_call_calls;
    return g_call_rc;
}
static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "err_probe", cb_init, cb_fini, cb_call };

static lv_arena *g_arena;

static void reset_calls(void)
{
    g_init_calls = 0u;
    g_fini_calls = 0u;
    g_call_calls = 0u;
    g_init_rc = LV_OK;
    g_fini_rc = LV_OK;
    g_call_rc = LV_OK;
}

static lv_host *fresh_host(void)
{
    lv_host *h = lv_host_create(g_arena, 4u);

    reset_calls();
    if (h == NULL) {
        return NULL;
    }
    if (lv_host_register(h, &g_vt) != LV_OK) {
        return NULL;
    }
    return h;
}

/* the spec 14.7 closed set (16 values, including LV_OK; 22/50 deleted, G79) */
static void closed_set_case(lv_err code)
{
    int expect_ok = (code == LV_OK) ? 1 : 0;
    lv_host *h;
    bool found = false;
    lv_err rc;

    /* --- init --- */
    h = fresh_host();
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    g_init_rc = code;
    rc = lv_host_init(h, "err_probe");
    ADV(expect_ok ? (rc == LV_OK) : (rc == code));
    ADV(g_init_calls == 1u);
    ADV(lv_host_state(h, "err_probe", &found) ==
        (expect_ok ? PLUGIN_READY : PLUGIN_FAILED));
    ADV(found);
    ADV(lv_host_consistency(h) == TRI_LEGAL);

    /* --- call: passthrough, lifecycle unchanged --- */
    h = fresh_host();
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    ADV(lv_host_init(h, "err_probe") == LV_OK);
    reset_calls();
    g_call_rc = code;
    rc = lv_host_call(h, "err_probe", 1u, 2u);
    ADV(rc == code);
    ADV(g_call_calls == 1u);
    ADV(lv_host_state(h, "err_probe", &found) == PLUGIN_READY);
    ADV(found);

    /* --- fini: passthrough, READY -> REGISTERED on success, -> FAILED on error --- */
    h = fresh_host();
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    ADV(lv_host_init(h, "err_probe") == LV_OK);
    reset_calls();
    g_fini_rc = code;
    rc = lv_host_fini(h, "err_probe");
    ADV(expect_ok ? (rc == LV_OK) : (rc == code));
    ADV(g_fini_calls == 1u);
    ADV(lv_host_state(h, "err_probe", &found) ==
        (expect_ok ? PLUGIN_REGISTERED : PLUGIN_FAILED));
    ADV(found);
}

static void out_of_set_case(lv_err code)
{
    lv_host *h;
    bool found = false;

    /* init: normalised to E_INTERNAL, FAILED */
    h = fresh_host();
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    g_init_rc = code;
    ADV(lv_host_init(h, "err_probe") == E_INTERNAL);
    ADV(g_init_calls == 1u);
    ADV(lv_host_state(h, "err_probe", &found) == PLUGIN_FAILED);
    ADV(found);

    /* call: normalised to E_INTERNAL, still READY */
    h = fresh_host();
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    ADV(lv_host_init(h, "err_probe") == LV_OK);
    reset_calls();
    g_call_rc = code;
    ADV(lv_host_call(h, "err_probe", 0u, 0u) == E_INTERNAL);
    ADV(g_call_calls == 1u);
    ADV(lv_host_state(h, "err_probe", &found) == PLUGIN_READY);
    ADV(found);

    /* fini: normalised to E_INTERNAL, FAILED */
    h = fresh_host();
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    ADV(lv_host_init(h, "err_probe") == LV_OK);
    reset_calls();
    g_fini_rc = code;
    ADV(lv_host_fini(h, "err_probe") == E_INTERNAL);
    ADV(g_fini_calls == 1u);
    ADV(lv_host_state(h, "err_probe", &found) == PLUGIN_FAILED);
    ADV(found);
}

int main(void)
{
    static const lv_err closed[] = {
        LV_OK,
        E_STALE_HANDLE, E_TYPE_MISMATCH, E_OWNER_MISMATCH,
        E_OUT_OF_SCOPE, E_UNJUDGED, E_LEASE_EXPIRED,
        E_NOT_READY, E_DRAINING, E_DESTROYED,
        E_POOL_GONE, E_POOL_EPOCH, E_POOL_FULL, E_NOT_POOLABLE,
        E_ARENA_FULL, E_INTERNAL
    };
    /* 22 / 50 = 已删除码（收尾批次任务 A，见 audit/spec-gaps.md G79）：
     * 它们已不在闭集内，插件返回这两个值时必须被归一化为 E_INTERNAL。 */
    static const int out_of_set[] = { 1, 2, 7, 13, 19, 22, 33, 50, 52, 99, 128, 254, 256, 1000,
                                      -1, 0x7fffffff };
    unsigned i;

    g_arena = lv_arena_create((size_t)2u << 20);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }

    for (i = 0u; i < sizeof closed / sizeof closed[0]; ++i) {
        closed_set_case(closed[i]);
    }
    for (i = 0u; i < sizeof out_of_set / sizeof out_of_set[0]; ++i) {
        out_of_set_case((lv_err)out_of_set[i]);
    }

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: 16 closed-set + %u out-of-set plugin return codes over 3 callbacks, "
                 "%d checks\n", (unsigned)(sizeof out_of_set / sizeof out_of_set[0]), g_checks);
    return g_bad == 0 ? 0 : 1;
}
