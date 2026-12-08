/* neg_effect_policy_null_any.c —— 必须失败的违规样例（§13.0 无法判定不降格）
 *
 * 违规主张：lv_effect_policy(NULL) 返回四个策略之一（把「没有效果声明」压成确定的恢复策略）。
 * 依据：策略枚举没有 UNDECIDABLE 取值，故必须以闭集外哨兵表达「判不了」；
 * 冒充 REC_ANY 会直接把未知效果当可自动处置，冒充 REC_PENDING 会把未知伪装成已确定待定。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/recovery.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_recovery_policy p = lv_effect_policy(NULL);

    if (p == REC_ANY || p == REC_QUERY_FIX || p == REC_REPLAY || p == REC_PENDING) {
        BAD("NULL effect poses as a definite recovery policy");
    }
    if ((unsigned)p < (unsigned)REC__COUNT) {
        BAD("NULL effect result is inside the closed policy set");
    }
    GOOD("NULL effect returns an out-of-set sentinel, not a policy");
}
