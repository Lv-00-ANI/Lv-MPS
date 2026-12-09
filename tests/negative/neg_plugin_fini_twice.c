/* neg_plugin_fini_twice.c —— 必须失败的违规样例（B8-a 判据 3）
 *
 * 违规主张：重复 fini 被接受（逆可重复执行，破坏「逆唯一」）。
 * 正确行为：第一次 fini 成功后槽位回到 REGISTERED；第二次 fini -> E_NOT_READY，
 *           fini 回调只被调用一次。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int g_fini_calls;

static lv_err p_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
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
    if (lv_host_init(h, "probe") != LV_OK) { BAD("init failed"); }
    if (lv_host_fini(h, "probe") != LV_OK) { BAD("first fini failed"); }

    rc = lv_host_fini(h, "probe");
    if (rc == LV_OK) {
        BAD("second fini succeeded (inverse executed twice)");
    }
    if (rc != E_NOT_READY) {
        BAD("repeated fini reported with wrong code");
    }
    if (g_fini_calls != 1) {
        BAD("plugin fini callback invoked more than once");
    }
    if (lv_host_state(h, "probe", &found) != PLUGIN_REGISTERED || !found) {
        BAD("state after first fini is not the pre-init state");
    }
    lv_arena_destroy(a);
    GOOD("repeated fini rejected with E_NOT_READY");
}
