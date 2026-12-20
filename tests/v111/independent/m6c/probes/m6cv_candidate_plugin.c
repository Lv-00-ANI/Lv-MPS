/* M6c P03 candidate entry plugin (built by build_probe.sh into a private
 * build dir; staged copy is the candidate entry loaded by A1's real loader).
 * Minimal generic kernel C plugin: no dependencies, init/fini are no-ops. */
#include <lvmps/kernel/plugin.h>
#include <stddef.h>

#define M6CV_CAND_PLUGIN_ID "m6cv.candidate.entry"
/* FNV-1a 64 of plugin_id "m6cv.candidate.entry" (real loader validates it). */
#define M6CV_CAND_PLUGIN_ID_HASH UINT64_C(0x8b6628323d9b0b8e)

static lv_err cand_init(const lv_kernel_plugin_env *env, void **instance_state);
static lv_err cand_fini(void *instance_state);

static const lv_kernel_plugin_desc k_desc = {
    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,
    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,
    .version = 1u,
    .flags = 0u,
    .plugin_id = M6CV_CAND_PLUGIN_ID,
    .plugin_id_hash = M6CV_CAND_PLUGIN_ID_HASH,
    .abi_major = LVMPS_ABI_MAJOR,
    .abi_minor = LVMPS_ABI_MINOR,
    .required_mechanisms = 0u,
    .dependencies = NULL,
    .dependency_count = 0u,
    .reserved = 0u,
    .build_id = "m6cv-candidate-entry-v1",
    .init = cand_init,
    .fini = cand_fini
};

static lv_err cand_init(const lv_kernel_plugin_env *env, void **instance_state)
{
    if (env == NULL || instance_state == NULL) return LV_E_INTERNAL;
    *instance_state = (void *)&k_desc;
    return LV_OK;
}
static lv_err cand_fini(void *instance_state)
{
    if (instance_state != (void *)&k_desc) return LV_E_INTERNAL;
    return LV_OK;
}

const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void);
const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)
{
    return &k_desc;
}
