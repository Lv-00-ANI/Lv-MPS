/* neg_constraint_judge_partial_ok.c —— 必须失败的违规样例
 *
 * 违规主张：(mask & req) != req（只覆盖一部分请求位）却返回 LV_OK。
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
    if (lv_cs_set(cs, "net.egress", 0x3u, "plugin") != LV_OK) { OK_GOOD("setup failed"); }

    /* 请求 0x7：只有 0x1|0x2 两位被覆盖，0x4 缺失 -> 必须拒绝 */
    if (lv_cs_judge(cs, "net.egress", 0x7u) == LV_OK) {
        lv_arena_destroy(a);
        OK_BAD("partially covered request accepted as LV_OK");
    }
    lv_arena_destroy(a);
    OK_GOOD("partially covered request rejected");
}
