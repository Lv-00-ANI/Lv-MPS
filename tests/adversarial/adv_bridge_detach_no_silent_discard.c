/* adv_bridge_detach_no_silent_discard.c -- B8v falsification: silent discard on detach
 *
 * Claim under attack (bridge.h:51-52 "detach 前必须所有引用计数归零; detach 时仍有人
 * 持有 -> E_NOT_READY (不静默丢弃)"; B8-b claim row 5): a detach that still has
 * outstanding references must be refused, and the bridge must not release/detach on the
 * caller's behalf. "Silent discard" is the archetypal bridge bug: it looks like success,
 * leaks, and leaves no trace.
 *
 * Part 1 (strict language side, the claimed contract): leak patterns across handles and
 * languages; detach must be E_NOT_READY with zero language detach/release calls, the
 * language-side counts must be unchanged, and the bridge must remain usable afterwards.
 * Part 2 (lenient language side): a language whose release accepts a mismatched handle.
 * After 裁定 U-3 (per-(lang,handle) accounting, bridge.h:51-67) this attack is CLOSED:
 * the bridge refuses the mismatched out itself (no book entry for that handle) and detach
 * stays E_NOT_READY. The attack construction is unchanged; only the expected values are
 * updated per the adjudication (审计留痕：期望值可改、攻击构造不可改).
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
static int g_lenient; /* language side: accept release for unknown/mismatched handles */
static void *g_rt = (void *)(uintptr_t)0x77u;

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
static lv_err stub_attach(void **out_rt) { ++g_attach_calls; *out_rt = g_rt; return LV_OK; }
static lv_err stub_detach(void *rt) { (void)rt; ++g_detach_calls; return LV_OK; }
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
    if (g_lenient) {
        /* language side does not validate the handle: it just says "fine" */
        return LV_OK;
    }
    if (i < 0 || g_refs[i].n == 0u) {
        return E_STALE_HANDLE;
    }
    --g_refs[i].n;
    return LV_OK;
}
static uint32_t stub_refcount(const lv_handle *h)
{
    int i = ref_index(h);

    return (i < 0) ? 0u : g_refs[i].n;
}

static const lv_bridge_ops g_ops = { "python", stub_attach, stub_detach, stub_retain,
                                     stub_release, stub_refcount };
static const lv_bridge_ops g_ops2 = { "lua", stub_attach, stub_detach, stub_retain,
                                      stub_release, stub_refcount };

static lv_arena *g_arena;
static lv_handletab *g_ht;
static lv_handle g_h[3];

static void reset(void)
{
    (void)memset(g_refs, 0, sizeof g_refs);
    g_attach_calls = 0u;
    g_detach_calls = 0u;
    g_retain_calls = 0u;
    g_release_calls = 0u;
    g_lenient = 0;
}

int main(void)
{
    lv_bridge *b;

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

    /* ================= Part 1: strict language side ================= */
    reset();
    b = lv_bridge_create(g_arena, 4u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_register(b, &g_ops) == LV_OK);
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);

    /* pattern (a): two references to the same handle */
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
    {
        unsigned detach_before = g_detach_calls;
        unsigned release_before = g_release_calls;
        ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
        ADV(g_detach_calls == detach_before);
        ADV(g_release_calls == release_before); /* no silent release */
        ADV(stub_refcount(&g_h[0]) == 2u);
        ADV(lv_bridge_check_constraints(b, "python") == TRI_LEGAL);
    }
    /* pattern (b): cross-handle imbalance - freeing the other handle does not pay for h0 */
    ADV(lv_bridge_transfer_in(b, "python", &g_h[1]) == LV_OK);
    ADV(lv_bridge_transfer_out(b, "python", &g_h[1]) == LV_OK);
    ADV(total_refs() == 2u);
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    /* pattern (c): one out is not enough */
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    /* bridge still usable while detach is refused */
    ADV(lv_bridge_transfer_in(b, "python", &g_h[2]) == LV_OK);
    ADV(lv_bridge_transfer_out(b, "python", &g_h[2]) == LV_OK);
    /* all returned: detach is allowed and reports success exactly once */
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
    ADV(total_refs() == 0u);
    ADV(lv_bridge_detach(b, "python") == LV_OK);
    {
        unsigned detach_after = g_detach_calls;
        ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
        ADV(g_detach_calls == detach_after); /* repeated detach does not run the inverse again */
    }

    /* pattern (d): two languages are accounted independently */
    reset();
    b = lv_bridge_create(g_arena, 4u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_register(b, &g_ops) == LV_OK);
    ADV(lv_bridge_register(b, &g_ops2) == LV_OK);
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    ADV(lv_bridge_attach(b, "lua") == LV_OK);
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
    ADV(lv_bridge_detach(b, "lua") == LV_OK);       /* lua has no refs of its own */
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY); /* python's ref is not lua's */
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
    ADV(lv_bridge_detach(b, "python") == LV_OK);
    ADV(total_refs() == 0u);

    /* ============ Part 2: lenient language side, after U-3 (per-handle books) ==========
     * Attack construction unchanged (in h0, out h1 with a language that accepts any
     * handle); expected values updated per 裁定 U-3. */
    reset();
    g_lenient = 1;
    b = lv_bridge_create(g_arena, 2u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_register(b, &g_ops) == LV_OK);
    ADV(lv_bridge_attach(b, "python") == LV_OK);
    /* real reference is taken on h0 ... */
    ADV(lv_bridge_transfer_in(b, "python", &g_h[0]) == LV_OK);
    {
        unsigned release_before = g_release_calls;
        /* ... and the out call names a different handle. U-3: the bridge refuses it
         * itself because (python, h1) has no book entry - it does not delegate the
         * pairing check to the (lenient) language side. */
        ADV(lv_bridge_transfer_out(b, "python", &g_h[1]) == E_STALE_HANDLE);
        ADV(g_release_calls == release_before);
    }
    /* detach must stay refused: h0's real reference is still outstanding */
    ADV(lv_bridge_detach(b, "python") == E_NOT_READY);
    ADV(g_detach_calls == 0u);
    ADV(stub_refcount(&g_h[0]) == 1u);
    ADV(total_refs() == 1u);
    /* paired out closes the bridge-side book, exactly as with the strict language side.
     * The lenient stub never decrements its own counter (by construction), so the
     * language-side book stays at 1; what matters here is that the bridge accounting is
     * per (lang,handle) and detach is decided on the bridge book. */
    ADV(lv_bridge_transfer_out(b, "python", &g_h[0]) == LV_OK);
    ADV(g_release_calls == 1u);
    ADV(lv_bridge_detach(b, "python") == LV_OK);
    ADV(g_detach_calls == 1u);

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: detach refuses outstanding refs without silent release, strict and "
                 "lenient language side (U-3 per-handle books closed the silent leak), "
                 "%d checks\n",
                 g_checks);
    return g_bad == 0 ? 0 : 1;
}
