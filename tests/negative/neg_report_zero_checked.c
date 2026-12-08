/* neg_report_zero_checked.c —— 必须失败的违规样例（规格 §0.2 / §13.1 / I-R1）
 *
 * 违规主张：expected = 5、checked = 0 的报告，投影为 TRI_LEGAL（把「一项都没跑」当成通过）。
 * 规格 §13.1 表第二行：执行 0 项、预期基数非零 -> 失败；
 * 规格 §14.5 I-R1：除预期基数为零外，检查数为零必须产出「无法判定」或「失败」。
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

    lv_report_init(&r, 5u);   /* expected = 5，checked = 0，三类原始项均为 0 */
    verdict = lv_report_project(&r);

    if (verdict == TRI_LEGAL) {
        (void)printf("BAD EXPECTATION HELD: expected=5, checked=0 projected LEGAL\n");
        return 0;             /* 违规主张成立：样例「通过了」，这是缺陷信号 */
    }

    (void)fprintf(stderr,
                  "OK: zero-checked violation rejected (expected=%u, checked=%u, verdict=%s)\n",
                  r.expected, r.checked, lv_tri_name(verdict));
    return 1;                 /* 违规主张失败：样例如期失败 */
}
