/* neg_constraint_lease_unissued_active.c —— 必须失败的违规样例（§13.0 三态不降格）
 *
 * 违规主张：未签发的租约 active 返回 TRI_LEGAL（或降格成 TRI_PROBLEM）。
 * 没有租约可判 -> UNDECIDABLE：既不是「授权有效」，也不是「明确违规」。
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
    if (lv_lease_active(&l, 0u) == TRI_LEGAL) {
        OK_BAD("unissued lease judged LEGAL");
    }
    if (lv_lease_active(&l, 0u) == TRI_PROBLEM) {
        OK_BAD("unissued lease downgraded to PROBLEM");
    }
    if (lv_lease_active(&l, 0u) != TRI_UNDECIDABLE) {
        OK_BAD("unissued lease is not TRI_UNDECIDABLE");
    }
    OK_GOOD("unissued lease is TRI_UNDECIDABLE");
}
