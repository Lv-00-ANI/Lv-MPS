/* neg_bridge_duplicate_lang.c -- 必须失败的违规样例（B8-b：一个语言一个桥）
 *
 * 违规主张：同一语言重复注册被接受，后注册的表覆盖/并存于先注册的表 ——
 *           同一语言出现两个桥（S4.4「一个语言一个桥」被破坏）。
 * 正确行为：第二次 lv_bridge_register 返回 E_TYPE_MISMATCH；语言数仍为 1；
 *           后续 attach/transfer 走的是**第一次**注册的表。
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
static lv_err st_retain(const lv_handle *h) { (void)h; return LV_OK; }
static lv_err st_release(const lv_handle *h) { (void)h; return LV_OK; }
static uint32_t st_refcount(const lv_handle *h) { (void)h; return 0u; }

static unsigned g_other_attach_calls;

static lv_err other_attach(void **out_rt) { ++g_other_attach_calls; *out_rt = g_rt; return LV_OK; }
static const lv_bridge_ops g_ops_py = { "python", st_attach, st_detach, st_retain, st_release, st_refcount };
static const lv_bridge_ops g_ops_dup = { "python", other_attach, st_detach, st_retain, st_release, st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops_py) != LV_OK) { lv_arena_destroy(a); SETUP(); }

    if (lv_bridge_register(b, &g_ops_dup) == LV_OK) {
        BAD("同一语言第二次注册被接受（一个语言一个桥被破坏）");
    }
    if (lv_bridge_register(b, &g_ops_dup) != E_TYPE_MISMATCH) {
        BAD("重复注册没有报 E_TYPE_MISMATCH");
    }
    if (lv_bridge_count(b) != 1u) {
        BAD("重复注册改变了语言数");
    }
    /* 首个注册仍生效：attach 走第一次注册的表，而不是后注册的表 */
    if (lv_bridge_attach(b, "python") != LV_OK) {
        BAD("重复注册破坏了首个注册（attach 失败）");
    }
    if (g_other_attach_calls != 0u) {
        BAD("attach 走了后注册的表（重复注册覆盖了首个桥）");
    }
    if (g_attach_calls != 1u) {
        BAD("attach 没有走第一次注册的表");
    }
    lv_arena_destroy(a);
    GOOD("duplicate language rejected with E_TYPE_MISMATCH");
}
