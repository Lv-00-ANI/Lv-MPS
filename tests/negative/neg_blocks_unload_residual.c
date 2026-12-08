/* neg_blocks_unload_residual.c -- 必须失败的违规样例（规格 §4.1 D / §8.11 / §1.5.2 R-2）
 *
 * 违规主张：卸载后仍残留状态（位域/计数/arena 用量/逆日志），即「卸载是删除而不是逆」。
 * 判据：加载 -> 卸载 -> 状态与加载前逐字节等价（lv_arena_used + 逐项登记数 + 规范字节）。
 * 退出码 0 = 违规主张成立（缺陷，make negative 报 FAIL）；非 0 = 如期失败。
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
    lv_arena *snapar = lv_arena_create(1u << 20);
    lv_registry *reg = lv_reg_create(regar, 8u);
    lv_meta_config cfg = { 8u, 8u, 32u };
    lv_meta *m = lv_meta_create(state, reg, &cfg);
    lv_ctx *ctx = lv_ctx_create(scratch);
    lv_load_result r;
    lv_snapshot *s;
    unsigned char ser[1u << 16];
    size_t ser_len = 0u;

    if (m == NULL || ctx == NULL) {
        return 1;
    }
    (void)lv_ctx_add_protocol(ctx, "demo.x@1.0", "content:" HX);
    s = lv_meta_snapshot(m, snapar);
    if (s == NULL) {
        return 1;
    }

    (void)lv_meta_load_text(m, scratch, Y_MOD, strlen(Y_MOD), LV_LOAD_MODULE_GROUP, ctx, &r);
    (void)lv_meta_load_text(m, scratch, Y_PL, strlen(Y_PL), LV_LOAD_PLUGIN, ctx, &r);
    /* 卸载本身失败也是违规：逆不完整时「卸载」不再成立，不能当作「如期拒绝」 */
    if (lv_meta_unload(m, "p") != LV_OK) {
        note("unload of plugin failed (inverse incomplete)");
    }
    if (lv_meta_unload(m, "g") != LV_OK) {
        note("unload of module group failed (inverse incomplete)");
    }

    /* 禁用行为 1：卸载后与加载前快照不逐字节等价 */
    {
        lv_report d;
        bool eq = lv_meta_snapshot_equal(m, s, &d);
        if (!eq || d.failures != 0u) {
            char msg[128];
            (void)snprintf(msg, sizeof msg, "unload left residual (failures=%u)",
                           (unsigned)d.failures);
            note(msg);
        }
    }
    /* 禁用行为 2：登记数/逆日志未归零 */
    if (lv_meta_domain_count(m, LV_DOM_MODULE) != 0u
        || lv_meta_domain_count(m, LV_DOM_PLUGIN) != 0u
        || lv_meta_domain_count(m, LV_DOM_PROTOCOL) != 0u) {
        note("domain counts not restored after unload");
    }
    if (lv_meta_journal_len(m) != 0u) {
        note("inverse journal not empty after unload");
    }
    /* 禁用行为 3：arena 用量未回到快照值（由快照比对第 3 项承载）。
     * 禁用行为 4：规范字节 memcmp 不等 */
    if (lv_meta_serialize(m, ser, sizeof ser, &ser_len) == LV_OK
        && memcmp(ser, lv_snapshot_bytes(s), lv_snapshot_len(s)) != 0) {
        note("canonical bytes differ from snapshot");
    }
    /* 禁用行为 5：第二次卸载返回 0（调用方会以为又释放了一次） */
    if (lv_meta_unload(m, "g") == LV_OK) {
        note("second unload returned LV_OK");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_blocks_unload_residual: VIOLATION OBSERVED\n");
        return 0; /* 违规主张成立 -> make negative 报 FAIL */
    }
    (void)fprintf(stderr,
                  "OK: unload residual forbidden; unload is the inverse of load,"
                  " so this sample fails as expected.\n");
    return 1;
}
