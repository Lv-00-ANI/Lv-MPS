/* neg_bridge_refcount_saturation.c -- 必须失败的违规样例（B8-b：计数不得回绕）
 *
 * 违规主张：按 (lang,handle) 的记账计数到 UINT32_MAX 后继续 +1 回绕成 0 ——
 *           「有在途引用」被回绕成「没有在途引用」，detach 从不可达变成可放行
 *           （D-021 同族：非空不得被回绕成空；U-3 之后按句柄饱和）。
 * 正确行为：饱和后 transfer_in 显式返回 E_ARENA_FULL，且**不调用**语言侧 retain
 *           （不产生无法记账的引用）；detach 仍因该句柄的记账项被拒。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/bridge.h"

/* 测试专用内部符号（定义在 src/bridge/bridge.c，不进公共头，不是 ABI 面）。 */
extern lv_err lv_bridge__inject_ref_sat(lv_bridge *b, const char *lang, const lv_handle *h);

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

static void *g_rt = (void *)(uintptr_t)0xABC0u;
static unsigned g_retain_calls;
static unsigned g_detach_calls;

static lv_err st_attach(void **out_rt) { *out_rt = g_rt; return LV_OK; }
static lv_err st_detach(void *rt) { (void)rt; ++g_detach_calls; return LV_OK; }
static lv_err st_retain(const lv_handle *h) { (void)h; ++g_retain_calls; return LV_OK; }
static lv_err st_release(const lv_handle *h) { (void)h; return LV_OK; }
static uint32_t st_refcount(const lv_handle *h) { (void)h; return 0u; }
static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, st_release,
                                     st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;
    lv_handle h = { 1u, 1u, 1u, 0u };

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK || lv_bridge_attach(b, "python") != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }
    if (lv_bridge__inject_ref_sat(b, "python", &h) != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }

    if (lv_bridge_transfer_in(b, "python", &h) == LV_OK) {
        BAD("记账饱和后 transfer_in 仍成功（计数可能回绕成 0）");
    }
    if (lv_bridge_transfer_in(b, "python", &h) != E_ARENA_FULL) {
        BAD("记账饱和后没有显式拒绝（E_ARENA_FULL）");
    }
    if (g_retain_calls != 0u) {
        BAD("拒绝前仍调用了语言侧 retain（产生了无法记账的引用）");
    }
    if (lv_bridge_detach(b, "python") == LV_OK) {
        BAD("饱和的记账项被当成空账（detach 放行 = 静默丢弃）");
    }
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("饱和时 detach 没有报 E_NOT_READY");
    }
    if (g_detach_calls != 0u) {
        BAD("被拒的 detach 仍调用了语言侧 detach");
    }
    lv_arena_destroy(a);
    GOOD("per-handle outstanding counter saturates instead of wrapping");
}
