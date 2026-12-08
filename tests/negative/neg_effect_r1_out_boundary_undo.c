/* neg_effect_r1_out_boundary_undo.c —— 必须失败的违规样例（规格 §9.4 R1/R2）
 *
 * 违规主张：界外（boundary == BOUNDARY_OUT）效果携带 undo 证据时，lv_effect_validate 判 LV_OK。
 * 规格 R1/R2：界外操作不得用「逆」描述，且不得提供 undo 字段。
 * 本例把补偿置为 true（R2 正向义务已满足），使「带 undo 证据」成为唯一违规，
 * 隔离出 R1/R2 检查本身。
 *
 * 判读方式：退出码 0 = 违规成立（R1/R2 的 undo 检查被删除）；非 0 = 如期失败（实现正确）。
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
    /* 界外 + 有补偿 + 有 undo 证据：补偿满足，唯一违规是 undo 证据 */
    lv_effect e = make_effect(EFF_NET, false, false, BOUNDARY_OUT, 7u, true, true);

    if (lv_effect_validate(&e) == LV_OK) {
        BAD("R1/R2 violated: out-of-boundary effect carrying undo evidence accepted");
    }
    GOOD("R1/R2: out-of-boundary undo evidence rejected");
}
