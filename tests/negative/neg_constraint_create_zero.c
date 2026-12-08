/* neg_constraint_create_zero.c —— 必须失败的违规样例（constraint.h 契约 / §6.1）
 *
 * 违规主张：容量 0 的约束集被接受（空集应通过 create(a,1) 不设键得到，
 * 容量 0 的对象无法设置任何键，与 A2/A3 的 create 边界同口径 -> NULL）。
 *
 * 判读方式（Makefile negative 目标）：退出码 0 = 违规主张成立；非 0 = 如期失败。
 */
#include <stdio.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_cs *cs;

    if (a == NULL) {
        OK_GOOD("setup failed");
    }
    cs = lv_cs_create(a, 0u);
    if (cs != NULL) {
        lv_arena_destroy(a);
        OK_BAD("create(capacity=0) accepted");
    }
    lv_arena_destroy(a);
    OK_GOOD("create(capacity=0) rejected");
}
