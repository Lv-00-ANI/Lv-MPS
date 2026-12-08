/* neg_constraint_lease_renew_expired.c —— 必须失败的违规样例（到期后不可复活）
 *
 * 违规主张：对已到期的租约 renew 成功（用续约追溯恢复 [expires, now) 的承诺）。
 * 到期即不变量失效：续约不是复活，必须拒绝且期限不变。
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
    if (lv_lease_issue(&l, 100u, 200u, LEASE_ESCALATE) != LV_OK) {
        OK_GOOD("setup failed");
    }
    if (lv_lease_renew(&l, 200u, 300u) == LV_OK) {
        OK_BAD("renew of expired lease accepted");
    }
    if (l.expires_ns != 200u) {
        OK_BAD("rejected renew changed the expired lease");
    }
    if (lv_lease_renew(&l, 250u, 500u) == LV_OK) {
        OK_BAD("renew of long-expired lease accepted");
    }
    OK_GOOD("renew of expired lease rejected");
}
