/* neg_effect_closed_set_accept.c —— 必须失败的违规样例（规格 §9.4 闭集 / §14.7 参数非法）
 *
 * 违规主张：闭集外的 kind 或 boundary 被 lv_effect_validate 判 LV_OK（闭集检查被删除）。
 * 依据：lv_eff_kind / lv_boundary 是闭集；闭集外造型是参数非法（E_INTERNAL），
 * 不是「明确越界」。放行会让未定义语义进入恢复策略。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/recovery.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_effect make_effect(lv_eff_kind k, bool q, bool idem, lv_boundary b,
                             uint32_t impact, bool proof)
{
    lv_effect e;

    e.kind = k;
    e.queryable = q;
    e.idempotent = idem;
    e.boundary = b;
    e.impact = impact;
    e.has_undo_proof = proof;
    return e;
}

int main(void)
{
    lv_effect bad_kind = make_effect((lv_eff_kind)99, true, true, BOUNDARY_IN, 1u, true);
    lv_effect bad_kind_sentinel =
        make_effect((lv_eff_kind)EFF__COUNT, true, true, BOUNDARY_IN, 1u, true);
    lv_effect bad_boundary =
        make_effect(EFF_NET, true, true, (lv_boundary)99, 1u, false);
    lv_effect bad_boundary_sentinel =
        make_effect(EFF_NET, true, true, (lv_boundary)BOUNDARY__COUNT, 1u, false);

    if (lv_effect_validate(&bad_kind) == LV_OK ||
        lv_effect_validate(&bad_kind_sentinel) == LV_OK ||
        lv_effect_validate(&bad_boundary) == LV_OK ||
        lv_effect_validate(&bad_boundary_sentinel) == LV_OK) {
        BAD("closed set violated: out-of-set kind/boundary accepted");
    }
    GOOD("closed set: out-of-set kind/boundary rejected");
}
