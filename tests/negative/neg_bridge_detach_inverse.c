/* neg_bridge_detach_inverse.c -- 必须失败的违规样例（B8-b：detach 是 attach 的逆）
 *
 * 违规主张：detach 不把 attach 交出的 rt 交回（传 NULL / 不调用 / 传别的指针），
 *           于是语言侧运行时泄漏，而桥以为自己完成了逆。
 * 正确行为：detach 恰好调用一次 ops.detach，且参数就是 attach 交出的那个 rt；
 *           之后 detach 态可观测（重复 detach -> E_NOT_READY），可重新 attach 并再 detach。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/bridge.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

#define MAX_REFS 4u


static void *g_rt = (void *)(uintptr_t)0xABC0u;
static unsigned g_attach_calls;
static unsigned g_detach_calls;
static unsigned g_retain_calls;
static unsigned g_release_calls;
static void *g_detach_arg;
static struct { lv_handle h; uint32_t n; } g_refs[MAX_REFS];
static unsigned g_refs_len;
static unsigned g_frees;

static int ref_index(const lv_handle *h)
{
    unsigned i;
    for (i = 0u; i < g_refs_len; ++i) {
        if (memcmp(&g_refs[i].h, h, sizeof(*h)) == 0) { return (int)i; }
    }
    return -1;
}

static uint32_t ref_of(const lv_handle *h)
{
    int i = ref_index(h);
    return (i < 0) ? 0u : g_refs[(unsigned)i].n;
}

static lv_err st_attach(void **out_rt) { ++g_attach_calls; *out_rt = g_rt; return LV_OK; }
static lv_err st_detach(void *rt) { ++g_detach_calls; g_detach_arg = rt; return LV_OK; }
static uint32_t st_refcount(const lv_handle *h) { return ref_of(h); }

static lv_err st_retain(const lv_handle *h)
{
    int i;
    ++g_retain_calls;
    i = ref_index(h);
    if (i < 0) {
        if (g_refs_len >= MAX_REFS) { return E_ARENA_FULL; }
        i = (int)g_refs_len;
        g_refs_len += 1u;
        g_refs[(unsigned)i].h = *h;
        g_refs[(unsigned)i].n = 0u;
    }
    g_refs[(unsigned)i].n += 1u;
    return LV_OK;
}

static lv_err st_release(const lv_handle *h)
{
    int i;
    ++g_release_calls;
    i = ref_index(h);
    if (i < 0 || g_refs[(unsigned)i].n == 0u) { return E_STALE_HANDLE; }
    g_refs[(unsigned)i].n -= 1u;
    if (g_refs[(unsigned)i].n == 0u) { ++g_frees; }
    return LV_OK;
}

static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, st_release, st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;
    void *token_a = (void *)(uintptr_t)0xA001u;
    void *token_b = (void *)(uintptr_t)0xB002u;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }

    g_rt = token_a;
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_detach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (g_detach_calls != 1u) {
        BAD("detach 没有调用语言侧 detach（逆未执行）");
    }
    if (g_detach_arg != token_a) {
        BAD("detach 交回的不是 attach 交出的那个 rt（运行时泄漏）");
    }
    /* 逆完成后的状态：再 detach 必被拒（state 真的回落了） */
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("detach 完成后状态没有回落到未 attach");
    }
    /* 可重新 attach（逆意味着可以再做一次正向） */
    g_rt = token_b;
    if (lv_bridge_attach(b, "python") != LV_OK) {
        BAD("detach 后无法重新 attach（逆不是往返）");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("重新 attach 后 detach 失败");
    }
    if (g_detach_arg != token_b) {
        BAD("第二次 detach 交回的不是第二次 attach 的 rt");
    }
    if (g_attach_calls != 2u || g_detach_calls != 2u) {
        BAD("attach/detach 调用次数不成对");
    }
    lv_arena_destroy(a);
    GOOD("detach hands back the exact rt of attach");
}
