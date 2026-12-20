/* LVMPS-NEG: reason=NOT_READY exit=1 side_effect=0 */
/* M10 WP-07: after a real unload of a required wrapper (kplug.effects) the
 * loader record remains UNLOADED; manifest_check must report not_active=1 and
 * manifest_ok=0 (never a pass, no duplicate since only one record exists). */
#include "unit/m10_manifest_test_util.h"

int main(void)
{
    m10m_env e;
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    lv_kernel_plugin_manifest_check chk;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_diag diag;
    uint32_t loaded = 0u;
    uint32_t count = 0u;
    uint32_t i;
    uint64_t eff_load = 0u;
    uint32_t eff_seen = 0u;
    lv_err err;
    int ok = 0;

    if (m10m_env_init(&e, 64u) != 0) {
        return 0;
    }
    if (lvmps_kernel_plugin_manifest(&manifest, &count) != LV_OK) {
        m10m_env_fini(&e);
        return 0;
    }
    memset(&diag, 0, sizeof(diag));
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    if (err != LV_OK || loaded != 22u) {
        (void)m10m_unload_all(&e);
        m10m_env_fini(&e);
        return 0;
    }
    memset(snap, 0, sizeof(snap));
    count = 0u;
    if (lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u, &count,
                                            &diag) != LV_OK) {
        (void)m10m_unload_all(&e);
        m10m_env_fini(&e);
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        if (snap[i].id == (uint32_t)LV_INIT_EFFECTS) {
            eff_load = snap[i].load_id;
            eff_seen += 1u;
        }
    }
    if (eff_seen != 1u || eff_load == 0u) {
        (void)m10m_unload_all(&e);
        m10m_env_fini(&e);
        return 0;
    }
    err = lvmps_plugin_loader_unload(e.loader, eff_load, &diag);
    memset(&chk, 0, sizeof(chk));
    if (err == LV_OK &&
        lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag) == LV_OK) {
        ok = chk.manifest_ok == 0u && chk.loaded_count == 22u &&
             chk.matched == 21u && chk.missing == 0u &&
             chk.not_active == 1u && chk.mismatched == 0u &&
             chk.unlisted == 0u && chk.duplicate == 0u &&
             chk.first_error == LV_E_NOT_READY &&
             chk.reason == LV_REASON_NOT_READY && chk.diag.detail != NULL &&
             strcmp(chk.diag.detail, "kplug.effects") == 0;
    }
    (void)m10m_unload_all(&e);
    m10m_env_fini(&e);
    if (ok) {
        printf("LVMPS-NEG-RESULT exit=1 reason=NOT_READY side_effect=0\n");
        return 1;
    }
    return 0;
}
