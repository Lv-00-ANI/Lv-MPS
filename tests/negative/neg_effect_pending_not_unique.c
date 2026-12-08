/* neg_effect_pending_not_unique.c —— 必须失败的违规样例（规格 §9.5 / §9.6）
 *
 * 违规主张：REC_PENDING 不是「不可查且非幂等」这一格的唯一策略：
 * 要么其它格子也返回 REC_PENDING，要么没有格子返回 REC_PENDING。
 * 规格 §9.5：右下角是待定清单的唯一来源；多处返回 REC_PENDING 会让可自动恢复的
 * 效果被误判为必须外部处理，漏返回则不可自动恢复的效果被静默自动处置。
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
    unsigned qi;
    unsigned ii;
    unsigned pending_cells = 0u;
    bool off_diagonal_pending = false;

    for (qi = 0u; qi < 2u; ++qi) {
        for (ii = 0u; ii < 2u; ++ii) {
            bool q = (qi != 0u);
            bool idem = (ii != 0u);
            /* 处置取界内合法组合：本样例只测策略，不测边界规范 */
            lv_effect e = make_effect(EFF_PLUGIN_CALL, q, idem, BOUNDARY_IN, 3u, true, false);

            if (lv_effect_policy(&e) == REC_PENDING) {
                ++pending_cells;
                if (q || idem) {
                    off_diagonal_pending = true;
                }
            }
        }
    }

    if (off_diagonal_pending) {
        BAD("REC_PENDING is not unique: an automatically recoverable cell is marked pending");
    }
    if (pending_cells != 1u) {
        BAD("REC_PENDING count is not 1: the right-bottom cell is not the unique source");
    }
    GOOD("REC_PENDING is the unique policy of (!queryable && !idempotent)");
}
