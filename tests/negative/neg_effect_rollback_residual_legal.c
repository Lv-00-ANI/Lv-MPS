/* neg_effect_rollback_residual_legal.c —— 必须失败的违规样例（规格 §9.8）
 *
 * 违规主张：residual > 0 的四栏报告被判 LEGAL。残留非空是确定的问题，必须 PROBLEM。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/recovery.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_rollback_report r;

    lv_rollback_report_init(&r);
    lv_rollback_residual(&r);
    if (lv_rollback_verdict(&r) == TRI_LEGAL) {
        BAD("residual > 0 judged LEGAL");
    }
    GOOD("residual > 0 is not LEGAL");
}
