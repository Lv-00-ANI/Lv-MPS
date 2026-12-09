/* adv_bridge_constraints_three_state.c -- B8v falsification: dumb-bridge constraints check
 *
 * Claim under attack (bridge.h:62-67; B8-b claim row 7 / D-9): lv_bridge_check_constraints
 * returns a three-valued judgement: UNDECIDABLE for missing input / unknown object (never
 * degraded to PROBLEM or LEGAL), PROBLEM when a C1/C2/C3 carrier is broken, LEGAL when all
 * measured carriers hold. B8-b also claims C3/I3 are "not violated because there is no
 * write path" (registered boundary G73) and PROBLEM is only reachable through white-box
 * corruption (D-9/D-11).
 *
 * Attack: the full input domain; lifecycle states that must stay LEGAL (detached,
 * attached, refs outstanding); a pure-observer check (the language side is never called);
 * and the three carrier corruptions via the test-only injection entry.
 * False-green note: LEGAL at a detached bridge with zero retain/release calls means
 * "no write path was exercised", not "I3 was verified" - pinned, reported as G73.
 */
#include "bridge/bridge.h"
#include "lv_mps.h"

#include <stdio.h>
#include <string.h>

/* test-only internal symbol of src/bridge/bridge.c (not a public ABI; same precedent as
 * lv_host__inject_state). Injection codes must match the implementation constants. */
extern lv_err lv_bridge__inject(lv_bridge *b, const char *lang, int which);
#define INJ_C1_NO_HANDLE_OPS 1
#define INJ_C2_RETAINED_RT   2
#define INJ_C3_NO_ARENA      3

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
static unsigned g_retain_calls;
static unsigned g_release_calls;
static unsigned g_detach_calls;

static lv_err stub_attach(void **out_rt) { ++g_attach_calls; *out_rt = (void *)(uintptr_t)0x42u; return LV_OK; }
static lv_err stub_detach(void *rt) { (void)rt; ++g_detach_calls; return LV_OK; }
static lv_err stub_retain(const lv_handle *h) { (void)h; ++g_retain_calls; return LV_OK; }
static lv_err stub_release(const lv_handle *h) { (void)h; ++g_release_calls; return LV_OK; }
static uint32_t stub_refcount(const lv_handle *h) { (void)h; return 0u; }

static const lv_bridge_ops g_ops = { "python", stub_attach, stub_detach, stub_retain,
                                     stub_release, stub_refcount };

static lv_arena *g_arena;
static lv_handletab *g_ht;
static lv_handle g_h;

static void no_language_calls_during_check(lv_bridge *b)
{
    unsigned a = g_attach_calls;
    unsigned r = g_retain_calls;
    unsigned o = g_release_calls;
    unsigned d = g_detach_calls;

    ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);
    ADV(g_attach_calls == a && g_retain_calls == r && g_release_calls == o &&
        g_detach_calls == d);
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

    /* ---- 1. UNDECIDABLE domain (input missing / object absent) ---- */
    ADV(lv_bridge_check_constraints(NULL, "python") == TRI_UNDECIDABLE);
    {
        lv_bridge *empty = lv_bridge_create(g_arena, 2u);
        ADV(empty != NULL);
        if (empty != NULL) {
            ADV(lv_bridge_check_constraints(empty, NULL) == TRI_UNDECIDABLE);
            ADV(lv_bridge_check_constraints(empty, "python") == TRI_UNDECIDABLE);
        }
    }
    b = lv_bridge_create(g_arena, 2u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_check_constraints(b, "python") == TRI_UNDECIDABLE); /* not registered */
    ADV(lv_bridge_check_constraints(b, "") == TRI_UNDECIDABLE);
    ADV(lv_bridge_check_constraints(b, "ruby") == TRI_UNDECIDABLE);
    ADV(lv_bridge_register(b, &g_ops) == LV_OK);
    ADV(lv_bridge_check_constraints(b, "ruby") == TRI_UNDECIDABLE);

    /* ---- 2. LEGAL in every normal lifecycle state, and the check is read-only ---- */
    no_language_calls_during_check(b); /* registered, detached */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    no_language_calls_during_check(b); /* attached */
    ADV(lv_bridge_transfer_in(b, "python", &g_h) == LV_OK);
    no_language_calls_during_check(b); /* one ref outstanding */
    ADV(lv_bridge_transfer_out(b, "python", &g_h) == LV_OK);
    no_language_calls_during_check(b);
    ADV(lv_bridge_detach(b, "python") == LV_OK);
    no_language_calls_during_check(b); /* detached again */

    /* ---- 3. each carrier corruption is PROBLEM (white-box injection only) ---- */
    {
        lv_bridge *c1 = lv_bridge_create(g_arena, 2u);
        lv_bridge *c2 = lv_bridge_create(g_arena, 2u);
        lv_bridge *c3 = lv_bridge_create(g_arena, 2u);

        ADV(c1 != NULL && c2 != NULL && c3 != NULL);
        if (c1 != NULL) {
            ADV(lv_bridge_register(c1, &g_ops) == LV_OK);
            ADV(lv_bridge_check_constraints(c1, "python") == TRI_LEGAL);
            ADV(lv_bridge__inject(c1, "python", INJ_C1_NO_HANDLE_OPS) == LV_OK);
            ADV(lv_bridge_check_constraints(c1, "python") == TRI_PROBLEM);
        }
        if (c2 != NULL) {
            ADV(lv_bridge_register(c2, &g_ops) == LV_OK);
            ADV(lv_bridge_attach(c2, "python") == LV_OK);
            ADV(lv_bridge__inject(c2, "python", INJ_C2_RETAINED_RT) == LV_OK);
            ADV(lv_bridge_check_constraints(c2, "python") == TRI_PROBLEM);
        }
        if (c3 != NULL) {
            ADV(lv_bridge_register(c3, &g_ops) == LV_OK);
            ADV(lv_bridge__inject(c3, "python", INJ_C3_NO_ARENA) == LV_OK);
            ADV(lv_bridge_check_constraints(c3, "python") == TRI_PROBLEM);
        }
        /* injection entry input domain: unknown language / unknown code do not corrupt */
        ADV(lv_bridge__inject(b, "ruby", INJ_C1_NO_HANDLE_OPS) == E_STALE_HANDLE);
        ADV(lv_bridge__inject(b, "python", 99) == E_INTERNAL);
        ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);
    }

    /* ---- 4. observation interfaces ---- */
    ADV(lv_bridge_count(b) == 1u);
    ADV(lv_bridge_count(NULL) == 0u);
    ADV(lv_bridge_lang_at(b, 0u) != NULL);
    ADV(strcmp(lv_bridge_lang_at(b, 0u), "python") == 0);
    ADV(lv_bridge_lang_at(b, 1u) == NULL);
    ADV(lv_bridge_lang_at(b, 0xFFFFFFFFu) == NULL);
    ADV(lv_bridge_lang_at(NULL, 0u) == NULL);

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: constraints three-state domain + read-only check + carrier "
                 "corruption, %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
