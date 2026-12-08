/* neg_constraint_subset_empty_legal.c —— 必须失败的违规样例（§13.1 零判据不得通过）
 *
 * 违规主张：两个空约束集的子集判定返回 TRI_LEGAL（空集不做判定 -> UNDECIDABLE）。
 */
#include <stdio.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(256u * 1024u);
    lv_cs *e1;
    lv_cs *e2;
    lv_tri v;

    if (a == NULL) { OK_GOOD("setup failed"); }
    e1 = lv_cs_create(a, 1u);
    e2 = lv_cs_create(a, 1u);
    if (e1 == NULL || e2 == NULL) { OK_GOOD("setup failed"); }
    v = lv_cs_subset(e1, e2);
    if (v == TRI_LEGAL) {
        lv_arena_destroy(a);
        OK_BAD("subset(empty, empty) returned TRI_LEGAL (zero criteria produced pass)");
    }
    if (v != TRI_UNDECIDABLE) {
        lv_arena_destroy(a);
        OK_BAD("subset(empty, empty) is neither LEGAL nor UNDECIDABLE");
    }
    lv_arena_destroy(a);
    OK_GOOD("subset(empty, empty) is TRI_UNDECIDABLE");
}
