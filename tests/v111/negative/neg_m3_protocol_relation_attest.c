/* LVMPS-NEG: reason=E_NOT_READY exit=14 side_effect=0 */
/* Withdraw/retire/remove with missing attestation while relations may exist
 * fails closed and changes nothing. */
#include "unit/m3_protocol_test_util.h"

int main(void) {
    m3p_env e;
    lv_protocol_method m[LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_protocol_definition d;
    lv_protocol_record dr;
    lv_protocol_instance_spec spec;
    lv_protocol_instance_record rec;
    lv_protocol_governance g;
    lv_group_protocol_req req;
    lv_module_group grp;
    lv_module_group_record gr;
    lv_diag diag;
    lv_err err;
    uint64_t iid;

    if (!m3p_setup(&e, 1)) {
        return 1;
    }
    d = m3p_echo_def(m, c, ".rel");
    memset(&dr, 0, sizeof(dr));
    dr.struct_size = (uint32_t)sizeof(dr);
    g = m3p_gov(&e, e.root);
    if (e.ps->register_definition(e.ps->ctx, &d, &g, &dr, NULL) != LV_OK) {
        return 1;
    }
    /* group requiring this definition */
    memset(&req, 0, sizeof(req));
    req.protocol_id = d.protocol_id;
    req.protocol_version = d.protocol_version;
    req.content_hash = dr.content_hash;
    memset(&grp, 0, sizeof(grp));
    grp.struct_size = (uint32_t)sizeof(grp);
    grp.group_id = "group.rel";
    grp.group_version = 1u;
    grp.match_mode = (uint32_t)LV_GROUP_MATCH_ALL;
    grp.protocol_count = 1u;
    grp.protocols = &req;
    memset(&gr, 0, sizeof(gr));
    gr.struct_size = (uint32_t)sizeof(gr);
    g = m3p_gov(&e, e.root);
    if (e.ps->register_group(e.ps->ctx, &grp, &g, &gr, NULL) != LV_OK) {
        return 1;
    }
    /* published instance -> relation exists */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.gov = m3p_gov(&e, e.root);
    spec.realm = M3P_REALM;
    spec.cell = e.inst;
    spec.protocol_id = d.protocol_id;
    spec.protocol_version = d.protocol_version;
    spec.content_hash = dr.content_hash;
    spec.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    if (e.ps->create_instance(e.ps->ctx, &spec, &rec, NULL) != LV_OK) {
        return 1;
    }
    iid = rec.instance_id;
    g = m3p_gov(&e, e.root);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    if (e.ps->publish_instance(e.ps->ctx, iid, &g, &rec, NULL) != LV_OK) {
        return 1;
    }
    /* withdraw without attestation */
    g = m3p_gov(&e, e.root);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e.ps->withdraw_instance(e.ps->ctx, iid, &g, NULL, &rec, &diag);
    if (err != LV_E_NOT_READY || diag.reason != LV_REASON_NOT_READY ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_RELATION) != 0) {
        (void)fprintf(stderr, "withdraw unexpected: %s %s\n",
                      lvmps_err_name(err),
                      diag.detail != NULL ? diag.detail : "");
        return 1;
    }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    if (e.ps->get_instance(e.ps->ctx, iid, &rec, NULL) != LV_OK ||
        rec.state != (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) {
        (void)fprintf(stderr, "instance state changed on rejected withdraw\n");
        return 1;
    }
    /* remove group without attestation */
    g = m3p_gov(&e, e.root);
    lvmps_diag_clear(&diag);
    err = e.ps->remove_group(e.ps->ctx, "group.rel", 1u, &g, NULL, &diag);
    if (err != LV_E_NOT_READY || diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_RELATION) != 0) {
        (void)fprintf(stderr, "remove unexpected: %s\n", lvmps_err_name(err));
        return 1;
    }
    memset(&gr, 0, sizeof(gr));
    gr.struct_size = (uint32_t)sizeof(gr);
    if (e.ps->get_group(e.ps->ctx, "group.rel", 1u, &gr, NULL) != LV_OK) {
        (void)fprintf(stderr, "group removed without attestation\n");
        return 1;
    }
    m3p_neg_result(14, "E_NOT_READY");
    m3p_teardown(&e);
    return 14;
}
