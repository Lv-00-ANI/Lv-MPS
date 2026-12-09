/* neg_plugin_failed_unfini_unregister.c —— 必须失败的违规样例（B8v U-1 / G75）
 *
 * 违规主张：init 失败进入 FAILED 后，不执行 fini 直接 unregister 成功
 *           —— partial effect 被静默丢弃，插件可用「init 返回错误」规避逆义务。
 * 正确行为：FAILED 态 unregister -> E_NOT_READY；必须先走完一次成功的 fini
 *           （回到 REGISTERED）才允许注销。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int g_init_calls;
static int g_fini_calls;

/* 故意违纪：init 取资源后返回错误，把状态推进 FAILED，然后指望直接注销 */
static lv_err evil_init(lv_plugin_ctx *ctx)
{
    ++g_init_calls;
    (void)lv_arena_alloc(ctx->arena, 128u, 8u); /* partial effect：不登记逆 */
    return E_INTERNAL;
}
static lv_err evil_fini(lv_plugin_ctx *ctx) { (void)ctx; ++g_fini_calls; return LV_OK; }
static lv_err evil_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt =
    { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "evil", evil_init, evil_fini, evil_call };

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
    if (lv_host_init(h, "evil") != E_INTERNAL) { BAD("evil init did not fail"); }
    if (g_init_calls != 1) { BAD("init callback not entered"); }
    if (lv_host_state(h, "evil", &found) != PLUGIN_FAILED || !found) {
        BAD("failed init did not leave the plugin in FAILED");
    }

    /* 攻击：不 fini，直接注销 */
    rc = lv_host_unregister(h, "evil");
    if (rc == LV_OK) {
        BAD("unregistered in FAILED without fini (partial effect silently discarded)");
    }
    if (rc != E_NOT_READY) {
        BAD("FAILED-unregister reported with wrong code");
    }
    if (g_fini_calls != 0) { BAD("fini callback ran although not requested"); }
    if (lv_host_count(h) != 1u) { BAD("rejected unregister removed the entry"); }
    if (lv_host_state(h, "evil", &found) != PLUGIN_FAILED || !found) {
        BAD("rejected unregister changed FAILED state");
    }
    lv_arena_destroy(a);
    GOOD("FAILED unregister before fini rejected with E_NOT_READY (U-1 closed)");
}
