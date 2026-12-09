/* adv_plugin_lifecycle_gate_matrix.c -- B8v falsification: 4 ops x 3 states = 12 cells
 *
 * Claim under attack (B8-a / plugin.h:51-73, after B8v U-1 / G75): lifecycle timing is a
 * total function of (operation, current state):
 *   init       only from REGISTERED;
 *   fini       from READY and from FAILED (G75: the inverse must stay reachable even
 *              when init or a previous fini failed, otherwise "init returns an error"
 *              becomes a way to evade the inverse obligation);
 *   call       only from READY;
 *   unregister only from REGISTERED (READY = unfini'd service; FAILED = unfinished
 *              inverse: both must be refused until a successful fini).
 * A rejected operation must be E_NOT_READY, must NOT invoke the plugin callback, and
 * must NOT change the state or the count.
 * Covers: call-before-init, call-after-fini, unregister-before-fini (READY and FAILED),
 * fini-from-FAILED, repeated init, all phase combinations.
 *
 * Independent oracle: expected code / post-state / callback count are derived from the
 * state-machine contract written below, not from src/plugin/host.c. Only public API used.
 */
#include "plugin/plugin.h"

#include <stdio.h>
#include <string.h>

static lv_arena *g_arena;

static unsigned g_init_calls;
static unsigned g_fini_calls;
static unsigned g_call_calls;
static lv_err g_init_rc;
static lv_err g_fini_rc;
static lv_err g_call_rc;

static lv_err probe_init(lv_plugin_ctx *ctx) { (void)ctx; ++g_init_calls; return g_init_rc; }
static lv_err probe_fini(lv_plugin_ctx *ctx) { (void)ctx; ++g_fini_calls; return g_fini_rc; }
static lv_err probe_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    ++g_call_calls;
    return g_call_rc;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", probe_init, probe_fini, probe_call };

enum { PS_REGISTERED = 0, PS_READY = 1, PS_FAILED = 2 };
enum { OP_INIT = 0, OP_FINI = 1, OP_CALL = 2, OP_UNREG = 3, OP__COUNT = 4 };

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

static void reset_counters(void)
{
    g_init_calls = 0u;
    g_fini_calls = 0u;
    g_call_calls = 0u;
    g_init_rc = LV_OK;
    g_fini_rc = LV_OK;
    g_call_rc = LV_OK;
}

/* independent expectation: which operations are legal in which state (post-G75) */
static int op_allowed(int state, int op)
{
    if (op == OP_INIT) {
        return state == PS_REGISTERED;
    }
    if (op == OP_FINI) {
        /* B8v U-1 / G75: an unfinished inverse must remain retryable in FAILED */
        return state == PS_READY || state == PS_FAILED;
    }
    if (op == OP_CALL) {
        return state == PS_READY;
    }
    /* unregister: only REGISTERED. READY (service not inverted) and FAILED
     * (inverse not completed) are both refused. */
    return state == PS_REGISTERED;
}

static lv_err expected_rc(int state, int op)
{
    return op_allowed(state, op) ? LV_OK : E_NOT_READY;
}

static int expected_state_after(int state, int op, lv_err rc)
{
    if (rc != LV_OK) {
        return state; /* a rejected operation must not migrate the state */
    }
    if (op == OP_INIT) {
        return PS_READY;
    }
    if (op == OP_FINI) {
        return PS_REGISTERED;
    }
    return state; /* call keeps state; unregister handled separately */
}

static lv_err run_op(lv_host *h, int op)
{
    if (op == OP_INIT) {
        return lv_host_init(h, "probe");
    }
    if (op == OP_FINI) {
        return lv_host_fini(h, "probe");
    }
    if (op == OP_CALL) {
        return lv_host_call(h, "probe", 0xA5u, 0x5Au);
    }
    return lv_host_unregister(h, "probe");
}

static unsigned callback_count(int op)
{
    if (op == OP_INIT) {
        return g_init_calls;
    }
    if (op == OP_FINI) {
        return g_fini_calls;
    }
    if (op == OP_UNREG) {
        return 0u; /* unregister has no plugin callback of its own */
    }
    return g_call_calls;
}

/* build a fresh host already in the requested state */
static lv_host *drive_to(int state)
{
    lv_host *h = lv_host_create(g_arena, 8u);

    if (h == NULL) {
        return NULL;
    }
    reset_counters();
    if (lv_host_register(h, &g_vt) != LV_OK) {
        return NULL;
    }
    if (state == PS_READY) {
        if (lv_host_init(h, "probe") != LV_OK) {
            return NULL;
        }
    } else if (state == PS_FAILED) {
        g_init_rc = E_INTERNAL;
        if (lv_host_init(h, "probe") != E_INTERNAL) {
            return NULL;
        }
    }
    reset_counters(); /* only calls caused by the attacked operation are counted */
    return h;
}

static void cell_attack(int state, int op)
{
    lv_host *h = drive_to(state);
    lv_err rc;
    lv_err want;
    bool found = true;
    lv_plugin_state got;
    unsigned want_calls;
    int allowed;

    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    allowed = op_allowed(state, op);
    want = expected_rc(state, op);
    rc = run_op(h, op);
    ADV(rc == want);
    if (rc != want) {
        (void)fprintf(stderr, "  cell state=%d op=%d rc=%s want=%s\n", state, op,
                      lv_err_name(rc), lv_err_name(want));
    }

    /* rejected operations have no side effects: the plugin callback is never entered */
    want_calls = (op == OP_UNREG) ? 0u : (allowed ? 1u : 0u);
    ADV(callback_count(op) == want_calls);

    got = lv_host_state(h, "probe", &found);
    if (op == OP_UNREG && rc == LV_OK) {
        ADV(!found);
        ADV(got == PLUGIN__COUNT);
        ADV(lv_host_count(h) == 0u);
    } else {
        ADV(found);
        ADV(got == (lv_plugin_state)expected_state_after(state, op, rc));
        ADV(lv_host_count(h) == 1u);
    }
    ADV(lv_host_consistency(h) == TRI_LEGAL);

    /* a rejected operation must not have touched the other two callback counters */
    if (!allowed) {
        ADV(g_init_calls == 0u && g_fini_calls == 0u && g_call_calls == 0u);
    }
}

/* registered-but-later-unregistered id: all four entries must report "not found" (I2),
 * never E_NOT_READY and never crash. */
static void unregistered_id_attack(void)
{
    lv_host *h = lv_host_create(g_arena, 4u);

    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    reset_counters();
    ADV(lv_host_register(h, &g_vt) == LV_OK);
    ADV(lv_host_unregister(h, "probe") == LV_OK);
    reset_counters();
    ADV(lv_host_init(h, "probe") == E_STALE_HANDLE);
    ADV(lv_host_fini(h, "probe") == E_STALE_HANDLE);
    ADV(lv_host_call(h, "probe", 0u, 0u) == E_STALE_HANDLE);
    ADV(lv_host_unregister(h, "probe") == E_STALE_HANDLE);
    ADV(g_init_calls == 0u && g_fini_calls == 0u && g_call_calls == 0u);
    ADV(lv_host_consistency(h) == TRI_LEGAL);
    ADV(lv_host_count(h) == 0u);
}

/* the three headline timing claims, spelled out on their own */
static void headline_claims(void)
{
    lv_host *h = lv_host_create(g_arena, 4u);

    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    reset_counters();
    ADV(lv_host_register(h, &g_vt) == LV_OK);
    /* init before call: call must be refused and the plugin must not run */
    ADV(lv_host_call(h, "probe", 1u, 1u) == E_NOT_READY);
    ADV(g_call_calls == 0u);
    /* repeated init: the second init must not enter the plugin again */
    ADV(lv_host_init(h, "probe") == LV_OK);
    ADV(lv_host_init(h, "probe") == E_NOT_READY);
    ADV(g_init_calls == 1u);
    /* unregister without fini: refused, plugin still present */
    ADV(lv_host_unregister(h, "probe") == E_NOT_READY);
    ADV(lv_host_count(h) == 1u);
    /* after fini, call must be refused and the plugin must not run */
    ADV(lv_host_fini(h, "probe") == LV_OK);
    ADV(lv_host_call(h, "probe", 2u, 2u) == E_NOT_READY);
    ADV(g_call_calls == 0u);
    ADV(lv_host_count(h) == 1u);
}

int main(void)
{
    int state;
    int op;

    g_arena = lv_arena_create((size_t)1u << 20);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }

    for (state = PS_REGISTERED; state <= PS_FAILED; ++state) {
        for (op = OP_INIT; op < OP__COUNT; ++op) {
            cell_attack(state, op);
        }
    }
    unregistered_id_attack();
    headline_claims();

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: plugin lifecycle 4 ops x 3 states complete, %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
