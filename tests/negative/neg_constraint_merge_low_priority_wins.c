/* neg_constraint_merge_low_priority_wins.c —— 必须失败的违规样例（M1 后者赢）
 *
 * 违规主张：两段有同键不同值时，结果取了低优先级段的值（先者赢 / 遍历序赢）。
 */
#include <stdio.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(256u * 1024u);
    lv_cs *low;
    lv_cs *high;
    const lv_cs *layers[2];
    lv_cs *r = NULL;
    uint64_t m;

    if (a == NULL) { OK_GOOD("setup failed"); }
    low = lv_cs_create(a, 1u);
    high = lv_cs_create(a, 1u);
    if (low == NULL || high == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(low, "res.a", 0x1u, "plugin") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(high, "res.a", 0x5u, "task") != LV_OK) { OK_GOOD("setup failed"); }
    layers[0] = low;
    layers[1] = high;
    if (lv_cs_merge(a, layers, 2u, &r) != LV_OK || r == NULL) { OK_GOOD("setup failed"); }

    m = lv_cs_mask(r, "res.a", NULL);
    if (m != 0x5u) {
        lv_arena_destroy(a);
        OK_BAD("merge did not take the higher-priority segment value (M1 violated)");
    }
    lv_arena_destroy(a);
    OK_GOOD("higher-priority segment wins (M1 holds)");
}
