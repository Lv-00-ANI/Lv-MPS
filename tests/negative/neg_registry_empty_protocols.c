/* neg_registry_empty_protocols.c —— 必须失败的违规样例（规格 §0.2 / registry.h 契约）
 *
 * 违规主张：空协议集（判定集不具备判定条件）被判为 TRI_PROBLEM —— 把「无法判定」降格为「有问题」。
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
    static const char *const impls[] = { "proto.a" };
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_module_group *mg;
    lv_tri v;

    if (a == NULL) { OK_GOOD("setup failed"); }
    mg = lv_mg_create(a, "empty");
    if (mg == NULL) { OK_GOOD("setup failed"); }

    v = lv_mg_classify(mg, impls, 1u);
    if (v == TRI_PROBLEM) { OK_BAD("empty protocol set downgraded to PROBLEM"); }
    lv_arena_destroy(a);
    OK_GOOD("empty protocol set is not PROBLEM");
}
