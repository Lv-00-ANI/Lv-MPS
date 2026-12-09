/* neg_bridge_refcount_saturation.c -- 必须失败的违规样例（B8-b：计数不得回绕）
 *
 * 违规主张：桥侧在途记账到 UINT32_MAX 后继续 +1 回绕成 0 ——
 *           「有在途引用」被回绕成「没有在途引用」，detach 从不可达变成可放行
 *           （D-021 同族：非空不得被回绕成空）。
 * 正确行为：饱和后 transfer_in 显式返回 E_ARENA_FULL，且**不调用**语言侧 retain
 *           （不产生无法记账的引用）；detach 仍因在途账被拒。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/bridge.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

static void *g_rt = (void *)(uintptr_t)0xABC0u;
static unsigned g_attach_calls;
static unsigned g_detach_calls;
static unsigned g_retain_calls;
static unsigned g_release_calls;
static lv_err g_attach_rc = LV_OK;
static lv_err g_detach_rc = LV_OK;
static lv_err g_retain_rc = LV_OK;
static lv_err g_release_rc = LV_OK;
static void *g_detach_arg;

static lv_err st_attach(void **out_rt)
{
    ++g_attach_calls;
    *out_rt = g_rt;
    return g_attach_rc;
}
static lv_err st_detach(void *rt) { ++g_detach_calls; g_detach_arg = rt; return g_detach_rc; }
static lv_err st_retain(const lv_handle *h) { (void)h; ++g_retain_calls; return g_retain_rc; }
static lv_err st_release(const lv_handle *h) { (void)h; ++g_release_calls; return g_release_rc; }
static uint32_t st_refcount(const lv_handle *h) { (void)h; return 0u; }
static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, st_release, st_refcount };

extern lv_err lv_bridge__inject(lv_bridge *b, const char *lang, int which);
#define INJ_OUTSTANDING_SAT 4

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
    if (lv_bridge__inject(b, "python", INJ_OUTSTANDING_SAT) != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }

    if (lv_bridge_transfer_in(b, "python", &h) == LV_OK) {
        BAD("记账饱和后 transfer_in 仍成功（在途账可能回绕成 0）");
    }
    if (lv_bridge_transfer_in(b, "python", &h) != E_ARENA_FULL) {
        BAD("记账饱和后没有显式拒绝（E_ARENA_FULL）");
    }
    if (g_retain_calls != 0u) {
        BAD("拒绝前仍调用了语言侧 retain（产生了无法记账的引用）");
    }
    if (lv_bridge_detach(b, "python") == LV_OK) {
        BAD("饱和的在途账被当成空账（detach 放行 = 静默丢弃）");
    }
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("饱和时 detach 没有报 E_NOT_READY");
    }
    lv_arena_destroy(a);
    GOOD("outstanding counter saturates instead of wrapping");
}
