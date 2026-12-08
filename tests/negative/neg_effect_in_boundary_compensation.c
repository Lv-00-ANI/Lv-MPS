/* neg_effect_in_boundary_compensation.c —— 必须失败的违规样例（规格 §9.4 R2 反面）
 *
 * 违规主张：界内效果同时携带 undo 证据与补偿（has_compensation=true）时判 LV_OK。
 * 依据：界内处置叫逆，界外处置叫补偿，两者不得混用（规格 §9.4 R1-R4 的总纲）；
 * 结构体两个处置槽由 boundary 决定哪个合法（recovery.h L39-44）：
 * 界内必须给 undo 证据、且不得给补偿。
 *
 * 判读方式：退出码 0 = 违规成立（界内补偿混入检查被删除）；非 0 = 如期失败（实现正确）。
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
    /* 界内 + undo 证据齐全 + 额外给了补偿：R3 已满足，唯一违规是把补偿混入界内 */
    lv_effect e = make_effect(EFF_ATOMIC_REPLACE, true, true, BOUNDARY_IN, 11u, true, true);

    if (lv_effect_validate(&e) == LV_OK) {
        BAD("R2-reverse violated: in-boundary effect with compensation accepted");
    }
    GOOD("R2-reverse: in-boundary compensation rejected");
}
