/* neg_report_checked_drift.c —— 必须失败的违规样例（规格 §0.2 / lv_mps.h I-R3）
 *
 * 违规主张：记账漂移（checked != passes + failures + unknowns）的报告，投影为 TRI_LEGAL
 *           —— 即「读数自相矛盾」被当成通过。
 * 头文件不变量 I-R3：checked == passes + failures + unknowns；checked 是导出量，
 * 调用方不得直接写。漂移只可能来自绕过 API 直接改字段。
 * 正确实现必须检测到漂移、拒绝 LEGAL（本实现判为 TRI_PROBLEM：可判定的明确违反）。
 *
 * 判读方式（与 Makefile 的 negative 目标一致）：
 *   退出码 0  = 违规主张成立（实现有缺陷）      -> make negative 判定「应当失败但通过了」
 *   退出码非 0 = 违规主张如期失败（实现正确）    -> make negative 判定「OK: failed as expected」
 */
#include <stdio.h>

#include "lv_mps.h"

int main(void)
{
    lv_report r;
    lv_tri verdict;

    lv_report_init(&r, 2u);
    lv_report_pass(&r);       /* 一致态：passes=1, checked=1（由 API 维护） */
    r.checked = 9u;           /* 绕过 API 直接写 checked：checked(9) != passes(1)+failures(0)+unknowns(0) */

    verdict = lv_report_project(&r);

    if (verdict == TRI_LEGAL) {
        (void)printf("BAD EXPECTATION HELD: drifted report (checked=%u, derived=%u) projected LEGAL\n",
                     r.checked, r.passes + r.failures + r.unknowns);
        return 0;             /* 违规主张成立：样例「通过了」，这是缺陷信号 */
    }

    (void)fprintf(stderr,
                  "OK: drift violation rejected (checked=%u, derived=%u, verdict=%s)\n",
                  r.checked, r.passes + r.failures + r.unknowns, lv_tri_name(verdict));
    return 1;                 /* 违规主张失败：样例如期失败 */
}
