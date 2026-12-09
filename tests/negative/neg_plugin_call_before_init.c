/* neg_plugin_call_before_init.c —— 必须失败的违规样例（B8-a 行为时序）
 *
 * 违规主张：init 之前 call 被接受（插件代码在未初始化状态下执行）。
 * 正确行为：call 仅 READY 态可执行；REGISTERED -> E_NOT_READY，回调不得被调用。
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
    bool found = false;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt) != LV_OK) { BAD("register failed"); }

    rc = lv_host_call(h, "probe", 1u, 2u);
    if (rc == LV_OK) {
        BAD("call succeeded before init");
    }
    if (rc != E_NOT_READY) {
        BAD("call-before-init reported with wrong code");
    }
    if (g_call_calls != 0) {
        BAD("plugin call callback invoked before init");
    }
    if (lv_host_state(h, "probe", &found) != PLUGIN_REGISTERED || !found) {
        BAD("rejected call changed plugin state");
    }
    lv_arena_destroy(a);
    GOOD("call before init rejected with E_NOT_READY");
}
