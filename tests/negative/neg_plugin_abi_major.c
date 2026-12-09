/* neg_plugin_abi_major.c —— 必须失败的违规样例（B8-a 判据 1）
 *
 * 违规主张：宿主接受 ABI 主版本 2 的插件（存在兼容层）。
 * 正确行为：主版本不符 -> E_TYPE_MISMATCH，且 ABI-2 插件在握手处拿不到 vtable，
 *           注册路径不可达 —— 没有翻译层、没有降级路径。
 *
 * 判读方式（与 Makefile 的 negative 目标一致）：
 *   exit 0  = 违规主张成立（实现发生违反）
 *   exit !=0 = 违规主张如期失败（实现正确）
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_err abi2_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err abi2_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err abi2_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

/* 这个插件按 ABI 2 编写：vtable 自报 2.0，且只对主版本 2 暴露 vtable */
static const lv_plugin_vtable g_abi2_vt = { 2u, 0u, "abi2.plugin", abi2_init, abi2_fini, abi2_call };

static const lv_plugin_vtable *abi2_entry(uint32_t major, uint32_t minor)
{
    if (major != 2u || minor != 0u) {
        return NULL; /* 不向 ABI-1 宿主提供 vtable（插件自证不兼容） */
    }
    return &g_abi2_vt;
}

int main(void)
{
    lv_plugin_entry_fn entry = abi2_entry;

    /* 握手：宿主说 1.0，ABI-2 插件不给 vtable */
    if (entry(LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR) != NULL) {
        BAD("ABI-2 plugin exposed a vtable to ABI-1 host (translation layer exists)");
    }
    /* 宿主侧 ABI 门：主版本 2 必须被拒，且码必须是 E_TYPE_MISMATCH */
    if (lv_host_check_abi(2u, 0u) == LV_OK) {
        BAD("host accepted ABI major 2: compatibility layer exists");
    }
    if (lv_host_check_abi(2u, 0u) != E_TYPE_MISMATCH) {
        BAD("ABI major mismatch was not reported as E_TYPE_MISMATCH");
    }
    if (lv_host_check_abi(2u, 9u) == LV_OK) {
        BAD("host accepted ABI major 2 minor 9");
    }
    GOOD("ABI major 2 rejected at handshake (no compatibility layer)");
}
