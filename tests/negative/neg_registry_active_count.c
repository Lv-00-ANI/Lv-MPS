/* neg_registry_active_count.c —— 必须失败的违规样例（规格 §0.2 / registry.h 契约）
 *
 * 违规主张：不可服务状态（ST_CREATED）被计入 lv_reg_active_count（可服务集合口径错误）。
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
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_registry *r;
    uint32_t n;

    if (a == NULL) { OK_GOOD("setup failed"); }
    r = lv_reg_create(a, 4u);
    if (r == NULL) { OK_GOOD("setup failed"); }
    if (lv_reg_insert(r, "created", 1u) != LV_OK) { OK_GOOD("setup failed"); }

    n = lv_reg_active_count(r); /* 只有 READY/RUNNING 可服务；CREATED 不是 */
    if (n != 0u) { OK_BAD("CREATED counted as serviceable"); }
    lv_arena_destroy(a);
    OK_GOOD("only READY/RUNNING counted");
}
