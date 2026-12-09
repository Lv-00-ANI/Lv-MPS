/* neg_plugin_consistency_half_state.c —— 必须失败的违规样例（B8-a 判据 5）
 *
 * 违规主张：登记表里存在闭集外状态（半初始化中间态），lv_host_consistency 仍判 LEGAL。
 * 正确行为：consistency 判 TRI_PROBLEM；闭集外状态是「第 4 态」的唯一可构造形态
 *           （正常路径上状态迁移只在回调返回后发生，见 neg_plugin_state_half_init）。
 *
 * 说明：注入入口 lv_host__inject_state 是 host.c 末尾的测试专用内部符号
 * （不进公共头；与 B1 的 lv_ht_next_epoch_from 同法），用于构造损坏态证据。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

extern bool lv_host__inject_state(lv_host *h, const char *id, unsigned raw);

static lv_err ok_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", ok_init, ok_fini, ok_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt) != LV_OK) { BAD("register failed"); }

    /* 闭集哨兵 3（PLUGIN__COUNT）与任意 99 都是「第 4 态」 */
    if (!lv_host__inject_state(h, "probe", (unsigned)PLUGIN__COUNT)) {
        BAD("cannot inject out-of-set state (test hook broken)");
    }
    if (lv_host_consistency(h) != TRI_PROBLEM) {
        BAD("consistency did not flag out-of-set state as PROBLEM");
    }
    if (!lv_host__inject_state(h, "probe", 99u)) {
        BAD("cannot inject out-of-set state 99");
    }
    if (lv_host_consistency(h) != TRI_PROBLEM) {
        BAD("consistency accepted out-of-set state 99");
    }
    lv_arena_destroy(a);
    GOOD("consistency flags half-initialized (out-of-set) state as PROBLEM");
}
