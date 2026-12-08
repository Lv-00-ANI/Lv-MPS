/* neg_registry_id_too_long.c —— 必须失败的违规样例（规格 §0.2 / registry.h 契约）
 *
 * 违规主张：64 字符 id（超出 lv_end_record.id[64] 承载上限）被接受登记，而不是 E_INTERNAL。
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
    char id[128];
    uint32_t i;
    lv_err e;

    for (i = 0u; i < 64u; ++i) { id[i] = (char)('a' + (char)(i % 26u)); }
    id[64] = '\0';

    if (a == NULL) { OK_GOOD("setup failed"); }
    r = lv_reg_create(a, 4u);
    if (r == NULL) { OK_GOOD("setup failed"); }

    e = lv_reg_insert(r, id, 1u);
    if (e == LV_OK) { OK_BAD("64-char id accepted (would be truncated in END record)"); }
    lv_arena_destroy(a);
    OK_GOOD("over-long id rejected");
}
