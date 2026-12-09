/* neg_bridge_constraint_c2.c -- 必须失败的违规样例（B8-b：三约束 check 三态）
 *
 * 违规主张：桥声称已 detach（attached == false）却仍持有语言侧运行时指针 rt ——
 *           「不持内核/外来指针」的载体被破坏，而检查判 LEGAL。
 * 正确行为：注入 C2 破坏后 lv_bridge_check_constraints 必须判 TRI_PROBLEM。
 *           这条对应 S4.4 哑桥约束二「只通过内核协议交互，不直接持有指针」的运行时载体。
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

#define INJ_C2_RETAINED_RT 2

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK || lv_bridge_attach(b, "python") != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }

    if (lv_bridge__inject(b, "python", INJ_C2_RETAINED_RT) != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }
    if (lv_bridge_check_constraints(b, "python") == TRI_LEGAL) {
        BAD("detach 后仍持有 rt 的桥被判 LEGAL（C2 载体检查缺失）");
    }
    if (lv_bridge_check_constraints(b, "python") != TRI_PROBLEM) {
        BAD("C2 载体被破坏时没有判 PROBLEM");
    }
    lv_arena_destroy(a);
    GOOD("C2 carrier corruption detected as TRI_PROBLEM");
}
