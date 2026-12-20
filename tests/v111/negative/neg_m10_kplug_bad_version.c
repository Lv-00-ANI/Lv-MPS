/* LVMPS-NEG: reason=VERSION_MISMATCH exit=1 side_effect=0 */
/* M10 WP-07: every new kplug wrapper is loaded through the real loader with a
 * wrong expected version (2); each attempt must fail closed with
 * E_TYPE_MISMATCH / VERSION_MISMATCH and leave a FAILED record, never ACTIVE,
 * and manifest_check must never report pass. */
#include "unit/m10_manifest_test_util.h"

#include <lvmps/kernel/initial.h>

int main(void)
{
    m10m_env e;
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    const uint32_t ids[] = {
        LV_INIT_EFFECTS,  LV_INIT_OUTBOX,       LV_INIT_FAULTS,
        LV_INIT_STORE,    LV_INIT_RECOVERY,     LV_INIT_ARTIFACT,
        LV_INIT_DIAG,     LV_INIT_BRIDGE,       LV_INIT_BRIDGE_PYTHON};
    lv_kernel_plugin_manifest_check chk;
    lv_diag diag;
    uint32_t count = 0u;
    uint32_t i;
    lv_err err;
    int ok = 1;

    if (m10m_env_init(&e, 32u) != 0) {
        return 0;
    }
    if (lvmps_kernel_plugin_manifest(&manifest, &count) != LV_OK) {
        m10m_env_fini(&e);
        return 0;
    }
    for (i = 0u; i < 9u && ok; ++i) {
        const lv_kernel_plugin_manifest_entry *ent =
            m10m_manifest_find(manifest, count, ids[i]);
        char path[1200];
        lv_plugin_load_spec spec;
        lv_plugin_load_record rec;

        if (ent == NULL ||
            snprintf(path, sizeof(path), "%s/%s", m10m_kplug_dir(),
                     ent->artifact_name) <= 0) {
            ok = 0;
            break;
        }
        memset(&spec, 0, sizeof(spec));
        spec.expected_id = ent->plugin_id;
        spec.expected_id_hash = ent->plugin_id_hash;
        spec.expected_version = 2u;
        spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
        spec.cell_max_inflight = 2u;
        spec.cell_quota_units = 64u;
        memset(&rec, 0, sizeof(rec));
        lvmps_diag_clear(&diag);
        err = lvmps_plugin_loader_load(e.loader, path, &spec, &rec, &diag);
        if (err != LV_E_TYPE_MISMATCH ||
            diag.reason != LV_REASON_VERSION_MISMATCH ||
            rec.state != (uint32_t)LV_PLUGIN_FAILED ||
            rec.load_id == 0u) {
            ok = 0;
        }
    }
    if (ok) {
        memset(&chk, 0, sizeof(chk));
        if (lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag) !=
            LV_OK) {
            ok = 0;
        } else {
            ok = chk.manifest_ok == 0u && chk.loaded_count == 9u &&
                 chk.matched == 0u && chk.missing == 22u &&
                 chk.not_active == 0u && chk.mismatched == 0u &&
                 chk.unlisted == 9u && chk.duplicate == 0u &&
                 chk.first_error == LV_E_OUT_OF_SCOPE &&
                 chk.reason == LV_REASON_MISSING_COVERAGE;
        }
    }
    (void)m10m_unload_all(&e);
    m10m_env_fini(&e);
    if (ok) {
        printf("LVMPS-NEG-RESULT exit=1 reason=VERSION_MISMATCH side_effect=0\n");
        return 1;
    }
    return 0;
}
