/* neg_constraint_on_expiry_name_aliasing.c —— 必须失败的违规样例（名称表）
 *
 * 违规主张：闭集外造型返回 NULL 或冒名为两个合法处置名之一；或两个合法名不互异。
 */
#include <stdio.h>
#include <string.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    const char *reclaim = lv_on_expiry_name(LEASE_RECLAIM);
    const char *escalate = lv_on_expiry_name(LEASE_ESCALATE);
    const char *bad = lv_on_expiry_name((lv_on_expiry)99);

    if (reclaim == NULL || escalate == NULL) {
        OK_BAD("valid on_expiry name is NULL");
    }
    if (strcmp(reclaim, escalate) == 0) {
        OK_BAD("two on_expiry names alias each other");
    }
    if (bad == NULL) {
        OK_BAD("out-of-set on_expiry returns NULL");
    }
    if (strcmp(bad, reclaim) == 0 || strcmp(bad, escalate) == 0) {
        OK_BAD("out-of-set on_expiry aliases a valid name");
    }
    OK_GOOD("on_expiry names are distinct and out-of-set has a sentinel");
}
