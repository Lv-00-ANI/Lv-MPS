/* neg_bridge_ops_null_attach.c -- 必须失败的违规样例（B8-b：ops 必填项缺失）
 *
 * 违规主张：attach 端口为 NULL 的语言仍被注册成功（桥在没有运行时初始化入口时被接受）。
 * 正确行为：lv_bridge_register 返回 E_TYPE_MISMATCH，语言数不变，后续 attach 不可能成功。
 *
 * 判读方式（与 Makefile 的 negative 目标一致）：
 *   退出码 0  = 违规主张成立（实现发生违反） -> make negative 判「应当失败但通过了」
 *   退出码非 0 = 违规主张如期失败（实现正确） -> make negative 判「OK: failed as expected」
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/bridge.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

static unsigned g_detach_calls;
static void *g_detach_arg;

static lv_err st_detach(void *rt) { ++g_detach_calls; g_detach_arg = rt; return LV_OK; }
static lv_err st_retain(const lv_handle *h) { (void)h; return LV_OK; }
static lv_err st_release(const lv_handle *h) { (void)h; return LV_OK; }
static uint32_t st_refcount(const lv_handle *h) { (void)h; return 0u; }

static const lv_bridge_ops g_ops = { "python", NULL, st_detach, st_retain, st_release, st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }

    if (lv_bridge_register(b, &g_ops) == LV_OK) {
        BAD("attach=NULL 的 ops 被注册成功（必填项检查缺失）");
    }
    if (lv_bridge_register(b, &g_ops) != E_TYPE_MISMATCH) {
        BAD("缺 attach 的注册没有报 E_TYPE_MISMATCH");
    }
    if (lv_bridge_count(b) != 0u) {
        BAD("被拒的注册改变了语言数（留下半成品）");
    }
    if (lv_bridge_attach(b, "python") == LV_OK) {
        BAD("未注册的语言 attach 成功");
    }
    lv_arena_destroy(a);
    GOOD("attach=NULL rejected with E_TYPE_MISMATCH");
}
