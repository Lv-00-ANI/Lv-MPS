/* neg_blocks_activation_order.c -- 必须失败的违规样例（规格 §4.2 加载序与激活序正交）
 *
 * 违规主张（任一即违规）：
 *   1. 激活序被加载序约束（后加载者不能先激活）；
 *   2. 未加载对象可被激活 / 模块组（分类器）可被激活；
 *   3. 激活改变加载序；
 *   4. 重复激活被当作成功（0）。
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
    lv_ctx *ctx = lv_ctx_create(scratch);
    lv_load_result r;
    lv_meta_view va;
    lv_meta_view vb;

    if (m == NULL || ctx == NULL) {
        return 1;
    }
    (void)lv_ctx_add_protocol(ctx, "demo.x@1.0", "content:" HX);
    (void)lv_meta_load_text(m, scratch, Y_MOD, strlen(Y_MOD), LV_LOAD_MODULE_GROUP, ctx, &r);
    (void)lv_meta_load_text(m, scratch, Y_PL, strlen(Y_PL), LV_LOAD_PLUGIN, ctx, &r);
    (void)lv_meta_load_text(m, scratch, Y_PL_NONE, strlen(Y_PL_NONE), LV_LOAD_PLUGIN, ctx, &r);
    (void)lv_meta_get(m, LV_DOM_PLUGIN, "q", &vb);
    (void)lv_meta_get(m, LV_DOM_PLUGIN, "p", &va);

    /* 禁用行为 1：后加载的 q 先激活必须合法（两序正交），被判 E_NOT_READY 即违规 */
    if (lv_meta_activate(m, "q") != LV_OK) {
        note("activation order constrained by load order (orthogonality broken)");
    }
    /* 禁用行为 3：激活改变加载序 */
    {
        lv_meta_view after;
        (void)lv_meta_get(m, LV_DOM_PLUGIN, "q", &after);
        if (after.load_seq != vb.load_seq) {
            note("activation changed load_seq");
        }
    }
    /* 禁用行为 2：未加载对象 / 分类器可被激活 */
    if (lv_meta_activate(m, "ghost") == LV_OK) {
        note("unloaded id activated");
    }
    if (lv_meta_activate(m, "g") == LV_OK) {
        note("module group (classifier) activated");
    }
    /* 禁用行为 4：重复激活返回 0 */
    if (lv_meta_activate(m, "q") == LV_OK) {
        note("double activation returned LV_OK");
    }
    (void)va;

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_activation_order: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: activation order is orthogonal to load order and invalid"
                  " activations are rejected; this sample fails as expected.\n");
    return 1;
}
