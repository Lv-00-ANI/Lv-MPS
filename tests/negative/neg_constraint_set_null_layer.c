/* neg_constraint_set_null_layer.c —— 必须失败的违规样例
 *
 * 违规主张：层名传 NULL 却被接受（来源追踪会失去提供段，或记成空条目）。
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
    if (lv_cs_set(cs, "k", 0x1u, NULL) == LV_OK) {
        lv_arena_destroy(a);
        OK_BAD("NULL layer accepted (provenance would be missing)");
    }
    if (lv_cs_count(cs) != 0u) {
        lv_arena_destroy(a);
        OK_BAD("rejected NULL-layer set left a half entry");
    }
    lv_arena_destroy(a);
    OK_GOOD("NULL layer rejected");
}
