/* LVMPS-NEG: reason=OUT_OF_SCOPE exit=1 side_effect=0 */
/* M10 WP-07: a real ACTIVE kernel plugin that is not in the manifest
 * (kplug.unlisted_fixture) is enumerated with id=0/UNLISTED and makes
 * manifest_check report unlisted=1, manifest_ok=0. */
#include "unit/m10_manifest_test_util.h"

int main(void)
{
    m10m_env e;
    lv_kernel_plugin_loaded_entry snap[32];
    lv_kernel_plugin_manifest_check chk;
    lv_plugin_load_record rec;
    lv_plugin_load_spec spec;
    lv_diag diag;
    char path[1200];
    uint32_t loaded = 0u;
    uint32_t count = 0u;
    uint32_t i;
    uint32_t saw = 0u;
    lv_err err;
    int ok = 0;

    if (m10m_env_init(&e, 64u) != 0) {
        return 0;
    }
    memset(&diag, 0, sizeof(diag));
    err = m10m_load_required(&e, 0u, &loaded, &diag);
    if (err != LV_OK || loaded != 22u ||
        t_fixture_path(path, sizeof(path),
                       "m10_manifest_fixture_unlisted.so") != 0) {
        (void)m10m_unload_all(&e);
        m10m_env_fini(&e);
        return 0;
    }
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = "kplug.unlisted_fixture";
    spec.expected_id_hash = lvmps_fnv1a64("kplug.unlisted_fixture",
                                          strlen("kplug.unlisted_fixture"));
    spec.expected_version = 1u;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 2u;
    spec.cell_quota_units = 64u;
    memset(&rec, 0, sizeof(rec));
    err = lvmps_plugin_loader_load(e.loader, path, &spec, &rec, &diag);
    if (err == LV_OK && rec.state == (uint32_t)LV_PLUGIN_ACTIVE) {
        memset(snap, 0, sizeof(snap));
        if (lvmps_kernel_plugin_loaded_snapshot(e.loader, snap, 32u, &count,
                                                &diag) == LV_OK) {
            for (i = 0u; i < count; ++i) {
                if (snap[i].load_id == rec.load_id) {
                    saw += 1u;
                    ok = snap[i].id == 0u &&
                         snap[i].state == (uint32_t)LV_PLUGIN_ACTIVE &&
                         snap[i].flags ==
                             (uint32_t)LV_KPLUG_LOADED_FLAG_UNLISTED &&
                         snap[i].manifest_matches == 0u &&
                         snap[i].manifest_expected_version == 0u &&
                         snap[i].plugin_id != NULL &&
                         strcmp(snap[i].plugin_id, "kplug.unlisted_fixture") ==
                             0;
                }
            }
        }
    }
    memset(&chk, 0, sizeof(chk));
    if (ok && saw == 1u &&
        lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag) == LV_OK) {
        ok = chk.manifest_ok == 0u && chk.loaded_count == 23u &&
             chk.matched == 22u && chk.missing == 0u &&
             chk.not_active == 0u && chk.mismatched == 0u &&
             chk.unlisted == 1u && chk.duplicate == 0u &&
             chk.first_unlisted_plugin != NULL &&
             strcmp(chk.first_unlisted_plugin, "kplug.unlisted_fixture") == 0 &&
             chk.first_error == LV_E_OUT_OF_SCOPE &&
             chk.reason == LV_REASON_OUT_OF_SCOPE && chk.diag.detail != NULL &&
             strcmp(chk.diag.detail, "kplug.unlisted_fixture") == 0;
    } else {
        ok = 0;
    }
    (void)m10m_unload_all(&e);
    m10m_env_fini(&e);
    if (ok) {
        printf("LVMPS-NEG-RESULT exit=1 reason=OUT_OF_SCOPE side_effect=0\n");
        return 1;
    }
    return 0;
}
