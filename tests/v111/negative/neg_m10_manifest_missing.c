/* LVMPS-NEG: reason=MISSING_COVERAGE exit=1 side_effect=0 */
/* M10 WP-07: a real loader missing one required kplug wrapper (kplug.store)
 * must make manifest_check report missing=1/manifest_ok=0, not pass. */
#include "unit/m10_manifest_test_util.h"

int main(void)
{
    m10m_env e;
    lv_kernel_plugin_manifest_check chk;
    lv_diag diag;
    uint32_t loaded = 0u;
    lv_err err;
    int ok;

    if (m10m_env_init(&e, 64u) != 0) {
        return 0;
    }
    memset(&diag, 0, sizeof(diag));
    err = m10m_load_required(&e, (uint32_t)LV_INIT_STORE, &loaded, &diag);
    memset(&chk, 0, sizeof(chk));
    ok = err == LV_OK && loaded == 21u &&
         lvmps_kernel_plugin_manifest_check(e.loader, &chk, &diag) == LV_OK &&
         chk.manifest_ok == 0u && chk.loaded_count == 21u &&
         chk.matched == 21u && chk.missing == 1u && chk.not_active == 0u &&
         chk.mismatched == 0u && chk.unlisted == 0u && chk.duplicate == 0u &&
         chk.first_missing_id == (uint32_t)LV_INIT_STORE &&
         chk.first_missing_plugin != NULL &&
         strcmp(chk.first_missing_plugin, "kplug.store") == 0 &&
         chk.first_error == LV_E_OUT_OF_SCOPE &&
         chk.reason == LV_REASON_MISSING_COVERAGE && chk.diag.detail != NULL &&
         strcmp(chk.diag.detail, "kplug.store") == 0;
    (void)m10m_unload_all(&e);
    m10m_env_fini(&e);
    if (ok) {
        printf("LVMPS-NEG-RESULT exit=1 reason=MISSING_COVERAGE side_effect=0\n");
        return 1;
    }
    return 0;
}
