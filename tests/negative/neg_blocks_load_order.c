/* neg_blocks_load_order.c -- 必须失败的违规样例（规格 §4.2 加载序：协议先于实现）
 *
 * 违规主张：实现可以先于协议加载（或依赖者先于依赖加载）。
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
    lv_state st;
    uint32_t ty = 0u;

    if (m == NULL || ctx == NULL) {
        return 1;
    }
    (void)lv_ctx_add_module(ctx, "g");
    (void)lv_ctx_add_protocol(ctx, "demo.x@1.0", "content:" HX);

    /* 禁用行为 1：协议未加载就加载实现（语境里有协议，装载链仍必须拒绝） */
    if (lv_meta_load_text(m, scratch, Y_PL, strlen(Y_PL), LV_LOAD_PLUGIN, ctx, &r)
        == TRI_LEGAL) {
        note("plugin loaded before its protocol");
    }
    if (lv_reg_lookup(reg, "p", &st, &ty) == LV_OK) {
        note("plugin registered although its protocol is absent");
    }
    /* 禁用行为 2：依赖未加载就加载依赖者 */
    if (lv_meta_load_text(m, scratch, Y_MOD2, strlen(Y_MOD2), LV_LOAD_MODULE_GROUP, ctx, &r)
        == TRI_LEGAL) {
        note("dependent module loaded before its dependency");
    }
    if (lv_reg_lookup(reg, "h", &st, &ty) == LV_OK) {
        note("dependent module registered although dependency is absent");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_load_order: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: load order (protocol before implementation) enforced;"
                  " this sample fails as expected.\n");
    return 1;
}
