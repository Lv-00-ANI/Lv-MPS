/* neg_plugin_fini_before_init.c —— 必须失败的违规样例（B8-a 判据 3）
 *
 * 违规主张：未 init 就 fini 返回成功（fini 不是 init 的逆，而是一个可重复的清理动作）。
 * 正确行为：fini 只能在 READY 态执行；未 init -> E_NOT_READY，插件 fini 回调不得被调用。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int g_init_calls;
static int g_fini_calls;

static lv_err p_init(lv_plugin_ctx *ctx) { (void)ctx; ++g_init_calls; return LV_OK; }
static lv_err p_fini(lv_plugin_ctx *ctx) { (void)ctx; ++g_fini_calls; return LV_OK; }
static lv_err p_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", p_init, p_fini, p_call };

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

    rc = lv_host_fini(h, "probe");
    if (rc == LV_OK) {
        BAD("fini succeeded before init (inverse performed without forward action)");
    }
    if (rc != E_NOT_READY) {
        BAD("fini-before-init reported with wrong code");
    }
    if (g_fini_calls != 0) {
        BAD("plugin fini callback was invoked without init");
    }
    if (lv_host_state(h, "probe", &found) != PLUGIN_REGISTERED || !found) {
        BAD("state changed by rejected fini");
    }
    if (lv_host_count(h) != 1u) {
        BAD("rejected fini changed registration count");
    }
    lv_arena_destroy(a);
    GOOD("fini before init rejected with E_NOT_READY");
}
