/* neg_effect_out_boundary_no_compensation.c —— 必须失败的违规样例（规格 §9.4 R2）
 *
 * 违规主张：界外效果既没有 undo 证据、也没有补偿（has_compensation=false）时判 LV_OK。
 * 依据：R2 的正向义务——界外只能提供 compensation 字段；没有补偿的界外效果
 * 在恢复层没有处置方式，只能被记成 skipped（假绿方向）。
 *
 * 判读方式：退出码 0 = 违规成立（R2 正向义务检查被删除）；非 0 = 如期失败（实现正确）。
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
    /* 界外 + 无 undo 证据（R1/R2 的否定面已满足）+ 无补偿：唯一违规是缺 compensation */
    lv_effect e = make_effect(EFF_NET, false, false, BOUNDARY_OUT, 13u, false, false);

    if (lv_effect_validate(&e) == LV_OK) {
        BAD("R2 violated: out-of-boundary effect without compensation accepted");
    }
    GOOD("R2: out-of-boundary effect without compensation rejected");
}
