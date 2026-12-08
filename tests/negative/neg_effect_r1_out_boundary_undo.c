/* neg_effect_r1_out_boundary_undo.c —— 必须失败的违规样例（规格 §9.4 R1）
 *
 * 违规主张：界外（boundary == BOUNDARY_OUT）效果携带 undo 证据时，lv_effect_validate 判 LV_OK。
 * 规格 R1：界外操作不得用「逆」描述，只能提供补偿；本结构体没有 reversible 字段，
 * 「用逆描述」的唯一载体就是 has_undo_proof == true。
 *
 * 判读方式：退出码 0 = 违规成立（R1 检查被删除）；非 0 = 如期失败（实现正确）。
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
    lv_effect e = make_effect(EFF_NET, false, false, BOUNDARY_OUT, 7u, true);

    if (lv_effect_validate(&e) == LV_OK) {
        BAD("R1 violated: out-of-boundary effect carrying undo evidence accepted");
    }
    GOOD("R1: out-of-boundary undo evidence rejected");
}
