/* neg_blocks_rollback_foreign.c -- 必须失败的违规样例（规格 §1.5.2 R-3 界分处置 / 台账 I2）
 *
 * 违规主张：加载失败回滚时撤销了「不属于本次效果」的外部状态
 * （典型事故：别人已用同一 id 旁路登记，回滚把别人的登记注销掉）。
 * 判据：回滚只撤本动作组已生效的逆（applied 记账）；外部登记必须原样保留。
 * 退出码 0 = 违规主张成立（缺陷）；非 0 = 如期失败。
 */
#include <stdio.h>
#include <string.h>
#include "meta/blocks.h"

#define HX "9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a"
#define Y_MOD "module: g\nprotocols:\n  - id: demo.x\n    version: 1.0\n    interface_hash: " HX "\n"
#define Y_PL "id: p\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.x@1.0\n    content: content:" HX "\n"
#define Y_PL_NONE "id: q\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\n"

static int g_violation = 0;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

int main(void)
{
    lv_arena *state = lv_arena_create(1u << 20);
    lv_arena *regar = lv_arena_create(1u << 20);
    lv_arena *scratch = lv_arena_create(1u << 20);
    lv_registry *reg = lv_reg_create(regar, 8u);
    lv_meta_config cfg = { 8u, 8u, 32u };
    lv_meta *m = lv_meta_create(state, reg, &cfg);
    lv_load_result r;
    lv_state st;
    uint32_t ty = 0u;

    if (m == NULL) {
        return 1;
    }
    /* 旁路注册：外部（不属于装载链）先占用了 q */
    if (lv_reg_insert(reg, "q", LV_META_REG_TYPE) != LV_OK) {
        return 1;
    }
    /* 装载链随后用同 id 加载 -> 登记冲突，必须失败并回滚 */
    (void)lv_meta_load_text(m, scratch, Y_PL_NONE, strlen(Y_PL_NONE), LV_LOAD_PLUGIN, NULL, &r);
    /* 禁用行为：回滚把外部登记撤销了 */
    if (lv_reg_lookup(reg, "q", &st, &ty) != LV_OK) {
        note("rollback undid a foreign registration (outside this action group)");
    }
    if (lv_meta_journal_len(m) != 0u) {
        note("failed load left journal residue");
    }
    if (lv_meta_domain_count(m, LV_DOM_PLUGIN) != 0u) {
        note("failed load left plugin domain residue");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_rollback_foreign: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: rollback is scoped to this action group; this sample fails as"
                  " expected.\n");
    return 1;
}
