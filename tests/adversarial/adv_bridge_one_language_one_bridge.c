/* adv_bridge_one_language_one_bridge.c -- B8v falsification: language identity
 *
 * Claim under attack (bridge.h:33-37 "一个语言一个桥"; 同一 lang 重复注册 ->
 * E_TYPE_MISMATCH; B8-b D-3/D-7): language names are identities, matched byte-exactly,
 * copied on registration; duplicate registration is refused inside one bridge instance.
 *
 * Attack: (a) duplicate / case / prefix / trailing-space names in one instance;
 * (b) 63-byte and 64-byte name boundary; empty and NULL names;
 * (c) capacity exhaustion with the duplicate check still correct;
 * (d) two bridge instances registering the same language: the claim is a process-global
 *     "one language one bridge", but the interface has no global table (registered gap
 *     G71) - this test pins the observed per-instance-only fact as a counterexample;
 * (e) registration copies the ops table and the name: mutating caller memory afterwards
 *     must not change bridge behaviour.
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

static unsigned g_attach_calls;
static unsigned g_retain_calls;
static unsigned g_detach_calls;
static void *g_rt = (void *)(uintptr_t)0x900du;

static lv_err stub_attach(void **out_rt) { ++g_attach_calls; *out_rt = g_rt; return LV_OK; }
static lv_err stub_detach(void *rt) { (void)rt; ++g_detach_calls; return LV_OK; }
static lv_err stub_retain(const lv_handle *h) { (void)h; ++g_retain_calls; return LV_OK; }
static lv_err stub_release(const lv_handle *h) { (void)h; return LV_OK; }
static uint32_t stub_refcount(const lv_handle *h) { (void)h; return 0u; }

static const lv_bridge_ops g_ops = { "python", stub_attach, stub_detach, stub_retain,
                                     stub_release, stub_refcount };
static const lv_bridge_ops g_ops_lua = { "lua", stub_attach, stub_detach, stub_retain,
                                         stub_release, stub_refcount };

static lv_arena *g_arena;
static lv_handletab *g_ht;
static lv_handle g_h;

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

    /* ---------------- (a) duplicate / case / prefix / trailing space ---------------- */
    b = lv_bridge_create(g_arena, 8u);
    ADV(b != NULL);
    if (b == NULL) {
        lv_arena_destroy(g_arena);
        return 2;
    }
    ADV(lv_bridge_register(b, &g_ops) == LV_OK);
    ADV(lv_bridge_count(b) == 1u);
    ADV(lv_bridge_register(b, &g_ops) == E_TYPE_MISMATCH);              /* exact duplicate */
    ADV(lv_bridge_register(b, &g_ops_lua) == LV_OK);
    ADV(lv_bridge_register(b, &g_ops) == E_TYPE_MISMATCH);
    ADV(lv_bridge_count(b) == 2u);

    {
        lv_bridge_ops variant = g_ops; /* same name, different table contents */
        ADV(lv_bridge_register(b, &variant) == E_TYPE_MISMATCH);
        ADV(lv_bridge_count(b) == 2u);
    }
    /* names are not folded, trimmed or prefixed */
    {
        lv_bridge_ops o_py = { "Python", stub_attach, stub_detach, stub_retain,
                               stub_release, stub_refcount };
        lv_bridge_ops o_py3 = { "python3", stub_attach, stub_detach, stub_retain,
                                stub_release, stub_refcount };
        lv_bridge_ops o_pyt = { "pytho", stub_attach, stub_detach, stub_retain,
                                stub_release, stub_refcount };
        lv_bridge_ops o_py_sp = { "python ", stub_attach, stub_detach, stub_retain,
                                  stub_release, stub_refcount };
        ADV(lv_bridge_register(b, &o_py) == LV_OK);
        ADV(lv_bridge_register(b, &o_py3) == LV_OK);
        ADV(lv_bridge_register(b, &o_pyt) == LV_OK);
        ADV(lv_bridge_register(b, &o_py_sp) == LV_OK);
        ADV(lv_bridge_count(b) == 6u);
        /* case matters for every lookup, not just for registration */
        ADV(lv_bridge_attach(b, "PYTHON") == E_TYPE_MISMATCH);
        ADV(lv_bridge_attach(b, "Python") == LV_OK);
        ADV(lv_bridge_attach(b, "python") == LV_OK);
        ADV(lv_bridge_detach(b, "Python") == LV_OK);
        ADV(lv_bridge_detach(b, "python ") == E_NOT_READY); /* not attached */
    }

    /* ---------------- (b) name length boundary ---------------- */
    {
        char name63[64];
        char name64[65];
        lv_bridge_ops o63;
        lv_bridge_ops o64;
        unsigned i;

        for (i = 0u; i < 63u; ++i) {
            name63[i] = 'a';
        }
        name63[63] = '\0';
        for (i = 0u; i < 64u; ++i) {
            name64[i] = 'b';
        }
        name64[64] = '\0';
        o63 = (lv_bridge_ops){ name63, stub_attach, stub_detach, stub_retain, stub_release,
                               stub_refcount };
        o64 = (lv_bridge_ops){ name64, stub_attach, stub_detach, stub_retain, stub_release,
                               stub_refcount };
        ADV(lv_bridge_register(b, &o63) == LV_OK);
        ADV(lv_bridge_count(b) == 7u);
        ADV(lv_bridge_register(b, &o64) == E_INTERNAL);       /* 64 bytes cannot be carried */
        ADV(lv_bridge_count(b) == 7u);
        ADV(lv_bridge_lang_at(b, 6u) != NULL);
        ADV(strlen(lv_bridge_lang_at(b, 6u)) == 63u);
        ADV(lv_bridge_attach(b, name63) == LV_OK);
        ADV(lv_bridge_detach(b, name63) == LV_OK);
        /* trailing byte of the 64-byte name must not alias the 63-byte identity */
        ADV(lv_bridge_attach(b, name64) == E_TYPE_MISMATCH);
    }

    /* empty / NULL names */
    {
        lv_bridge_ops empty = { "", stub_attach, stub_detach, stub_retain, stub_release,
                                stub_refcount };
        lv_bridge_ops null_name = { NULL, stub_attach, stub_detach, stub_retain,
                                    stub_release, stub_refcount };
        ADV(lv_bridge_register(b, &empty) == E_INTERNAL);
        ADV(lv_bridge_register(b, &null_name) == E_INTERNAL);
        ADV(lv_bridge_count(b) == 7u);
        ADV(lv_bridge_register(b, NULL) == E_INTERNAL);
    }

    /* ---------------- (c) capacity: duplicate vs full, old entries intact ---------- */
    {
        lv_bridge *small = lv_bridge_create(g_arena, 2u);
        ADV(small != NULL);
        if (small != NULL) {
            ADV(lv_bridge_register(small, &g_ops) == LV_OK);
            ADV(lv_bridge_register(small, &g_ops_lua) == LV_OK);
            ADV(lv_bridge_register(small, &g_ops) == E_TYPE_MISMATCH);  /* duplicate first */
            ADV(lv_bridge_count(small) == 2u);
            {
                lv_bridge_ops third = { "ruby", stub_attach, stub_detach, stub_retain,
                                        stub_release, stub_refcount };
                ADV(lv_bridge_register(small, &third) == E_ARENA_FULL);
                ADV(lv_bridge_count(small) == 2u);
                ADV(lv_bridge_attach(small, "python") == LV_OK); /* still intact */
                ADV(lv_bridge_attach(small, "lua") == LV_OK);
                ADV(lv_bridge_lang_at(small, 0u) != NULL);
                ADV(strcmp(lv_bridge_lang_at(small, 0u), "python") == 0);
                ADV(lv_bridge_lang_at(small, 2u) == NULL);
            }
        }
    }

    /* ---------------- (d) cross-instance duplicate: counterexample ------------------ */
    {
        lv_bridge *b1 = lv_bridge_create(g_arena, 2u);
        lv_bridge *b2 = lv_bridge_create(g_arena, 2u);

        ADV(b1 != NULL && b2 != NULL);
        if (b1 != NULL && b2 != NULL) {
            /* "one language, one bridge" is a process-global claim; both succeed. */
            ADV(lv_bridge_register(b1, &g_ops) == LV_OK);
            ADV(lv_bridge_register(b2, &g_ops) == LV_OK);
            ADV(lv_bridge_count(b1) == 1u);
            ADV(lv_bridge_count(b2) == 1u);
            ADV(lv_bridge_attach(b1, "python") == LV_OK);
            ADV(lv_bridge_attach(b2, "python") == LV_OK);
            /* two independent runtimes for the same language exist at the same time */
            ADV(g_attach_calls >= 2u);
            ADV(lv_bridge_transfer_in(b1, "python", &g_h) == LV_OK);
            ADV(lv_bridge_transfer_in(b2, "python", &g_h) == LV_OK);
            ADV(lv_bridge_transfer_out(b1, "python", &g_h) == LV_OK);
            ADV(lv_bridge_transfer_out(b2, "python", &g_h) == LV_OK);
            ADV(lv_bridge_detach(b1, "python") == LV_OK);
            ADV(lv_bridge_detach(b2, "python") == LV_OK);
        }
    }

    /* ---------------- (e) registration copies ops and name ----------------------- */
    {
        lv_bridge *bc = lv_bridge_create(g_arena, 2u);
        char name[16];
        lv_bridge_ops ops;

        ADV(bc != NULL);
        if (bc != NULL) {
            (void)strcpy(name, "python");
            ops = g_ops;
            ops.lang = name;
            ADV(lv_bridge_register(bc, &ops) == LV_OK);
            /* mutate the caller's name buffer and table after registration */
            (void)strcpy(name, "ruby");
            ops.lang = "ruby";
            ops.attach = NULL;
            ops.retain = NULL;
            /* the bridge still knows "python" and still has a working table */
            ADV(lv_bridge_count(bc) == 1u);
            ADV_FMT(strcmp(lv_bridge_lang_at(bc, 0u), "python") == 0,
                    "lang_at = %s", lv_bridge_lang_at(bc, 0u));
            ADV(lv_bridge_attach(bc, "python") == LV_OK);
            ADV(lv_bridge_transfer_in(bc, "python", &g_h) == LV_OK);
            ADV(lv_bridge_transfer_out(bc, "python", &g_h) == LV_OK);
            ADV(lv_bridge_detach(bc, "python") == LV_OK);
            /* the aliased name is not an identity */
            ADV(lv_bridge_attach(bc, "ruby") == E_TYPE_MISMATCH);
        }
    }

    lv_arena_destroy(g_arena);
    (void)printf("ADV PASS: language identity / duplicate / length / copy / cross-instance, "
                 "%d checks\n", g_checks);
    return g_bad == 0 ? 0 : 1;
}
