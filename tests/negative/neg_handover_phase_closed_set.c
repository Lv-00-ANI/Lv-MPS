/* tests/negative/neg_handover_phase_closed_set.c -- 必须失败样例（v-b5 F1）
 *
 * 白盒构造：直接包含实现翻译单元，把内部相位注入为闭集外的值（6/7/99/0xFFFFFFFF）。
 *
 * 被禁止的行为：修改入口把闭集外相位当成合法相位处理 ——
 *   返回 LV_OK（把失败报成成功），或改变对象任何字节（静默改写损坏证据）。
 * 原缺陷形态：abort 的 switch 缺 default，phase=99 时返回 LV_OK 并把 phase
 * 改写成 ABORTED —— 一次「成功的假回滚」，且从此再也看不到损坏。
 *
 * 正确实现：12 个修改入口全部返回 E_INTERNAL 且对象字节不变 -> 本程序 exit 1。
 * 违规实现：任一入口返回非 E_INTERNAL 或字节被改写 -> 本程序 exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include "../../src/meta/handover.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOT_NAME "slot.neg.phase"

static int g_bad;

static int violation(const char *what, uint32_t phase, lv_err code)
{
    (void)fprintf(stderr, "VIOLATION: %s（phase=%u 返回 %s）\n", what,
                  (unsigned)phase, lv_err_name(code));
    return EXIT_SUCCESS;   /* 违规成立 -> 阴性样例「通过」-> make negative 报 FAIL */
}

int main(void)
{
    static const uint32_t bad[] = {
        (uint32_t)HO_PHASE__COUNT, 7u, 99u, 0xFFFFFFFFu
    };
    size_t i;

    for (i = 0u; i < sizeof bad / sizeof bad[0]; ++i) {
        lv_arena     *a = lv_arena_create(4096u);
        lv_ho        *h = NULL;
        unsigned char damaged[sizeof(struct lv_ho)];
        size_t        n = sizeof(struct lv_ho);
        lv_err        e;

        if (a == NULL) {
            (void)fprintf(stderr, "neg_handover_phase_closed_set: arena create failed\n");
            return EXIT_FAILURE;
        }
        if (lv_ho_begin(a, SLOT_NAME, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
            lv_arena_destroy(a);
            (void)fprintf(stderr, "neg_handover_phase_closed_set: begin failed\n");
            return EXIT_FAILURE;
        }

        h->phase = bad[i];
        (void)memcpy(damaged, h, n);

#define ATTACK(expr)                                                         \
        do {                                                                 \
            e = (expr);                                                      \
            if (e != E_INTERNAL) {                                           \
                lv_arena_destroy(a);                                         \
                return violation(#expr " 未拒绝损坏相位", bad[i], e);        \
            }                                                                \
            if (memcmp(h, damaged, n) != 0) {                                \
                lv_arena_destroy(a);                                         \
                return violation(#expr " 改写了损坏对象", bad[i], e);        \
            }                                                                \
        } while (0)

        ATTACK(lv_ho_enter(h, "old"));
        ATTACK(lv_ho_enter(h, "new"));
        ATTACK(lv_ho_leave(h, "old"));
        ATTACK(lv_ho_leave(h, "new"));
        ATTACK(lv_ho_drain(h));
        ATTACK(lv_ho_old_write(h));
        ATTACK(lv_ho_note_pending_write(h, 1u));
        ATTACK(lv_ho_note_background(h, 1u));
        ATTACK(lv_ho_fence(h));
        ATTACK(lv_ho_commit(h));
        ATTACK(lv_ho_abort(h));
        ATTACK(lv_ho_destroy_old(h));

#undef ATTACK

        /* 观测面：损坏相位不得被报告成某个合法相位 */
        if (lv_ho_phase_of(h) != HO_PHASE__COUNT) {
            lv_arena_destroy(a);
            return violation("phase_of 把损坏相位报告成合法值", bad[i], LV_OK);
        }
        if (lv_ho_safe_point(h) != TRI_PROBLEM) {
            lv_arena_destroy(a);
            return violation("safe_point 未把损坏状态判为 PROBLEM", bad[i], LV_OK);
        }

        lv_arena_destroy(a);
    }

    (void)g_bad;
    (void)fprintf(stderr,
                  "neg_handover_phase_closed_set: 闭集外相位被全部修改入口拒绝且"
                  "字节不变；契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;   /* 契约成立 -> 阴性样例「失败」-> make negative 报 OK */
}
