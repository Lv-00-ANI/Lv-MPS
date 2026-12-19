/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=31 side_effect=0 */
/* Duplicate key inside one config segment is rejected before any attempt is
 * created; no definition/group/admission is registered. */
#include "unit/m3_assembly_test_util.h"

int main(void) {
    m3a_env e;
    m3a_bundle b;
    lv_assembly_info info;
    lv_assembly_stats st;
    lv_diag d;
    lv_err err;

    if (!m3a_setup(&e)) {
        return 1;
    }
    m3a_build(&e, &b, e.prov0, e.prov0, e.prov0);
    b.cfg_entries[0][1].key = "entry.port"; /* duplicate within ENTRY */
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = e.as->begin(e.as->ctx, &b.req, &info, &d);
    if (err != LV_E_OUT_OF_SCOPE || d.reason != LV_REASON_OUT_OF_SCOPE ||
        d.detail == NULL || strcmp(d.detail, LVMPS_DETAIL_ASSEMBLY_CONFIG) != 0) {
        (void)fprintf(stderr, "unexpected: %s %s\n", lvmps_err_name(err),
                      d.detail != NULL ? d.detail : "");
        return 1;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.as->stats(e.as->ctx, &st, &d) != LV_OK || st.attempts != 0u ||
        st.config_rejects == 0u) {
        (void)fprintf(stderr, "attempt created on bad config: attempts=%llu\n",
                      (unsigned long long)st.attempts);
        return 1;
    }
    {
        lv_protocol_system_stats ps;
        memset(&ps, 0, sizeof(ps));
        ps.struct_size = (uint32_t)sizeof(ps);
        if (e.ps->stats(e.ps->ctx, &ps, &d) != LV_OK || ps.definitions != 1u ||
            ps.groups != 0u) {
            (void)fprintf(stderr, "state changed on bad config\n");
            return 1;
        }
    }
    m3a_neg_result(31, "E_OUT_OF_SCOPE");
    m3a_teardown(&e);
    return 31;
}
