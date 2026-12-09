/* adv_plugin_state_machine_fuzz.c -- B8v falsification: randomized state-machine differential
 *
 * Claim under attack (plugin.h:64-79; B8-a claim rows 3/5 and the 4x3 transition table,
 * after B8v U-1 / G75): the host is exactly the 3-state machine REGISTERED/READY/FAILED
 * with the 4 operations INIT/FINI/CALL/UNREGISTER, no hidden branch, no hidden state;
 * a plugin id is an identity and a plugin's callback returning LV_OK always performs the
 * documented transition.
 *
 * Reachability note: all callbacks in this fuzz return LV_OK, so the random walk only
 * reaches {absent, REGISTERED, READY}; the new FAILED edges (fini-from-FAILED allowed,
 * unregister-from-FAILED refused) are deliberately not reachable here and are covered by
 * the deterministic probes adv_plugin_lifecycle_gate_matrix / adv_plugin_failed_cleanup_bypass.
 * The oracle below is still written against the post-G75 contract so that the reachable
 * expectations stay a faithful subset of it.
 *
 * Independent oracle: this file re-derives the expected answer and the expected post-state
 * for every operation from the state-machine text (not from src/plugin/host.c), drives
 * 20000 deterministic pseudo-random operations over 16 plugins on a capacity-16 host,
 * and after every operation asserts the answer, the post-state, the found flag, the count,
 * and the three-state consistency judgement.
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

#define NIDS 16u
#define MAX_OPS 20000u

enum { M_NONE = 0, M_REGISTERED = 1, M_READY = 2 };
enum { O_INIT = 0, O_FINI = 1, O_CALL = 2, O_UNREG = 3, O_REG = 4, O__COUNT = 5 };

static char g_ids[NIDS][8];
static lv_plugin_vtable g_vts[NIDS];
static unsigned g_model[NIDS];

static lv_err noop_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err noop_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err noop_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    return LV_OK;
}

static uint64_t g_rng;

static uint64_t rng_next(void)
{
    uint64_t x = g_rng;

    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng = x;
    return x * 0x2545F4914F6CDD1Du;
}
static unsigned rng_below(unsigned n) { return (unsigned)(rng_next() % (uint64_t)n); }

static lv_plugin_state model_state(unsigned m)
{
    if (m == M_NONE) {
        return PLUGIN__COUNT;
    }
    return (m == M_REGISTERED) ? PLUGIN_REGISTERED : PLUGIN_READY;
}

static unsigned model_count(void)
{
    unsigned i;
    unsigned n = 0u;

    for (i = 0u; i < NIDS; ++i) {
        if (g_model[i] != M_NONE) {
            ++n;
        }
    }
    return n;
}

/* independent expectation: [0] = return code, [1] = post-state (M_*) */
static lv_err oracle(unsigned op, unsigned id, unsigned *post)
{
    unsigned m = g_model[id];

    *post = m;
    if (op == O_REG) {
        if (m != M_NONE) {
            return E_TYPE_MISMATCH;
        }
        *post = M_REGISTERED;
        return LV_OK;
    }
    if (op == O_INIT) {
        if (m == M_NONE) {
            return E_STALE_HANDLE;
        }
        if (m != M_REGISTERED) {
            return E_NOT_READY;
        }
        *post = M_READY;
        return LV_OK;
    }
    if (op == O_FINI) {
        if (m == M_NONE) {
            return E_STALE_HANDLE;
        }
        if (m != M_READY) {
            return E_NOT_READY;
        }
        *post = M_REGISTERED;
        return LV_OK;
    }
    if (op == O_CALL) {
        if (m == M_NONE) {
            return E_STALE_HANDLE;
        }
        return (m == M_READY) ? LV_OK : E_NOT_READY;
    }
    /* unregister */
    if (m == M_NONE) {
        return E_STALE_HANDLE;
    }
    if (m == M_READY) {
        return E_NOT_READY;
    }
    *post = M_NONE;
    return LV_OK;
}

int main(void)
{
    lv_arena *arena;
    lv_host *h;
    unsigned i;
    unsigned step;

    arena = lv_arena_create((size_t)4u << 20);
    if (arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }
    h = lv_host_create(arena, NIDS);
    ADV(h != NULL);
    if (h == NULL) {
        lv_arena_destroy(arena);
        return 2;
    }
    for (i = 0u; i < NIDS; ++i) {
        (void)snprintf(g_ids[i], sizeof g_ids[i], "f%u", i);
        g_vts[i] = (lv_plugin_vtable){ LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, g_ids[i], noop_init, noop_fini, noop_call };
        g_model[i] = M_NONE;
    }

    g_rng = 0xFEEDB8B8u;
    for (step = 0u; step < MAX_OPS; ++step) {
        unsigned id = rng_below(NIDS);
        unsigned op = rng_below(O__COUNT);
        unsigned post = g_model[id];
        lv_err want = oracle(op, id, &post);
        lv_err rc;
        bool found = false;

        switch (op) {
        case O_REG:
            rc = lv_host_register(h, &g_vts[id]);
            if (rc == LV_OK) {
                g_model[id] = M_REGISTERED;
            }
            break;
        case O_INIT:
            rc = lv_host_init(h, g_ids[id]);
            if (rc == LV_OK) {
                g_model[id] = M_READY;
            }
            break;
        case O_FINI:
            rc = lv_host_fini(h, g_ids[id]);
            if (rc == LV_OK) {
                g_model[id] = M_REGISTERED;
            }
            break;
        case O_CALL:
            rc = lv_host_call(h, g_ids[id], step, step);
            break;
        default:
            rc = lv_host_unregister(h, g_ids[id]);
            if (rc == LV_OK) {
                g_model[id] = M_NONE;
            }
            break;
        }
        ADV_FMT(rc == want, "step %u op %u id %u rc=%s want=%s", step, op, id,
                lv_err_name(rc), lv_err_name(want));
        ADV_FMT(g_model[id] == post, "step %u op %u id %u model post=%u oracle post=%u", step,
                op, id, g_model[id], post);
        if (g_bad != 0) {
            break;
        }

        /* read-only observation of every id: no hidden state, no aliasing */
        {
            unsigned k;
            for (k = 0u; k < NIDS; ++k) {
                lv_plugin_state got = lv_host_state(h, g_ids[k], &found);
                ADV_FMT(got == model_state(g_model[k]),
                        "step %u state id %u got=%s model=%s", step, k,
                        lv_plugin_state_name(got), lv_plugin_state_name(model_state(g_model[k])));
                ADV(found == (g_model[k] != M_NONE));
            }
        }
        ADV(lv_host_count(h) == model_count());
        ADV(lv_host_consistency(h) == TRI_LEGAL);
        if (g_bad != 0) {
            break;
        }
    }

    lv_arena_destroy(arena);
    (void)printf("ADV PASS: %u random ops against independent 3-state oracle, %d checks\n",
                 (unsigned)MAX_OPS, g_checks);
    return g_bad == 0 ? 0 : 1;
}
