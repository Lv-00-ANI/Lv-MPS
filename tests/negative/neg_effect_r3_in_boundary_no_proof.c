/* neg_effect_r3_in_boundary_no_proof.c —— 必须失败的违规样例（规格 §9.4 R3）
 *
 * 违规主张：界内（boundary == BOUNDARY_IN）效果没有 has_undo_proof 时，lv_effect_validate 判 LV_OK。
 * 规格 R3：界内效果要标为可逆，必须有逐字节备份 + 试跑逆成功；§9.4 另规定
 * 「未登记即视为不可逆，注册拒绝」。本例不带补偿，使「缺 undo 证据」成为唯一违规。
 *
 * 判读方式：退出码 0 = 违规成立（R3 检查被删除）；非 0 = 如期失败（实现正确）。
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
    /* 界内 + 无 undo 证据 + 无补偿：唯一违规是缺逆证据 */
    lv_effect e = make_effect(EFF_ATOMIC_REPLACE, true, true, BOUNDARY_IN, 5u, false, false);

    if (lv_effect_validate(&e) == LV_OK) {
        BAD("R3 violated: in-boundary reversibility claim without undo proof accepted");
    }
    GOOD("R3: in-boundary effect without undo proof rejected");
}
