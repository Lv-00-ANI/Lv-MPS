/* neg_registry_capacity_ceiling.c —— 必须失败的违规样例（规格 §0.2 / registry.h 契约）
 *
 * 违规主张：容量上限 0xFFFFF 被突破：lv_reg_create(0xFFFFF+1) 返回非 NULL。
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
    /* arena 足够容纳 0xFFFFF+1 个槽位（约 84 MB）：超限若被接受，create 会真的成功。
     * 这样「删掉上限检查」的变异体会让本样例 exit 0，边界检查因此有判别力。 */
    lv_arena *a = lv_arena_create(96u * 1024u * 1024u);
    lv_registry *r;

    if (a == NULL) { OK_GOOD("setup failed"); }
    r = lv_reg_create(a, 0xFFFFFu + 1u);
    if (r != NULL) { OK_BAD("capacity 0xFFFFF+1 accepted, ceiling silently truncated or ignored"); }
    lv_arena_destroy(a);
    OK_GOOD("capacity ceiling rejected");
}
