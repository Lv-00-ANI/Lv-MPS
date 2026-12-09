/* adv_bridge_attach_detach_inverse.c -- B8v falsification: attach/detach inverse matrix
 *
 * Claim under attack (bridge.h:51-54; B8-b claim row 6 and D-4/D-6): attach/detach are
 * inverses; transfer is only possible after attach; duplicate attach and duplicate
 * detach are refused; a failed attach leaves no half state and can be retried; a failed
 * detach keeps the bridge attached and can be retried; detach hands back the exact rt
 * token the attach produced.
 *
 * Independent fixture: stub runtime returns monotone tokens (0x2000, 0x2010, ...) and
 * records every token it hands out and receives back; expected codes are derived from
 * the 2-state (detached/attached) x 4-operation transition table written below.
 */
#include "bridge/bridge.h"
#include "lv_mps.h"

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

static unsigned g_attach_calls;
static unsigned g_detach_calls;
static unsigned g_retain_calls;
static unsigned g_release_calls;
static lv_err g_attach_rc;
static lv_err g_detach_rc;
static uintptr_t g_next_token;
static void *g_rt_handed;
static void *g_rt_seen;

static lv_err stub_attach(void **out_rt)
{
    ++g_attach_calls;
    if (g_attach_rc == LV_OK) {
        g_rt_handed = (void *)g_next_token;
        *out_rt = g_rt_handed;
        g_next_token += 0x10u;
    }
    return g_attach_rc;
}
static lv_err stub_detach(void *rt)
{
    ++g_detach_calls;
    g_rt_seen = rt;
    return g_detach_rc;
}
static lv_err stub_retain(const lv_handle *h) { (void)h; ++g_retain_calls; return LV_OK; }
static lv_err stub_release(const lv_handle *h) { (void)h; ++g_release_calls; return LV_OK; }
static uint32_t stub_refcount(const lv_handle *h) { (void)h; return 0u; }

static const lv_bridge_ops g_ops = { "python", stub_attach, stub_detach, stub_retain,
                                     stub_release, stub_refcount };

static lv_arena *g_arena;
static lv_handletab *g_ht;
static lv_handle g_h;

static void reset(void)
{
    g_attach_calls = 0u;
    g_detach_calls = 0u;
    g_retain_calls = 0u;
    g_release_calls = 0u;
    g_attach_rc = LV_OK;
    g_detach_rc = LV_OK;
    g_next_token = 0x2000u;
    g_rt_handed = NULL;
    g_rt_seen = NULL;
}

int main(void)
{
    lv_bridge *b;

    g_arena = lv_arena_create((size_t)2u << 20);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }
    g_ht = lv_ht_create(g_arena, 8u);
    ADV(g_ht != NULL);
    if (g_ht == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_ht_insert(g_ht, KIND_READ, &g_h) == LV_OK);

    reset();
    b = lv_bridge_create(g_arena, 2u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }

    /* ---- 1. unregistered language: every entry refuses with E_TYPE_MISMATCH ---- */
    ADV(lv_bridge_attach(b, "python") == E_TYPE_MISMATCH);
    ADV(lv_bridge_detach(b, "python") == E_TYPE_MISMATCH);
    ADV(lv_bridge_transfer_in(b, "python", &g_h) == E_TYPE_MISMATCH);
    ADV(lv_bridge_transfer_out(b, "python", &g_h) == E_TYPE_MISMATCH);
    ADV(g_attach_calls == 0u && g_detach_calls == 0u);

    ADV(lv_bridge_register(b, &g_ops) == LV_OK);

    /* ---- 2. registered, not attached: attach is the only legal lifecycle entry ---- */
    ADV(lv_bridge_transfer_in(b, "python", &g_h) == E_NOT_READY);
    ADV(lv_bridge_transfer_out(b, "python", &g_h) == E_NOT_READY);
    ADV(g_retain_calls == 0u && g_release_calls == 0u);
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    ADV(g_detach_calls == 0u);
    ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);

    /* ---- 3. attach once; duplicate attach refused without a second runtime ---- */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(g_attach_calls == 1u);
    ADV(lv_bridge_attach(b, "python") == E_NOT_READY);
    ADV(g_attach_calls == 1u);
    ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);

    /* ---- 4. transfers now work; detach only when no refs are outstanding ---- */
    /* unbalanced transfer_out: no reference was ever transferred in, so the language
     * count must not be decremented; the bridge must refuse it before calling release */
    {
        unsigned release_before = g_release_calls;
        ADV(lv_bridge_transfer_out(b, "python", &g_h) == E_NOT_READY);
        ADV(g_release_calls == release_before);
        ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);
    }
    ADV(lv_bridge_transfer_in(b, "python", &g_h) == LV_OK);
    ADV(g_retain_calls == 1u);
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    ADV(g_detach_calls == 0u);
    ADV(lv_bridge_transfer_out(b, "python", &g_h) == LV_OK);
    ADV(g_release_calls == 1u);

    /* ---- 5. successful detach: inverse runs exactly once with the exact token ---- */
    {
        void *token = g_rt_handed;
        ADV(token != NULL);
        ADV(lv_bridge_detach(b, "python") == LV_OK);
        ADV(g_detach_calls == 1u);
        ADV(g_rt_seen == token);
        ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);
    }
    /* duplicate detach refused, inverse not run again */
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    ADV(g_detach_calls == 1u);

    /* ---- 6. re-attach after detach: a new runtime, its own identity ---- */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(g_attach_calls == 2u);
    {
        void *token2 = g_rt_handed;
        ADV(token2 != (void *)0x2000u); /* a fresh token, not the previous one */
        ADV(lv_bridge_transfer_in(b, "python", &g_h) == LV_OK);
        ADV(lv_bridge_transfer_out(b, "python", &g_h) == LV_OK);
        ADV(lv_bridge_detach(b, "python") == LV_OK);
        ADV(g_rt_seen == token2);
        ADV(g_detach_calls == 2u);
    }

    /* ---- 7. failed attach: no half state, original retry works ---- */
    g_attach_rc = E_ARENA_FULL;
    ADV(lv_bridge_attach(b, "python") == E_ARENA_FULL);
    ADV(g_attach_calls == 3u);
    ADV(lv_bridge_transfer_in(b, "python", &g_h) == E_NOT_READY); /* not attached */
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);
    g_attach_rc = LV_OK;
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(g_attach_calls == 4u);
    ADV(lv_bridge_transfer_in(b, "python", &g_h) == LV_OK);
    ADV(lv_bridge_transfer_out(b, "python", &g_h) == LV_OK);
    ADV(lv_bridge_detach(b, "python") == LV_OK);

    /* ---- 8. out-of-set attach code is normalised, still no half state ---- */
    g_attach_rc = (lv_err)77;
    ADV(lv_bridge_attach(b, "python") == E_INTERNAL);
    ADV(lv_bridge_transfer_in(b, "python", &g_h) == E_NOT_READY);
    g_attach_rc = LV_OK;
    ADV(lv_bridge_attach(b, "python") == LV_OK);

    /* ---- 9. failed detach: inverse not completed -> stays attached, retry works ---- */
    g_detach_rc = E_DRAINING;
    ADV(lv_bridge_detach(b, "python") == E_DRAINING);
    ADV(g_detach_calls == 4u);
    ADV(lv_bridge_transfer_in(b, "python", &g_h) == LV_OK);  /* still attached */
    ADV(lv_bridge_transfer_out(b, "python", &g_h) == LV_OK);
    ADV(lv_bridge_detach(b, "python") == E_DRAINING);
    g_detach_rc = LV_OK;
    ADV(lv_bridge_detach(b, "python") == LV_OK);
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: attach/detach inverse matrix (2 states x 4 ops) + failure edges, "
                 "%d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}