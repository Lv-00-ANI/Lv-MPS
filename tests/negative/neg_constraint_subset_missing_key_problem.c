/* neg_constraint_subset_missing_key_problem.c —— 必须失败的违规样例（裁定 D-012）
 *
 * 违规主张：a 有键不在 b 中（未覆盖），子集判定返回 TRI_PROBLEM。
 * 未覆盖不等于拒绝：注册期结论是「待定」（人还能补规则），不是「明确违反」；
 * 「必须拒绝执行」是运行时 lv_cs_judge 的 E_UNJUDGED，不是本函数的结论。
 */
#include <stdio.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(256u * 1024u);
    lv_cs *sub;
    lv_cs *sup;

    if (a == NULL) { OK_GOOD("setup failed"); }
    sub = lv_cs_create(a, 2u);
    sup = lv_cs_create(a, 1u);
    if (sub == NULL || sup == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(sub, "x", 0x1u, "ct") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(sub, "y", 0x2u, "ct") != LV_OK) { OK_GOOD("setup failed"); }
    /* sup 覆盖了 x 且值足够；只有 y 未覆盖（没有明确违反的键） */
    if (lv_cs_set(sup, "x", 0x3u, "cp") != LV_OK) { OK_GOOD("setup failed"); }

    if (lv_cs_subset(sub, sup) == TRI_PROBLEM) {
        lv_arena_destroy(a);
        OK_BAD("subset with uncovered key judged PROBLEM (uncovered treated as reject)");
    }
    lv_arena_destroy(a);
    OK_GOOD("subset with uncovered key is not PROBLEM");
}
