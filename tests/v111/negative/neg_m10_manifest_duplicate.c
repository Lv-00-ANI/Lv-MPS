/* LVMPS-NEG: reason=TYPE_MISMATCH exit=1 side_effect=0 */
/* M10 WP-07: a second real load attempt of an already ACTIVE required wrapper
 * ends as a FAILED loader record with the same id; manifest_check must report
 * duplicate=1 and manifest_ok=0 (the existing record stays ACTIVE). */
#include "unit/m10_manifest_test_util.h"

int main(void)
{
    m10m_env e;
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    const lv_kernel_plugin_manifest_entry *eff = NULL;
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_diag diag;
    uint32_t loaded = 0u;
    uint32_t count = 0u;
    lv_err err;
    int ok = 0;

    if (m10m_env_init(&e, 64u) != 0) {
        return 0;
    }
    if (lvmps_kernel_plugin_manifest(&manifest, &count) != LV_OK ||
        m10m_manifest_find(manifest, count, LV_INIT_EFFECTS) == NULL) {
        m10m_env_fini(&e);
        return 0;
    }
    eff = m10m_manifest_find(manifest, count, LV_INIT_EFFECTS);
    memset(&diag, 0, sizeof(diag));
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    if (err == LV_OK && loaded == 22u) {
        memset(&rec, 0, sizeof(rec));
        err = m10m_load_entry(&e, eff, &rec, &diag);
        if (err == LV_E_TYPE_MISMATCH &&
            diag.reason == LV_REASON_TYPE_MISMATCH &&
            rec.state == (uint32_t)LV_PLUGIN_FAILED && rec.plugin_id != NULL &&
            strcmp(rec.plugin_id, "kplug.effects") == 0) {
            memset(&chk, 0, sizeof(chk));
            if (lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag) ==
                LV_OK) {
                ok = chk.manifest_ok == 0u && chk.loaded_count == 23u &&
                     chk.matched == 22u && chk.missing == 0u &&
                     chk.not_active == 0u && chk.mismatched == 0u &&
                     chk.unlisted == 0u && chk.duplicate == 1u &&
                     chk.first_error == LV_E_TYPE_MISMATCH &&
                     chk.reason == LV_REASON_TYPE_MISMATCH &&
                     chk.diag.detail != NULL &&
                     strcmp(chk.diag.detail, "kplug.effects") == 0;
            }
        }
    }
    (void)m10m_unload_all(&e);
    m10m_env_fini(&e);
    if (ok) {
        printf("LVMPS-NEG-RESULT exit=1 reason=TYPE_MISMATCH side_effect=0\n");
        return 1;
    }
    return 0;
}
