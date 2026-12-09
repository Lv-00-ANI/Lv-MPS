/* adv_plugin_abi_register_unchecked.c -- B8v falsification: is the ABI major gate ENFORCED?
 *
 * Claim under attack (plugin.h:54-55 claim text: "ABI 检查: 主版本不符返回 E_TYPE_MISMATCH,
 * 不提供兼容层"; B8-a report claim row 1). The predicate lv_host_check_abi() does reject
 * a mismatched major. This test probes the mechanism: does the host enforce that gate
 * before a plugin is registered and called?
 *
 * Attack: build a plugin "built for ABI major 2" (it never self-checks, as a broken or
 * hostile plugin would not). If the host really refuses major-mismatched plugins, the
 * registration path must reject it. Observable fact: it does not - there is no version
 * channel in lv_plugin_vtable and no (major, minor) parameter in lv_host_register; the
 * gate is an advisory pure function plus a cooperative entry handshake.
 *
 * Classification: COUNTEREXAMPLE at the enforcement level. The interface registers a
 * gap for this (G67: entry symbol has no consumer; static registration path does not go
 * through dlopen) - recorded in report-B8v.md as a claim-mechanism gap, not as a hidden
 * code defect. This test PASSES by pinning the observed mechanism: if a later revision
 * makes registration actually refuse foreign-ABI vtables, this test turns RED and must
 * be updated together with the claim.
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

/* hypothetical plugin built against ABI major 2: it records the ctx version the host
 * gave it and proceeds (no self-check, no compatibility shim). */
static unsigned g_foreign_init_calls;
static unsigned g_foreign_call_calls;
static unsigned g_foreign_fini_calls;
static uint32_t g_seen_major;
static uint32_t g_seen_minor;
static int g_ctx_host_valid;

static lv_err foreign_init(lv_plugin_ctx *ctx)
{
    ++g_foreign_init_calls;
    if (ctx != NULL) {
        g_seen_major = ctx->abi_major;
        g_seen_minor = ctx->abi_minor;
        g_ctx_host_valid = ctx->host != NULL;
    }
    return LV_OK;
}
static lv_err foreign_fini(lv_plugin_ctx *ctx) { (void)ctx; ++g_foreign_fini_calls; return LV_OK; }
static lv_err foreign_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    ++g_foreign_call_calls;
    return LV_OK;
}
static const lv_plugin_vtable g_foreign_vt = { "plugin_abi2", foreign_init, foreign_fini,
                                               foreign_call };

/* cooperative plugin: self-check inside its entry handshake */
static const lv_plugin_vtable *cooperative_entry(uint32_t major, uint32_t minor)
{
    if (lv_host_check_abi(major, minor) != LV_OK) {
        return NULL;
    }
    return &g_foreign_vt;
}

int main(void)
{
    lv_arena *arena;
    lv_host *h;

    arena = lv_arena_create((size_t)1u << 20);
    if (arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }
    h = lv_host_create(arena, 4u);
    ADV(h != NULL);
    if (h == NULL) {
        lv_arena_destroy(arena);
        return 2;
    }

    /* 1. the pure predicate refuses the foreign major (the claim's only real carrier) */
    ADV(lv_host_check_abi(2u, 0u) == E_TYPE_MISMATCH);
    ADV(lv_host_check_abi(0u, 0u) == E_TYPE_MISMATCH);

    /* 2. the cooperative handshake gives the loader nothing to register */
    ADV(cooperative_entry(2u, 0u) == NULL);

    /* 3. structural fact: the vtable has no ABI version field to check. Four pointer
     *    sized members: id + init + fini + call. There is no place to put a version,
     *    and lv_host_register() takes no version argument. */
    ADV_FMT(sizeof(lv_plugin_vtable) == 4u * sizeof(void *),
            "sizeof(lv_plugin_vtable) = %u, expected 4 pointers (%u)",
            (unsigned)sizeof(lv_plugin_vtable), (unsigned)(4u * sizeof(void *)));

    /* 4. the attack: hand the host the foreign-ABI vtable exactly as a non-cooperative
     *    loader would (no entry handshake). The registration path accepts it. */
    ADV(lv_host_register(h, &g_foreign_vt) == LV_OK);
    ADV(lv_host_count(h) == 1u);
    {
        bool found = false;
        ADV(lv_host_state(h, "plugin_abi2", &found) == PLUGIN_REGISTERED);
        ADV(found);
    }

    /* 5. the foreign plugin is initialised and served with an ABI-1 ctx; if the host had
     *    really refused "major != host", steps 4-6 would be unreachable. */
    ADV(lv_host_init(h, "plugin_abi2") == LV_OK);
    ADV(g_foreign_init_calls == 1u);
    ADV(g_seen_major == LV_PLUGIN_ABI_MAJOR);
    ADV(g_seen_minor == LV_PLUGIN_ABI_MINOR);
    ADV(g_ctx_host_valid == 1);
    ADV(lv_host_call(h, "plugin_abi2", 1u, 2u) == LV_OK);
    ADV(g_foreign_call_calls == 1u);
    ADV(lv_host_fini(h, "plugin_abi2") == LV_OK);
    ADV(g_foreign_fini_calls == 1u);
    ADV(lv_host_unregister(h, "plugin_abi2") == LV_OK);

    lv_arena_destroy(arena);
    (void)printf("ADV PASS: ABI major gate is not enforced at registration (G67 mechanism gap), "
                 "%d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
