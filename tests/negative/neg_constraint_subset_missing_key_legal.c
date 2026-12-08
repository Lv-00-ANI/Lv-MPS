/* neg_constraint_subset_missing_key_legal.c —— 必须失败的违规样例（§6.3 / I-C1）
 *
 * 违规主张：a 有键不在 b 中，子集判定仍返回 TRI_LEGAL（漏键被当成「未覆盖」放过）。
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

    if (lv_cs_subset(sub, sup) == TRI_LEGAL) {
        lv_arena_destroy(a);
        OK_BAD("subset with missing key judged LEGAL");
    }
    if (lv_cs_subset(sub, sup) != TRI_PROBLEM) {
        lv_arena_destroy(a);
        OK_BAD("subset with missing key not judged PROBLEM (downgraded)");
    }
    lv_arena_destroy(a);
    OK_GOOD("subset with missing key is TRI_PROBLEM");
}
