/* neg_plugin_failed_fini_unreachable.c —— 必须失败的违规样例（B8v U-1 / G75）
 *
 * 违规主张：FAILED 态 fini 不可达（返回 E_NOT_READY，回调不被进入）
 *           —— 这正是 U-1 的旧缺陷：逆函数没有失败态入口，义务被规避。
 * 正确行为：fini 的合法前置是 {READY, FAILED}；FAILED 上 fini -> 执行插件回调，
 *           成功后回到可注销的 REGISTERED。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int g_fini_calls;

static lv_err fail_init(lv_plugin_ctx *ctx) { (void)ctx; return E_INTERNAL; }
static lv_err ok_fini(lv_plugin_ctx *ctx) { (void)ctx; ++g_fini_calls; return LV_OK; }
static lv_err ok_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt =
    { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", fail_init, ok_fini, ok_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;
    bool found = false;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt) != LV_OK) { BAD("register failed"); }
    if (lv_host_init(h, "probe") != E_INTERNAL) { BAD("init did not fail"); }

    /* 违规主张：FAILED 上 fini 不可达 */
    rc = lv_host_fini(h, "probe");
    if (rc == E_NOT_READY) {
        BAD("fini unreachable from FAILED (U-1 regression: inverse has no failure-state path)");
    }
    if (rc != LV_OK) { BAD("fini from FAILED did not succeed"); }
    if (g_fini_calls != 1) { BAD("plugin fini callback was not entered from FAILED"); }
    if (lv_host_state(h, "probe", &found) != PLUGIN_REGISTERED || !found) {
        BAD("successful fini from FAILED did not return to a unregister-able state");
    }
    if (lv_host_unregister(h, "probe") != LV_OK) {
        BAD("plugin still cannot be unregistered after the cleanup fini");
    }
    lv_arena_destroy(a);
    GOOD("fini reachable from FAILED; callback ran; registration cleanly unregisterable");
}
