/* neg_constraint_lease_expired_active.c —— 必须失败的违规样例（到期即不变量失效）
 *
 * 违规主张：now == expires（契约边界）时 active 返回 TRI_LEGAL。
 * 有效约束 = Ct for [now, expires)：now >= expires 即失效，必须 PROBLEM。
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
    if (lv_lease_active(&l, 200u) == TRI_LEGAL) {
        OK_BAD("active(now == expires) judged LEGAL");
    }
    if (lv_lease_active(&l, 200u) != TRI_PROBLEM) {
        OK_BAD("active(now == expires) is not TRI_PROBLEM");
    }
    if (lv_lease_active(&l, 201u) == TRI_LEGAL) {
        OK_BAD("active(now > expires) judged LEGAL");
    }
    OK_GOOD("expired lease is TRI_PROBLEM");
}
