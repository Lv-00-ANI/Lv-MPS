/* neg_effect_rollback_undone_problem.c —— 必须失败的违规样例（规格 §9.8）
 *
 * 违规主张：只有 undone 非零的报告被判 PROBLEM（把「撤销成功」当成问题）。
 * 依据：undone = 真的撤销了，是成功列；四栏统计口径不同，undone 不参与判定。
 * 反向过严也会破坏判据：能确定合法时必须确定（D-15 的对称面）。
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
    lv_rollback_undone(&r);
    lv_rollback_undone(&r);
    lv_rollback_undone(&r);

    if (lv_rollback_verdict(&r) == TRI_PROBLEM) {
        BAD("successful undo counted as a problem");
    }
    GOOD("undone does not change the verdict");
}
