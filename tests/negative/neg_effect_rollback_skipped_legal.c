/* neg_effect_rollback_skipped_legal.c —— 必须失败的违规样例（规格 §9.8）
 *
 * 违规主张：skipped > 0 而 residual == 0 的报告被判 LEGAL。
 * 这正是只检查 residual 会漏掉的一栏：「本来不需要撤」与「该撤却撤不了」在事故里
 * 是完全不同的两件事，且都可能掩盖残留。规格判据要求残留为空 <=> skipped 与 refused 皆为零。
 *
 * 判读方式：退出码 0 = 违规成立（派单钉住的负例）；非 0 = 如期失败（实现正确）。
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
    lv_rollback_skipped(&r);

    if (r.residual != 0u) {
        (void)fprintf(stderr, "SETUP FAILED: residual must stay zero\n");
        return 2;
    }
    if (lv_rollback_verdict(&r) == TRI_LEGAL) {
        BAD("skipped > 0 with residual == 0 judged LEGAL");
    }
    GOOD("skipped > 0 with residual == 0 is not LEGAL");
}
