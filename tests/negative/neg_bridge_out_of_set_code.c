/* neg_bridge_out_of_set_code.c -- 必须失败的违规样例（B8-b：错误码闭集）
 *
 * 违规主张：语言侧（外部代码）返回 §14.7 闭集外的值（7 / 200）被桥原样透传给调用方 ——
 *           内核账本里出现码表外的码。
 * 正确行为：闭集外的返回值归一化为 E_INTERNAL；闭集内的失败码原样透传；
 *           失败不改变桥状态（attach 失败仍 detached、retain 失败不记账）。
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
    lv_handle h = { 1u, 1u, 1u, 0u };

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }

    /* attach 返回闭集外 -> E_INTERNAL，且状态不变（仍 detached） */
    g_attach_rc = (lv_err)7;
    if (lv_bridge_attach(b, "python") == LV_OK) { BAD("attach 失败却返回成功"); }
    if (lv_bridge_attach(b, "python") != E_INTERNAL) {
        BAD("闭集外的 attach 返回值被原样透传（未归一化）");
    }
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("失败的 attach 留下了 attached 状态");
    }

    /* 闭集内的码原样透传（不能把所有失败都变成 E_INTERNAL） */
    g_attach_rc = E_NOT_READY;
    if (lv_bridge_attach(b, "python") != E_NOT_READY) {
        BAD("闭集内的失败码没有原样透传");
    }

    g_attach_rc = LV_OK;
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }

    /* retain 返回闭集外 -> E_INTERNAL，且不记账（detach 仍可） */
    g_retain_rc = (lv_err)200;
    if (lv_bridge_transfer_in(b, "python", &h) == LV_OK) { BAD("retain 失败却搬入成功"); }
    if (lv_bridge_transfer_in(b, "python", &h) != E_INTERNAL) {
        BAD("闭集外的 retain 返回值被原样透传");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("失败的 retain 被记成了在途引用（detach 被拒）");
    }
    lv_arena_destroy(a);
    GOOD("out-of-set codes normalized to E_INTERNAL");
}
