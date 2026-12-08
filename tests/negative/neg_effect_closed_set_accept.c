/* neg_effect_closed_set_accept.c —— 必须失败的违规样例（规格 §9.4 闭集 / §14.7 参数非法）
 *
 * 违规主张：闭集外的 kind 或 boundary 被 lv_effect_validate 判 LV_OK（闭集检查被删除）。
 * 依据：lv_eff_kind / lv_boundary 是闭集；闭集外造型是参数非法（E_INTERNAL），
 * 不是「明确越界」。放行会让未定义语义进入恢复策略。
 * 每个构造都取「若对应闭集检查被删除就会被接受」的处置组合，以隔离出该检查。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/recovery.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_effect make_effect(lv_eff_kind kind, bool queryable, bool idempotent,
                             lv_boundary boundary, uint32_t impact,
                             bool undo_proof, bool compensation)
{
    lv_effect e;

    e.kind = kind;
    e.queryable = queryable;
    e.idempotent = idempotent;
    e.boundary = boundary;
    e.impact = impact;
    e.has_undo_proof = undo_proof;
    e.has_compensation = compensation;
    return e;
}

int main(void)
{
    /* kind 非法：处置取界内合法组合（undo + 无 comp），删掉 kind 检查即 LV_OK */
    lv_effect bad_kind = make_effect((lv_eff_kind)99, true, true, BOUNDARY_IN, 1u, true, false);
    lv_effect bad_kind_sentinel =
        make_effect((lv_eff_kind)EFF__COUNT, true, true, BOUNDARY_IN, 1u, true, false);

    /* boundary 非法：处置取界外合法组合（无 undo + comp），删掉 boundary 检查即落入
     * 界外分支并被接受 */
    lv_effect bad_boundary =
        make_effect(EFF_NET, true, true, (lv_boundary)99, 1u, false, true);
    lv_effect bad_boundary_sentinel =
        make_effect(EFF_NET, true, true, (lv_boundary)BOUNDARY__COUNT, 1u, false, true);

    if (lv_effect_validate(&bad_kind) == LV_OK ||
        lv_effect_validate(&bad_kind_sentinel) == LV_OK ||
        lv_effect_validate(&bad_boundary) == LV_OK ||
        lv_effect_validate(&bad_boundary_sentinel) == LV_OK) {
        BAD("closed set violated: out-of-set kind/boundary accepted");
    }
    GOOD("closed set: out-of-set kind/boundary rejected");
}
