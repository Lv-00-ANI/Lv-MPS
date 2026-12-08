/* neg_effect_rollback_refused_legal.c —— 必须失败的违规样例（规格 §9.8）
 *
 * 违规主张：refused > 0 而 residual == 0 的报告被判 LEGAL。
 * 「该撤却撤不了」是最可能掩盖残留的一栏；只看 residual 会把这一栏判成通过。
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
    lv_rollback_refused(&r);

    if (r.residual != 0u) {
        (void)fprintf(stderr, "SETUP FAILED: residual must stay zero\n");
        return 2;
    }
    if (lv_rollback_verdict(&r) == TRI_LEGAL) {
        BAD("refused > 0 with residual == 0 judged LEGAL");
    }
    GOOD("refused > 0 with residual == 0 is not LEGAL");
}
