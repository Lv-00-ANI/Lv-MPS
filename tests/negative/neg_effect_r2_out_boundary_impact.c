/* neg_effect_r2_out_boundary_impact.c —— 必须失败的违规样例（规格 §9.4 R2）
 *
 * 违规主张：界外效果携带 undo 证据、且 impact 取另一个值时，lv_effect_validate 判 LV_OK。
 * 规格 R2：界外效果不得提供 undo 字段，只能提供 compensation 字段。
 * 本结构体无 undo / compensation 字段，唯一载体是 has_undo_proof；impact 是影响范围 id
 * （§9.7），不参与边界判定，因此换 impact 不能改变越界结论。
 *
 * 判读方式：退出码 0 = 违规成立（R2 检查被删除，或 impact 被误当成区分依据）；
 *           非 0 = 如期失败（实现正确）。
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
    lv_effect e = make_effect(EFF_NET, false, false, BOUNDARY_OUT, 9u, true);
    lv_effect other = make_effect(EFF_NET, false, false, BOUNDARY_OUT, 7u, true);

    if (lv_effect_validate(&e) == LV_OK) {
        BAD("R2 violated: out-of-boundary undo evidence accepted at impact=9");
    }
    if (lv_effect_validate(&other) == LV_OK) {
        BAD("R2 violated: out-of-boundary undo evidence accepted at impact=7");
    }
    GOOD("R2: out-of-boundary undo evidence rejected regardless of impact");
}
