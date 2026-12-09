/* neg_bridge_transfer_before_attach.c -- 必须失败的违规样例（B8-b：attach 后才能 transfer）
 *
 * 违规主张：未 attach（运行时未初始化）就把句柄搬给语言侧 —— 语言侧拿到句柄时没有可用的
 *           运行时/引用计数域，句柄的所有权转移发生在不存在的域上。
 * 正确行为：attach 前 transfer_in / transfer_out 都返回 E_NOT_READY，语言侧一次不被调用；
 *            attach 后放行；detach 后又回到拒绝态。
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

    if (lv_bridge_transfer_in(b, "python", &H1) == LV_OK) {
        BAD("未 attach 就搬入成功");
    }
    if (lv_bridge_transfer_in(b, "python", &H1) != E_NOT_READY) {
        BAD("未 attach 的搬入没有报 E_NOT_READY");
    }
    if (lv_bridge_transfer_out(b, "python", &H1) == LV_OK) {
        BAD("未 attach 就搬出成功");
    }
    if (lv_bridge_transfer_out(b, "python", &H1) != E_NOT_READY) {
        BAD("未 attach 的搬出没有报 E_NOT_READY");
    }
    if (g_retain_calls != 0u || g_release_calls != 0u) {
        BAD("未 attach 的搬运调用了语言侧");
    }

    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_transfer_in(b, "python", &H1) != LV_OK) {
        BAD("attach 后合法搬入仍被拒（桥只拒绝不工作）");
    }
    if (lv_bridge_transfer_out(b, "python", &H1) != LV_OK) {
        BAD("attach 后合法搬出仍被拒");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_transfer_in(b, "python", &H1) == LV_OK) {
        BAD("detach 之后仍可搬运（生命周期门失效）");
    }
    lv_arena_destroy(a);
    GOOD("transfer before attach rejected with E_NOT_READY");
}
