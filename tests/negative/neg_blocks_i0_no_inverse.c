/* neg_blocks_i0_no_inverse.c -- 必须失败的违规样例（规格 §1.5.2 R-2 / I0）
 *
 * 违规主张：逆动作写不进内核逆日志时，效果仍然发生（「发生后才找逆」）。
 * 判据：逆日志容量不足 -> 加载必须整体失败且零效果。
 * 退出码 0 = 违规主张成立（缺陷）；非 0 = 如期失败。
 */
#include <stdio.h>
#include <string.h>
#include "meta/blocks.h"

#define HX "9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a"
#define Y_MOD "module: g\nprotocols:\n  - id: demo.x\n    version: 1.0\n    interface_hash: " HX "\n"
#define Y_MOD2 "module: h\nrequires_modules:\n  - g\n"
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
    /* 逆日志只有 3 格：一次 plain 加载恰好要 3 格（SEQ/REG_INSERT/DOM_ADD） */
    lv_meta_config cfg = { 8u, 8u, 3u };
    lv_meta *m = lv_meta_create(state, reg, &cfg);
    lv_load_result r;
    lv_state st;
    uint32_t ty = 0u;
    const char *mod_plain = "module: g\n"; /* plain 加载：SEQ + REG_INSERT + DOM_ADD = 3 条逆 */

    if (m == NULL) {
        return 1;
    }
    /* 占满逆日志（合法：3 格正好够一次加载） */
    if (lv_meta_load_text(m, scratch, mod_plain, strlen(mod_plain),
                          LV_LOAD_MODULE_GROUP, NULL, &r) != TRI_LEGAL) {
        return 1;
    }
    if (lv_meta_journal_len(m) != 3u) {
        return 1;
    }
    /* 禁用行为：逆写不进去却仍登记了插件（效果先于逆发生） */
    (void)lv_meta_load_text(m, scratch, Y_PL_NONE, strlen(Y_PL_NONE), LV_LOAD_PLUGIN, NULL, &r);
    if (lv_reg_lookup(reg, "q", &st, &ty) == LV_OK) {
        note("effect happened although its inverse could not be registered");
    }
    if (lv_meta_domain_count(m, LV_DOM_PLUGIN) != 0u) {
        note("plugin domain mutated despite inverse registration failure");
    }
    if (lv_meta_journal_len(m) != 3u) {
        note("journal mutated by a failed load (partial effect)");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_i0_no_inverse: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: no-inverse-no-effect (I0/R-2) enforced; this sample fails as"
                  " expected.\n");
    return 1;
}
