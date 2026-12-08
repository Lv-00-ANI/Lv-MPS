/* neg_constraint_unjudged_is_out_of_scope.c —— 必须失败的违规样例（§6.5，派单钉住）
 *
 * 违规主张：未覆盖的键被报成 E_OUT_OF_SCOPE（把「规则写漏了」和「明确禁止」混为一谈）。
 * 构造：只有读权限的约束集（只声明了 fs.read），判写请求（键 fs.write 没有任何规则覆盖）。
 * 期望：E_UNJUDGED（不是 E_OUT_OF_SCOPE）。
 */
#include <stdio.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(256u * 1024u);
    lv_cs *cs;
    lv_err e;

    if (a == NULL) { OK_GOOD("setup failed"); }
    cs = lv_cs_create(a, 1u);
    if (cs == NULL) { OK_GOOD("setup failed"); }
    /* 只有读权限：声明了 fs.read 一位 */
    if (lv_cs_set(cs, "fs.read", 0x1u, "plugin") != LV_OK) { OK_GOOD("setup failed"); }

    e = lv_cs_judge(cs, "fs.write", 0x2u);
    if (e != E_UNJUDGED) {
        lv_arena_destroy(a);
        OK_BAD("uncovered key mislabeled (must be E_UNJUDGED, not E_OUT_OF_SCOPE)");
    }
    lv_arena_destroy(a);
    OK_GOOD("uncovered key is E_UNJUDGED");
}
