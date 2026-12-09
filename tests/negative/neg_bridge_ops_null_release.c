/* neg_bridge_ops_null_release.c -- 必须失败的违规样例（B8-b：ops 必填项缺失）
 *
 * 违规主张：release 端口为 NULL 的语言被注册成功 —— 搬出时无法完成 -1，
 *           引用永远不归零，detach 将永不可达。
 * 正确行为：lv_bridge_register 返回 E_TYPE_MISMATCH，语言数不变。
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
static uint32_t st_refcount(const lv_handle *h) { (void)h; return 0u; }

static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, NULL, st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }

    if (lv_bridge_register(b, &g_ops) == LV_OK) {
        BAD("release=NULL 的 ops 被注册成功（搬出入口缺失）");
    }
    if (lv_bridge_register(b, &g_ops) != E_TYPE_MISMATCH) {
        BAD("缺 release 的注册没有报 E_TYPE_MISMATCH");
    }
    if (lv_bridge_count(b) != 0u) {
        BAD("被拒的注册改变了语言数（留下半成品）");
    }
    lv_arena_destroy(a);
    GOOD("release=NULL rejected with E_TYPE_MISMATCH");
}
