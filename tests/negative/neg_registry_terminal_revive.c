/* neg_registry_terminal_revive.c —— 必须失败的违规样例（规格 §0.2 / registry.h / 裁定 A）
 *
 * 违规主张：从终止态（DESTROYED / FAILED）出发的非法转移返回的不是 E_DESTROYED（终止态可复活）。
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
    lv_err e;

    if (a == NULL) { OK_GOOD("setup failed"); }
    r = lv_reg_create(a, 4u);
    if (r == NULL) { OK_GOOD("setup failed"); }

    /* DESTROYED 绝对终止：CREATED -> DESTROYED 合法；再从 DESTROYED 出发一律 E_DESTROYED */
    if (lv_reg_insert(r, "dead", 1u) != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_reg_transition(r, "dead", ST_DESTROYED) != LV_OK) { OK_GOOD("setup failed"); }
    e = lv_reg_transition(r, "dead", ST_READY);
    if (e != E_DESTROYED) { OK_BAD("DESTROYED -> READY not rejected with E_DESTROYED"); }

    /* FAILED：唯一合法出口 DESTROYED；FAILED -> RUNNING / FAILED -> FAILED 均 E_DESTROYED */
    if (lv_reg_insert(r, "failed", 1u) != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_reg_transition(r, "failed", ST_LOADING) != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_reg_transition(r, "failed", ST_FAILED) != LV_OK) { OK_GOOD("setup failed"); }
    e = lv_reg_transition(r, "failed", ST_RUNNING);
    if (e != E_DESTROYED) { OK_BAD("FAILED -> RUNNING not rejected with E_DESTROYED"); }
    e = lv_reg_transition(r, "failed", ST_FAILED);
    if (e != E_DESTROYED) { OK_BAD("FAILED -> FAILED self transition not rejected"); }

    lv_arena_destroy(a);
    OK_GOOD("terminal states cannot revive");
}
