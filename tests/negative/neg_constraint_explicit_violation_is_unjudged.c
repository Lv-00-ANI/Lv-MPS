/* neg_constraint_explicit_violation_is_unjudged.c —— 必须失败的违规样例（§6.5 反向）
 *
 * 违规主张：键存在但授权位不足（有规则说不行）被报成 E_UNJUDGED（未覆盖）。
 * 这两种情形处置可以同为拒绝，但码必须不同。
 */
#include <stdio.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(256u * 1024u);
    lv_cs *cs;

    if (a == NULL) { OK_GOOD("setup failed"); }
    cs = lv_cs_create(a, 1u);
    if (cs == NULL) { OK_GOOD("setup failed"); }
    /* 只有读权限（同键 mask 只有 0x1 位） */
    if (lv_cs_set(cs, "fs.op", 0x1u, "plugin") != LV_OK) { OK_GOOD("setup failed"); }

    if (lv_cs_judge(cs, "fs.op", 0x2u) != E_OUT_OF_SCOPE) {
        lv_arena_destroy(a);
        OK_BAD("explicit violation mislabeled (must be E_OUT_OF_SCOPE, not E_UNJUDGED)");
    }
    lv_arena_destroy(a);
    OK_GOOD("explicit violation is E_OUT_OF_SCOPE");
}
