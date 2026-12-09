/* neg_bridge_constraint_c1.c -- 必须失败的违规样例（B8-b：三约束 check 三态）
 *
 * 违规主张：一个「只搬句柄」的载体已被破坏的注册（句柄搬运入口 retain/release 缺失）
 *           被 lv_bridge_check_constraints 判为 LEGAL（或降格成 UNDECIDABLE）。
 * 正确行为：先对健康注册判 LEGAL；注入 C1 破坏后必须判 TRI_PROBLEM。
 *           这条对应 S4.4 哑桥约束一「只做句柄搬运」的运行时载体。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/bridge.h"

/* 测试专用内部符号（定义在 src/bridge/bridge.c，不进公共头，不是 ABI 面）。 */
extern lv_err lv_bridge__inject(lv_bridge *b, const char *lang, int which);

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
static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, st_release, st_refcount };

#define INJ_C1_NO_HANDLE_OPS 1

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }

    if (lv_bridge_check_constraints(b, "python") != TRI_LEGAL) {
        BAD("健康注册的三约束检查不是 LEGAL（基线不成立，后续断言无意义）");
    }
    if (lv_bridge__inject(b, "python", INJ_C1_NO_HANDLE_OPS) != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }
    if (lv_bridge_check_constraints(b, "python") == TRI_LEGAL) {
        BAD("句柄搬运入口缺失的注册被判 LEGAL（C1 载体检查缺失）");
    }
    if (lv_bridge_check_constraints(b, "python") != TRI_PROBLEM) {
        BAD("C1 载体被破坏时没有判 PROBLEM（降格成 UNDECIDABLE 也是违规）");
    }
    lv_arena_destroy(a);
    GOOD("C1 carrier corruption detected as TRI_PROBLEM");
}
