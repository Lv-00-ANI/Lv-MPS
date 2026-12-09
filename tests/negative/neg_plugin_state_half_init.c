/* neg_plugin_state_half_init.c —— 必须失败的违规样例（B8-a 判据 5）
 *
 * 违规主张：宿主存在半初始化中间态 —— 插件在自己的 init 回调里查询状态时，
 *           看到的不是「注册态（REGISTERED）」，而是早产的 READY / 闭集外第 4 态。
 * 正确行为：状态迁移在回调返回之后；回调期间状态 = REGISTERED。
 *           另外 init 失败后状态必须是 FAILED，不能是 READY。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_plugin_state g_seen;
static int g_seen_found;

static lv_err probe_init(lv_plugin_ctx *ctx)
{
    bool found = false;
    lv_plugin_state st = lv_host_state((const lv_host *)ctx->host, "probe", &found);

    g_seen = st;
    g_seen_found = found ? 1 : 0;
    return LV_OK;
}
static lv_err probe_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err probe_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}
static const lv_plugin_vtable g_vt_probe = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", probe_init, probe_fini, probe_call };

static lv_err fail_init(lv_plugin_ctx *ctx) { (void)ctx; return E_INTERNAL; }
static const lv_plugin_vtable g_vt_fail = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "fail", fail_init, probe_fini, probe_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    bool found = false;
    unsigned raw;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt_probe) != LV_OK) { BAD("register failed"); }

    if (lv_host_init(h, "probe") != LV_OK) { BAD("init failed"); }
    if (!g_seen_found) {
        BAD("state query inside init could not see the plugin (half-initialized slot)");
    }
    raw = (unsigned)g_seen;
    if (raw >= (unsigned)PLUGIN__COUNT) {
        BAD("state query inside init returned a fourth state (half-initialized intermediate)");
    }
    if (g_seen != PLUGIN_REGISTERED) {
        BAD("state inside init is not REGISTERED (premature transition)");
    }

    /* init 失败后必须是 FAILED：谎报 READY 就是半初始化态 */
    if (lv_host_register(h, &g_vt_fail) != LV_OK) { BAD("register fail-plugin failed"); }
    if (lv_host_init(h, "fail") != E_INTERNAL) { BAD("failing init did not return its code"); }
    if (lv_host_state(h, "fail", &found) != PLUGIN_FAILED) {
        BAD("failed init left the plugin outside FAILED (half-initialized)");
    }
    if (!found) { BAD("failed plugin vanished from registry"); }
    lv_arena_destroy(a);
    GOOD("no half-initialized intermediate state observable");
}
