/* neg_plugin_vtable_null_init.c —— 必须失败的违规样例（B8-a 判据 2）
 *
 * 违规主张：vtable 缺少 init 成员仍被注册。
 * 正确行为：三成员任一 NULL -> 拒绝注册（E_TYPE_MISMATCH），登记项不产生。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_err ok_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "missing.init", NULL, ok_fini, ok_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }

    rc = lv_host_register(h, &g_vt);
    if (rc == LV_OK) {
        BAD("vtable with NULL init was registered");
    }
    if (rc != E_TYPE_MISMATCH) {
        BAD("missing init member reported with wrong code");
    }
    if (lv_host_count(h) != 0u) {
        BAD("rejected registration left a registry entry behind");
    }
    lv_arena_destroy(a);
    GOOD("vtable with NULL init rejected");
}
