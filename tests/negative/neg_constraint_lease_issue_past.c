/* neg_constraint_lease_issue_past.c —— 必须失败的违规样例（§6.7）
 *
 * 违规主张：issue(now=100, expires=50) 被接受（签发已过期的租约）。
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
    if (lv_lease_issue(&l, 100u, 50u, LEASE_RECLAIM) == LV_OK) {
        OK_BAD("issue with past expiry accepted");
    }
    if (l.issued) {
        OK_BAD("failed issue left the lease marked as issued");
    }
    OK_GOOD("issue with past expiry rejected");
}
