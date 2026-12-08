/* neg_constraint_create_overlimit.c —— 必须失败的违规样例（容量上限 0xFFFFF）
 *
 * 违规主张：create(0xFFFFF+1) 被接受（上限被静默截断成 0xFFFFF 也算违规，
 * 那会让两个键共享同一槽）。arena 给 64 MiB，使「删掉上限检查」的变异体
 * 真的能分配成功（约 36 MiB），负例因此有判别力。
 */
#include <stdio.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u * 1024u);
    lv_cs *cs;

    if (a == NULL) {
        OK_GOOD("setup failed");
    }
    cs = lv_cs_create(a, 0xFFFFFu + 1u);
    if (cs != NULL) {
        lv_arena_destroy(a);
        OK_BAD("create(0xFFFFF+1) accepted");
    }
    lv_arena_destroy(a);
    OK_GOOD("create(0xFFFFF+1) rejected");
}
