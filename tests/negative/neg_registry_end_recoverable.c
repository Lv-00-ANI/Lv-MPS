/* neg_registry_end_recoverable.c —— 必须失败的违规样例（规格 §0.2 / registry.h 契约）
 *
 * 违规主张：recoverable 与 END 处置方式不一致：END_RELEASE/END_TRANSFER 被标为可恢复，或唯一可恢复的 END_POOL 被标为不可恢复。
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
    static const lv_end_kind kinds[3] = { END_RELEASE, END_TRANSFER, END_POOL };
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_registry *r;
    uint32_t i;

    if (a == NULL) { OK_GOOD("setup failed"); }
    r = lv_reg_create(a, 4u);
    if (r == NULL) { OK_GOOD("setup failed"); }

    for (i = 0u; i < 3u; ++i) {
        lv_end_record rec = { { 0 }, END_RELEASE, false };
        bool expected = (kinds[i] == END_POOL);

        if (lv_reg_insert(r, "x", 1u) != LV_OK) { OK_GOOD("setup failed"); }
        if (lv_reg_end(r, "x", kinds[i], &rec) != LV_OK) { OK_GOOD("setup failed"); }
        if (rec.recoverable != expected) {
            OK_BAD("recoverable disagrees with END kind (only END_POOL is recoverable)");
        }
    }
    lv_arena_destroy(a);
    OK_GOOD("recoverable only for END_POOL");
}
