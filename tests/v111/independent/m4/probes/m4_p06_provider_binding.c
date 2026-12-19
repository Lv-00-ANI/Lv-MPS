/* M4-P06 provider 绑定宿主/显式默认 vs 缺失/多套路由/恢复不升级 (EU5/EU6; MPS-39/54/51).
 *
 * Independent public-ABI probe. Oracle: O6/O5, D13 19.1-19.3/12.5/6.7, T5
 * MPS-39/54, frozen kernel/auth.h + kernel/binding.h + plugin/auth.h.
 */
#include "m4_helpers.h"
#include "m4_user_providers.h"

#include <stdio.h>
#include <string.h>

#define TT_A 0x3201u

static m4_fixture g_fx;
static m4_ctx g_ctx;
static uint32_t g_faults;

static uint32_t fault_count(void) {
    uint32_t n = 0;
    (void)lvmps_fault_count(g_fx.faults, &n);
    return n;
}

static lv_err set_tuple(lv_cell_id task, const lv_allow_binding *vb,
                        uint64_t auth_version, uint64_t bgen, uint64_t tgen,
                        lv_diag *diag) {
    lv_gate_versions gv;
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = vb->view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = bgen;
    gv.task_gen = tgen;
    gv.type_version = 1u;
    gv.auth_version = auth_version;
    gv.constraint_version = vb->constraint_version;
    gv.disposal_version = 0u;
    return m4_fx_set_versions(&g_fx, task, &gv, diag);
}

static lv_err gate_call(lv_cell_id task, lv_handle target, m4_target_obs *obs,
                        lv_finish_report *rep, lv_diag *diag) {
    lv_gate_request req;
    lv_err err = m4_fx_request(&g_fx, task, target, TT_A, LV_MODE_RESTRICTED,
                               LV_EFFECT_NONE, 1u, &req, diag);
    if (err != LV_OK) return err;
    memset(obs, 0, sizeof(*obs));
    return m4_fx_invoke(&g_fx, &req, obs, rep, diag);
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, task, r1, r2, u1, u2, u3;
    lv_auth_capability_snapshot p;
    lv_allow_entry cp[1] = {m4_allow(LV_EFFECT_NONE, TT_A, 0u)};
    lv_allow_entry view[1] = {m4_allow(LV_EFFECT_NONE, TT_A, 0u)};
    lv_auth_grant gT;
    lv_binding_record auth_dom, got, out, req;
    lv_auth_local_binding b, b2, b3, ub1, ub2, ub3;
    lv_allow_binding vbT, vbU1, vbU2, vbU3;
    lv_handle tA, tA1, tA2;
    m4_query_spec qs;
    lv_auth_result res;
    m4_target_obs obs;
    lv_finish_report rep;
    m4_prov pA, pA2, pC, pD;
    lv_binding_key kcell_u1, kdom_r1, kdom_r2;
    lv_err err;

    m4_init(&g_ctx, "M4-P06", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model && g_fx.mode,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.model == NULL) return m4_finish(&g_ctx);
    err = m4_fx_setup_gate_type(&g_fx, TT_A, &diag);
    m4_check(&g_ctx, "gate_type_checker_view_setup", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &task, &diag);
    if (err == LV_OK) err = m4_fx_install_p(&g_fx, cp, 1u, 0u, &p, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, root, TT_A, LV_MODE_RESTRICTED, &tA, &diag);
    if (err == LV_OK) err = m4_fx_install_allow_view(&g_fx, task, view, 1u, &vbT, &diag);
    m4_check(&g_ctx, "setup_root_task_P_target_view", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);

    /* ---- A. absent AuthBinding vs explicit kernel default ---- */
    {
        lv_binding_key kd = m4_key_domain(M4_FX_REALM, root.instance);
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        err = g_fx.model->get_provider_binding(g_fx.model->ctx, &kd, &got, &diag);
        m4_check(&g_ctx, "absent_AuthBinding_is_binding_absent",
                 err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY
                 && diag.detail != NULL && strcmp(diag.detail, "binding.absent") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    }
    {
        m4_grant_spec gs;
        memset(&gs, 0, sizeof(gs));
        gs.subject = task; gs.instance = task; gs.resource_owner = root;
        gs.issuer_cell = root; gs.issuer_kind = LV_AUTH_ISSUER_RESOURCE_OWNER;
        gs.issuer_hash = M4_RESOURCE_OWNER_HASH; gs.p_ref = p.snapshot_version;
        gs.ct = cp; gs.ct_count = 1u;
        lv_auth_grant in = m4_grant_build(&gs);
        memset(&gT, 0, sizeof(gT));
        gT.struct_size = (uint32_t)sizeof(gT);
        err = g_fx.model->grant_issue(g_fx.model->ctx, &in, &gT, &diag);
        m4_check(&g_ctx, "grant_issued_for_task", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
    }
    /* task_bind without AuthBinding fails closed with auth.binding_missing. */
    err = m4_fx_task_bind(&g_fx, task, task, gT.grant_id, gT.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b, &diag);
    m4_check(&g_ctx, "task_bind_absent_AuthBinding_fail_closed",
             err == LV_E_NOT_READY && diag.detail != NULL
             && strcmp(diag.detail, "auth.binding_missing") == 0,
             "err=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    /* gate with no AuthBinding / no v1 binding -> E_UNJUDGED/AUTH_MISSING, zero callbacks. */
    {
        uint32_t f0 = fault_count();
        uint32_t f1 = 0;
        err = set_tuple(task, &vbT, 0u, 1u, 1u, &diag);
        if (err == LV_OK) err = gate_call(task, tA, &obs, &rep, &diag);
        f1 = fault_count();
        m4_check(&g_ctx, "gate_absent_binding_fail_closed_zero_callback",
                 err == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING
                 && obs.calls == 0 && f1 == f0 + 1u,
                 "err=%s reason=%s calls=%d faults=%u->%u detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), obs.calls, f0, f1, m4_diag_detail(&diag));
    }
    /* model decide without B: fail closed. */
    {
        memset(&qs, 0, sizeof(qs));
        qs.subject = task; qs.target_owner = root; qs.target = tA; qs.effect_kind = LV_EFFECT_NONE;
        qs.target_type = TT_A; qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
        qs.binding_gen = 1u; qs.task_gen = 1u; qs.view_epoch = vbT.view_epoch; qs.policy_version = 1u;
        memset(&res, 0, sizeof(res));
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "decide_without_B_or_binding_fail_closed",
                 res.verdict != LV_TRI_LEGAL && res.action != LV_AUTH_ALLOW,
                 "err=%s verdict=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_reason_name(res.reason), m4_diag_detail(&diag));
    }

    /* explicit kernel default binding */
    err = m4_fx_bind_default_auth_domain(&g_fx, root, &auth_dom, &diag);
    m4_check(&g_ctx, "explicit_kernel_default_bind_assigns_generation_hash",
             err == LV_OK && auth_dom.record_generation == 1u && auth_dom.content_hash != 0u
             && auth_dom.u.auth.provider_id_hash == LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH,
             "err=%s gen=%llu hash=%llx detail=%s", lvmps_err_name(err),
             (unsigned long long)auth_dom.record_generation,
             (unsigned long long)auth_dom.content_hash, m4_diag_detail(&diag));
    {
        lv_binding_key kd = m4_key_domain(M4_FX_REALM, root.instance);
        lv_binding_validation val;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        err = g_fx.model->get_provider_binding(g_fx.model->ctx, &kd, &got, &diag);
        memset(&val, 0, sizeof(val));
        val.struct_size = (uint32_t)sizeof(val);
        lv_err verr = lvmps_binding_validate(&got, NULL, &val, &diag);
        m4_check(&g_ctx, "explicit_default_get_and_validate_active",
                 err == LV_OK && verr == LV_OK && val.state == LV_BINDING_STATE_ACTIVE
                 && got.content_hash == auth_dom.content_hash
                 && got.u.auth.auth_kind == LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT,
                 "err=%s validate=%s state=%u hash=%llx detail=%s", lvmps_err_name(err),
                 lvmps_err_name(verr), val.state, (unsigned long long)got.content_hash,
                 m4_diag_detail(&diag));
    }
    err = m4_fx_task_bind(&g_fx, task, task, gT.grant_id, gT.auth_version, p.snapshot_version,
                          1u, 1u, LV_MODE_RESTRICTED, &b, &diag);
    m4_check(&g_ctx, "task_bind_after_explicit_default_ok",
             err == LV_OK && b.provider_binding_hash == auth_dom.content_hash,
             "err=%s provhash=%llx want=%llx detail=%s", lvmps_err_name(err),
             (unsigned long long)b.provider_binding_hash,
             (unsigned long long)auth_dom.content_hash, m4_diag_detail(&diag));
    err = set_tuple(task, &vbT, b.auth_version, b.binding_gen, b.task_gen, &diag);
    if (err == LV_OK) err = gate_call(task, tA, &obs, &rep, &diag);
    m4_check(&g_ctx, "gate_explicit_default_admits_once",
             err == LV_OK && obs.calls == 1 && rep.outcome == LV_FINISH_PERFORMED,
             "err=%s calls=%d outcome=%u detail=%s", lvmps_err_name(err), obs.calls,
             (unsigned)rep.outcome, m4_diag_detail(&diag));
    /* explicit default decision flags (informational; must be LEGAL). */
    {
        memset(&qs, 0, sizeof(qs));
        qs.subject = task; qs.target_owner = root; qs.target = tA; qs.effect_kind = LV_EFFECT_NONE;
        qs.target_type = TT_A; qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
        qs.binding_gen = b.binding_gen; qs.task_gen = b.task_gen;
        qs.view_epoch = vbT.view_epoch; qs.policy_version = b.policy_version;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "explicit_default_model_decide_legal",
                 err == LV_OK && res.verdict == LV_TRI_LEGAL && res.action == LV_AUTH_ALLOW,
                 "err=%s verdict=%s flags=%x detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), res.flags, m4_diag_detail(&diag));
    }

    /* idempotent bind + explicit new generation, no auto-upgrade. */
    {
        lv_binding_record r2 = auth_dom;
        lv_binding_record r3 = auth_dom;
        lv_binding_key kd = m4_key_domain(M4_FX_REALM, root.instance);
        r2.record_generation = 0u; r2.content_hash = 0u; r2.issued_at_ns = 0u;
        err = g_fx.model->bind_provider(g_fx.model->ctx, &r2, NULL, NULL, &out, &diag);
        m4_check(&g_ctx, "bind_provider_identical_content_idempotent",
                 err == LV_OK && out.record_generation == auth_dom.record_generation
                 && out.content_hash == auth_dom.content_hash,
                 "err=%s gen=%llu hash=%llx detail=%s", lvmps_err_name(err),
                 (unsigned long long)out.record_generation, (unsigned long long)out.content_hash,
                 m4_diag_detail(&diag));

        r3.record_generation = 0u; r3.content_hash = 0u; r3.issued_at_ns = 0u;
        r3.u.auth.provider_version = 2u; /* explicit new provider version */
        memset(&out, 0, sizeof(out));
        out.struct_size = (uint32_t)sizeof(out);
        err = g_fx.model->bind_provider(g_fx.model->ctx, &r3, NULL, NULL, &out, &diag);
        m4_check(&g_ctx, "bind_provider_explicit_new_generation",
                 err == LV_OK && out.record_generation == auth_dom.record_generation + 1u
                 && out.content_hash != auth_dom.content_hash,
                 "err=%s gen=%llu hash=%llx detail=%s", lvmps_err_name(err),
                 (unsigned long long)out.record_generation, (unsigned long long)out.content_hash,
                 m4_diag_detail(&diag));
        /* Old B stale against new binding. */
        memset(&qs, 0, sizeof(qs));
        qs.subject = task; qs.target_owner = root; qs.target = tA; qs.effect_kind = LV_EFFECT_NONE;
        qs.target_type = TT_A; qs.mode = LV_MODE_RESTRICTED; qs.units = 1u;
        qs.binding_gen = b.binding_gen; qs.task_gen = b.task_gen;
        qs.view_epoch = vbT.view_epoch; qs.policy_version = b.policy_version;
        err = m4_model_decide(&g_fx, &qs, &res, &diag);
        m4_check(&g_ctx, "old_B_stale_after_binding_generation",
                 err == LV_OK && res.status == LV_E_CONSTRAINT_CHANGED
                 && res.verdict != LV_TRI_LEGAL,
                 "err=%s verdict=%s status=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_tri_name(res.verdict), lvmps_err_name(res.status),
                 lvmps_reason_name(res.reason), m4_diag_detail(&diag));
        /* Gate with old tuple fails closed with E_CONSTRAINT_CHANGED, zero callbacks. */
        {
            uint32_t f0 = fault_count();
            uint32_t f1 = 0;
            err = gate_call(task, tA, &obs, &rep, &diag);
            f1 = fault_count();
            m4_check(&g_ctx, "gate_old_B_stale_zero_callback",
                     err == LV_E_CONSTRAINT_CHANGED && obs.calls == 0 && f1 == f0 + 1u,
                     "err=%s calls=%d faults=%u->%u detail=%s", lvmps_err_name(err), obs.calls,
                     f0, f1, m4_diag_detail(&diag));
        }
        /* Rebind B -> new provider hash, gate works again. */
        err = m4_fx_task_bind(&g_fx, task, task, gT.grant_id, gT.auth_version, p.snapshot_version,
                              2u, 1u, LV_MODE_RESTRICTED, &b2, &diag);
        m4_check(&g_ctx, "task_bind_adopts_new_binding_generation",
                 err == LV_OK && b2.provider_binding_hash == out.content_hash
                 && b2.effective_generation > b.effective_generation,
                 "err=%s provhash=%llx want=%llx effgen=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)b2.provider_binding_hash, (unsigned long long)out.content_hash,
                 (unsigned long long)b2.effective_generation, m4_diag_detail(&diag));
        err = set_tuple(task, &vbT, b2.auth_version, b2.binding_gen, b2.task_gen, &diag);
        if (err == LV_OK) err = gate_call(task, tA, &obs, &rep, &diag);
        m4_check(&g_ctx, "gate_new_B_admits_once",
                 err == LV_OK && obs.calls == 1, "err=%s calls=%d detail=%s",
                 lvmps_err_name(err), obs.calls, m4_diag_detail(&diag));
        /* unbind: CAS mismatch, unauthorized, authorized. */
        {
            lv_binding_revoke_spec rs;
            memset(&rs, 0, sizeof(rs));
            rs.struct_size = (uint32_t)sizeof(rs);
            rs.revoker_cell = root;
            rs.revoker_id_hash = M4_DOMAIN_OWNER_HASH;
            rs.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
            rs.reason = LV_REASON_AUTH_DENIED;
            err = g_fx.model->unbind_provider(g_fx.model->ctx, &kd, out.record_generation - 1u, &rs, &diag);
            m4_check(&g_ctx, "unbind_cas_mismatch_rejected",
                     err == LV_E_CONSTRAINT_CHANGED && diag.detail != NULL
                     && strcmp(diag.detail, "binding.generation") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            rs.revoker_cell = task; rs.revoker_id_hash = UINT64_C(0x9999);
            err = g_fx.model->unbind_provider(g_fx.model->ctx, &kd, out.record_generation, &rs, &diag);
            m4_check(&g_ctx, "unbind_unauthorized_rejected",
                     err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OWNER_MISMATCH
                     && diag.detail != NULL && strcmp(diag.detail, "auth.revoke_unauthorized") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            rs.revoker_cell = root; rs.revoker_id_hash = M4_DOMAIN_OWNER_HASH;
            err = g_fx.model->unbind_provider(g_fx.model->ctx, &kd, out.record_generation, &rs, &diag);
            m4_check(&g_ctx, "unbind_authorized_ok", err == LV_OK, "err=%s detail=%s",
                     lvmps_err_name(err), m4_diag_detail(&diag));
            memset(&got, 0, sizeof(got));
            err = g_fx.model->get_provider_binding(g_fx.model->ctx, &kd, &got, &diag);
            m4_check(&g_ctx, "unbound_binding_reads_revoked",
                     err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && strcmp(diag.detail, "binding.revoked") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            /* old B cannot be used; gate fails closed. */
            {
                uint32_t f0 = fault_count();
                uint32_t f1 = 0;
                err = gate_call(task, tA, &obs, &rep, &diag);
                f1 = fault_count();
                m4_check(&g_ctx, "gate_after_unbind_fail_closed",
                         err != LV_OK && obs.calls == 0 && f1 > f0,
                         "err=%s calls=%d faults=%u->%u detail=%s", lvmps_err_name(err), obs.calls,
                         f0, f1, m4_diag_detail(&diag));
            }
            /* Explicit re-selection of kernel default (no implicit fallback before this). */
            memset(&req, 0, sizeof(req));
            req = m4_rec_auth_domain_default(M4_FX_REALM, root.instance, M4_DOMAIN_OWNER_HASH);
            memset(&out, 0, sizeof(out));
            out.struct_size = (uint32_t)sizeof(out);
            err = g_fx.model->bind_provider(g_fx.model->ctx, &req, NULL, NULL, &out, &diag);
            m4_check(&g_ctx, "re_explicit_kernel_default_after_unbind",
                     err == LV_OK && out.record_generation > auth_dom.record_generation + 1u,
                     "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                     (unsigned long long)out.record_generation, m4_diag_detail(&diag));
            err = m4_fx_task_bind(&g_fx, task, task, gT.grant_id, gT.auth_version, p.snapshot_version,
                                  3u, 1u, LV_MODE_RESTRICTED, &b3, &diag);
            m4_check(&g_ctx, "task_bind_after_re_explicit_default", err == LV_OK,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        }
    }

    /* ---- B. multiple user providers, CELL > DOMAIN routing, provider switch ---- */
    err = m4_fx_make_root(&g_fx, 1000u, 8u, &r1, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &r2, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, r1, 100u, 4u, &u1, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, r2, 100u, 4u, &u2, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, r1, 100u, 4u, &u3, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, r1, TT_A, LV_MODE_RESTRICTED, &tA1, &diag);
    if (err == LV_OK) err = m4_fx_issue_target(&g_fx, r2, TT_A, LV_MODE_RESTRICTED, &tA2, &diag);
    if (err == LV_OK) err = m4_fx_install_allow_view(&g_fx, u1, view, 1u, &vbU1, &diag);
    if (err == LV_OK) err = m4_fx_install_allow_view(&g_fx, u2, view, 1u, &vbU2, &diag);
    if (err == LV_OK) err = m4_fx_install_allow_view(&g_fx, u3, view, 1u, &vbU3, &diag);
    m4_check(&g_ctx, "user_routing_setup", err == LV_OK,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));

    m4_prov_init(&pA, "user.m4v.auth.A", 3u, LV_AUTH_FAST, M4_PROV_ALLOW, 0, 0u);
    m4_prov_init(&pA2, "user.m4v.auth.A2", 6u, LV_AUTH_FAST, M4_PROV_ALLOW, 0, 0u);
    m4_prov_init(&pC, "user.m4v.auth.C", 5u, LV_AUTH_FAST, M4_PROV_DENY, 0, 0u);
    m4_prov_init(&pD, "user.m4v.auth.D", 4u, LV_AUTH_FAST, M4_PROV_DENY, 0, 0u);

    kdom_r1 = m4_key_domain(M4_FX_REALM, r1.instance);
    kdom_r2 = m4_key_domain(M4_FX_REALM, r2.instance);
    kcell_u1 = m4_key_cell(u1, 0u);
    {
        lv_binding_record rq;
        /* DOMAIN r1 -> deny provider C; CELL u1 -> allow provider A (precedence). */
        rq = m4_prov_binding(&pC, kdom_r1, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pC.v1, NULL, &out, &diag);
        m4_check(&g_ctx, "bind_user_provider_C_domain_r1", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        rq = m4_prov_binding(&pA, kcell_u1, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pA.v1, NULL, &out, &diag);
        m4_check(&g_ctx, "bind_user_provider_A_cell_u1", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        rq = m4_prov_binding(&pD, kdom_r2, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pD.v1, NULL, &out, &diag);
        m4_check(&g_ctx, "bind_user_provider_D_domain_r2", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    }

    /* user-branch B for u1 (CELL provider A allow, version 3). */
    err = m4_fx_task_bind(&g_fx, u1, u1, 0u, 3u, 0u, 1u, 1u, LV_MODE_RESTRICTED, &ub1, &diag);
    m4_check(&g_ctx, "user_branch_task_bind_fields",
             err == LV_OK && ub1.policy_version == 3u && ub1.auth_version == 3u
             && ub1.grant_id == 0u && ub1.p_ref == 0u
             && ub1.provider_binding_hash != 0u,
             "err=%s policy=%llu authver=%llu provhash=%llx detail=%s", lvmps_err_name(err),
             (unsigned long long)ub1.policy_version, (unsigned long long)ub1.auth_version,
             (unsigned long long)ub1.provider_binding_hash, m4_diag_detail(&diag));
    err = set_tuple(u1, &vbU1, ub1.auth_version, ub1.binding_gen, ub1.task_gen, &diag);
    if (err == LV_OK) err = gate_call(u1, tA1, &obs, &rep, &diag);
    m4_check(&g_ctx, "gate_u1_cell_provider_A_allows_once",
             err == LV_OK && obs.calls == 1 && pA.state.calls >= 1u && pC.state.calls == 0u,
             "err=%s calls=%d A_calls=%u C_calls=%u detail=%s", lvmps_err_name(err), obs.calls,
             pA.state.calls, pC.state.calls, m4_diag_detail(&diag));
    m4_check(&g_ctx, "cell_scope_precedence_over_domain_provider",
             pA.state.calls >= 1u && pC.state.calls == 0u,
             "A_calls=%u C_calls=%u", pA.state.calls, pC.state.calls);

    /* u2: DOMAIN r2 provider D (deny) -> fail closed, no other provider/kernel fallback. */
    err = m4_fx_task_bind(&g_fx, u2, u2, 0u, 4u, 0u, 1u, 1u, LV_MODE_RESTRICTED, &ub2, &diag);
    m4_check(&g_ctx, "user_branch_task_bind_u2", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));
    {
        uint32_t f0 = fault_count();
        uint32_t f1 = 0;
        err = set_tuple(u2, &vbU2, ub2.auth_version, ub2.binding_gen, ub2.task_gen, &diag);
        if (err == LV_OK) err = gate_call(u2, tA2, &obs, &rep, &diag);
        f1 = fault_count();
        m4_check(&g_ctx, "gate_u2_provider_deny_fail_closed_zero_callback",
                 err != LV_OK && obs.calls == 0 && pD.state.calls >= 1u && f1 > f0
                 && pC.state.calls == 0u,
                 "err=%s calls=%d D_calls=%u C_calls=%u faults=%u->%u detail=%s",
                 lvmps_err_name(err), obs.calls, pD.state.calls, pC.state.calls, f0, f1,
                 m4_diag_detail(&diag));
    }
    /* u3: in r1 domain, no cell binding -> resolves DOMAIN provider C (deny). */
    err = m4_fx_task_bind(&g_fx, u3, u3, 0u, 5u, 0u, 1u, 1u, LV_MODE_RESTRICTED, &ub3, &diag);
    m4_check(&g_ctx, "user_branch_task_bind_u3", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));
    {
        uint32_t f0 = fault_count();
        uint32_t f1 = 0;
        err = set_tuple(u3, &vbU3, ub3.auth_version, ub3.binding_gen, ub3.task_gen, &diag);
        if (err == LV_OK) err = gate_call(u3, tA1, &obs, &rep, &diag);
        f1 = fault_count();
        m4_check(&g_ctx, "gate_u3_domain_provider_C_deny_fail_closed",
                 err != LV_OK && obs.calls == 0 && pC.state.calls >= 1u && f1 > f0,
                 "err=%s calls=%d C_calls=%u faults=%u->%u detail=%s", lvmps_err_name(err),
                 obs.calls, pC.state.calls, f0, f1, m4_diag_detail(&diag));
    }

    /* provider switch on u1 CELL: new generation, old B stale, re-bind then allow. */
    {
        lv_binding_record rq = m4_prov_binding(&pA2, kcell_u1, LV_BINDING_AUTHORITY_DOMAIN_OWNER, M4_DOMAIN_OWNER_HASH, NULL, 0u);
        memset(&out, 0, sizeof(out)); out.struct_size = (uint32_t)sizeof(out);
        err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pA2.v1, NULL, &out, &diag);
        m4_check(&g_ctx, "provider_switch_explicit_new_generation",
                 err == LV_OK && out.record_generation >= 2u,
                 "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)out.record_generation, m4_diag_detail(&diag));
        err = gate_call(u1, tA1, &obs, &rep, &diag);
        m4_check(&g_ctx, "gate_old_user_B_stale_after_switch",
                 err == LV_E_CONSTRAINT_CHANGED && obs.calls == 0 && pA2.state.calls == 0u,
                 "err=%s calls=%d A2_calls=%u detail=%s", lvmps_err_name(err), obs.calls,
                 pA2.state.calls, m4_diag_detail(&diag));
        err = m4_fx_task_bind(&g_fx, u1, u1, 0u, 6u, 0u, 2u, 1u, LV_MODE_RESTRICTED, &ub1, &diag);
        m4_check(&g_ctx, "user_B_rebind_new_provider_version", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        err = set_tuple(u1, &vbU1, ub1.auth_version, ub1.binding_gen, ub1.task_gen, &diag);
        if (err == LV_OK) err = gate_call(u1, tA1, &obs, &rep, &diag);
        m4_check(&g_ctx, "gate_u1_new_provider_admits_once",
                 err == LV_OK && obs.calls == 1 && pA2.state.calls >= 1u,
                 "err=%s calls=%d A2_calls=%u detail=%s", lvmps_err_name(err), obs.calls,
                 pA2.state.calls, m4_diag_detail(&diag));
    }

    /* list provider bindings and get current u1 cell binding. */
    {
        lv_binding_record list[32];
        size_t count = 0;
        memset(list, 0, sizeof(list));
        for (size_t i = 0; i < 32u; i++) list[i].struct_size = (uint32_t)sizeof(list[i]);
        err = g_fx.model->list_provider_bindings(g_fx.model->ctx, NULL, list, 32u, &count, &diag);
        int saw_kernel = 0, saw_u1 = 0, saw_r2 = 0;
        for (size_t i = 0; i < count && i < 32u; i++) {
            if (list[i].u.auth.auth_kind == LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT) saw_kernel = 1;
            if (list[i].key.scope == LV_BINDING_SCOPE_CELL && list[i].key.cell.instance == u1.instance) saw_u1 = 1;
            if (list[i].key.scope == LV_BINDING_SCOPE_DOMAIN && list[i].key.domain == r2.instance) saw_r2 = 1;
        }
        m4_check(&g_ctx, "list_provider_bindings_coexist",
                 err == LV_OK && count >= 4u && saw_kernel && saw_u1 && saw_r2,
                 "err=%s count=%zu kernel=%d u1=%d r2=%d detail=%s", lvmps_err_name(err),
                 count, saw_kernel, saw_u1, saw_r2, m4_diag_detail(&diag));
        memset(&got, 0, sizeof(got));
        err = g_fx.model->get_provider_binding(g_fx.model->ctx, &kcell_u1, &got, &diag);
        m4_check(&g_ctx, "get_provider_binding_cell_u1_current",
                 err == LV_OK && got.key.scope == LV_BINDING_SCOPE_CELL
                 && got.u.auth.auth_kind == LV_BINDING_AUTH_USER_PLUGIN
                 && got.u.auth.provider_version == 6u,
                 "err=%s kind=%u pver=%u detail=%s", lvmps_err_name(err),
                 got.u.auth.auth_kind, got.u.auth.provider_version, m4_diag_detail(&diag));
        /* get on an unknown key -> binding.absent (not default) */
        {
            lv_binding_key kmiss = m4_key_domain(M4_FX_REALM, UINT64_C(0xDEADBEEF));
            memset(&got, 0, sizeof(got));
            err = g_fx.model->get_provider_binding(g_fx.model->ctx, &kmiss, &got, &diag);
            m4_check(&g_ctx, "get_unknown_key_absent_not_default",
                     err == LV_E_NOT_READY && diag.detail != NULL
                     && strcmp(diag.detail, "binding.absent") == 0,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        }
    }

    (void)g_faults;
    return m4_finish(&g_ctx);
}
