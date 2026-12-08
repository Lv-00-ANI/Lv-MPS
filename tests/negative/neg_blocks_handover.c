/* neg_blocks_handover.c -- 必须失败的违规样例（规格 §8.9 / I-D / §8.11）
 *
 * 违规主张（任一即违规）：
 *   1. 被篡改的状态 S 仍被接管（摘要不等却判等价）；
 *   2. 开始服务后同一槽位出现两个服务者（I-D）；
 *   3. 切回原服务者失败（E 步的逆不成立）。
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

static uint32_t count_serving(lv_meta *m, uint32_t slot)
{
    uint32_t i;
    uint32_t n = 0u;
    lv_meta_view v;
    for (i = 0u; lv_meta_at(m, LV_DOM_PLUGIN, i, &v) == LV_OK; ++i) {
        if (v.serving && v.slot == slot) {
            n += 1u;
        }
    }
    return n;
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
    unsigned char buf[256];
    size_t len = 0u;
    char sbuf[64];

    if (m == NULL || ctx == NULL) {
        return 1;
    }
    (void)lv_ctx_add_protocol(ctx, "demo.x@1.0", "content:" HX);
    (void)lv_meta_load_text(m, scratch, Y_MOD, strlen(Y_MOD), LV_LOAD_MODULE_GROUP, ctx, &r);
    (void)lv_meta_load_text(m, scratch, Y_PL, strlen(Y_PL), LV_LOAD_PLUGIN, ctx, &r);
    (void)lv_meta_load_text(m, scratch, Y_PL_NONE, strlen(Y_PL_NONE), LV_LOAD_PLUGIN, ctx, &r);
    if (lv_boot_serialize(m, "p", buf, sizeof buf, &len) != LV_OK) {
        return 1;
    }

    /* 禁用行为 1：篡改一字节后仍被接管（摘要不等不得判等价） */
    buf[len - 12u] ^= 0xFFu;
    if (lv_boot_takeover(m, "q", buf, len) == LV_OK) {
        note("tampered state S accepted by takeover");
    }
    buf[len - 12u] ^= 0xFFu;

    /* 禁用行为 2：切换后同槽多于一个服务者（I-D） */
    if (lv_boot_start_service(m, "p", 1u) != LV_OK) {
        return 1;
    }
    if (lv_boot_start_service(m, "q", 1u) != LV_OK) {
        return 1;
    }
    if (count_serving(m, 1u) != 1u) {
        note("I-D violated: not exactly one server on slot 1");
    }

    /* 禁用行为 3：切回原服务者失败（E 步的逆） */
    if (lv_boot_revert_service(m, "q") != LV_OK
        || lv_meta_slot_server(m, 1u, sbuf, sizeof sbuf) != LV_OK
        || strcmp(sbuf, "p") != 0
        || count_serving(m, 1u) != 1u) {
        note("revert_service did not restore previous server (I-D inverse broken)");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_handover: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: handover byte-equality, I-D and service revert enforced;"
                  " this sample fails as expected.\n");
    return 1;
}
