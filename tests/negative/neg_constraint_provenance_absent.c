/* neg_constraint_provenance_absent.c —— 必须失败的违规样例（来源追踪）
 *
 * 违规主张：查询不存在的键的 provenance 返回非 NULL（凭空造出一个来源段）。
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
    cs = lv_cs_create(a, 1u);
    if (cs == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(cs, "present", 0x1u, "s") != LV_OK) { OK_GOOD("setup failed"); }

    if (lv_cs_provenance(cs, "absent") != NULL) {
        lv_arena_destroy(a);
        OK_BAD("provenance of absent key is non-NULL");
    }
    lv_arena_destroy(a);
    OK_GOOD("provenance of absent key is NULL");
}
