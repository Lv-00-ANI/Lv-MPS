/* neg_bridge_double_attach.c -- 必须失败的违规样例（B8-b：attach 只能成功一次）
 *
 * 违规主张：重复 attach 被接受 —— 桥建立第二个运行时，第一个运行时的 rt 被覆盖
 *           （资源泄漏，且 detach 只会交回第二个）。
 * 正确行为：第二次 attach 返回 E_NOT_READY，语言侧 attach 只被调用一次，
 *           后续 detach 交回的是第一次的 rt。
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
    void *token_first = (void *)(uintptr_t)0x1111u;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }

    g_rt = token_first;
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    g_rt = (void *)(uintptr_t)0x2222u; /* 若重复 attach 被允许，槽位会换成这个 */
    if (lv_bridge_attach(b, "python") == LV_OK) {
        BAD("重复 attach 成功（第二个运行时覆盖第一个）");
    }
    if (lv_bridge_attach(b, "python") != E_NOT_READY) {
        BAD("重复 attach 没有报 E_NOT_READY");
    }
    if (g_attach_calls != 1u) {
        BAD("重复 attach 调用了语言侧（运行时被建立两次）");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (g_detach_arg != token_first) {
        BAD("detach 交回的不是第一次 attach 的 rt（第一个运行时已泄漏）");
    }
    lv_arena_destroy(a);
    GOOD("double attach rejected with E_NOT_READY");
}
