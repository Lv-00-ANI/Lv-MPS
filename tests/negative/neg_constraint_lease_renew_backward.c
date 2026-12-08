/* neg_constraint_lease_renew_backward.c —— 必须失败的违规样例（续约只能前进）
 *
 * 违规主张：renew 到更早时刻被接受（或原地续约被接受，或期限被改写）。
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
    if (lv_lease_issue(&l, 100u, 200u, LEASE_RECLAIM) != LV_OK) {
        OK_GOOD("setup failed");
    }
    /* 倒退 */
    if (lv_lease_renew(&l, 150u, 180u) == LV_OK) {
        OK_BAD("backward renew accepted");
    }
    if (l.expires_ns != 200u) {
        OK_BAD("rejected backward renew changed expires_ns");
    }
    /* 原地（不前进） */
    if (lv_lease_renew(&l, 150u, 200u) == LV_OK) {
        OK_BAD("non-advancing renew accepted");
    }
    if (l.expires_ns != 200u) {
        OK_BAD("rejected non-advancing renew changed expires_ns");
    }
    OK_GOOD("backward / non-advancing renew rejected");
}
