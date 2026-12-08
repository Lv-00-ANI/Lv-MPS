/* neg_constraint_duplicate_key.c —— 必须失败的违规样例
 *
 * 违规主张：同一对象内重复设置同一键被接受（或原值被静默覆盖）。
 * 键在同一约束集里只有一格；重复设置 > E_TYPE_MISMATCH，原值/来源不得被覆盖。
 */
#include <stdio.h>
#include <string.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(256u * 1024u);
    lv_cs *cs;
    lv_err e;

    if (a == NULL) { OK_GOOD("setup failed"); }
    cs = lv_cs_create(a, 4u);
    if (cs == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(cs, "k", 0x1u, "s1") != LV_OK) { OK_GOOD("setup failed"); }

    e = lv_cs_set(cs, "k", 0x2u, "s2");
    if (e == LV_OK) {
        lv_arena_destroy(a);
        OK_BAD("duplicate key accepted");
    }
    if (lv_cs_mask(cs, "k", NULL) != 0x1u) {
        lv_arena_destroy(a);
        OK_BAD("original value overwritten by rejected duplicate");
    }
    if (lv_cs_provenance(cs, "k") == NULL ||
        strcmp(lv_cs_provenance(cs, "k"), "s1") != 0) {
        lv_arena_destroy(a);
        OK_BAD("original provenance overwritten by rejected duplicate");
    }
    lv_arena_destroy(a);
    OK_GOOD("duplicate key rejected and original preserved");
}
