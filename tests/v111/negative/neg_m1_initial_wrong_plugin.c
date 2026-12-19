/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M1 initial group load with a real kernel plugin .so whose identity is not
 * kplug.meta_loader: the loader's expected-id check rejects it, the attempt
 * fails closed with E_TYPE_MISMATCH, no material becomes ACTIVE and no service
 * is opened. Uses the M0 loader_ok.so fixture as the wrong-identity material. */
#include "unit/boot_env_util.h"
#include "unit/m1_initial_test_util.h"

#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/initial.h>

#include <stdio.h>
#include <string.h>

int main(void)
{
    t_env e;
    m1i_fixture fx;
    lv_boot *boot = NULL;
    lv_boot_config bc;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    lv_diag diag;
    lv_boot_attempt st;
    uint32_t cnt = 99u;
    uint32_t lcount = 0u;
    lv_err err;
    char fixture[1024];

    if (t_fixture_path(fixture, sizeof(fixture), "loader_ok.so") != 0) {
        return 2;
    }
    m1i_fixture_init(&fx, NULL);
    (void)snprintf(fx.paths[0], sizeof(fx.paths[0]), "%s", fixture);
    if (t_env_init(&e, 64u, 16u * 1024u * 1024u, 1) != 0) {
        return 2;
    }
    memset(&bc, 0, sizeof(bc));
    bc.arena = e.arena;
    bc.cells = e.cells;
    bc.handles = e.handles;
    bc.loader = e.loader;
    bc.mechanisms = &e.mech;
    bc.trusted_commit = M1I_COMMIT;
    bc.issuance_domain = 1u;
    if (lvmps_boot_create(&bc, &boot) != LV_OK || boot == NULL) {
        return 2;
    }
    if (lvmps_boot_select(boot, &fx.image, &diag) != LV_OK ||
        lvmps_boot_verify_image(boot, &diag) != LV_OK) {
        return 2;
    }
    memset(&svc, 0xAA, sizeof(svc));
    lvmps_diag_clear(&diag);
    err = lvmps_boot_load_initial_group(boot, &fx.plan, &svc, recs, 8u, &cnt,
                                        &diag);
    (void)lvmps_boot_status(boot, &st);
    (void)lvmps_plugin_loader_count(e.loader, &lcount);
    if (err != LV_E_TYPE_MISMATCH || diag.status != LV_E_TYPE_MISMATCH ||
        diag.reason != LV_REASON_TYPE_MISMATCH || svc.type_system != NULL ||
        svc.loaded_count != 0u || cnt != 0u || st.stage != LV_BOOT_FAILED ||
        lcount != 1u) {
        fprintf(stderr,
                "unexpected result err=%s reason=%s stage=%u count=%u lcount=%u\n",
                lvmps_err_name(err), lvmps_reason_name(diag.reason),
                (unsigned)st.stage, (unsigned)cnt, (unsigned)lcount);
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}
