/* neg_plugin_unknown_id.c —— 必须失败的违规样例（14.2 I2 / B8-a）
 *
 * 违规主张：对未登记 id 的 init/call/fini/unregister 返回成功（或崩溃以外的「成功」）。
 * 正确行为：未登记 -> E_STALE_HANDLE；不崩溃、不改计数。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_err ok_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", ok_init, ok_fini, ok_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;
    bool found = true;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt) != LV_OK) { BAD("register failed"); }

    rc = lv_host_init(h, "absent");
    if (rc == LV_OK) { BAD("init on unregistered id succeeded"); }
    if (rc != E_STALE_HANDLE) { BAD("init on unregistered id: wrong code"); }

    rc = lv_host_call(h, "absent", 1u, 2u);
    if (rc == LV_OK) { BAD("call on unregistered id succeeded"); }
    if (rc != E_STALE_HANDLE) { BAD("call on unregistered id: wrong code"); }

    rc = lv_host_fini(h, "absent");
    if (rc == LV_OK) { BAD("fini on unregistered id succeeded"); }
    if (rc != E_STALE_HANDLE) { BAD("fini on unregistered id: wrong code"); }

    rc = lv_host_unregister(h, "absent");
    if (rc == LV_OK) { BAD("unregister on unregistered id succeeded"); }
    if (rc != E_STALE_HANDLE) { BAD("unregister on unregistered id: wrong code"); }

    if (lv_host_count(h) != 1u) { BAD("unknown-id operations changed count"); }
    if (lv_host_state(h, "absent", &found) != PLUGIN__COUNT || found) {
        BAD("state query for unregistered id claims an entry");
    }
    lv_arena_destroy(a);
    GOOD("unregistered id rejected with E_STALE_HANDLE");
}
