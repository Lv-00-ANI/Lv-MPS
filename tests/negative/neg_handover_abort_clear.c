/* tests/negative/neg_handover_abort_clear.c -- 必须失败样例
 * （规格 §14.3 I-E / §8.11 细节二：逆要回到旧值，不是删除）
 *
 * 被禁止的行为：abort 用「清空」代替「回滚」—— 旧实例与新实例都不服务
 * （serving 变 0），或旧实例不再接受请求。
 *
 * 正确实现：abort 后 old_serving 被恢复（serving==1、enter(old) 成功）
 *          -> 本程序 exit 1；清空式 abort -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.abortclear"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_abort_clear: abort 恢复旧值而不是清空；"
                  "契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}

int main(void)
{
    lv_arena *a = lv_arena_create(8192u);

    if (a == NULL) {
        return violation("arena create failed");
    }

    /* 情形 1：DRAINED 中 abort（未 fence）—— 一个「清空式」abort 会把两个
     * 服务者标志都清零，导致无人服务。 */
    {
        lv_ho *h = NULL;

        if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
            return violation("lv_ho_begin failed");
        }
        if (lv_ho_drain(h) != LV_OK) {
            return violation("drain 被拒");
        }
        if (lv_ho_abort(h) != LV_OK) {
            return violation("DRAINED 相位 abort 被拒");
        }
        if (lv_ho_serving(h) == 0u) {
            return violation("abort 后 serving == 0（旧值被删除，不是恢复）");
        }
        if (lv_ho_serving(h) != 1u) {
            return violation("abort 后 serving != 1");
        }
        if (lv_ho_enter(h, "old") != LV_OK) {
            return violation("abort 后 enter(old) 被拒（旧实例不再服务）");
        }
    }

    /* 情形 2：INIT 中 abort（没有任何转移发生）也必须回到开始前 */
    {
        lv_ho *h = NULL;

        if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
            return violation("second lv_ho_begin failed");
        }
        if (lv_ho_abort(h) != LV_OK) {
            return violation("INIT 相位 abort 被拒");
        }
        if (lv_ho_serving(h) != 1u) {
            return violation("INIT abort 后 serving != 1");
        }
        if (lv_ho_enter(h, "old") != LV_OK) {
            return violation("INIT abort 后 enter(old) 被拒");
        }
    }

    return contract_holds();
}
