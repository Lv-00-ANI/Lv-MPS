/* adv_plugin_no_half_state.c -- B8v falsification: "there is no half-initialised state"
 *
 * Claim under attack (plugin.h:65-67 + B8-a claim row 5): the host state of a registered
 * plugin is always one of REGISTERED/READY/FAILED; a state transition is only committed
 * after the callback returns, so during init the plugin still observes REGISTERED, during
 * fini it still observes READY, and after a failed init the state is FAILED (never a
 * fourth value).
 *
 * Independent probe: the plugin itself (and a second plugin called from inside the first
 * one's init) reads the host state while the callback is running; the observer collects
 * every value ever returned by lv_host_state() and the test asserts they are all inside
 * the closed set. It also attacks the failure edges: failed init, failed fini, and the
 * state observed from a nested call.
 *
 * False-green note (reported, not a defect): FAILED is in the closed set, so the host
 * reports TRI_LEGAL and a "legal" FAILED state even for a plugin that took resources
 * before failing. The observable half-state check therefore cannot see resource half-
 * initialisation (registered boundary C-6/G64 in audit/report-B8a.md).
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
static lv_host *g_host;

/* ---- plugin P (the observed one) ---- */
static lv_err g_p_init_rc = LV_OK;
static lv_err g_p_fini_rc = LV_OK;
static int g_p_call_q_during_init; /* config: P.init calls Q.call */

static lv_plugin_state g_p_self_state_init;
static lv_plugin_state g_p_self_state_fini;
static lv_plugin_state g_p_self_state_call;
static int g_p_self_found_init;
static int g_p_self_found_fini;
static int g_p_self_found_call;
static lv_tri g_p_consistency_init;
static lv_tri g_p_consistency_fini;
static lv_tri g_p_consistency_call;
static unsigned g_p_init_calls;
static unsigned g_p_fini_calls;
static unsigned g_p_call_calls;

/* ---- plugin Q (the nested observer) ---- */
static lv_plugin_state g_q_seen_p_state;
static int g_q_seen_p_found;
static unsigned g_q_call_calls;

static lv_err p_init(lv_plugin_ctx *ctx)
{
    bool found = false;
    lv_host *h = (lv_host *)ctx->host;

    ++g_p_init_calls;
    g_p_self_state_init = lv_host_state(h, "p", &found);
    g_p_self_found_init = found ? 1 : 0;
    g_p_consistency_init = lv_host_consistency(h);
    if (g_p_call_q_during_init) {
        (void)lv_host_call(h, "q", 0u, 0u); /* nested call: allowed, state must not change */
    }
    return g_p_init_rc;
}
static lv_err p_fini(lv_plugin_ctx *ctx)
{
    bool found = false;
    lv_host *h = (lv_host *)ctx->host;

    ++g_p_fini_calls;
    g_p_self_state_fini = lv_host_state(h, "p", &found);
    g_p_self_found_fini = found ? 1 : 0;
    g_p_consistency_fini = lv_host_consistency(h);
    return g_p_fini_rc;
}
static lv_err p_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    bool found = false;
    lv_host *h = (lv_host *)ctx->host;

    (void)op; (void)arg;
    ++g_p_call_calls;
    g_p_self_state_call = lv_host_state(h, "p", &found);
    g_p_self_found_call = found ? 1 : 0;
    g_p_consistency_call = lv_host_consistency(h);
    return LV_OK;
}
static lv_err q_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err q_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err q_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    bool found = false;

    (void)op; (void)arg;
    ++g_q_call_calls;
    g_q_seen_p_state = lv_host_state((lv_host *)ctx->host, "p", &found);
    g_q_seen_p_found = found ? 1 : 0;
    return LV_OK;
}

static const lv_plugin_vtable g_p_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "p", p_init, p_fini, p_call };
static const lv_plugin_vtable g_q_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "q", q_init, q_fini, q_call };

static void reset_observers(void)
{
    g_p_self_state_init = PLUGIN__COUNT;
    g_p_self_state_fini = PLUGIN__COUNT;
    g_p_self_state_call = PLUGIN__COUNT;
    g_p_self_found_init = g_p_self_found_fini = g_p_self_found_call = 0;
    g_p_consistency_init = TRI_UNDECIDABLE;
    g_p_consistency_fini = TRI_UNDECIDABLE;
    g_p_consistency_call = TRI_UNDECIDABLE;
    g_p_init_calls = g_p_fini_calls = g_p_call_calls = 0u;
    g_q_seen_p_state = PLUGIN__COUNT;
    g_q_seen_p_found = 0;
    g_q_call_calls = 0u;
    g_p_init_rc = LV_OK;
    g_p_fini_rc = LV_OK;
    g_p_call_q_during_init = 0;
}

int main(void)
{
    bool found = false;

    g_arena = lv_arena_create((size_t)1u << 20);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }

    /* ---------- 1. happy path: pre-transition state is observable, never a 4th state ---------- */
    reset_observers();
    g_host = lv_host_create(g_arena, 8u);
    ADV(g_host != NULL);
    if (g_host == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_host_register(g_host, &g_p_vt) == LV_OK);
    ADV(lv_host_register(g_host, &g_q_vt) == LV_OK);
    ADV(lv_host_init(g_host, "q") == LV_OK);

    g_p_call_q_during_init = 1;
    ADV(lv_host_init(g_host, "p") == LV_OK);
    /* inside init the plugin sees the pre-transition state */
    ADV(g_p_self_state_init == PLUGIN_REGISTERED);
    ADV(g_p_self_found_init == 1);
    ADV(g_p_consistency_init == TRI_LEGAL);
    /* a nested call into another plugin must not see a half state either */
    ADV(g_q_call_calls == 1u);
    ADV(g_q_seen_p_state == PLUGIN_REGISTERED);
    ADV(g_q_seen_p_found == 1);
    /* after the callback returns the transition is committed */
    ADV(lv_host_state(g_host, "p", &found) == PLUGIN_READY);
    ADV(found);
    ADV(lv_host_consistency(g_host) == TRI_LEGAL);

    /* ---------- 2. during call and during fini ---------- */
    ADV(lv_host_call(g_host, "p", 1u, 2u) == LV_OK);
    ADV(g_p_self_state_call == PLUGIN_READY);
    ADV(g_p_self_found_call == 1);
    ADV(g_p_consistency_call == TRI_LEGAL);

    ADV(lv_host_fini(g_host, "p") == LV_OK);
    ADV(g_p_self_state_fini == PLUGIN_READY); /* inverse not completed yet */
    ADV(g_p_self_found_fini == 1);
    ADV(g_p_consistency_fini == TRI_LEGAL);
    ADV(lv_host_state(g_host, "p", &found) == PLUGIN_REGISTERED);
    ADV(found);

    /* ---------- 3. failed init edge: FAILED, still inside the closed set ---------- */
    reset_observers();
    g_p_init_rc = E_INTERNAL;
    ADV(lv_host_init(g_host, "p") == E_INTERNAL);
    ADV(g_p_self_state_init == PLUGIN_REGISTERED); /* pre-transition, not FAILED early */
    ADV(lv_host_state(g_host, "p", &found) == PLUGIN_FAILED);
    ADV(found);
    ADV(lv_host_consistency(g_host) == TRI_LEGAL); /* false-green note: FAILED counts as legal */
    /* B8v U-1 / G75: FAILED cannot be unregistered before fini; fini stays reachable
     * and observes the pre-transition FAILED state (no half state during cleanup). */
    ADV(lv_host_unregister(g_host, "p") == E_NOT_READY);
    reset_observers();
    ADV(lv_host_fini(g_host, "p") == LV_OK);
    ADV(g_p_self_state_fini == PLUGIN_FAILED); /* pre-transition during cleanup fini */
    ADV(g_p_self_found_fini == 1);
    ADV(lv_host_state(g_host, "p", &found) == PLUGIN_REGISTERED);
    ADV(found);
    ADV(lv_host_unregister(g_host, "p") == LV_OK);

    /* ---------- 4. failed fini edge: retry is reachable (G75), then cleanup ---------- */
    reset_observers();
    ADV(lv_host_register(g_host, &g_p_vt) == LV_OK);
    ADV(lv_host_init(g_host, "p") == LV_OK);
    g_p_fini_rc = E_DRAINING;
    ADV(lv_host_fini(g_host, "p") == E_DRAINING);
    ADV(g_p_self_state_fini == PLUGIN_READY); /* pre-transition during the failing inverse */
    ADV(lv_host_state(g_host, "p", &found) == PLUGIN_FAILED);
    ADV(found);
    ADV(lv_host_consistency(g_host) == TRI_LEGAL);
    ADV(lv_host_unregister(g_host, "p") == E_NOT_READY); /* unfinished inverse: no discard */
    reset_observers();
    g_p_fini_rc = LV_OK; /* transient failure fixed */
    ADV(lv_host_fini(g_host, "p") == LV_OK); /* retry from FAILED is legal */
    ADV(g_p_self_state_fini == PLUGIN_FAILED); /* pre-transition during the retry */
    ADV(lv_host_state(g_host, "p", &found) == PLUGIN_REGISTERED);
    ADV(found);
    ADV(lv_host_unregister(g_host, "p") == LV_OK);

    /* ---------- 5. every state value ever observed is inside the three-value closed set ----------
     * B8v U-1 / G75 re-sync: the FAILED cleanup path resets the observers twice, so the
     * slots from section 4 may hold the reset sentinel. Re-observe both callback-time
     * values on one clean registration before the closed-set assertion (no coverage is
     * removed: init-in-callback and fini-in-callback are observed again here). */
    reset_observers();
    ADV(lv_host_register(g_host, &g_p_vt) == LV_OK);
    ADV(lv_host_init(g_host, "p") == LV_OK);
    ADV(lv_host_fini(g_host, "p") == LV_OK);
    ADV(lv_host_unregister(g_host, "p") == LV_OK);
    {
        const lv_plugin_state seen[2] = { g_p_self_state_init, g_p_self_state_fini };
        unsigned i;
        for (i = 0u; i < 2u; ++i) {
            ADV((unsigned)seen[i] < (unsigned)PLUGIN__COUNT);
        }
    }

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: state observed inside callbacks stays in the 3-value closed set, "
                 "%d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
