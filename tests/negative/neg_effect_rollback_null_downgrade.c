/* neg_effect_rollback_null_downgrade.c —— 必须失败的违规样例（§13.0）
 *
 * 违规主张：lv_rollback_verdict(NULL) 被判 LEGAL 或 PROBLEM（把「输入缺失」降格成确定结论）。
 * 依据：§13.0 判据「输入缺失」属于无法判定，不得降格。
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
    lv_tri v = lv_rollback_verdict(NULL);

    if (v == TRI_LEGAL || v == TRI_PROBLEM) {
        BAD("NULL rollback report downgraded to a definite verdict");
    }
    GOOD("NULL rollback report is UNDECIDABLE");
}
