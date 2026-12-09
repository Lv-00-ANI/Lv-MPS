/* adv_plugin_failed_cleanup_bypass.c -- B8v U-1 / G75 REGRESSION PIN
 *
 * Claim under attack (plugin.h:65-73 "卸载 = fini + 注销; 未 fini 就 unregister 必须被拒",
 * plus the G75 ruling "fini 的合法前置是 {READY, FAILED}"): a plugin must NOT be able to
 * evade the inverse obligation by failing. Before G75 the host had exactly that hole:
 *   init allocates + returns E_INTERNAL  ->  FAILED
 *   fini was unreachable (E_NOT_READY)   ->  inverse never ran
 *   unregister succeeded (LV_OK)         ->  partial effect silently discarded
 * The ruling closes it: FAILED must be fini-able, and unregister in FAILED (before fini)
 * must be refused.
 *
 * THIS TEST IS NOW A REGRESSION PIN, NOT A COUNTEREXAMPLE.
 * It still constructs the exact same attack (a plugin takes a resource in init and then
 * fails; a transient failing fini); if the old hole ever comes back, the ADV()s fail.
 *
 *   A. init takes a resource then returns E_INTERNAL -> FAILED
 *      -> unregister without fini must be E_NOT_READY (old defect: LV_OK)
 *      -> fini must be reachable (LV_OK, callback entered) -> REGISTERED
 *      -> unregister now succeeds; the host never silently discarded the partial effect.
 *   B. init succeeds, fini fails transiently (E_DRAINING) -> FAILED
 *      -> unregister without a successful fini must be E_NOT_READY
 *      -> fini retry must be legal (G75) -> REGISTERED -> unregister LV_OK.
 *   C. control: the READY gate itself stays intact (unregister without fini -> E_NOT_READY).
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
            (void)fprintf(stderr, "REGRESSION %s:%d: %s\n", __FILE__,           \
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
static const lv_plugin_vtable g_vt =
    { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "evil", evil_init, evil_fini, evil_call };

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
    ADV(lv_host_consistency(h) == TRI_LEGAL);

    /* G75: the partial effect cannot be discarded by unregistering in FAILED */
    ADV(lv_host_unregister(h, "evil") == E_NOT_READY);
    ADV(g_fini_calls == 0u);
    ADV(lv_host_count(h) == 1u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN_FAILED);

    /* G75: the inverse stays reachable from FAILED; the plugin's fini runs */
    ADV(lv_host_fini(h, "evil") == LV_OK);
    ADV(g_fini_calls == 1u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN_REGISTERED);
    ADV(found);

    /* now the cleanup path is the honest one: fini already ran, unregister succeeds */
    ADV(lv_host_unregister(h, "evil") == LV_OK);
    ADV(lv_host_count(h) == 0u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN__COUNT);
    ADV(!found);
    /* the resource is still charged against the caller's arena (no per-effect registry:
     * registered boundary C-6 / G64) -- but the host did force the inverse path to run */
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

    /* the unfinished inverse cannot be silently discarded ... */
    ADV(lv_host_unregister(h, "evil") == E_NOT_READY);
    ADV(g_fini_calls == 1u);
    ADV(lv_host_count(h) == 1u);
    /* ... and the retry path exists (G75) */
    ADV(lv_host_init(h, "evil") == E_NOT_READY);
    ADV(lv_host_call(h, "evil", 1u, 1u) == E_NOT_READY);
    g_fini_rc = LV_OK;
    ADV(lv_host_fini(h, "evil") == LV_OK);
    ADV(g_fini_calls == 2u);
    ADV(lv_host_state(h, "evil", &found) == PLUGIN_REGISTERED);
    ADV(lv_host_unregister(h, "evil") == LV_OK);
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
    (void)printf("ADV PASS (regression pin, B8v U-1/G75 closed): FAILED cannot bypass fini; "
                 "fini is reachable; %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
