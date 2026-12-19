/* lv-MPS v1.11: kplug.boot_update kernel C plugin wrapper (M6c).
 *
 * Built by v111-plugins into $(BUILD)/v111/kplug/kplug_boot_update.so; not
 * compiled into liblvmps_v111.a. Exports the kernel plugin entry and the
 * lvmps_boot_update_ops_v1 update ops symbol (LVMPS_UPDATE_OPS_SYMBOL).
 * init resolves the host-exported service ops table and fini clears it; before
 * init / after fini the symbol returns NULL (fail closed). One wrapper mapping
 * owns one published ops table; callers open independent update services with
 * lv_update_ops.open(config).
 */
#include "internal/update/update_internal.h"
#include <lvmps/kernel/plugin.h>
#include <stddef.h>

#define LVMPS_BOOT_UPDATE_PLUGIN_ID "kplug.boot_update"
#define LVMPS_BOOT_UPDATE_PLUGIN_ID_HASH UINT64_C(0xf51a7e6b47903168)
#define LVMPS_BOOT_UPDATE_PLUGIN_VERSION 1u

static const lv_update_ops *g_ops;
static const lv_update_ops *g_instance_token;

static lv_err kplug_boot_update_init(const lv_kernel_plugin_env *env,
                                     void **instance_state);
static lv_err kplug_boot_update_fini(void *instance_state);

static const char *const k_deps[] = {
    "kplug.kernel_auth", "kplug.type_system", "kplug.constraint"
};

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = LV_KPLUG_KIND_GENERIC,
    .version = LVMPS_BOOT_UPDATE_PLUGIN_VERSION,
    .flags = 0u,
    .plugin_id = LVMPS_BOOT_UPDATE_PLUGIN_ID,
    .plugin_id_hash = LVMPS_BOOT_UPDATE_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = k_deps,
    .dependency_count = 3u,
    .reserved = 0u,
    .build_id = "m6c-boot-update-v1",
    .init = kplug_boot_update_init,
    .fini = kplug_boot_update_fini
};

static lv_err kplug_boot_update_init(const lv_kernel_plugin_env *env,
                                     void **instance_state)
{
    const lv_update_ops *ops;
    if (instance_state == NULL) return LV_E_INTERNAL;
    *instance_state = NULL;
    if (env == NULL) return LV_E_INTERNAL;
    if (g_ops != NULL || g_instance_token != NULL) return LV_E_NOT_READY;
    ops = lvmps_update_service_ops_v1();
    if (ops == NULL || ops->api_version != LVMPS_UPDATE_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_update_ops) || ops->open == NULL ||
        ops->stage == NULL || ops->check_a0 == NULL || ops->check_a1 == NULL ||
        ops->check_a2 == NULL || ops->check_a3 == NULL || ops->check_compat == NULL ||
        ops->commit == NULL || ops->abort == NULL || ops->rollback == NULL ||
        ops->release_old == NULL || ops->status == NULL ||
        ops->list_generations == NULL || ops->get_active_generation == NULL ||
        ops->get_evidence == NULL) {
        return LV_E_INTERNAL;
    }
    g_ops = ops;
    g_instance_token = ops;
    *instance_state = (void *)ops;
    return LV_OK;
}

static lv_err kplug_boot_update_fini(void *instance_state)
{
    if (instance_state == NULL) return LV_OK;
    if (g_ops == NULL || instance_state != (void *)g_instance_token) return LV_E_INTERNAL;
    g_ops = NULL;
    g_instance_token = NULL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_update_ops *lvmps_boot_update_ops_v1(void);

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}

const lv_update_ops *lvmps_boot_update_ops_v1(void)
{
    return g_ops;
}
