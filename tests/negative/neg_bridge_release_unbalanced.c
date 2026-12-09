/* neg_bridge_release_unbalanced.c -- 必须失败的违规样例（B8-b：引用计数协议）
 *
 * 违规主张：没有任何 transfer_in 的情况下 transfer_out 成功 —— 桥把语言侧引用减到 -1
 *           （或调用 release 让语言侧计数下溢），净效果是「多减一次」。
 * 正确行为：桥侧记账为 0 时 transfer_out 返回 E_NOT_READY，且不调用 ops.release；
 *           只有与 transfer_in 配对的搬出才被接受。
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
    if (lv_bridge_register(b, &g_ops) != LV_OK || lv_bridge_attach(b, "python") != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }

    if (lv_bridge_transfer_out(b, "python", &H1) == LV_OK) {
        BAD("没有搬入就搬出成功（引用计数被减成负）");
    }
    if (lv_bridge_transfer_out(b, "python", &H1) != E_NOT_READY) {
        BAD("无对应搬入的搬出没有报 E_NOT_READY");
    }
    if (g_release_calls != 0u) {
        BAD("无对应搬入的搬出调用了语言侧 release（语言侧计数可能下溢）");
    }
    if (ref_of(&H1) != 0u) {
        BAD("语言侧计数被改成非零");
    }
    /* 配对之后放行，且 detach 只在配对归还后成功 */
    if (lv_bridge_transfer_in(b, "python", &H1) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_detach(b, "python") == LV_OK) {
        BAD("在途引用未归还时 detach 成功");
    }
    if (lv_bridge_transfer_out(b, "python", &H1) != LV_OK) {
        BAD("配对后的搬出被拒");
    }
    if (ref_of(&H1) != 0u || g_frees != 1u) {
        BAD("配对搬出后语言侧没有归零释放");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("配对归还后 detach 仍失败");
    }
    lv_arena_destroy(a);
    GOOD("unbalanced transfer_out rejected with E_NOT_READY");
}
