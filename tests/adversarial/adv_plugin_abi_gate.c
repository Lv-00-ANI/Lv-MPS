/* adv_plugin_abi_gate.c -- B8v falsification: ABI major/minor gate
 *
 * Claim under attack (plugin.h:22-23, 44, 54-55; B8-a D-2): a plugin whose ABI major
 * version differs from the host is refused with E_TYPE_MISMATCH and there is no
 * compatibility layer; a plugin requiring a newer minor is refused; an older/equal
 * minor is accepted. The entry handshake must therefore return NULL (no vtable) for
 * any major-mismatched handshake.
 *
 * Independent oracle: full (major, minor) matrix with the expected value computed
 * from the rule "major must be equal; minor must not exceed the host minor", plus a
 * simulated loader that refuses to register when the entry returns NULL.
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

static lv_err ok_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    return LV_OK;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "abi_probe", ok_init, ok_fini, ok_call };
static const lv_plugin_vtable g_vt_null_init = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "abi_ni", NULL, ok_fini, ok_call };
static const lv_plugin_vtable g_vt_null_fini = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "abi_nf", ok_init, NULL, ok_call };
static const lv_plugin_vtable g_vt_null_call = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "abi_nc", ok_init, ok_fini, NULL };

/* the entry handshake from plugin.h: the plugin refuses to hand out a vtable unless
 * the host speaks exactly the ABI it was built for. */
static const lv_plugin_vtable *entry_handshake(uint32_t major, uint32_t minor)
{
    if (lv_host_check_abi(major, minor) != LV_OK) {
        return NULL;
    }
    return &g_vt;
}

int main(void)
{
    static const uint32_t majors[] = { 0u, 1u, 2u, 9u, 0xFFFFFFFFu };
    static const uint32_t minors[] = { 0u, 1u, 2u, 0xFFFFFFFFu };
    lv_arena *arena;
    lv_host *h;
    unsigned i;
    unsigned j;
    uint32_t major;
    uint32_t minor;

    /* interface constants are part of the claim: ABI 1.0 */
    ADV_FMT(LV_PLUGIN_ABI_MAJOR == 1u, "ABI major = %u", (unsigned)LV_PLUGIN_ABI_MAJOR);
    ADV_FMT(LV_PLUGIN_ABI_MINOR == 0u, "ABI minor = %u", (unsigned)LV_PLUGIN_ABI_MINOR);

    for (i = 0u; i < sizeof majors / sizeof majors[0]; ++i) {
        for (j = 0u; j < sizeof minors / sizeof minors[0]; ++j) {
            int expect_ok;
            lv_err rc;

            major = majors[i];
            minor = minors[j];
            expect_ok = (major == LV_PLUGIN_ABI_MAJOR) && (minor <= LV_PLUGIN_ABI_MINOR);
            rc = lv_host_check_abi(major, minor);
            ADV_FMT(expect_ok ? (rc == LV_OK) : (rc == E_TYPE_MISMATCH),
                    "check_abi(%u,%u) = %s", (unsigned)major, (unsigned)minor,
                    lv_err_name(rc));
            /* every refusal is the same code: no compatibility layer of any kind */
            if (!expect_ok) {
                ADV(rc == E_TYPE_MISMATCH);
            }
            /* pure function: same input, same answer, no state */
            ADV(lv_host_check_abi(major, minor) == rc);
        }
    }

    /* minor direction: a newer plugin is refused, an older one accepted */
    ADV(lv_host_check_abi(1u, 0u) == LV_OK);
    ADV(lv_host_check_abi(1u, 1u) == E_TYPE_MISMATCH);
    /* major mismatch dominates: even the "good" minor is refused */
    ADV(lv_host_check_abi(0u, 0u) == E_TYPE_MISMATCH);
    ADV(lv_host_check_abi(2u, 0u) == E_TYPE_MISMATCH);

    /* entry handshake: a mismatched plugin returns no vtable, so a loader has nothing
     * to register. This is the only ABI enforcement path the interface offers. */
    ADV(entry_handshake(LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR) == &g_vt);
    ADV(entry_handshake(0u, 0u) == NULL);
    ADV(entry_handshake(2u, 0u) == NULL);
    ADV(entry_handshake(1u, 1u) == NULL);
    ADV(entry_handshake(UINT32_MAX, 0u) == NULL);

    /* vtable completeness is part of the ABI gate: missing member -> E_TYPE_MISMATCH */
    arena = lv_arena_create((size_t)1u << 20);
    ADV(arena != NULL);
    if (arena == NULL) {
        return 2;
    }
    h = lv_host_create(arena, 8u);
    ADV(h != NULL);
    if (h != NULL) {
        ADV(lv_host_register(h, &g_vt_null_init) == E_TYPE_MISMATCH);
        ADV(lv_host_register(h, &g_vt_null_fini) == E_TYPE_MISMATCH);
        ADV(lv_host_register(h, &g_vt_null_call) == E_TYPE_MISMATCH);
        ADV(lv_host_count(h) == 0u);
        ADV(lv_host_consistency(h) == TRI_LEGAL);
        /* a complete, matching vtable is accepted */
        ADV(lv_host_register(h, &g_vt) == LV_OK);
        ADV(lv_host_count(h) == 1u);
    }
    lv_arena_destroy(arena);

    (void)printf("ADV PASS: ABI gate matrix %ux%u + entry handshake, %d checks\n",
                 (unsigned)(sizeof majors / sizeof majors[0]),
                 (unsigned)(sizeof minors / sizeof minors[0]), g_checks);
    return g_bad == 0 ? 0 : 1;
}
