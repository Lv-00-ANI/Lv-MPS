/* neg_bridge_zero_handle.c -- 必须失败的违规样例（B8-b：句柄无效 -> E_STALE_HANDLE）
 *
 * 违规主张：语法上不可能有效的句柄（NULL / 全零 / resource_id==0 / gen==0）被搬运，
 *           桥把「无效句柄」当普通句柄交给语言侧。
 * 正确行为：一律 E_STALE_HANDLE（I2：任何句柄失效只返回码，绝不崩溃），
 *           且语言侧 retain/release 一次都不被调用。
 *
 * 注意（报告 C-I3）：语义有效性（存在 + epoch + gen 匹配）需要句柄表参数，
 * 本接口没有 —— 本负例只钉住本层可判定的语法无效部分。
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

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;
    lv_handle zero = { 0u, 0u, 0u, 0u };
    lv_handle rid0 = { 7u, 0u, 1u, 0u };
    lv_handle gen0 = { 7u, 5u, 0u, 0u };
    lv_handle good = { 7u, 5u, 1u, 0u };

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK || lv_bridge_attach(b, "python") != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }

    if (lv_bridge_transfer_in(b, "python", NULL) == LV_OK) { BAD("NULL 句柄被搬入"); }
    if (lv_bridge_transfer_in(b, "python", NULL) != E_STALE_HANDLE) {
        BAD("NULL 句柄没有报 E_STALE_HANDLE");
    }
    if (lv_bridge_transfer_in(b, "python", &zero) == LV_OK) { BAD("全零句柄被搬入"); }
    if (lv_bridge_transfer_in(b, "python", &zero) != E_STALE_HANDLE) {
        BAD("全零句柄没有报 E_STALE_HANDLE");
    }
    if (lv_bridge_transfer_in(b, "python", &rid0) == LV_OK) { BAD("resource_id==0 的句柄被搬入"); }
    if (lv_bridge_transfer_in(b, "python", &rid0) != E_STALE_HANDLE) {
        BAD("resource_id==0 的句柄没有报 E_STALE_HANDLE");
    }
    if (lv_bridge_transfer_in(b, "python", &gen0) == LV_OK) { BAD("gen==0 的句柄被搬入"); }
    if (lv_bridge_transfer_out(b, "python", &zero) == LV_OK) { BAD("全零句柄被搬出"); }
    if (lv_bridge_transfer_out(b, "python", NULL) != E_STALE_HANDLE) {
        BAD("NULL 句柄搬出没有报 E_STALE_HANDLE");
    }
    if (g_retain_calls != 0u || g_release_calls != 0u) {
        BAD("无效句柄的搬运调用了语言侧（把无效句柄交给了语言）");
    }
    /* 语法有效的句柄必须放行：拒绝不能靠「全拒」实现 */
    if (lv_bridge_transfer_in(b, "python", &good) != LV_OK) {
        BAD("语法有效的句柄被拒（桥只会拒绝）");
    }
    if (g_retain_calls != 1u) { BAD("有效句柄的搬运没有 retain"); }
    lv_arena_destroy(a);
    GOOD("syntactically invalid handles rejected with E_STALE_HANDLE");
}
