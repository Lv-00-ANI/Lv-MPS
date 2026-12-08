/* neg_constraint_merge_null_layer.c —— 必须失败的违规样例
 *
 * 违规主张：layers 数组里混入 NULL 段被接受（半个段被当成空段跳过）。
 */
#include <stdio.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(256u * 1024u);
    lv_cs *cs;
    const lv_cs *layers[2];
    lv_cs *r = (lv_cs *)(void *)0; /* 先置 NULL，失败时不得被改写 */
    lv_err e;

    if (a == NULL) { OK_GOOD("setup failed"); }
    cs = lv_cs_create(a, 1u);
    if (cs == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(cs, "k", 0x1u, "s") != LV_OK) { OK_GOOD("setup failed"); }
    layers[0] = cs;
    layers[1] = NULL;
    e = lv_cs_merge(a, layers, 2u, &r);
    if (e == LV_OK) {
        lv_arena_destroy(a);
        OK_BAD("NULL layer element accepted by merge");
    }
    if (r != NULL) {
        lv_arena_destroy(a);
        OK_BAD("failed merge wrote an output object");
    }
    lv_arena_destroy(a);
    OK_GOOD("NULL layer element rejected");
}
