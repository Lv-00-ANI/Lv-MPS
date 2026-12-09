/* neg_plugin_id_too_long.c —— 必须失败的违规样例（G21 口径）
 *
 * 违规主张：64 字符插件 id 被接受（静默截断到 63 + NUL，两个不同 id 撞成同一个）。
 * 正确行为：register 与四个生命周期入口对超长 id 一律 E_INTERNAL，不截断。
 */
#include <stdio.h>
#include <string.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static char g_id[80];

static lv_err ok_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, g_id, ok_init, ok_fini, ok_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;

    if (a == NULL) { BAD("cannot create arena"); }
    (void)memset(g_id, 'x', 64u);
    g_id[64] = '\0';
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }

    rc = lv_host_register(h, &g_vt);
    if (rc == LV_OK) {
        BAD("64-char plugin id accepted (would be silently truncated)");
    }
    if (rc != E_INTERNAL) {
        BAD("overlong id reported with wrong code");
    }
    if (lv_host_count(h) != 0u) { BAD("overlong id left a registry entry"); }

    /* 四个入口同口径：超长 id 不是「未登记」，是非法入参 */
    if (lv_host_init(h, g_id) == E_STALE_HANDLE) {
        BAD("overlong id treated as ordinary unregistered id (truncation path exists)");
    }
    if (lv_host_init(h, g_id) != E_INTERNAL) { BAD("init overlong id: wrong code"); }
    if (lv_host_call(h, g_id, 0u, 0u) != E_INTERNAL) { BAD("call overlong id: wrong code"); }
    if (lv_host_fini(h, g_id) != E_INTERNAL) { BAD("fini overlong id: wrong code"); }
    if (lv_host_unregister(h, g_id) != E_INTERNAL) { BAD("unregister overlong id: wrong code"); }
    lv_arena_destroy(a);
    GOOD("overlong plugin id rejected with E_INTERNAL");
}
