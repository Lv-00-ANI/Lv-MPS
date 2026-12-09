/* adv_bridge_refcount_cycle.c -- B8v falsification: D-024 direction of transfer in/out
 *
 * Claim under attack (bridge.h:40-49; B8-b D-5/D-024): transfer_in is +1 (one ops.retain,
 * one unit of bridge-side outstanding accounting), transfer_out is -1 (one ops.release,
 * one unit less). Looping in/out must return the language-side reference count to zero
 * every time and let detach succeed; a never-balanced in must block detach.
 *
 * Independent fixture: a strict stub runtime with a per-handle reference table (the
 * bridge layer itself only counts totals - the stub is the independent per-handle
 * oracle). Handles come from a real handle table.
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

#define REFS_MAX 8u

typedef struct {
    int used;
    lv_handle h;
    unsigned n;
} ref_ent;

static ref_ent g_refs[REFS_MAX];
static unsigned g_attach_calls;
static unsigned g_detach_calls;
static unsigned g_retain_calls;
static unsigned g_release_calls;
static unsigned g_free_calls;
static void *g_next_token;
static void *g_last_token;
static void *g_detach_arg;

static int ref_index(const lv_handle *h)
{
    unsigned i;

    for (i = 0u; i < REFS_MAX; ++i) {
        if (g_refs[i].used && memcmp(&g_refs[i].h, h, sizeof(*h)) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static unsigned total_refs(void)
{
    unsigned i;
    unsigned total = 0u;

    for (i = 0u; i < REFS_MAX; ++i) {
        total += g_refs[i].n;
    }
    return total;
}

static lv_err stub_attach(void **out_rt)
{
    ++g_attach_calls;
    g_last_token = g_next_token;
    if (out_rt != NULL) {
        *out_rt = g_next_token;
    }
    return LV_OK;
}
static lv_err stub_detach(void *rt)
{
    ++g_detach_calls;
    g_detach_arg = rt;
    return LV_OK;
}
static lv_err stub_retain(const lv_handle *h)
{
    int i;
    unsigned k;

    ++g_retain_calls;
    i = ref_index(h);
    if (i < 0) {
        for (k = 0u; k < REFS_MAX; ++k) {
            if (!g_refs[k].used) {
                g_refs[k].used = 1;
                g_refs[k].h = *h;
                g_refs[k].n = 0u;
                i = (int)k;
                break;
            }
        }
    }
    if (i < 0) {
        return E_ARENA_FULL;
    }
    ++g_refs[i].n;
    return LV_OK;
}
static lv_err stub_release(const lv_handle *h)
{
    int i = ref_index(h);

    ++g_release_calls;
    if (i < 0 || g_refs[i].n == 0u) {
        return E_STALE_HANDLE; /* never let the language count go negative */
    }
    --g_refs[i].n;
    if (g_refs[i].n == 0u) {
        ++g_free_calls;
    }
    return LV_OK;
}
static uint32_t stub_refcount(const lv_handle *h)
{
    int i = ref_index(h);

    return (i < 0) ? 0u : g_refs[i].n;
}

static const lv_bridge_ops g_ops = { "python", stub_attach, stub_detach, stub_retain,
                                     stub_release, stub_refcount };

static lv_arena *g_arena;
static lv_handletab *g_ht;
static lv_handle g_h[3];

static void reset_stub(void)
{
    (void)memset(g_refs, 0, sizeof g_refs);
    g_attach_calls = 0u;
    g_detach_calls = 0u;
    g_retain_calls = 0u;
    g_release_calls = 0u;
    g_free_calls = 0u;
    g_next_token = (void *)(uintptr_t)0x1000u;
    g_last_token = NULL;
    g_detach_arg = NULL;
}

int main(void)
{
    lv_bridge *b;
    unsigned round;

    g_arena = lv_arena_create((size_t)4u << 20);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }
    g_ht = lv_ht_create(g_arena, 16u);
    ADV(g_ht != NULL);
    if (g_ht == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    {
        unsigned i;
        for (i = 0u; i < 3u; ++i) {
            ADV(lv_ht_insert(g_ht, KIND_READ, &g_h[i]) == LV_OK);
        }
    }

    reset_stub();
    b = lv_bridge_create(g_arena, 2u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_register(b, &g_ops) == LV_OK);

    /* ---------------- 32 cycles: in/out +/-1, detach reachable only at zero ---------- */
    for (round = 0u; round < 32u; ++round) {
        unsigned base_free = g_free_calls;

        ADV(lv_bridge_attach(b, "python") == LV_OK);
        ADV(g_attach_calls == round + 1u);
        ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);

        /* two refs on h0, one on h1 */
        ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
        ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
        ADV(lv_bridge_transfer_in(b, "python", &g_h[1]) == LV_OK);
        ADV(stub_refcount(&g_h[0]) == 2u);
        ADV(stub_refcount(&g_h[1]) == 1u);
        ADV(total_refs() == 3u);
        /* with references outstanding, detach must be refused without calling detach */
        ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
        ADV(g_detach_calls == round);
        ADV(total_refs() == 3u);

        /* -1, -1, -1 */
        ADV(lv_bridge_transfer_out(b, "python", &g_h[1]) == LV_OK);
        ADV(stub_refcount(&g_h[1]) == 0u);
        ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
        ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
        ADV(stub_refcount(&g_h[0]) == 0u);
        ADV(total_refs() == 0u);
        /* one language-side free per handle that reached zero */
        ADV(g_free_calls == base_free + 2u);
        /* now detach is the inverse of attach and receives the exact token */
        ADV(lv_bridge_detach(b, "python") == LV_OK);
        ADV(g_detach_calls == round + 1u); /* refused detach never runs the inverse */
        ADV(g_detach_arg == g_last_token);
        ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);
        /* detached: transfer must not reach the language */
        {
            unsigned retain_before = g_retain_calls;
            ADV(lv_bridge_transfer_in(b, "python", &g_h[2]) == E_NOT_READY);
            ADV(g_retain_calls == retain_before);
            ADV(total_refs() == 0u);
        }
        g_next_token = (void *)(uintptr_t)(0x1000u + ((round + 1u) * 0x10u));
    }
    ADV(g_retain_calls == 32u * 3u);
    ADV(g_release_calls == 32u * 3u);

    /* ---------------- leak one reference: detach must refuse, not silently drop ------- */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    {
        unsigned release_before = g_release_calls;
        unsigned detach_before = g_detach_calls;
        ADV(lv_bridge_transfer_in(b, "python", &g_h[2]) == LV_OK);
        ADV(total_refs() == 1u);
        ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
        ADV(g_detach_calls == detach_before);      /* the inverse was not run */
        ADV(g_release_calls == release_before);    /* nothing was silently released */
        ADV(stub_refcount(&g_h[2]) == 1u);         /* the language still holds it */
        ADV(lv_bridge_transfer_out(b, "python", &g_h[2]) == LV_OK);
        ADV(total_refs() == 0u);
        ADV(lv_bridge_detach(b, "python") == LV_OK);
    }

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: 32 in/out +/-1 cycles + leak-then-detach, %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
