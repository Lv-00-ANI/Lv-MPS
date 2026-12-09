/* adv_plugin_abi_register_unchecked.c -- B8v U-2 / G76 REGRESSION PIN
 *
 * Claim under attack (plugin.h:34-59 after the U-2 ruling): the ABI major gate is
 * ENFORCED at registration. Before G76 there was no version channel: lv_plugin_vtable
 * had no version field and lv_host_register() took no (major, minor), so a plugin built
 * for ABI major 2 could be registered, initialised and called -- the gate existed only
 * as the advisory lv_host_check_abi() pure function plus a cooperative entry handshake.
 * The ruling added abi_major / abi_minor to the vtable; the host now checks the plugin's
 * SELF-REPORTED version on the registration path.
 *
 * THIS TEST IS NOW A REGRESSION PIN, NOT A COUNTEREXAMPLE.
 * Same attack: hand the host a non-cooperative foreign-ABI vtable (self-reported 2.0,
 * plugin does not call check_abi itself). If the old hole ever comes back, the ADV()s fail.
 *
 *   A. vtable layout: the version fields exist (offset/size sanity).
 *   B. foreign vtable (self-reported 2.0) -> register E_TYPE_MISMATCH; no entry; the
 *      foreign plugin's callbacks are never entered; init/call report E_STALE_HANDLE.
 *   C. major 0 and "newer minor than host" are refused the same way (no compat layer).
 *   D. control: self-reported 1.0 is accepted and served end-to-end.
 *   E. cooperative entry handshake still gives a loader nothing to register for major 2.
 */
#include "plugin/plugin.h"

#include <stddef.h>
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

#define ADV_FMT(cond, ...)                                                     \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            (void)fprintf(stderr, "REGRESSION %s:%d: ", __FILE__, __LINE__);   \
            (void)fprintf(stderr, __VA_ARGS__);                                \
            (void)fputc('\n', stderr);                                         \
            ++g_bad;                                                           \
        }                                                                      \
    } while (0)

static unsigned g_foreign_init_calls;
static unsigned g_foreign_call_calls;
static unsigned g_foreign_fini_calls;
static uint32_t g_seen_major;
static uint32_t g_seen_minor;

static lv_err foreign_init(lv_plugin_ctx *ctx)
{
    ++g_foreign_init_calls;
    if (ctx != NULL) {
        g_seen_major = ctx->abi_major;
        g_seen_minor = ctx->abi_minor;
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

/* hypothetical plugin built against ABI major 2, non-cooperative (no self-check) */
static const lv_plugin_vtable g_foreign_vt =
    { 2u, 0u, "plugin_abi2", foreign_init, foreign_fini, foreign_call };
/* plugin built against major 0 (never a valid host ABI) */
static const lv_plugin_vtable g_zero_vt =
    { 0u, 0u, "plugin_abi0", foreign_init, foreign_fini, foreign_call };
/* plugin requiring a newer minor than the host (1.1 on a 1.0 host) */
static const lv_plugin_vtable g_newer_minor_vt =
    { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR + 1u, "plugin_newer_minor",
      foreign_init, foreign_fini, foreign_call };
static const lv_plugin_vtable g_matching_vt =
    { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "plugin_abi1", foreign_init, foreign_fini,
      foreign_call };

/* cooperative plugin: self-checks inside its entry handshake */
static const lv_plugin_vtable *cooperative_entry(uint32_t major, uint32_t minor)
{
    if (lv_host_check_abi(major, minor) != LV_OK) {
        return NULL;
    }
    return &g_matching_vt;
}

int main(void)
{
    lv_arena *arena;
    lv_host *h;
    bool found = false;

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

    /* A. the version channel exists and is part of the vtable */
    ADV_FMT(offsetof(lv_plugin_vtable, abi_major) == 0u, "abi_major is not first field");
    ADV_FMT(offsetof(lv_plugin_vtable, abi_minor) == sizeof(uint32_t),
            "abi_minor is not adjacent to abi_major");
    ADV_FMT(sizeof(lv_plugin_vtable) == 2u * sizeof(uint32_t) + 4u * sizeof(void *),
            "sizeof(lv_plugin_vtable) = %u, expected %u",
            (unsigned)sizeof(lv_plugin_vtable),
            (unsigned)(2u * sizeof(uint32_t) + 4u * sizeof(void *)));

    /* B. the attack: non-cooperative foreign-ABI vtable handed straight to register */
    ADV(lv_host_register(h, &g_foreign_vt) == E_TYPE_MISMATCH);
    ADV(lv_host_count(h) == 0u);
    ADV(lv_host_state(h, "plugin_abi2", &found) == PLUGIN__COUNT);
    ADV(!found);
    ADV(lv_host_init(h, "plugin_abi2") == E_STALE_HANDLE);
    ADV(lv_host_call(h, "plugin_abi2", 1u, 2u) == E_STALE_HANDLE);
    ADV(lv_host_fini(h, "plugin_abi2") == E_STALE_HANDLE);
    ADV(g_foreign_init_calls == 0u);
    ADV(g_foreign_call_calls == 0u);
    ADV(g_foreign_fini_calls == 0u);

    /* C. major 0 and a too-new minor are refused the same way: no compatibility layer */
    ADV(lv_host_register(h, &g_zero_vt) == E_TYPE_MISMATCH);
    ADV(lv_host_register(h, &g_newer_minor_vt) == E_TYPE_MISMATCH);
    ADV(lv_host_count(h) == 0u);

    /* the pure predicate still agrees with the registration gate */
    ADV(lv_host_check_abi(2u, 0u) == E_TYPE_MISMATCH);
    ADV(lv_host_check_abi(0u, 0u) == E_TYPE_MISMATCH);
    ADV(lv_host_check_abi(LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR + 1u) == E_TYPE_MISMATCH);
    ADV(lv_host_check_abi(LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR) == LV_OK);

    /* E. cooperative handshake still refuses to expose a foreign vtable */
    ADV(cooperative_entry(2u, 0u) == NULL);
    ADV(cooperative_entry(0u, 0u) == NULL);

    /* D. control: matching ABI 1.0 is accepted and served end-to-end */
    ADV(lv_host_register(h, &g_matching_vt) == LV_OK);
    ADV(lv_host_count(h) == 1u);
    ADV(lv_host_init(h, "plugin_abi1") == LV_OK);
    ADV(g_foreign_init_calls == 1u);
    ADV(g_seen_major == LV_PLUGIN_ABI_MAJOR);
    ADV(g_seen_minor == LV_PLUGIN_ABI_MINOR);
    ADV(lv_host_call(h, "plugin_abi1", 1u, 2u) == LV_OK);
    ADV(g_foreign_call_calls == 1u);
    ADV(lv_host_fini(h, "plugin_abi1") == LV_OK);
    ADV(g_foreign_fini_calls == 1u);
    ADV(lv_host_unregister(h, "plugin_abi1") == LV_OK);

    lv_arena_destroy(arena);
    (void)printf("ADV PASS (regression pin, B8v U-2/G76 closed): self-reported foreign ABI is "
                 "refused at registration, %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
