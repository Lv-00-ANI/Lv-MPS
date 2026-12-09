/* neg_plugin_ctx_narrow.c —— 必须失败的违规样例（B8-a 判据 6：窄签名）
 *
 * 违规主张：
 *   (a) 入口上下文被加宽（出现第二个内核对象指针 / 额外字段），不再是「2 个 u32 + 2 指针」；
 *   (b) 不透明 host 句柄在回调期间可用来改宿主登记表（插件有能力经由 ctx 越界操作内核）。
 * 正确行为：
 *   (a) lv_plugin_ctx 保持窄形态；
 *   (b) 回调期间 register/init/fini/unregister 一律被拒（E_NOT_READY），
 *       只读查询（state/count/consistency）可用。
 */
#include <stddef.h>
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_err other_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err other_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err other_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}
static const lv_plugin_vtable g_vt_other = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "other", other_init, other_fini, other_call };

static int g_ctx_ok;
static int g_host_equals_arena;
static lv_err g_re_register_rc;
static lv_err g_re_unregister_rc;

static lv_err probe_init(lv_plugin_ctx *ctx)
{
    g_ctx_ok = (ctx != NULL
                && ctx->abi_major == LV_PLUGIN_ABI_MAJOR
                && ctx->abi_minor == LV_PLUGIN_ABI_MINOR
                && ctx->host != NULL
                && ctx->arena != NULL);
    g_host_equals_arena = (ctx->host == (void *)ctx->arena) ? 1 : 0;
    g_re_register_rc = lv_host_register((lv_host *)ctx->host, &g_vt_other);
    return LV_OK;
}
static lv_err probe_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err probe_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg;
    g_re_unregister_rc = lv_host_unregister((lv_host *)ctx->host, "other");
    return LV_OK;
}
static const lv_plugin_vtable g_vt_probe = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", probe_init, probe_fini, probe_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    bool found = false;

    /* (a) 结构绊线：ctx 一旦加宽即违规。 */
    if (sizeof(lv_plugin_ctx) != 2u * sizeof(void *) + 2u * sizeof(uint32_t)) {
        BAD("lv_plugin_ctx widened (extra field / extra kernel pointer)");
    }
    if (offsetof(lv_plugin_ctx, host) !=
        2u * sizeof(uint32_t) + sizeof(void *)) {
        BAD("lv_plugin_ctx field order changed (more pointers than arena+host)");
    }

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt_other) != LV_OK) { BAD("register other failed"); }
    if (lv_host_register(h, &g_vt_probe) != LV_OK) { BAD("register probe failed"); }
    if (lv_host_init(h, "other") != LV_OK) { BAD("init other failed"); }

    if (lv_host_init(h, "probe") != LV_OK) { BAD("init probe failed"); }
    if (!g_ctx_ok) { BAD("ctx does not carry exactly the documented arena/host/abi"); }
    if (g_host_equals_arena) { BAD("ctx.host aliases the arena (kernel object confusion)"); }
    if (g_re_register_rc != E_NOT_READY) {
        BAD("plugin reached host registry mutation (register) from inside init");
    }
    if (lv_host_call(h, "probe", 1u, 2u) != LV_OK) { BAD("call probe failed"); }
    if (g_re_unregister_rc != E_NOT_READY) {
        BAD("plugin mutated host registry (unregister other) through opaque ctx.host");
    }
    if (lv_host_count(h) != 2u) {
        BAD("mutating op from callback changed registry count");
    }
    if (lv_host_state(h, "other", &found) != PLUGIN_READY || !found) {
        BAD("other plugin state changed by plugin callback mutation");
    }
    lv_arena_destroy(a);
    GOOD("ctx is narrow; opaque host handle grants no mutation during callbacks");
}
