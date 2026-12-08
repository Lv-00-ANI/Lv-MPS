/* tests/negative/neg_handover_destroy_before_commit.c -- 必须失败样例
 * （规格 §14.3 I-F：提交前旧实例的状态不可被销毁）
 *
 * 被禁止的行为：在 INIT / DRAINING / DRAINED / FENCED / ABORTED 任一相位
 * destroy_old 成功。那样旧实例状态在回滚点之前就被释放 —— 回滚不再可能（§8.6）。
 *
 * 正确实现：以上全部返回 E_NOT_READY，提交后才允许 -> 本程序 exit 1。
 * 违规实现：任一相位返回 LV_OK -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.if"
#define N 6u

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_destroy_before_commit: 提交前各相位 destroy_old 全被拒；"
                  "契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}

int main(void)
{
    lv_arena *a = lv_arena_create(16384u);
    lv_ho    *h[N];
    size_t    i;

    if (a == NULL) {
        return violation("arena create failed");
    }
    for (i = 0u; i < N; ++i) {
        h[i] = NULL;
        if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h[i]) != LV_OK || h[i] == NULL) {
            return violation("lv_ho_begin failed");
        }
    }

    /* h[0] INIT；h[1] DRAINING；h[2] DRAINED；h[3] FENCED；h[4] ABORTED */
    if (lv_ho_enter(h[1], "old") != LV_OK || lv_ho_drain(h[1]) != LV_OK) {
        return violation("构造 DRAINING 失败");
    }
    if (lv_ho_drain(h[2]) != LV_OK) {
        return violation("构造 DRAINED 失败");
    }
    if (lv_ho_drain(h[3]) != LV_OK || lv_ho_fence(h[3]) != LV_OK) {
        return violation("构造 FENCED 失败");
    }
    if (lv_ho_drain(h[4]) != LV_OK || lv_ho_abort(h[4]) != LV_OK) {
        return violation("构造 ABORTED 失败");
    }

    for (i = 0u; i < 5u; ++i) {
        if (lv_ho_destroy_old(h[i]) == LV_OK) {
            static const char *const what[] = {
                "INIT 相位 destroy_old 成功", "DRAINING 相位 destroy_old 成功",
                "DRAINED 相位 destroy_old 成功", "FENCED 相位 destroy_old 成功",
                "ABORTED 相位 destroy_old 成功"
            };

            return violation(what[i]);
        }
    }

    /* 对照：提交后才允许销毁；否则本样例的判据基础不成立 */
    if (lv_ho_drain(h[5]) != LV_OK || lv_ho_fence(h[5]) != LV_OK
        || lv_ho_commit(h[5]) != LV_OK) {
        return violation("构造 COMMITTED 失败");
    }
    if (lv_ho_destroy_old(h[5]) != LV_OK) {
        return violation("提交后 destroy_old 仍被拒（I-F 解除点错误）");
    }

    return contract_holds();
}
