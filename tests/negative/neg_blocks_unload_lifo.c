/* neg_blocks_unload_lifo.c -- 必须失败的违规样例（规格 §4.1 D / 提炼 10 LIFO）
 *
 * 违规主张（任一即违规）：
 *   1. 越过更晚的加载去卸载（非栈顶）成功；
 *   2. 固定点/协议声明被当可卸载对象；
 *   3. 未加载 id 卸载返回 0（调用方会以为刚释放过）。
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

    if (m == NULL || ctx == NULL) {
        return 1;
    }
    (void)lv_ctx_add_protocol(ctx, "demo.x@1.0", "content:" HX);
    (void)lv_meta_load_text(m, scratch, Y_MOD, strlen(Y_MOD), LV_LOAD_MODULE_GROUP, ctx, &r);
    (void)lv_meta_load_text(m, scratch, Y_PL, strlen(Y_PL), LV_LOAD_PLUGIN, ctx, &r);

    /* 禁用行为 1：g 的逆被 p 的加载压住，卸载 g 必须失败（LIFO） */
    if (lv_meta_unload(m, "g") == LV_OK) {
        note("non-top unload succeeded (LIFO broken)");
    }
    /* 禁用行为 2：固定点/协议不是可卸载对象 */
    if (lv_meta_unload(m, "kernel.arena") == LV_OK) {
        note("mechanism-kernel fixed point unloaded");
    }
    if (lv_meta_unload(m, "demo.x") == LV_OK) {
        note("protocol declaration unloaded independently");
    }
    /* 禁用行为 3：从未加载的 id 卸载返回 0 */
    if (lv_meta_unload(m, "never_loaded") == LV_OK) {
        note("unload of never-loaded id returned LV_OK");
    }
    /* 正常卸载后第二次卸载不得返回 0 */
    if (lv_meta_unload(m, "p") != LV_OK || lv_meta_unload(m, "p") == LV_OK) {
        note("second unload of same id returned LV_OK");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_unload_lifo: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: unload LIFO discipline and non-unloadable kinds enforced;"
                  " this sample fails as expected.\n");
    return 1;
}
