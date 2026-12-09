/* neg_plugin_call_after_fini.c —— 必须失败的违规样例（B8-a 行为时序）
 *
 * 违规主张：fini 之后 call 被接受（插件资源已撤销却继续被调用）。
 * 正确行为：fini 成功后槽位回到 REGISTERED；call -> E_NOT_READY，回调不得被调用。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int g_call_calls;

static lv_err p_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err p_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err p_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; ++g_call_calls; return LV_OK;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", p_init, p_fini, p_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt) != LV_OK) { BAD("register failed"); }
    if (lv_host_init(h, "probe") != LV_OK) { BAD("init failed"); }
    if (lv_host_fini(h, "probe") != LV_OK) { BAD("fini failed"); }

    rc = lv_host_call(h, "probe", 1u, 2u);
    if (rc == LV_OK) {
        BAD("call succeeded after fini");
    }
    if (rc != E_NOT_READY) {
        BAD("call-after-fini reported with wrong code");
    }
    if (g_call_calls != 0) {
        BAD("plugin call callback invoked after fini");
    }
    lv_arena_destroy(a);
    GOOD("call after fini rejected with E_NOT_READY");
}
