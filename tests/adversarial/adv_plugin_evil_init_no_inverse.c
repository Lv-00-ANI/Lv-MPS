/* adv_plugin_evil_init_no_inverse.c -- B8v falsification: required attack (evil plugin)
 *
 * Claim under attack (plugin.h:61 "卸载 = fini + 注销"; B8-a claim row "fini is the
 * inverse of init"): a plugin that takes a side effect in init and records no inverse
 * must not be able to unregister silently; the host must either refuse or detect it.
 *
 * Attack (the exact one the work order asks for): the plugin allocates from ctx->arena
 * inside init, returns LV_OK, implements fini as a no-op that returns LV_OK, and its call
 * returns LV_OK without doing anything.
 * Observable result: the host says LV_OK/LV_OK/LV_OK and consistency LEGAL at every step
 * while the arena bytes are never released. This is a FALSE-GREEN demonstration, not a
 * hidden code defect: the interface has no per-effect inverse registry (registered as
 * C-6 / G64 in audit/spec-gaps.md), so the host can only enforce the timing gate.
 *
 * This test PASSES by pinning the whole green sequence; the report classifies it as a
 * registered-boundary false-green, not as a defect.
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

#define ADV_FMT(cond, ...)                                                     \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__);                                \
            (void)fputc('\n', stderr);                                         \
            ++g_bad;                                                           \
        }                                                                      \
    } while (0)

static unsigned g_init_calls;
static unsigned g_fini_calls;
static unsigned g_call_calls;
static size_t g_used_after_init;
static int g_took_resource;

/* "success but does nothing": init takes 64 bytes, fini returns LV_OK without undoing */
static lv_err evil_init(lv_plugin_ctx *ctx)
{
    ++g_init_calls;
    if (ctx != NULL && ctx->arena != NULL) {
        g_took_resource = lv_arena_alloc(ctx->arena, 64u, 8u) != NULL;
        g_used_after_init = lv_arena_used(ctx->arena);
    }
    return LV_OK;
}
static lv_err evil_fini(lv_plugin_ctx *ctx)
{
    ++g_fini_calls;
    (void)ctx;
    return LV_OK; /* claims the inverse is done; it is not */
}
static lv_err evil_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    ++g_call_calls;
    return LV_OK; /* success, no work */
}
static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "evil_noop", evil_init, evil_fini, evil_call };

int main(void)
{
    lv_arena *arena;
    lv_host *h;
    bool found = false;
    size_t used_before;

    arena = lv_arena_create((size_t)2u << 20);
    if (arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }
    h = lv_host_create(arena, 8u);
    ADV(h != NULL);
    if (h == NULL) {
        lv_arena_destroy(arena);
        return 2;
    }
    used_before = lv_arena_used(arena);

    ADV(lv_host_register(h, &g_vt) == LV_OK);
    used_before = lv_arena_used(arena); /* register is zero-allocation */
    ADV(lv_host_init(h, "evil_noop") == LV_OK);
    ADV(g_init_calls == 1u);
    ADV(g_took_resource);
    ADV(g_used_after_init >= used_before + 64u);
    ADV(lv_host_state(h, "evil_noop", &found) == PLUGIN_READY);
    ADV(found);
    ADV(lv_host_consistency(h) == TRI_LEGAL); /* 1st green */

    /* the timing gate works: READY cannot be unregistered */
    ADV(lv_host_unregister(h, "evil_noop") == E_NOT_READY); /* honest refusal */
    ADV(lv_host_count(h) == 1u);

    /* call "succeeds" without doing anything */
    ADV(lv_host_call(h, "evil_noop", 0u, 0u) == LV_OK); /* 2nd green */
    ADV(g_call_calls == 1u);
    ADV(lv_host_consistency(h) == TRI_LEGAL);

    /* fini returns LV_OK without undoing anything */
    size_t used_at_fini = lv_arena_used(arena);
    ADV(lv_host_fini(h, "evil_noop") == LV_OK); /* 3rd green */
    ADV(g_fini_calls == 1u);
    ADV(lv_arena_used(arena) == used_at_fini); /* no inverse effect at all */
    ADV(lv_host_state(h, "evil_noop", &found) == PLUGIN_REGISTERED);
    ADV(found);
    ADV(lv_host_consistency(h) == TRI_LEGAL); /* 4th green */

    /* now the gate opens: unregister succeeds while the resource is still leaked */
    ADV(lv_host_unregister(h, "evil_noop") == LV_OK); /* 5th green */
    ADV(lv_host_count(h) == 0u);
    ADV(lv_host_state(h, "evil_noop", &found) == PLUGIN__COUNT);
    ADV(!found);
    ADV(lv_host_consistency(h) == TRI_LEGAL); /* 6th green: nothing left to check */
    ADV(g_fini_calls == 1u);

    /* the leaked bytes are still charged against the caller's arena: no trace remains */
    ADV_FMT(lv_arena_used(arena) >= used_before + 64u,
            "arena_used=%u, expected >= %u (leak is invisible to the host)",
            (unsigned)lv_arena_used(arena), (unsigned)(used_before + 64u));

    lv_arena_destroy(arena);
    (void)printf("ADV PASS: evil plugin (init takes resource, fini is a no-op) is served and "
                 "unregistered with all-green host verdicts, %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
