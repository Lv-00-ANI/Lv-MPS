/* neg_registry_state_name_aliasing.c —— 必须失败的违规样例（规格 §0.2 / registry.h 契约）
 *
 * 违规主张：闭集外状态被 lv_state_name 冒名为某个合法状态名（没有独立哨兵，诊断会指错态）。
 *
 * 判读方式（与 Makefile 的 negative 目标一致）：
 *   退出码 0  = 违规主张成立（实现发生违反）   -> make negative 判定「应当失败但通过了」
 *   退出码非 0 = 违规主张如期失败（实现正确）   -> make negative 判定「OK: failed as expected」
 */
#include <stdio.h>
#include <string.h>

#include "kernel/registry.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    static const char *const valid[] = { "CREATED", "LOADING", "READY", "RUNNING",
                                         "DRAINING", "DRAINED", "FAILED",
                                         "DESTROYED" };
    const char *name = lv_state_name((lv_state)99);
    size_t i;

    if (name == NULL) { OK_BAD("invalid state has no stable sentinel name"); }
    for (i = 0u; i < 8u; ++i) {
        if (strcmp(name, valid[i]) == 0) { OK_BAD("invalid state aliases a legal state name"); }
    }
    OK_GOOD("invalid state has its own sentinel name");
}
