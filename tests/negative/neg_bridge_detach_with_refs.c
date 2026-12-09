/* neg_bridge_detach_with_refs.c -- 必须失败的违规样例（B8-b：detach 时有在途引用）
 *
 * 违规主张：仍有未归还的搬运引用时 detach 成功 —— 桥把语言侧仍持有的句柄丢弃，
 *           静默泄漏且无声（bridge.h 明确要求「不静默丢弃」）。
 * 正确行为：detach 返回 E_NOT_READY；ops.detach 一次都不被调用；引用与状态都不变；
 *           只有全部 transfer_out 之后 detach 才成功。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/bridge.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

#define MAX_REFS 4u

static const lv_handle H1 = { 1u, 1u, 1u, 0u };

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

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_transfer_in(b, "python", &H1) != LV_OK ||
        lv_bridge_transfer_in(b, "python", &H1) != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }

    if (lv_bridge_detach(b, "python") == LV_OK) {
        BAD("两次 retain 后直接 detach 成功（在途引用被静默丢弃）");
    }
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("有在途引用时 detach 没有报 E_NOT_READY");
    }
    if (g_detach_calls != 0u) {
        BAD("被拒的 detach 仍然调用了语言侧 detach");
    }
    if (ref_of(&H1) != 2u) {
        BAD("被拒的 detach 偷改了语言侧引用计数（静默替调用方 release）");
    }
    if (g_release_calls != 0u) {
        BAD("被拒的 detach 调用了 release");
    }
    /* 只还一半仍不够 */
    if (lv_bridge_transfer_out(b, "python", &H1) != LV_OK ||
        lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("归还一半引用后 detach 被放行");
    }
    /* 全部归还后才成功 */
    if (lv_bridge_transfer_out(b, "python", &H1) != LV_OK ||
        lv_bridge_detach(b, "python") != LV_OK) {
        BAD("引用归零后 detach 仍被拒");
    }
    if (g_detach_calls != 1u) {
        BAD("detach 回调调用次数不是 1");
    }
    lv_arena_destroy(a);
    GOOD("detach with outstanding refs rejected with E_NOT_READY");
}
