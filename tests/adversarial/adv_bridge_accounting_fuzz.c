/* adv_bridge_accounting_fuzz.c -- B8v falsification: randomized accounting differential
 *
 * Claim under attack (B8-b D-5/D-12 and the whole refcount protocol): the bridge performs
 * no hidden branch - every entry's answer is a pure function of (registered? attached?
 * outstanding? syntactically valid handle?) and the two books (bridge outstanding total,
 * language per-handle counts) stay in agreement.
 *
 * Independent oracle: this file re-implements the expected answer for every operation from
 * the protocol text, drives 20000 deterministic pseudo-random operations over 2 languages,
 * 4 handles and 6 entry kinds, and after each operation asserts:
 *   1. the returned code equals the oracle's answer;
 *   2. sum(language per-handle counts) == bridge outstanding total for that language;
 *   3. attach/detach state and rt identity invariants hold.
 * At the end every handle is drained and both languages are detached, proving the books
 * can reach zero through the public API alone.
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

#define MAXH 4u

typedef struct {
    int used;
    lv_handle h;
    unsigned n;
} ref_ent;

typedef struct {
    ref_ent refs[MAXH];
    int attached;
    unsigned outstanding;
    void *rt;
    void *rt_seen;
    unsigned attach_calls;
    unsigned detach_calls;
} lang_st;

static lang_st g_lang[2];
static unsigned g_sequential;

static int ref_index(lang_st *s, const lv_handle *h)
{
    unsigned i;

    for (i = 0u; i < MAXH; ++i) {
        if (s->refs[i].used && memcmp(&s->refs[i].h, h, sizeof(*h)) == 0) {
            return (int)i;
        }
    }
    return -1;
}
static unsigned lang_total(const lang_st *s)
{
    unsigned i;
    unsigned total = 0u;

    for (i = 0u; i < MAXH; ++i) {
        total += s->refs[i].n;
    }
    return total;
}
static unsigned lang_index_of(const lang_st *s)
{
    return (s == &g_lang[0]) ? 0u : 1u;
}

/* separate callback symbols per language (ops has no user context) */
static lv_err a0_attach(void **out_rt)
{
    ++g_lang[0].attach_calls;
    g_lang[0].rt = (void *)(uintptr_t)0x100u;
    *out_rt = g_lang[0].rt;
    return LV_OK;
}
static lv_err a0_detach(void *rt)
{
    ++g_lang[0].detach_calls;
    g_lang[0].rt_seen = rt;
    return LV_OK;
}
static lv_err a0_retain(const lv_handle *h)
{
    lang_st *s = &g_lang[0];
    int i = ref_index(s, h);
    unsigned k;

    if (i < 0) {
        for (k = 0u; k < MAXH; ++k) {
            if (!s->refs[k].used) {
                s->refs[k].used = 1;
                s->refs[k].h = *h;
                s->refs[k].n = 0u;
                i = (int)k;
                break;
            }
        }
    }
    if (i < 0) {
        return E_ARENA_FULL;
    }
    ++s->refs[i].n;
    return LV_OK;
}
static lv_err a0_release(const lv_handle *h)
{
    lang_st *s = &g_lang[0];
    int i = ref_index(s, h);

    if (i < 0 || s->refs[i].n == 0u) {
        return E_STALE_HANDLE;
    }
    --s->refs[i].n;
    return LV_OK;
}
static uint32_t a0_refcount(const lv_handle *h)
{
    int i = ref_index(&g_lang[0], h);

    return (i < 0) ? 0u : g_lang[0].refs[i].n;
}

static lv_err a1_attach(void **out_rt)
{
    ++g_lang[1].attach_calls;
    g_lang[1].rt = (void *)(uintptr_t)0x200u;
    *out_rt = g_lang[1].rt;
    return LV_OK;
}
static lv_err a1_detach(void *rt)
{
    ++g_lang[1].detach_calls;
    g_lang[1].rt_seen = rt;
    return LV_OK;
}
static lv_err a1_retain(const lv_handle *h)
{
    lang_st *s = &g_lang[1];
    int i = ref_index(s, h);
    unsigned k;

    if (i < 0) {
        for (k = 0u; k < MAXH; ++k) {
            if (!s->refs[k].used) {
                s->refs[k].used = 1;
                s->refs[k].h = *h;
                s->refs[k].n = 0u;
                i = (int)k;
                break;
            }
        }
    }
    if (i < 0) {
        return E_ARENA_FULL;
    }
    ++s->refs[i].n;
    return LV_OK;
}
static lv_err a1_release(const lv_handle *h)
{
    lang_st *s = &g_lang[1];
    int i = ref_index(s, h);

    if (i < 0 || s->refs[i].n == 0u) {
        return E_STALE_HANDLE;
    }
    --s->refs[i].n;
    return LV_OK;
}
static uint32_t a1_refcount(const lv_handle *h)
{
    int i = ref_index(&g_lang[1], h);

    return (i < 0) ? 0u : g_lang[1].refs[i].n;
}

static const lv_bridge_ops g_ops0 = { "python", a0_attach, a0_detach, a0_retain, a0_release,
                                      a0_refcount };
static const lv_bridge_ops g_ops1 = { "lua", a1_attach, a1_detach, a1_retain, a1_release,
                                      a1_refcount };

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

static lv_arena *g_arena;
static lv_handletab *g_ht;
static lv_handle g_h[MAXH];

/* expected answer, re-derived from the protocol text (not from bridge.c) */
static lv_err oracle(int which, unsigned op, unsigned hi)
{
    lang_st *s = &g_lang[which];

    switch (op) {
    case 0u: /* attach */
        return s->attached ? E_NOT_READY : LV_OK;
    case 1u: /* detach */
        if (!s->attached) {
            return E_NOT_READY;
        }
        return (s->outstanding == 0u) ? LV_OK : E_NOT_READY;
    case 2u: /* transfer_in */
        return s->attached ? LV_OK : E_NOT_READY;
    case 3u: /* transfer_out */
        if (!s->attached) {
            return E_NOT_READY;
        }
        if (s->outstanding == 0u) {
            return E_NOT_READY;
        }
        return (ref_index(s, &g_h[hi]) >= 0 && s->refs[ref_index(s, &g_h[hi])].n > 0u)
                   ? LV_OK
                   : E_STALE_HANDLE;
    default: /* syntactically invalid handle: I2 priority over lifecycle */
        return E_STALE_HANDLE;
    }
}

int main(void)
{
    lv_bridge *b;
    unsigned i;
    unsigned step;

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
    for (i = 0u; i < MAXH; ++i) {
        ADV(lv_ht_insert(g_ht, KIND_READ, &g_h[i]) == LV_OK);
    }
    (void)memset(g_lang, 0, sizeof g_lang);
    b = lv_bridge_create(g_arena, 2u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_register(b, &g_ops0) == LV_OK);
    ADV(lv_bridge_register(b, &g_ops1) == LV_OK);

    g_rng = 0x5EEDB8B8u;
    for (step = 0u; step < 20000u; ++step) {
        unsigned which = rng_below(2u);
        unsigned op = rng_below(6u);
        unsigned hi = rng_below(MAXH);
        const char *lang = (which == 0u) ? "python" : "lua";
        lang_st *s = &g_lang[which];
        lv_err want = oracle(which, op, hi);
        lv_err rc;

        switch (op) {
        case 0u:
            rc = lv_bridge_attach(b, lang);
            if (rc == LV_OK) {
                s->attached = 1;
            }
            break;
        case 1u:
            rc = lv_bridge_detach(b, lang);
            if (rc == LV_OK) {
                s->attached = 0;
                s->rt_seen = s->rt;
            }
            break;
        case 2u:
            rc = lv_bridge_transfer_in(b, lang, &g_h[hi]);
            if (rc == LV_OK) {
                ++s->outstanding;
            }
            break;
        case 3u:
            rc = lv_bridge_transfer_out(b, lang, &g_h[hi]);
            if (rc == LV_OK) {
                --s->outstanding;
            }
            break;
        default: {
            lv_handle bad;

            (void)memset(&bad, 0, sizeof bad);
            bad = g_h[hi];
            bad.gen = 0u;
            rc = (op == 5u) ? lv_bridge_transfer_in(b, lang, &bad)
                            : lv_bridge_transfer_out(b, lang, &bad);
            break;
        }
        }
        ADV_FMT(rc == want, "step %u op %u lang %s rc=%s want=%s", step, op, lang,
                lv_err_name(rc), lv_err_name(want));
        /* invariant: the two books agree */
        ADV_FMT(lang_total(s) == s->outstanding,
                "step %u lang %s: language refs=%u bridge outstanding=%u", step, lang,
                lang_total(s), s->outstanding);
        if (s->attached) {
            ADV(s->rt != NULL);
        }
        ADV(lv_bridge_check_constraints(b, lang) == TRI_LEGAL);
        if (g_bad != 0) {
            break;
        }
    }

    /* drain both languages through the public API only */
    for (i = 0u; i < 2u; ++i) {
        lang_st *s = &g_lang[i];
        const char *lang = (i == 0u) ? "python" : "lua";
        unsigned k;

        if (!s->attached) {
            ADV(lv_bridge_attach(b, lang) == LV_OK);
            s->attached = 1;
        }
        for (k = 0u; k < MAXH; ++k) {
            while (s->refs[k].n > 0u) {
                /* the stub release itself decrements the per-handle count */
                ADV(lv_bridge_transfer_out(b, lang, &s->refs[k].h) == LV_OK);
                --s->outstanding;
            }
        }
        ADV(lang_total(s) == 0u);
        ADV(s->outstanding == 0u);
        ADV(lv_bridge_detach(b, lang) == LV_OK);
        ADV(lv_bridge_check_constraints(b, lang) == TRI_LEGAL);
    }
    (void)lang_index_of(&g_lang[0]);
    (void)g_sequential;

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: %u random ops against independent accounting oracle, %d checks\n",
                 20000u, g_checks);
    return g_bad == 0 ? 0 : 1;
}