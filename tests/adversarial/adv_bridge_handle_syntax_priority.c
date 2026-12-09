/* adv_bridge_handle_syntax_priority.c -- B8v falsification: handle validity boundary
 *
 * Claim under attack (bridge.h:41-49 "句柄无效 -> E_STALE_HANDLE"; B8-b D-5/C-I3/G70):
 * the handle error has priority over the lifecycle gates (I2 first), but the bridge has
 * no handle table, so only syntactic invalidity (NULL / resource_id==0 / gen==0) is
 * detectable. A semantically invalid but syntactically valid handle is accepted.
 *
 * Part 1: every syntactic-invalid shape must be E_STALE_HANDLE in every lifecycle state,
 * before/after attach, and must not call the language retain/release; the language gate
 * (unregistered language -> E_TYPE_MISMATCH) stays first.
 * Part 2: a forged handle (never issued by the handle table) and an unknown type are
 * accepted - counterexample to the literal "invalid handle -> E_STALE_HANDLE" claim.
 * This is the registered interface boundary G70 (no handle table parameter), reported as
 * a false-green: the bridge cannot be the handle-validity authority.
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

static unsigned g_retain_calls;
static unsigned g_release_calls;
static unsigned g_attach_calls;
static unsigned g_detach_calls;

static lv_err stub_attach(void **out_rt) { ++g_attach_calls; *out_rt = (void *)(uintptr_t)0x55u; return LV_OK; }
static lv_err stub_detach(void *rt) { (void)rt; ++g_detach_calls; return LV_OK; }
static lv_err stub_retain(const lv_handle *h) { (void)h; ++g_retain_calls; return LV_OK; }
static lv_err stub_release(const lv_handle *h) { (void)h; ++g_release_calls; return LV_OK; }
static uint32_t stub_refcount(const lv_handle *h) { (void)h; return 0u; }

static const lv_bridge_ops g_ops = { "python", stub_attach, stub_detach, stub_retain,
                                     stub_release, stub_refcount };

static lv_arena *g_arena;
static lv_handletab *g_ht;
static lv_handle g_valid;
static uint64_t g_epoch;

static void check_invalid_everywhere(lv_bridge *b, const lv_handle *bad, const char *what)
{
    unsigned r0 = g_retain_calls;
    unsigned r1 = g_release_calls;

    /* registered + not attached */
    ADV(lv_bridge_transfer_in(b, "python", bad) == E_STALE_HANDLE);
    ADV(lv_bridge_transfer_out(b, "python", bad) == E_STALE_HANDLE);

    /* registered + attached */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(lv_bridge_transfer_in(b, "python", bad) == E_STALE_HANDLE);
    ADV(lv_bridge_transfer_out(b, "python", bad) == E_STALE_HANDLE);

    /* detached again */
    ADV(lv_bridge_detach(b, "python") == LV_OK);
    ADV(lv_bridge_transfer_in(b, "python", bad) == E_STALE_HANDLE);

    /* the language side was never asked to retain/release a syntactically bad handle */
    ADV(g_retain_calls == r0);
    ADV(g_release_calls == r1);
    (void)what;
}

int main(void)
{
    lv_bridge *b;
    lv_handle bad;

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
    ADV(lv_ht_insert(g_ht, KIND_READ, &g_valid) == LV_OK);
    g_epoch = lv_ht_epoch(g_ht);

    b = lv_bridge_create(g_arena, 2u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_register(b, &g_ops) == LV_OK);

    /* ---- 1. the language gate is first: unregistered language + bad handle ---- */
    ADV(lv_bridge_transfer_in(b, "lua", NULL) == E_TYPE_MISMATCH);
    ADV(lv_bridge_transfer_in(b, "lua", &g_valid) == E_TYPE_MISMATCH);

    /* ---- 2. NULL / zero / rid==0 / gen==0 are syntactic invalidity in every state ---- */
    ADV(lv_bridge_transfer_in(b, "python", NULL) == E_STALE_HANDLE);
    ADV(lv_bridge_transfer_out(b, "python", NULL) == E_STALE_HANDLE);

    (void)memset(&bad, 0, sizeof bad);
    check_invalid_everywhere(b, &bad, "all-zero");

    bad = (lv_handle){ g_epoch, 0u, 1u, 0u }; /* resource_id == 0 is the table sentinel */
    check_invalid_everywhere(b, &bad, "rid==0");

    bad = (lv_handle){ g_epoch, 1u, 0u, 0u }; /* gen 0 = never allocated */
    check_invalid_everywhere(b, &bad, "gen==0");

    /* epoch is not part of the syntactic check (no table): epoch 0 is accepted below */

    /* ---- 3. a real handle is accepted, balanced, detach works ---- */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(lv_bridge_transfer_in(b, "python", &g_valid) == LV_OK);
    ADV(lv_bridge_transfer_out(b, "python", &g_valid) == LV_OK);
    ADV(lv_bridge_detach(b, "python") == LV_OK);

    /* ---- 4. forged / unknown-type handles are accepted: no semantic validity ---- */
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    {
        lv_handle forged = { g_epoch, 99999u, 1u, 0u };  /* resource id far beyond the table */
        lv_handle unknown_type = { g_epoch, g_valid.resource_id, g_valid.gen, 0xFFFFFFFFu };
        lv_handle wrong_epoch = { g_epoch + 777u, g_valid.resource_id, g_valid.gen, 0u };
        lv_handle zero_epoch = { 0u, 1u, 1u, 0u };       /* epoch 0 is never issued */

        /* ATTACK RESULT: the bridge accepts all three (it has no handle table). */
        ADV(lv_bridge_transfer_in(b, "python", &forged) == LV_OK);
        ADV(lv_bridge_transfer_out(b, "python", &forged) == LV_OK);
        ADV(lv_bridge_transfer_in(b, "python", &unknown_type) == LV_OK);
        ADV(lv_bridge_transfer_out(b, "python", &unknown_type) == LV_OK);
        ADV(lv_bridge_transfer_in(b, "python", &wrong_epoch) == LV_OK);
        ADV(lv_bridge_transfer_out(b, "python", &wrong_epoch) == LV_OK);
        ADV(lv_bridge_transfer_in(b, "python", &zero_epoch) == LV_OK);
        ADV(lv_bridge_transfer_out(b, "python", &zero_epoch) == LV_OK);
    }
    ADV(lv_bridge_detach(b, "python") == LV_OK);
    ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: syntactic handle invalidity has I2 priority; semantic validity not "
                 "checkable (G70), %d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}