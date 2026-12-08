/* neg_constraint_lease_issue_equal.c —— 必须失败的违规样例（时间边界）
 *
 * 违规主张：issue(now=100, expires=100) 被接受。租约区间是 [now, expires)，
 * now == expires 是空区间：没有可承诺的时刻，与「过去时间」同判。
 */
#include <stdio.h>
#include <string.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_lease l;

    (void)memset(&l, 0, sizeof l);
    if (lv_lease_issue(&l, 100u, 100u, LEASE_RECLAIM) == LV_OK) {
        OK_BAD("issue with zero-length interval accepted");
    }
    OK_GOOD("issue with zero-length interval rejected");
}
