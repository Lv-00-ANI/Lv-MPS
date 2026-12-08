/* neg_constraint_capacity_full.c —— 必须失败的违规样例
 *
 * 违规主张：键容量满后仍接受设置（静默丢弃/挤掉已有键）。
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
    cs = lv_cs_create(a, 2u);
    if (cs == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(cs, "a", 0x1u, "s") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(cs, "b", 0x2u, "s") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(cs, "c", 0x4u, "s") == LV_OK) {
        lv_arena_destroy(a);
        OK_BAD("set beyond capacity accepted");
    }
    if (lv_cs_count(cs) != 2u || lv_cs_mask(cs, "a", NULL) != 0x1u) {
        lv_arena_destroy(a);
        OK_BAD("existing keys disturbed by over-capacity set");
    }
    lv_arena_destroy(a);
    OK_GOOD("set beyond capacity rejected");
}
