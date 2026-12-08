/* neg_constraint_merge_input_mutated.c —— 必须失败的违规样例（不可变对象纪律）
 *
 * 违规主张：merge 原地修改了输入对象（键集/值/来源被改写）。
 */
#include <stdio.h>
#include <string.h>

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
    const char *p;

    if (a == NULL) { OK_GOOD("setup failed"); }
    low = lv_cs_create(a, 2u);
    high = lv_cs_create(a, 2u);
    if (low == NULL || high == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(low, "res.a", 0x1u, "plugin") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(low, "res.b", 0x3u, "plugin") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(high, "res.a", 0x5u, "task") != LV_OK) { OK_GOOD("setup failed"); }
    layers[0] = low;
    layers[1] = high;
    if (lv_cs_merge(a, layers, 2u, &r) != LV_OK || r == NULL) { OK_GOOD("setup failed"); }

    if (lv_cs_count(low) != 2u) {
        lv_arena_destroy(a);
        OK_BAD("merge changed input key count");
    }
    if (lv_cs_mask(low, "res.a", NULL) != 0x1u) {
        lv_arena_destroy(a);
        OK_BAD("merge changed input value");
    }
    p = lv_cs_provenance(low, "res.a");
    if (p == NULL || strcmp(p, "plugin") != 0) {
        lv_arena_destroy(a);
        OK_BAD("merge changed input provenance");
    }
    lv_arena_destroy(a);
    OK_GOOD("merge input unmodified");
}
