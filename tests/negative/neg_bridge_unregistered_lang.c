/* neg_bridge_unregistered_lang.c -- 必须失败的违规样例（B8-b：目标语言未注册）
 *
 * 违规主张：向一个没有注册桥的语言搬运句柄被接受（E_TYPE_MISMATCH 被漏掉）——
 *           句柄会进入一个不存在所有权规则的域。
 * 正确行为：transfer_in / transfer_out 都返回 E_TYPE_MISMATCH；
 *           语言侧一次都不被调用；已注册语言不受影响。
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
static void *g_detach_arg;

static lv_err st_attach(void **out_rt) { ++g_attach_calls; *out_rt = g_rt; return LV_OK; }
static lv_err st_detach(void *rt) { ++g_detach_calls; g_detach_arg = rt; return LV_OK; }
static uint32_t st_refcount(const lv_handle *h) { (void)h; return 0u; }

static unsigned g_retain_calls;
static unsigned g_release_calls;

static lv_err st_retain2(const lv_handle *h) { (void)h; ++g_retain_calls; return LV_OK; }
static lv_err st_release2(const lv_handle *h) { (void)h; ++g_release_calls; return LV_OK; }
static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain2, st_release2, st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;
    lv_handle h = { 1u, 1u, 1u, 0u };

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }

    if (lv_bridge_transfer_in(b, "lua", &h) == LV_OK) {
        BAD("向未注册语言 lua 搬入成功");
    }
    if (lv_bridge_transfer_in(b, "lua", &h) != E_TYPE_MISMATCH) {
        BAD("未注册语言的搬入没有报 E_TYPE_MISMATCH（与 E_NOT_READY/E_STALE 混用）");
    }
    if (lv_bridge_transfer_out(b, "lua", &h) == LV_OK) {
        BAD("向未注册语言 lua 搬出成功");
    }
    if (lv_bridge_transfer_out(b, "lua", &h) != E_TYPE_MISMATCH) {
        BAD("未注册语言的搬出没有报 E_TYPE_MISMATCH");
    }
    if (g_retain_calls != 0u || g_release_calls != 0u) {
        BAD("未注册语言的搬运调用了语言侧（没有所有权规则的域被写入）");
    }
    /* 已注册语言不受影响 */
    if (lv_bridge_transfer_in(b, "python", &h) != LV_OK) {
        BAD("未注册语言的请求污染了已注册语言");
    }
    if (g_retain_calls != 1u) {
        BAD("已注册语言的搬运没有调用 retain");
    }
    lv_arena_destroy(a);
    GOOD("unregistered language rejected with E_TYPE_MISMATCH");
}
