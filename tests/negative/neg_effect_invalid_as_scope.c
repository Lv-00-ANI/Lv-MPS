/* neg_effect_invalid_as_scope.c —— 必须失败的违规样例（规格 §14.7 码分离）
 *
 * 违规主张：参数非法（NULL / 闭集外枚举）被 lv_effect_validate 报成 E_OUT_OF_SCOPE。
 * 依据：§14.7 闭集里 E_OUT_OF_SCOPE = 明确越界（有规则说不行），E_INTERNAL = 内部/参数错；
 * 两者处置可以相同，但码必须不同，否则账本无法分辨「参数写错」与「真的越界」。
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
    lv_effect bad_kind = make_effect((lv_eff_kind)99, true, true, BOUNDARY_IN, 1u, true, false);
    lv_effect bad_boundary =
        make_effect(EFF_NET, true, true, (lv_boundary)99, 1u, false, true);

    if (lv_effect_validate(NULL) == E_OUT_OF_SCOPE ||
        lv_effect_validate(&bad_kind) == E_OUT_OF_SCOPE ||
        lv_effect_validate(&bad_boundary) == E_OUT_OF_SCOPE) {
        BAD("code aliasing: invalid parameter reported as E_OUT_OF_SCOPE (must be E_INTERNAL)");
    }
    GOOD("code separation: invalid parameter is not reported as out-of-scope");
}
