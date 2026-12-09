/* neg_plugin_duplicate_id.c —— 必须失败的违规样例（B8-a 注册检查）
 *
 * 违规主张：同 id 的两个 vtable 被接受（后者覆盖前者），插件身份不再唯一。
 * 正确行为：id 是身份，重复注册 -> E_TYPE_MISMATCH；原登记项不被覆盖，状态不变。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int g_a_init_calls;
static int g_b_init_calls;

static lv_err a_init(lv_plugin_ctx *ctx) { (void)ctx; ++g_a_init_calls; return LV_OK; }
static lv_err b_init(lv_plugin_ctx *ctx) { (void)ctx; ++g_b_init_calls; return LV_OK; }
static lv_err ok_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err ok_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt_a = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "dup", a_init, ok_fini, ok_call };
static const lv_plugin_vtable g_vt_b = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "dup", b_init, ok_fini, ok_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;
    bool found = false;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt_a) != LV_OK) { BAD("register A failed"); }

    rc = lv_host_register(h, &g_vt_b);
    if (rc == LV_OK) {
        BAD("duplicate plugin id accepted (identity overwritten)");
    }
    if (rc != E_TYPE_MISMATCH) {
        BAD("duplicate id reported with wrong code");
    }
    if (lv_host_count(h) != 1u) {
        BAD("duplicate registration created a second entry");
    }
    if (lv_host_state(h, "dup", &found) != PLUGIN_REGISTERED || !found) {
        BAD("original entry state changed by rejected duplicate");
    }
    /* 原登记项仍然可初始化，且执行的是 A 的 init */
    if (lv_host_init(h, "dup") != LV_OK) { BAD("original plugin no longer init-able"); }
    if (g_a_init_calls != 1 || g_b_init_calls != 0) {
        BAD("duplicate registration hijacked the entry (B init ran)");
    }
    lv_arena_destroy(a);
    GOOD("duplicate plugin id rejected; original identity preserved");
}
