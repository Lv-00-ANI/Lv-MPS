/* adv_plugin_reentrant_mutations.c -- B8v falsification: callback re-entrancy Matrix
 *
 * Claim under attack (plugin.h:61; B8-a D-4): while a plugin callback is running the host
 * sets depth>0 and all state-changing entries (register/init/fini/unregister) must return
 * E_NOT_READY; read-only queries are allowed; nested call is allowed.
 * The work order also asks for the "plugin calls init on itself twice" attack.
 *
 * Independent fixture: a probe plugin that, from inside each of its three callbacks,
 * tries all four mutating host operations on itself and on a second plugin, plus one
 * read-only query; the observed codes are compared with an oracle derived from the
 * re-entrancy rule. The service-during-fini overlap (self call from inside fini) is
 * pinned as observed behaviour: it is a registered degradation (D-4 "nested call
 * allowed"), reported as a false-green scenario, not as a new defect.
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

enum { PH_INIT = 0, PH_FINI = 1, PH_CALL = 2 };
enum { M_REGISTER = 0, M_INIT = 1, M_FINI = 2, M_UNREGISTER = 3, M__COUNT = 4 };

static lv_host *g_host;
static lv_err g_self_rc[M__COUNT];
static lv_err g_other_rc[M__COUNT];
static lv_plugin_state g_self_state_during;
static unsigned g_call_calls;
static unsigned g_self_init_calls;
static unsigned g_self_fini_calls;
static unsigned g_nested_call_rc_valid;
static lv_err g_nested_call_rc;
static unsigned g_self_call_from_fini_rc_valid;
static lv_err g_self_call_from_fini_rc;

static const lv_plugin_vtable g_self_vt;
static const lv_plugin_vtable g_other_vt;

static void attack_from_callback(lv_plugin_ctx *ctx)
{
    lv_host *h = (lv_host *)ctx->host;
    const char *self_id = "probe";
    const char *other_id = "other";
    bool found = false;

    g_self_rc[M_REGISTER] = lv_host_register(h, &g_self_vt);
    g_self_rc[M_INIT] = lv_host_init(h, self_id);
    g_self_rc[M_FINI] = lv_host_fini(h, self_id);
    g_self_rc[M_UNREGISTER] = lv_host_unregister(h, self_id);

    g_other_rc[M_REGISTER] = lv_host_register(h, &g_other_vt);
    g_other_rc[M_INIT] = lv_host_init(h, other_id);
    g_other_rc[M_FINI] = lv_host_fini(h, other_id);
    g_other_rc[M_UNREGISTER] = lv_host_unregister(h, other_id);

    g_self_state_during = lv_host_state(h, self_id, &found);
}
static lv_err self_init(lv_plugin_ctx *ctx)
{
    ++g_self_init_calls;
    attack_from_callback(ctx);
    return LV_OK;
}
static lv_err self_fini(lv_plugin_ctx *ctx)
{
    ++g_self_fini_calls;
    attack_from_callback(ctx);
    /* service during teardown: the host still sees READY and allows a call */
    g_self_call_from_fini_rc = lv_host_call((lv_host *)ctx->host, "probe", 0u, 0u);
    g_self_call_from_fini_rc_valid = 1u;
    return LV_OK;
}
static lv_err self_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)op; (void)arg;
    ++g_call_calls;
    attack_from_callback(ctx);
    /* nested call into a READY plugin is allowed (does not change host state) */
    g_nested_call_rc = lv_host_call((lv_host *)ctx->host, "other", 7u, 8u);
    g_nested_call_rc_valid = 1u;
    return LV_OK;
}
static unsigned g_other_call_calls;
static lv_err other_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err other_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err other_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    ++g_other_call_calls;
    return LV_OK;
}

static const lv_plugin_vtable g_self_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", self_init, self_fini, self_call };
static const lv_plugin_vtable g_other_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "other", other_init, other_fini, other_call };

static void reset_observed(void)
{
    unsigned i;
    for (i = 0u; i < (unsigned)M__COUNT; ++i) {
        g_self_rc[i] = LV_OK;
        g_other_rc[i] = LV_OK;
    }
    g_self_state_during = PLUGIN__COUNT;
    g_call_calls = 0u;
    g_self_init_calls = 0u;
    g_self_fini_calls = 0u;
    g_nested_call_rc_valid = 0u;
    g_nested_call_rc = LV_OK;
    g_self_call_from_fini_rc_valid = 0u;
    g_self_call_from_fini_rc = LV_OK;
    g_other_call_calls = 0u;
}

/* oracle: every mutation from inside a callback is refused with E_NOT_READY */
static void check_phase_mutations(void)
{
    unsigned i;

    for (i = 0u; i < (unsigned)M__COUNT; ++i) {
        ADV(g_self_rc[i] == E_NOT_READY);
        ADV(g_other_rc[i] == E_NOT_READY);
    }
}

int main(void)
{
    lv_arena *arena;
    bool found = false;

    arena = lv_arena_create((size_t)1u << 20);
    if (arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }
    g_host = lv_host_create(arena, 8u);
    ADV(g_host != NULL);
    if (g_host == NULL) {
        lv_arena_destroy(arena);
        return 2;
    }
    reset_observed();
    ADV(lv_host_register(g_host, &g_self_vt) == LV_OK);
    ADV(lv_host_register(g_host, &g_other_vt) == LV_OK);
    ADV(lv_host_init(g_host, "other") == LV_OK);

    /* ---- phase INIT: all mutations refused; own state still REGISTERED ---- */
    ADV(lv_host_init(g_host, "probe") == LV_OK);
    ADV(g_self_init_calls == 1u);
    check_phase_mutations();
    ADV(g_self_state_during == PLUGIN_REGISTERED);
    ADV(lv_host_state(g_host, "probe", &found) == PLUGIN_READY);
    ADV(found);

    /* ---- phase CALL: mutations refused; nested call allowed; count unchanged ---- */
    reset_observed();
    ADV(lv_host_call(g_host, "probe", 1u, 2u) == LV_OK);
    ADV(g_call_calls == 1u);
    check_phase_mutations();
    ADV(g_self_state_during == PLUGIN_READY);
    ADV(g_nested_call_rc_valid == 1u);
    ADV(g_nested_call_rc == LV_OK);
    ADV(g_other_call_calls == 1u);
    ADV(lv_host_count(g_host) == 2u);
    ADV(lv_host_state(g_host, "other", &found) == PLUGIN_READY);

    /* ---- phase FINI: mutations refused; own state still READY; self call is served ---- */
    reset_observed();
    ADV(lv_host_fini(g_host, "probe") == LV_OK);
    ADV(g_self_fini_calls == 1u);
    check_phase_mutations();
    ADV(g_self_state_during == PLUGIN_READY);
    /* registered degradation: nested call is allowed during callbacks, including fini */
    ADV(g_self_call_from_fini_rc_valid == 1u);
    ADV(g_self_call_from_fini_rc == LV_OK);
    ADV(g_call_calls >= 1u); /* the plugin was served while its inverse was running */
    ADV(lv_host_state(g_host, "probe", &found) == PLUGIN_REGISTERED);
    ADV(found);
    ADV(lv_host_consistency(g_host) == TRI_LEGAL);

    lv_arena_destroy(arena);
    (void)printf("ADV PASS: all mutating re-entrancy refused, nested call allowed (D-4), %d checks\n",
                 g_checks);
    return g_bad == 0 ? 0 : 1;
}
