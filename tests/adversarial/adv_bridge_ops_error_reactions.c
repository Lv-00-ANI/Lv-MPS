/* adv_bridge_ops_error_reactions.c -- B8v falsification: external runtime errors
 *
 * Claim under attack (bridge.h:51-58; B8-b D-5/D-6/D-8): the language side is external
 * code; a failing ops callback must not be accounted as success - retain failure must not
 * credit a reference, release failure must not drop the accounting, attach failure must
 * not leave a half state, detach failure must keep the bridge attached - and closed-set
 * codes pass through while out-of-set codes normalise to E_INTERNAL. The report also says
 * the operation can be retried after the language side is repaired.
 *
 * Attack: (1) every ops callback failing with a closed-set and an out-of-set code;
 * (2) the "error after partial effect" case: a language side that applies the -1 and
 * then returns an error. If the bridge assumed "failure == no effect", its outstanding
 * accounting can never be repaired: detach becomes unreachable. This is reported as a
 * conditional counterexample to the retryability claim (the "no effect on error"
 * assumption is not written into bridge.h).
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

static lv_arena *g_arena;
static lv_handletab *g_ht;
static lv_handle g_h[2];

static unsigned g_attach_calls;
static unsigned g_detach_calls;
static unsigned g_retain_calls;
static unsigned g_release_calls;
static lv_err g_attach_rc;
static lv_err g_detach_rc;
static lv_err g_retain_rc;
static lv_err g_release_rc;
static unsigned g_refs;
static int g_partial_effect;

static void reset_stub(void)
{
    g_attach_calls = 0u;
    g_detach_calls = 0u;
    g_retain_calls = 0u;
    g_release_calls = 0u;
    g_attach_rc = LV_OK;
    g_detach_rc = LV_OK;
    g_retain_rc = LV_OK;
    g_release_rc = LV_OK;
    g_refs = 0u;
    g_partial_effect = 0;
}

static lv_err stub_attach(void **out_rt)
{
    ++g_attach_calls;
    *out_rt = (void *)(uintptr_t)0x31u;
    return g_attach_rc;
}
static lv_err stub_detach(void *rt) { (void)rt; ++g_detach_calls; return g_detach_rc; }
static lv_err stub_retain(const lv_handle *h)
{
    (void)h;
    ++g_retain_calls;
    if (g_retain_rc != LV_OK) {
        return g_retain_rc;
    }
    ++g_refs;
    return LV_OK;
}
static lv_err stub_release(const lv_handle *h)
{
    (void)h;
    ++g_release_calls;
    if (g_partial_effect) {
        /* language applies the -1 first, then reports an error */
        if (g_refs > 0u) {
            --g_refs;
        }
        return g_release_rc;
    }
    if (g_release_rc != LV_OK) {
        return g_release_rc;
    }
    if (g_refs == 0u) {
        return E_STALE_HANDLE;
    }
    --g_refs;
    return LV_OK;
}
static uint32_t stub_refcount(const lv_handle *h) { (void)h; return g_refs; }

static const lv_bridge_ops g_ops = { "python", stub_attach, stub_detach, stub_retain,
                                     stub_release, stub_refcount };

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
    ADV(lv_ht_insert(g_ht, KIND_READ, &g_h[0]) == LV_OK);
    ADV(lv_ht_insert(g_ht, KIND_READ, &g_h[1]) == LV_OK);

    reset_stub();
    b = lv_bridge_create(g_arena, 2u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_register(b, &g_ops) == LV_OK);
    ADV(lv_bridge_attach(b, "python") == LV_OK);

    /* ---- 1. retain failure: no reference credited, detach still reachable ---- */
    g_retain_rc = E_ARENA_FULL;
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == E_ARENA_FULL);
    ADV(g_refs == 0u);
    ADV(g_retain_calls == 1u);
    ADV(lv_bridge_detach(b, "python") == LV_OK); /* nothing was credited */
    ADV(g_detach_calls == 1u);

    /* ---- 2. retain out-of-set code normalised; still no credit ---- */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    g_retain_rc = (lv_err)200;
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == E_INTERNAL);
    ADV(g_refs == 0u);
    ADV(lv_bridge_detach(b, "python") == LV_OK);

    /* ---- 3. release failure keeps the accounting; repair then retry works ---- */
    g_retain_rc = LV_OK;
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
    ADV(g_refs == 1u);
    g_release_rc = E_POOL_FULL;
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == E_POOL_FULL);
    ADV(g_refs == 1u);                                   /* language did not release */
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);   /* accounting retained */
    ADV(g_detach_calls == 2u); /* refused detach does not run the language inverse */
    g_release_rc = LV_OK;
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
    ADV(g_refs == 0u);
    ADV(lv_bridge_detach(b, "python") == LV_OK);

    /* ---- 4. release out-of-set code is normalised, accounting retained ---- */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
    g_release_rc = (lv_err)2;
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == E_INTERNAL);
    ADV(g_refs == 1u);
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    g_release_rc = LV_OK;
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
    ADV(lv_bridge_detach(b, "python") == LV_OK);

    /* ---- 5. attach failure: not attached, retry works ---- */
    g_retain_rc = LV_OK;
    g_release_rc = LV_OK;
    g_attach_rc = E_TYPE_MISMATCH;
    ADV(lv_bridge_attach(b, "python") == E_TYPE_MISMATCH);
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == E_NOT_READY);
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    g_attach_rc = LV_OK;
    ADV(lv_bridge_attach(b, "python") == LV_OK);

    /* ---- 6. detach failure: stays attached, retry works ---- */
    g_detach_rc = E_OUT_OF_SCOPE; /* 任意闭集内失败码；E_CONSTRAINT_CHANGED 已删除（G79） */
    ADV(lv_bridge_detach(b, "python") == E_OUT_OF_SCOPE);
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK); /* still attached */
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
    g_detach_rc = LV_OK;
    ADV(lv_bridge_detach(b, "python") == LV_OK);

    /* ================= 7. partial-effect counterexample =================
     * Language side decrements its own count and then returns an error. The bridge
     * cannot tell "failed, nothing happened" from "failed after applying the -1". */
    g_retain_rc = LV_OK;
    g_release_rc = LV_OK;
    g_attach_rc = LV_OK;
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
    ADV(g_refs == 1u);
    g_partial_effect = 1;
    g_release_rc = E_ARENA_FULL;
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == E_ARENA_FULL);
    ADV(g_refs == 0u);                                 /* language applied the -1 anyway */
    /* repair: from now on release succeeds, but the language count is already 0 */
    g_partial_effect = 0;
    g_release_rc = LV_OK;
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == E_STALE_HANDLE); /* nothing to release */
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY); /* bridge accounting stuck at 1 */
    {
        unsigned i;
        for (i = 0u; i < 3u; ++i) {
            /* a later balanced in/out pair releases the language count but cannot
             * repair the leaked accounting unit */
            ADV(lv_bridge_transfer_in(b, "python", &g_h[1]) == LV_OK);
            ADV(lv_bridge_transfer_out(b, "python", &g_h[1]) == LV_OK);
            ADV(g_refs == 0u);
            ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
        }
    }
    ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL); /* nothing looks wrong */

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: ops failure reactions + partial-effect wedge (conditional "
                 "counterexample), %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
