/* tests/negative/neg_err_deleted_code_still_known.c -- 必须失败样例
 * （收尾批次任务 A：删除两个无发射点的错误码；规格 §14.7；audit/spec-gaps.md G79）
 *
 * 被禁止的行为：**已删除的码仍被闭集认领**，或删除时重排了历史码值。
 *   - 若 E_CONSTRAINT_CHANGED(22) / E_DEPTH_EXCEEDED(50) 仍在闭集里，lv_err_name 会
 *     返回旧名 —— 说明「删除」没有发生（或只删了枚举项、没清理名称表）。
 *   - 若删除时把后续枚举值往前挪，E_LEASE_EXPIRED / E_ARENA_FULL 等的值会漂移，
 *     历史日志里的旧码会被错误解释。
 *
 * 对照组（正确实现）：两个旧值回落到 E_UNKNOWN_CODE，且空洞两侧码值保持不变
 *   -> 本样例 exit 1（如期失败，make 判 OK）。
 * 违规实现：旧名仍被认领，或码值被重排 -> 本样例 exit 0（make 判红）。
 *
 * 说明：本样例只消费公共头 lv_mps.h（枚举项已不存在，因此不能引用符号，只能用
 *   旧数值验证「值空间」）；它不 include 任何实现文件。
 */
#include "lv_mps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_err_deleted_code_still_known: 22/50 均回落 E_UNKNOWN_CODE 且"
                  "码值未漂移；删除契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}

int main(void)
{
    const char *n22 = lv_err_name((lv_err)22);
    const char *n50 = lv_err_name((lv_err)50);

    if (n22 == NULL || n50 == NULL) {
        return violation("lv_err_name 对已删除码返回 NULL（必须是非空哨兵串）");
    }
    /* 已删除的码不得再被名称表认领为旧名（旧名不是「预留」，是「不存在」）。 */
    if (strcmp(n22, "E_CONSTRAINT_CHANGED") == 0) {
        return violation("22 仍被认领为 E_CONSTRAINT_CHANGED（删除未生效）");
    }
    if (strcmp(n50, "E_DEPTH_EXCEEDED") == 0) {
        return violation("50 仍被认领为 E_DEPTH_EXCEEDED（删除未生效）");
    }
    if (strcmp(n22, "E_UNKNOWN_CODE") != 0 || strcmp(n50, "E_UNKNOWN_CODE") != 0) {
        return violation("已删除码没有回落到 E_UNKNOWN_CODE（名称表出现第三种行为）");
    }

    /* 空洞纪律：删除不得重排历史码值（否则日志里的旧码被错误解释）。 */
    if ((int)E_LEASE_EXPIRED != 23) {
        return violation("E_LEASE_EXPIRED 的值不再是 23（空洞被重排）");
    }
    if ((int)E_POOL_GONE != 40) {
        return violation("E_POOL_GONE 的值不再是 40");
    }
    if ((int)E_ARENA_FULL != 51) {
        return violation("E_ARENA_FULL 的值不再是 51（空洞被重排）");
    }
    if ((int)E_INTERNAL != 255) {
        return violation("E_INTERNAL 的值不再是 255");
    }
    /* 闭集规模：删除后 15 个码（含 LV_OK）。这里用「已删码不再被认领」间接判，
     * 不把码表复制进样例（复制会变成第二个真相来源）。 */
    return contract_holds();
}
