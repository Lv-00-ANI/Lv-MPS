/* neg_report_downgrade.c —— 必须失败的违规样例（规格 §0.2 / §13.0 / I-R1）
 *
 * 违规主张：只有 unknowns、没有 failures 的报告，投影为 TRI_PROBLEM（把「无法判定」降格为「有问题」）。
 * 规格 §13.0：「无法判定」不得因「更严重」而降格成「有问题」。
 * 投影规则：失败非空 -> 失败；否则未知非空 -> 无法判定。
 *
 * 判读方式（与 Makefile 的 negative 目标一致）：
 *   退出码 0  = 违规主张成立（实现发生降格）     -> make negative 判定「应当失败但通过了」
 *   退出码非 0 = 违规主张如期失败（实现正确）     -> make negative 判定「OK: 如期失败」
 */
#include <stdio.h>

#include "lv_mps.h"

int main(void)
{
    lv_report r;
    lv_tri verdict;

    lv_report_init(&r, 3u);
    r.checked = 3u;           /* 名义上查了 3 条 */
    lv_report_unknown(&r);    /* 记录一条未知：unknowns = 1，failures = 0 */

    verdict = lv_report_project(&r);

    if (verdict == TRI_PROBLEM) {
        (void)printf("BAD EXPECTATION HELD: unknowns-only report downgraded to PROBLEM\n");
        return 0;             /* 违规主张成立：样例「通过了」，这是缺陷信号 */
    }

    (void)fprintf(stderr,
                  "OK: downgrade violation rejected (failures=%u, unknowns=%u, verdict=%s)\n",
                  r.failures, r.unknowns, lv_tri_name(verdict));
    return 1;                 /* 违规主张失败：样例如期失败 */
}
