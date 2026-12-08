/* neg_constraint_subset_missing_key_legal.c —— 必须失败的违规样例（§6.3 字面 / 裁定 D-012）
 *
 * 违规主张：a 有键不在 b 中（未覆盖），子集判定却返回 TRI_LEGAL（把「规则没覆盖」
 * 当成「包含成立」放过了）。
 * 正确结论：TRI_UNDECIDABLE（注册期待定 —— 人还能补规则），既不是 LEGAL 也不是 PROBLEM。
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
    if (lv_cs_set(sup, "x", 0x7u, "cp") != LV_OK) { OK_GOOD("setup failed"); }

    /* y 在 sup 中不存在 = 未覆盖 -> 必须 UNDECIDABLE；判 LEGAL 就是违规 */
    if (lv_cs_subset(sub, sup) == TRI_LEGAL) {
        lv_arena_destroy(a);
        OK_BAD("subset with missing key judged LEGAL (uncovered treated as pass)");
    }
    lv_arena_destroy(a);
    OK_GOOD("subset with missing key is not LEGAL");
}
