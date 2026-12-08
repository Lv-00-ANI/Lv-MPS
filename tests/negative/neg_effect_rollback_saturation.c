/* neg_effect_rollback_saturation.c —— 必须失败的违规样例（协调者裁定 D-021）
 *
 * 违规主张：四栏计数在 UINT32_MAX 处回绕（++ 变回 0），于是「非空」被投影成 LEGAL。
 * 依据：D-021 裁定四个计数函数必须饱和到 UINT32_MAX、不回绕；
 * 回绕的后果是「非空看起来是空」——四栏判定把已发生的残留/跳过/拒绝投影成 LEGAL，
 * 正是本项目要防的假绿方向（§13.10「三种假绿」同族）。
 *
 * 构造方式：lv_rollback_report 是公开结构体，直接置计数为 UINT32_MAX 再调用递增入口，
 * 即「2^32 次操作后的边界状态」；4 亿次调用不可行，而直接构造边界状态是真实调用路径
 * 的极限情形（与 adv_report_* 直接写字段的既有做法一致）。
 *
 * 判读方式：退出码 0 = 违规成立（计数回绕，或非空投影成 LEGAL）；
 *           非 0 = 如期失败（实现正确：饱和且判定仍非 LEGAL）。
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

    /* residual > 0 且饱和：不得回绕，也不得判 LEGAL */
    lv_rollback_report_init(&r);
    r.residual = UINT32_MAX;
    lv_rollback_residual(&r);
    if (r.residual != UINT32_MAX) {
        BAD("residual wrapped at UINT32_MAX");
    }
    if (lv_rollback_verdict(&r) == TRI_LEGAL) {
        BAD("non-empty residual projected as LEGAL");
    }

    /* skipped > 0 且饱和 */
    lv_rollback_report_init(&r);
    r.skipped = UINT32_MAX;
    lv_rollback_skipped(&r);
    if (r.skipped != UINT32_MAX) {
        BAD("skipped wrapped at UINT32_MAX");
    }
    if (lv_rollback_verdict(&r) == TRI_LEGAL) {
        BAD("non-empty skipped projected as LEGAL");
    }

    /* refused > 0 且饱和 */
    lv_rollback_report_init(&r);
    r.refused = UINT32_MAX;
    lv_rollback_refused(&r);
    if (r.refused != UINT32_MAX) {
        BAD("refused wrapped at UINT32_MAX");
    }
    if (lv_rollback_verdict(&r) == TRI_LEGAL) {
        BAD("non-empty refused projected as LEGAL");
    }

    /* undone 同样不得回绕（它不参与判定，但计数本身是四栏之一） */
    lv_rollback_report_init(&r);
    r.undone = UINT32_MAX;
    lv_rollback_undone(&r);
    if (r.undone != UINT32_MAX) {
        BAD("undone wrapped at UINT32_MAX");
    }

    /* 三栏同时饱和：判定必须仍是 PROBLEM（不能「加起来溢出成零」） */
    lv_rollback_report_init(&r);
    r.skipped = UINT32_MAX;
    r.refused = UINT32_MAX;
    r.residual = UINT32_MAX;
    lv_rollback_skipped(&r);
    lv_rollback_refused(&r);
    lv_rollback_residual(&r);
    if (r.skipped != UINT32_MAX || r.refused != UINT32_MAX ||
        r.residual != UINT32_MAX) {
        BAD("one or more columns wrapped at UINT32_MAX");
    }
    if (lv_rollback_verdict(&r) != TRI_PROBLEM) {
        BAD("all-three-saturated report is not PROBLEM");
    }

    GOOD("counters saturate at UINT32_MAX; non-empty never projects as LEGAL");
}
