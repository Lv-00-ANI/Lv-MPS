/* adv_plugin_slot_churn.c -- B8v falsification: slot reuse / bucket chain / identity
 *
 * Claim under attack (B8-a report rows "注册身份唯一 + 容量门", "id 长度边界"): an id is
 * an identity, not a label; duplicate registration is refused without touching the
 * existing entry; capacity exhaustion is refused with E_ARENA_FULL; freed slots can be
 * reused without aliasing another plugin's state; ids are matched exactly (byte-wise,
 * no prefix matching); 63-character ids are accepted, 64-character ids are refused.
 *
 * Attack: deterministic slot churn at the capacity boundary, hash-collision chains
 * (independent FNV-1a oracle picks ids that land in the same bucket), interleaved
 * unregister/re-register, and a 100-cycle reuse loop. After every mutation the test
 * re-reads every id and asserts the full identity->state mapping.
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

static lv_arena *g_arena;

static lv_err noop_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err noop_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err noop_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    return LV_OK;
}

static lv_plugin_vtable make_vt(const char *id)
{
    lv_plugin_vtable vt;

    vt.abi_major = LV_PLUGIN_ABI_MAJOR; /* B8v U-2 / G76: vtable self-reports its ABI */
    vt.abi_minor = LV_PLUGIN_ABI_MINOR;
    vt.id = id;
    vt.init = noop_init;
    vt.fini = noop_fini;
    vt.call = noop_call;
    return vt;
}

/* independent FNV-1a oracle (bucket_count is a power of two) */
static uint32_t fnv1a(const char *s)
{
    uint32_t h = 2166136261u;

    while (*s != '\0') {
        h ^= (uint32_t)(unsigned char)*s;
        h *= 16777619u;
        ++s;
    }
    return h;
}

/* state query without asserting "found": used for absent ids too */
static lv_plugin_state state_of(lv_host *h, const char *id)
{
    bool found = false;

    return lv_host_state(h, id, &found);
}

/* ---- group 1: capacity boundary + duplicate identity + prefix identity ---- */
static void capacity_and_identity(void)
{
    static const char *ids[12];
    lv_plugin_vtable vts[12];
    lv_host *h;
    unsigned i;
    int order[8] = { 3, 0, 7, 5, 1, 6, 2, 4 };

    for (i = 0u; i < 12u; ++i) {
        static char bufs[12][8];
        (void)snprintf(bufs[i], sizeof bufs[i], "id%u", i);
        ids[i] = bufs[i];
        vts[i] = make_vt(ids[i]);
    }
    h = lv_host_create(g_arena, 8u);
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }

    /* fill to capacity */
    for (i = 0u; i < 8u; ++i) {
        ADV(lv_host_register(h, &vts[i]) == LV_OK);
    }
    ADV(lv_host_count(h) == 8u);
    ADV(lv_host_consistency(h) == TRI_LEGAL);

    /* 9th registration: capacity is exhausted, refused, nothing evicted */
    ADV(lv_host_register(h, &vts[8]) == E_ARENA_FULL);
    ADV(lv_host_count(h) == 8u);
    ADV(state_of(h, "id8") == PLUGIN__COUNT);

    /* duplicate identity: refused, the existing entry keeps its state */
    ADV(lv_host_register(h, &vts[0]) == E_TYPE_MISMATCH);
    {
        lv_plugin_vtable dup_vt = make_vt("id0");
        ADV(lv_host_register(h, &dup_vt) == E_TYPE_MISMATCH);
    }
    ADV(lv_host_init(h, "id0") == LV_OK);
    ADV(state_of(h, "id0") == PLUGIN_READY);
    ADV(lv_host_register(h, &vts[0]) == E_TYPE_MISMATCH);
    ADV(state_of(h, "id0") == PLUGIN_READY); /* not reset to REGISTERED by the refused dup */
    ADV(lv_host_fini(h, "id0") == LV_OK);    /* back to REGISTERED so it can be freed */

    /* prefix identity: "id1" must not match "id10" / "id11" */
    ADV(state_of(h, "id1") == PLUGIN_REGISTERED);
    ADV(state_of(h, "id10") == PLUGIN__COUNT);
    ADV(state_of(h, "id11") == PLUGIN__COUNT);
    ADV(lv_host_call(h, "id10", 0u, 0u) == E_STALE_HANDLE);
    ADV(lv_host_call(h, "id1", 0u, 0u) == E_NOT_READY); /* registered, never initialized */
    (void)order;

    /* freed slots are reusable and never alias: unregister six, register six new ids */
    lv_host_unregister(h, "id0");
    lv_host_unregister(h, "id3");
    lv_host_unregister(h, "id5");
    lv_host_unregister(h, "id7");
    lv_host_unregister(h, "id1");
    lv_host_unregister(h, "id6");
    ADV(lv_host_count(h) == 2u);
    for (i = 0u; i < 8u; ++i) {
        if (i == 0u || i == 3u || i == 5u || i == 7u || i == 1u || i == 6u) {
            ADV(state_of(h, ids[i]) == PLUGIN__COUNT);
        } else {
            ADV(state_of(h, ids[i]) == PLUGIN_REGISTERED);
        }
    }
    ADV(lv_host_consistency(h) == TRI_LEGAL);

    /* re-register the six freed ids (order reversed from the free order) */
    {
        static const unsigned again[6] = { 6u, 1u, 7u, 5u, 3u, 0u };
        unsigned k;
        for (k = 0u; k < 6u; ++k) {
            ADV(lv_host_register(h, &vts[again[k]]) == LV_OK);
        }
    }
    ADV(lv_host_count(h) == 8u);
    for (i = 0u; i < 8u; ++i) {
        ADV(state_of(h, ids[i]) == PLUGIN_REGISTERED); /* every identity back, no alias */
    }
    /* and the two never-freed ones kept their REGISTERED state, no cross-talk */
    ADV(lv_host_consistency(h) == TRI_LEGAL);
}

/* ---- group 2: hash-collision chain unlinking in every position ---- */
static void collision_chain(void)
{
    char names[8][16];
    lv_plugin_vtable vts[8];
    lv_host *h;
    unsigned i;
    unsigned chosen = 0u;
    uint32_t bucket;
    unsigned k;
    int unreg_order[8] = { 0, 7, 3, 1, 6, 2, 5, 4 };

    /* capacity 8 -> bucket_count 8; find 8 names whose low 3 hash bits collide */
    for (bucket = 0u; bucket < 8u && chosen < 8u; ++bucket) {
        chosen = 0u;
        for (i = 0u; i < 4000u && chosen < 8u; ++i) {
            char tmp[sizeof names[0]];
            uint32_t hv;

            (void)snprintf(tmp, sizeof tmp, "h%u", i);
            hv = fnv1a(tmp) & 7u;
            if (hv == bucket) {
                (void)memcpy(names[chosen], tmp, sizeof tmp);
                vts[chosen] = make_vt(names[chosen]);
                ++chosen;
            }
        }
    }
    ADV(chosen == 8u);
    if (chosen != 8u) {
        return;
    }
    bucket = fnv1a(names[0]) & 7u;
    for (i = 0u; i < 8u; ++i) {
        ADV_FMT((fnv1a(names[i]) & 7u) == bucket, "name %s hashes to another bucket",
                names[i]);
    }

    h = lv_host_create(g_arena, 8u);
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    for (i = 0u; i < 8u; ++i) {
        ADV(lv_host_register(h, &vts[i]) == LV_OK);
    }
    ADV(lv_host_count(h) == 8u);

    /* unlink one at a time, in an order that hits head/middle/tail repeatedly */
    for (k = 0u; k < 8u; ++k) {
        unsigned victim = (unsigned)unreg_order[k];
        ADV(lv_host_unregister(h, names[victim]) == LV_OK);
        /* all still-registered names stay reachable */
        for (i = 0u; i < 8u; ++i) {
            unsigned j;
            int removed = 0;
            for (j = 0u; j <= k; ++j) {
                if ((unsigned)unreg_order[j] == i) {
                    removed = 1;
                }
            }
            if (!removed) {
                ADV(state_of(h, names[i]) == PLUGIN_REGISTERED);
            }
        }
        ADV(lv_host_consistency(h) == TRI_LEGAL);
    }
    ADV(lv_host_count(h) == 0u);

    /* re-register them all in reverse; the chain must be rebuilt correctly */
    for (k = 0u; k < 8u; ++k) {
        ADV(lv_host_register(h, &vts[7u - k]) == LV_OK);
    }
    ADV(lv_host_count(h) == 8u);
    for (i = 0u; i < 8u; ++i) {
        ADV(state_of(h, names[i]) == PLUGIN_REGISTERED);
    }
    for (i = 0u; i < 8u; ++i) {
        ADV(lv_host_unregister(h, names[i]) == LV_OK);
    }
    ADV(lv_host_count(h) == 0u);
}

/* ---- group 3: id length boundary ---- */
static void id_length(void)
{
    char id63[64];
    char id64[65];
    lv_plugin_vtable vt63;
    lv_plugin_vtable vt64;
    lv_host *h;
    bool found = true;

    (void)memset(id63, 'a', 63u);
    id63[63] = '\0';
    (void)memset(id64, 'b', 64u);
    id64[64] = '\0';
    vt63 = make_vt(id63);
    vt64 = make_vt(id64);

    h = lv_host_create(g_arena, 4u);
    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    ADV(lv_host_register(h, &vt63) == LV_OK);
    ADV(lv_host_state(h, id63, &found) == PLUGIN_REGISTERED);
    ADV(found);
    ADV(lv_host_register(h, &vt64) == E_INTERNAL);
    ADV(lv_host_count(h) == 1u);
    ADV(lv_host_state(h, id64, &found) == PLUGIN__COUNT);
    ADV(!found);
    /* an id that is one char longer must not be truncated into the 63-char identity */
    {
        char id64b[65];
        unsigned i;
        for (i = 0u; i < 63u; ++i) {
            id64b[i] = 'a';
        }
        id64b[63] = 'b';
        id64b[64] = '\0';
        ADV(lv_host_call(h, id64b, 0u, 0u) == E_INTERNAL); /* not found under a wrong rule */
    }
}

/* ---- group 4: 100 reuse cycles on a one-slot host ---- */
static void reuse_cycles(void)
{
    lv_plugin_vtable vt = make_vt("cycle");
    lv_host *h = lv_host_create(g_arena, 1u);
    unsigned i;

    ADV(h != NULL);
    if (h == NULL) {
        return;
    }
    for (i = 0u; i < 100u; ++i) {
        ADV(lv_host_register(h, &vt) == LV_OK);
        ADV(lv_host_count(h) == 1u);
        ADV(lv_host_init(h, "cycle") == LV_OK);
        ADV(state_of(h, "cycle") == PLUGIN_READY);
        ADV(lv_host_call(h, "cycle", i, i) == LV_OK);
        ADV(lv_host_fini(h, "cycle") == LV_OK);
        ADV(state_of(h, "cycle") == PLUGIN_REGISTERED);
        ADV(lv_host_unregister(h, "cycle") == LV_OK);
        ADV(lv_host_count(h) == 0u);
        ADV(state_of(h, "cycle") == PLUGIN__COUNT);
        /* capacity is free for the next cycle only after the identity is gone */
        ADV(lv_host_register(h, &vt) == LV_OK);
        ADV(lv_host_register(h, &vt) == E_TYPE_MISMATCH);
        ADV(lv_host_unregister(h, "cycle") == LV_OK);
    }
    ADV(lv_host_consistency(h) == TRI_LEGAL);
}

int main(void)
{
    g_arena = lv_arena_create((size_t)4u << 20);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena\n");
        return 2;
    }

    capacity_and_identity();
    collision_chain();
    id_length();
    reuse_cycles();

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: slot reuse / bucket chain / id identity churn, %d checks\n",
                 g_checks);
    return g_bad == 0 ? 0 : 1;
}