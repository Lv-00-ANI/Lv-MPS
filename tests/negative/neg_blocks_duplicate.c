/* neg_blocks_duplicate.c -- 必须失败的违规样例（规格 §11.3 全局唯一 / id 是身份）
 *
 * 违规主张（任一即违规）：
 *   1. 同 id 重复登记模块组成立（第二次覆盖/放行）；
 *   2. 跨清单重复声明同一协议成立；
 *   3. 模块组与插件跨域重名成立；
 *   4. 同 id 重复加载插件成立。
 * 退出码 0 = 违规主张成立（缺陷）；非 0 = 如期失败。
 */
#include <stdio.h>
#include <string.h>
#include "meta/blocks.h"

#define HX "9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a"
#define Y_MOD "module: g\nprotocols:\n  - id: demo.x\n    version: 1.0\n    interface_hash: " HX "\n"
#define Y_PL "id: p\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.x@1.0\n    content: content:" HX "\n"
#define Y_PL_NONE "id: q\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\n"

static const char *Y_PL_ASMOD =
    "id: g\n"
    "version: 1.0\n"
    "interface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\n"
    "handover_class: stateless\n";

static const char *Y_MOD_PROTO_DUP =
    "module: other\n"
    "protocols:\n"
    "  - id: demo.x\n"
    "    version: 1.0\n"
    "    interface_hash: " HX "\n";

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
    (void)lv_meta_load_text(m, scratch, Y_MOD, strlen(Y_MOD), LV_LOAD_MODULE_GROUP, NULL, &r);

    /* 禁用行为 1：同 id 重复登记模块组 */
    if (lv_meta_load_text(m, scratch, Y_MOD, strlen(Y_MOD), LV_LOAD_MODULE_GROUP, NULL, &r)
        == TRI_LEGAL) {
        note("duplicate module id accepted");
    }
    if (lv_meta_domain_count(m, LV_DOM_MODULE) != 1u) {
        note("duplicate module id duplicated the registration");
    }
    /* 禁用行为 2：跨清单重复协议 */
    if (lv_meta_load_text(m, scratch, Y_MOD_PROTO_DUP, strlen(Y_MOD_PROTO_DUP),
                          LV_LOAD_MODULE_GROUP, NULL, &r) == TRI_LEGAL) {
        note("duplicate protocol declaration across manifests accepted");
    }
    /* 禁用行为 3：模块组与插件跨域重名 */
    if (lv_meta_load_text(m, scratch, Y_PL_ASMOD, strlen(Y_PL_ASMOD), LV_LOAD_PLUGIN, ctx, &r)
        == TRI_LEGAL) {
        note("module/plugin cross-domain id collision accepted");
    }
    /* 禁用行为 4：同 id 重复加载插件 */
    (void)lv_meta_load_text(m, scratch, Y_PL_NONE, strlen(Y_PL_NONE), LV_LOAD_PLUGIN, ctx, &r);
    if (lv_meta_load_text(m, scratch, Y_PL_NONE, strlen(Y_PL_NONE), LV_LOAD_PLUGIN, ctx, &r)
        == TRI_LEGAL) {
        note("duplicate plugin id accepted");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_duplicate: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: identity uniqueness enforced (no overwrite/alias); this sample"
                  " fails as expected.\n");
    return 1;
}
