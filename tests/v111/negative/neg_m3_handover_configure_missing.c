/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* M3.B handover negative: configuring kplug.slots_handover without the
 * required revalidate/probe callbacks fails closed with
 * E_NOT_READY/handover.args; no handover operation is available afterwards. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_handover_config hcfg;
    lv_err err;
    lv_handover_info info;
    lv_handover_stats hs;
    int detail_ok;

    memset(&hcfg, 0, sizeof(hcfg));
    memset(&info, 0, sizeof(info));
    memset(&hs, 0, sizeof(hs));
    if (m3sh_start_unconfigured(&e) != LV_OK) {
        return 2;
    }
    hcfg.struct_size = (uint32_t)sizeof(hcfg);
    hcfg.arena = e.arena;
    hcfg.cells = e.cells;
    hcfg.probe = m3sh_cb_probe;
    hcfg.probe_ctx = &e.hooks;
    /* revalidate is deliberately missing. */
    err = e.handover->configure(e.handover->ctx, &hcfg, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_ARGS) == 0;
    if (err == LV_E_NOT_READY && detail_ok) {
        lv_err se = e.handover->stats(e.handover->ctx, &hs, &e.diag);
        lv_err ge = e.handover->get(e.handover->ctx, 1u, &info, &e.diag);
        if (se == LV_E_NOT_READY && ge == LV_E_NOT_READY) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}
