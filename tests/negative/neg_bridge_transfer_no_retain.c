/* neg_bridge_transfer_no_retain.c -- 必须失败的违规样例（B8-b：搬运成功即 retain）
 *
 * 违规主张：transfer_in 返回 LV_OK 却没有调用 ops.retain —— 语义上句柄「搬进了」语言侧，
 *           但语言侧引用计数没有 +1。这正是「桥只搬句柄不做语义」被读成「连计数都不做」的退化。
 * 正确行为：每次成功 transfer_in 恰好一次 retain（同一句柄搬两次 -> 计数 2），
 *           transfer_out 恰好一次 release；计数到零由语言侧释放。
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

    if (lv_bridge_transfer_in(b, "python", &H1) == LV_OK) {
        if (g_retain_calls != 1u) { BAD("transfer_in 成功但没有调用 retain"); }
        if (ref_of(&H1) != 1u) { BAD("搬运后语言侧引用计数没有 +1"); }
    } else {
        BAD("合法搬运被拒绝");
    }
    if (lv_bridge_transfer_in(b, "python", &H1) == LV_OK) {
        if (ref_of(&H1) != 2u) { BAD("同一句柄第二次搬入后计数不是 2"); }
        if (g_retain_calls != 2u) { BAD("第二次搬入没有再次 retain"); }
    } else {
        BAD("第二次合法搬运被拒绝");
    }
    if (lv_bridge_transfer_out(b, "python", &H1) == LV_OK) {
        if (ref_of(&H1) != 1u) { BAD("transfer_out 没有调用 release(-1)"); }
    } else {
        BAD("合法搬出被拒绝");
    }
    if (lv_bridge_transfer_out(b, "python", &H1) == LV_OK) {
        if (ref_of(&H1) != 0u) { BAD("搬出到零后语言侧计数不为 0"); }
        if (g_frees != 1u) { BAD("到零时语言侧没有释放"); }
    } else {
        BAD("第二次合法搬出被拒绝");
    }
    lv_arena_destroy(a);
    GOOD("transfer retains exactly once and releases exactly once");
}
