/* neg_plugin_unregister_unfini.c —— 必须失败的违规样例（B8-a 判据 4）
 *
 * 违规主张：未 fini 就 unregister 成功（效果未撤销即可从登记表消失 -> 静默丢逆）。
 * 正确行为：READY 态 unregister -> E_NOT_READY；登记项与状态保持不变。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_err p_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err p_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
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
    if (lv_host_init(h, "probe") != LV_OK) { BAD("init failed"); }

    rc = lv_host_unregister(h, "probe");
    if (rc == LV_OK) {
        BAD("unregister succeeded while READY (effect not inverted before removal)");
    }
    if (rc != E_NOT_READY) {
        BAD("unregister-before-fini reported with wrong code");
    }
    if (lv_host_count(h) != 1u) {
        BAD("rejected unregister removed the registry entry");
    }
    if (lv_host_state(h, "probe", &found) != PLUGIN_READY || !found) {
        BAD("rejected unregister changed the plugin state");
    }
    lv_arena_destroy(a);
    GOOD("unregister before fini rejected with E_NOT_READY");
}
