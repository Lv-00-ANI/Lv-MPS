/* neg_blocks_schema_gate.c -- 必须失败的违规样例（规格 §4.1 B/C + §13.0）
 *
 * 违规主张（任一即违规）：
 *   1. schema 判 PROBLEM 的清单仍被登记；
 *   2. schema 判 UNDECIDABLE 的清单被放行或降格成 PROBLEM 后照常拒绝（降格=把「不知道」当「知道」）。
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
    lv_meta_config cfg = { 8u, 8u, 32u };
    lv_meta *m = lv_meta_create(state, reg, &cfg);
    lv_load_result r;
    lv_state st;
    uint32_t ty = 0u;
    const char *bad = "id: badp\nversion: 1.0\ninterface_hash: " HX "\nhandover_class: hybrid\n";

    if (m == NULL) {
        return 1;
    }
    /* 禁用行为 1：PROBLEM 清单被登记（schema 是登记的前置门） */
    if (lv_meta_load_text(m, scratch, bad, strlen(bad), LV_LOAD_PLUGIN, NULL, &r)
        != TRI_PROBLEM) {
        note("schema PROBLEM manifest was not rejected");
    }
    if (lv_meta_domain_count(m, LV_DOM_PLUGIN) != 0u
        || lv_reg_lookup(reg, "badp", &st, &ty) == LV_OK) {
        note("schema PROBLEM manifest reached the registry");
    }

    /* 禁用行为 2：UNDECIDABLE 被降格成 PROBLEM（§13.0 不得降格） */
    if (lv_meta_load_text(m, scratch, Y_PL, strlen(Y_PL), LV_LOAD_PLUGIN, NULL, &r)
        == TRI_PROBLEM) {
        note("UNDECIDABLE (empty context) degraded to PROBLEM");
    }
    /* 禁用行为 3：UNDECIDABLE 被放行登记 */
    if (lv_meta_domain_count(m, LV_DOM_PLUGIN) != 0u
        || lv_reg_lookup(reg, "p", &st, &ty) == LV_OK) {
        note("UNDECIDABLE manifest reached the registry");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_schema_gate: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: schema gate (PROBLEM rejects, UNDECIDABLE does not degrade);"
                  " this sample fails as expected.\n");
    return 1;
}
