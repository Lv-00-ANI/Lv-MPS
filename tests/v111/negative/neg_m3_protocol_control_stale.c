/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=13 side_effect=0 */
/* After a meta-protocol replacement the old controller's commands are
 * rejected (stale control generation); the new controller is accepted. */
#include "unit/m3_protocol_test_util.h"

int main(void) {
    m3p_env e;
    lv_meta_install_spec spec;
    lv_meta_install_record rec;
    lv_protocol_governance old;
    lv_module_group grp;
    lv_module_group_record gr;
    lv_group_protocol_req req;
    lv_protocol_system_stats st;
    lv_diag diag;
    lv_err err;
    uint64_t echo_h = 0u;

    if (!m3p_setup(&e, 1)) {
        return 1;
    }
    /* register one definition so the group payload is otherwise valid */
    {
        lv_protocol_method m[LVMPS_PROTOCOL_METHOD_MAX];
        lv_protocol_capability c[LVMPS_PROTOCOL_CAPABILITY_MAX];
        lv_protocol_definition d = m3p_echo_def(m, c, ".ctrl");
        lv_protocol_record r;
        lv_protocol_governance g = m3p_gov(&e, e.root);
        memset(&r, 0, sizeof(r));
        r.struct_size = (uint32_t)sizeof(r);
        if (e.ps->register_definition(e.ps->ctx, &d, &g, &r, NULL) != LV_OK) {
            return 1;
        }
        echo_h = r.content_hash;
    }
    /* replace the controller */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.flags = (uint32_t)LV_META_INSTALL_REPLACE;
    spec.realm = M3P_REALM;
    spec.old_control_gen = 1u;
    spec.candidate_cell = e.prov;
    spec.rules_control_gen = 1u;
    spec.checks_passed = (uint32_t)LV_BOOT_CHECK_MASK;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.gov = m3p_gov(&e, e.root);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e.ps->install_meta(e.ps->ctx, &spec, &rec, &diag);
    if (err != LV_OK || rec.new_control_gen != 2u) {
        (void)fprintf(stderr, "install_meta failed: %s\n", lvmps_err_name(err));
        return 1;
    }
    /* old controller (root, control_gen=1) command must be rejected */
    memset(&req, 0, sizeof(req));
    req.protocol_id = "demo.echo.ctrl";
    req.protocol_version = 1u;
    req.content_hash = echo_h;
    memset(&grp, 0, sizeof(grp));
    grp.struct_size = (uint32_t)sizeof(grp);
    grp.group_id = "group.stale";
    grp.group_version = 1u;
    grp.match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
    grp.protocol_count = 1u;
    grp.protocols = &req;
    memset(&gr, 0, sizeof(gr));
    gr.struct_size = (uint32_t)sizeof(gr);
    old = m3p_gov(&e, e.root);
    old.control_gen = 1u;
    old.controller = e.root;
    old.op = m3p_op(&e);
    lvmps_diag_clear(&diag);
    err = e.ps->register_group(e.ps->ctx, &grp, &old, &gr, &diag);
    if (err != LV_E_OUT_OF_SCOPE || diag.reason != LV_REASON_OUT_OF_SCOPE ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_CONTROL_STALE) != 0) {
        (void)fprintf(stderr, "unexpected: %s %s\n", lvmps_err_name(err),
                      diag.detail != NULL ? diag.detail : "");
        return 1;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ps->stats(e.ps->ctx, &st, &diag) != LV_OK || st.groups != 0u ||
        st.stale_control_rejects == 0u) {
        (void)fprintf(stderr, "stale command left a group or counter\n");
        return 1;
    }
    /* new controller accepted */
    memset(&gr, 0, sizeof(gr));
    gr.struct_size = (uint32_t)sizeof(gr);
    {
        lv_protocol_governance cur = m3p_gov(&e, e.root);
        cur.control_gen = 2u;
        cur.controller = e.prov;
        lvmps_diag_clear(&diag);
        err = e.ps->register_group(e.ps->ctx, &grp, &cur, &gr, &diag);
    }
    if (err != LV_OK) {
        (void)fprintf(stderr, "new controller rejected: %s\n",
                      lvmps_err_name(err));
        return 1;
    }
    m3p_neg_result(13, "E_OUT_OF_SCOPE");
    m3p_teardown(&e);
    return 13;
}
