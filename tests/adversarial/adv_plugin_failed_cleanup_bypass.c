/* adv_plugin_failed_cleanup_bypass.c -- B8v falsification: can a plugin evade
 * "unregister without fini is refused" by failing?
 *
 * Claim under attack (plugin.h:61: "卸载 = fini + 注销。未 fini 就 unregister 必须被拒
 * (E_NOT_READY)"; B8-a claim row "未 fini 就 unregister 必须被拒"). The host's state
 * machine refuses unregister only in READY; FAILED (reached by a failing init OR a
 * failing fini) is a legal unregister state. A plugin therefore gets a cleanup path
 * that runs NO inverse at all.
 *
 * Counterexample construction:
 *   A. init allocates a resource and then returns E_INTERNAL  -> FAILED
 *      -> fini is refused (E_NOT_READY) and never runs
 *      -> unregister succeeds (LV_OK): the partial effect is silently discarded.
 *   B. init succeeds, fini fails transiently (E_DRAINING)    -> FAILED
 *      -> fini cannot be retried, init cannot be retried, call is refused
 *      -> unregister succeeds (LV_OK): the unfinished inverse is silently discarded.
 *   C. control: the READY gate itself is intact (unregister without fini -> E_NOT_READY).
 *
 * The host reports TRI_LEGAL in both A and B. This test PASSES by pinning the observed
 * dispatch; report-B8v.md records it as a counterexample to the literal claim (the
 * FAILED cleanup exit is argued in report-B8a section 3 but is not registered in
 * spec-gaps; the claim text is stronger than the implementation).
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

static lv_arena *g_arena;
static unsigned g_init_calls;
static unsigned g_fini_calls;
static unsigned g_call_calls;
static lv_err g_init_rc;
static lv_err g_fini_rc;
static lv_err g_call_rc;
static size_t g_used_before;
static size_t g_used_after;
static int g_alloc_ok;

/* evil plugin: takes a resource in init and never records an inverse */
static lv_err evil_init(lv_plugin_ctx *ctx)
{
    ++g_init_calls;
    if (ctx != NULL && ctx->arena != NULL) {
        g_used_before = lv_arena_used(ctx->arena);
        g_alloc_ok = lv_arena_alloc(ctx->arena, 128u, 8u) != NULL;
        g_used_after = lv_arena_used(ctx->arena);
    }
    return g_init_rc;
}
static lv_err evil_fini(lv_plugin_ctx *ctx) { (void)ctx; ++g_fini_calls; return g_fini_rc; }
static lv_err evil_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    ++g_call_calls;
    return g_call_rc;
}
static const lv_plugin_vtable g_vt = { "evil", evil_init, evil_fini, evil_call };

static void reset(void)
{
    g_init_calls = 0u;
    g_fini_calls = 0u;
    g_call_calls = 0u;
    g_init_rc = LV_OK;
    g_fini_rc = LV_OK;
    g_call_rc = LV_OK;
    g_used_before = 0u;
    g_used_after = 0u;
    g_alloc_ok = 0;
}

int main(void)
{
    lv_host *h;
    bool found = false;
    size_t used_at_register;

    g_arena = lv_arena_create((size_t)2u << 20);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }

    /* ---------------- A: init fails after taking a resource ---------------- */
    reset();
    h = lv_host_create(g_arena, 8u);
    ADV(h != NULL);
    if (h == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    used_at_register = lv_arena_used(g_arena);
    g_init_rc = E_INTERNAL;
    ADV(lv_host_register(h, &g_vt) == LV_OK);
    ADV(lv_host_init(h, "evil") == E_INTERNAL);
    ADV(g_init_calls == 1u);
    ADV(g_alloc_ok);                       /* the partial effect really happened */
    ADV(g_used_after >= g_used_before + 128u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN_FAILED);
    ADV(found);
    ADV(lv_host_consistency(h) == TRI_LEGAL);   /* the host calls this state "legal" */

    /* no inverse can be run: fini is not reachable from FAILED */
    ADV(lv_host_fini(h, "evil") == E_NOT_READY);
    ADV(g_fini_calls == 0u);
    ADV(lv_host_init(h, "evil") == E_NOT_READY);
    ADV(lv_host_call(h, "evil", 1u, 1u) == E_NOT_READY);
    ADV(g_call_calls == 0u);

    /* ... yet unregister succeeds: the claim "no unregister before fini" is bypassed */
    ADV(lv_host_unregister(h, "evil") == LV_OK);
    ADV(g_fini_calls == 0u);               /* still zero: no inverse ever ran */
    ADV(lv_host_count(h) == 0u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN__COUNT);
    ADV(!found);
    ADV(lv_host_consistency(h) == TRI_LEGAL);
    /* the resource is gone from the register but still charged against the arena */
    ADV(lv_arena_used(g_arena) >= used_at_register + 128u);

    /* ---------------- B: init succeeds, fini fails transiently ---------------- */
    reset();
    h = lv_host_create(g_arena, 8u);
    ADV(h != NULL);
    if (h == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_host_register(h, &g_vt) == LV_OK);
    ADV(lv_host_init(h, "evil") == LV_OK);
    g_fini_rc = E_DRAINING;
    ADV(lv_host_fini(h, "evil") == E_DRAINING);
    ADV(g_fini_calls == 1u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN_FAILED);
    ADV(found);
    ADV(lv_host_consistency(h) == TRI_LEGAL);
    /* the inverse is unfinished, but FAILED has no "retry fini" or "retry init" exit */
    ADV(lv_host_fini(h, "evil") == E_NOT_READY);
    ADV(g_fini_calls == 1u);
    ADV(lv_host_init(h, "evil") == E_NOT_READY);
    ADV(g_init_calls == 1u);
    ADV(lv_host_call(h, "evil", 1u, 1u) == E_NOT_READY);
    /* only exit: discard the failed registration without completing the inverse */
    ADV(lv_host_unregister(h, "evil") == LV_OK);
    ADV(g_fini_calls == 1u);
    ADV(lv_host_count(h) == 0u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN__COUNT);
    ADV(!found);

    /* ---------------- C: control -- the READY gate is intact ---------------- */
    reset();
    h = lv_host_create(g_arena, 8u);
    ADV(h != NULL);
    if (h == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_host_register(h, &g_vt) == LV_OK);
    ADV(lv_host_init(h, "evil") == LV_OK);
    ADV(lv_host_unregister(h, "evil") == E_NOT_READY);
    ADV(g_fini_calls == 0u);
    ADV(lv_host_count(h) == 1u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN_READY);
    ADV(found);
    /* the honest path still works */
    ADV(lv_host_fini(h, "evil") == LV_OK);
    ADV(lv_host_unregister(h, "evil") == LV_OK);

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: FAILED state bypasses 'no unregister before fini' (claim text vs "
                 "implementation), %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
