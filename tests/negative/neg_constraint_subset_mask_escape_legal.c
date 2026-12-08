/* neg_constraint_subset_mask_escape_legal.c —— 必须失败的违规样例（位图子集）
 *
 * 违规主张：a[k] & ~b[k] != 0（位图越界）却仍判 TRI_LEGAL。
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
    sub = lv_cs_create(a, 1u);
    sup = lv_cs_create(a, 1u);
    if (sub == NULL || sup == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(sub, "x", 0x5u, "ct") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(sup, "x", 0x1u, "cp") != LV_OK) { OK_GOOD("setup failed"); }

    if (lv_cs_subset(sub, sup) == TRI_LEGAL) {
        lv_arena_destroy(a);
        OK_BAD("subset with escaping bits judged LEGAL (a[k] & ~b[k] != 0)");
    }
    lv_arena_destroy(a);
    OK_GOOD("subset with escaping bits is not LEGAL");
}
