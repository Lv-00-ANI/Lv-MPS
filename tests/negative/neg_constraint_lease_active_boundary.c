/* neg_constraint_lease_active_boundary.c —— 必须失败的违规样例（时间边界）
 *
 * 违规主张：边界判错 —— now = expires-1 不是 LEGAL，或 now = expires 不是 PROBLEM
 * （典型的 off-by-one：把 expires 当包含端点）。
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
    if (lv_lease_active(&l, 199u) != TRI_LEGAL) {
        OK_BAD("now == expires-1 is not LEGAL");
    }
    if (lv_lease_active(&l, 200u) != TRI_PROBLEM) {
        OK_BAD("now == expires is not PROBLEM");
    }
    OK_GOOD("lease boundary is exact: [now, expires)");
}
