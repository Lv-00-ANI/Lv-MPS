/* neg_registry_mg_duplicate_protocol.c —— 必须失败的违规样例（规格 §0.2 / registry.h 契约）
 *
 * 违规主张：同一协议被重复加入模块组协议集（返回 LV_OK），而不是 E_TYPE_MISMATCH。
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
    lv_module_group *mg;
    lv_err e;

    if (a == NULL) { OK_GOOD("setup failed"); }
    mg = lv_mg_create(a, "m");
    if (mg == NULL) { OK_GOOD("setup failed"); }
    if (lv_mg_add_protocol(mg, "proto.a") != LV_OK) { OK_GOOD("setup failed"); }

    e = lv_mg_add_protocol(mg, "proto.a");
    if (e == LV_OK) { OK_BAD("duplicate protocol accepted"); }
    lv_arena_destroy(a);
    OK_GOOD("duplicate protocol rejected");
}
