/* neg_effect_r3_in_boundary_no_proof.c —— 必须失败的违规样例（规格 §9.4 R3）
 *
 * 违规主张：界内（boundary == BOUNDARY_IN）效果没有 has_undo_proof 时，lv_effect_validate 判 LV_OK。
 * 规格 R3：界内效果要标为可逆，必须有逐字节备份 + 试跑逆成功；§9.4 另规定
 * 「未登记即视为不可逆，注册拒绝」—— 注册门就是本函数，缺证据必须拒绝（明确越界）。
 *
 * 判读方式：退出码 0 = 违规成立（R3 检查被删除）；非 0 = 如期失败（实现正确）。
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
    lv_effect e = make_effect(EFF_ATOMIC_REPLACE, true, true, BOUNDARY_IN, 5u, false);

    if (lv_effect_validate(&e) == LV_OK) {
        BAD("R3 violated: in-boundary reversibility claim without undo proof accepted");
    }
    GOOD("R3: in-boundary effect without undo proof rejected");
}
