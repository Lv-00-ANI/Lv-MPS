/* neg_plugin_self_abi_mismatch.c —— 必须失败的违规样例（B8v U-2 / G76）
 *
 * 违规主张：vtable 自报 ABI 主版本 2，宿主仍接受注册（版本通道没接进注册门）。
 * 正确行为：register 用**插件自报的 abi_major/abi_minor** 校验：
 *           主版本不符或次版本高于宿主 -> E_TYPE_MISMATCH，登记项不产生，
 *           插件的 init/call/fini 回调永不被进入。
 * 对照：自报 1.0 的 vtable 必须被接受（门不是一律拒绝）。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int g_foreign_init_calls;
static int g_foreign_call_calls;
static int g_good_init_calls;

/* 按 ABI 2 构建、且不自我校验的插件（敌对/坏插件） */
static lv_err foreign_init(lv_plugin_ctx *ctx) { (void)ctx; ++g_foreign_init_calls; return LV_OK; }
static lv_err foreign_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err foreign_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; ++g_foreign_call_calls; return LV_OK;
}

static const lv_plugin_vtable g_vt_abi2 =
    { 2u, 0u, "foreign_abi2", foreign_init, foreign_fini, foreign_call };
static const lv_plugin_vtable g_vt_abi0 =
    { 0u, 0u, "foreign_abi0", foreign_init, foreign_fini, foreign_call };
/* 插件要求的次版本高于宿主（1.1 对 1.0）：同样必须被拒 */
static const lv_plugin_vtable g_vt_newer_minor =
    { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR + 1u, "newer_minor",
      foreign_init, foreign_fini, foreign_call };

static lv_err good_init(lv_plugin_ctx *ctx) { (void)ctx; ++g_good_init_calls; return LV_OK; }
static const lv_plugin_vtable g_vt_good =
    { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "good", good_init, foreign_fini, foreign_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }

    /* 攻击：把自报 major=2 的 vtable 直接交给 register（不经过协作式 entry 握手） */
    rc = lv_host_register(h, &g_vt_abi2);
    if (rc == LV_OK) {
        BAD("self-reported ABI major 2 vtable was registered (no ABI channel at register)");
    }
    if (rc != E_TYPE_MISMATCH) { BAD("foreign-ABI registration reported with wrong code"); }
    if (lv_host_count(h) != 0u) { BAD("rejected foreign-ABI registration left an entry"); }
    /* 未注册 -> 四个入口都不得进入插件 */
    if (lv_host_init(h, "foreign_abi2") == LV_OK) { BAD("init served unregistered plugin"); }
    if (lv_host_call(h, "foreign_abi2", 1u, 2u) == LV_OK) {
        BAD("call served unregistered plugin");
    }
    if (g_foreign_init_calls != 0 || g_foreign_call_calls != 0) {
        BAD("foreign plugin callback was entered although never registered");
    }

    /* 主版本 0 与「次版本高于宿主」同样被拒 */
    if (lv_host_register(h, &g_vt_abi0) != E_TYPE_MISMATCH) {
        BAD("major 0 vtable not refused with E_TYPE_MISMATCH");
    }
    if (lv_host_register(h, &g_vt_newer_minor) != E_TYPE_MISMATCH) {
        BAD("plugin requiring newer minor not refused with E_TYPE_MISMATCH");
    }
    if (lv_host_count(h) != 0u) { BAD("refused vtables changed the count"); }

    /* 对照：自报 1.0 的 vtable 被接受且可服务（门不是一律拒绝） */
    if (lv_host_register(h, &g_vt_good) != LV_OK) {
        BAD("matching ABI 1.0 vtable was refused (gate too strict)");
    }
    if (lv_host_init(h, "good") != LV_OK) { BAD("matching plugin init failed"); }
    if (g_good_init_calls != 1) { BAD("matching plugin init callback not entered"); }
    lv_arena_destroy(a);
    GOOD("self-reported ABI major 2 (and newer minor) rejected at registration");
}
