/* M4-P08 模式授予/权威/禁自授/受限父与独立授予/撤销到期/恢复同模式 (EU7; MPS-51/33).
 *
 * Independent public-ABI probe. Oracle: O7, D13 6.7/12.5/19.3, T5 MPS-51,
 * frozen kernel/modes.h + kernel/binding.h, and the contract ruling on
 * independent grants under a restricted parent (v111-m4-contract-review 6.3).
 */
#include "m4_helpers.h"
#include "m4_user_providers.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static m4_fixture g_fx;
static m4_ctx g_ctx;

static lv_err issue_mode(const m4_mode_grant_spec *ms, lv_binding_record *out, lv_diag *diag) {
    lv_binding_record rq = m4_rec_mode_grant(ms);
    lv_binding_record res;
    memset(&res, 0, sizeof(res));
    res.struct_size = (uint32_t)sizeof(res);
    lv_err err = g_fx.mode->grant_issue(g_fx.mode->ctx, &rq, &res, diag);
    if (err == LV_OK && out != NULL) *out = res;
    return err;
}

static lv_err check_mode(const lv_binding_key *k, const lv_mono_time *now,
                         lv_mode_check_result *out, lv_diag *diag) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return g_fx.mode->grant_check(g_fx.mode->ctx, k, now, out, diag);
}

static uint32_t child_count(lv_cell_id parent) {
    size_t n = 0;
    (void)lvmps_cell_core_children(g_fx.cells, &parent, NULL, 0u, &n);
    return (uint32_t)n;
}

static int cell_is_zero(const lv_cell_id *c) {
    return c->realm == 0u && c->instance == 0u && c->generation == 0u;
}

static void check_unrestricted_cell(lv_cell_id id, uint32_t want_mode) {
    lv_cell_info ci;
    memset(&ci, 0, sizeof(ci));
    lv_err err = lvmps_cell_core_get(g_fx.cells, &id, &ci);
    m4_check(&g_ctx, "cell_mode_tag_from_cellcore",
             err == LV_OK && ci.mode == want_mode,
             "err=%s mode=%u want=%u", lvmps_err_name(err), ci.mode, want_mode);
}

int main(void) {
    lv_diag diag;
    lv_cell_id root, root2, parent, child, u, uroot, zero;
    lv_allow_entry dummy[1] = {m4_allow(LV_EFFECT_NONE, 0u, 0u)};
    lv_binding_record out, out2, stored;
    lv_mono_time now;
    lv_mode_check_result mc;
    lv_binding_key kdom_root, kcell_u, kkern, kdom_k;
    m4_mode_grant_spec ms;
    lv_mode_stats st0, st1;
    lv_err err;
    uint64_t gen;
    uint32_t before;
    int ok;

    m4_init(&g_ctx, "M4-P08", "real-abi");
    memset(&diag, 0, sizeof(diag));
    err = m4_fx_start(&g_fx, NULL, &diag);
    m4_check(&g_ctx, "boot_resolve_ops", err == LV_OK && g_fx.model && g_fx.mode,
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK || g_fx.mode == NULL) return m4_finish(&g_ctx);
    err = m4_fx_now(&g_fx, &now);
    m4_check(&g_ctx, "clock_mono", err == LV_OK && now.boot_generation != 0u && now.ns != 0u,
             "err=%s", lvmps_err_name(err));
    memset(&st0, 0, sizeof(st0));
    st0.struct_size = (uint32_t)sizeof(st0);
    err = g_fx.mode->stats(g_fx.mode->ctx, &st0, &diag);
    m4_check(&g_ctx, "mode_stats_readable", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));

    /* ---- A. default restricted; M0 add still rejects unrestricted ---- */
    err = m4_fx_make_root(&g_fx, 1000u, 8u, &root, &diag);
    if (err == LV_OK) err = m4_fx_make_root(&g_fx, 1000u, 8u, &root2, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &parent, &diag);
    if (err == LV_OK) err = m4_fx_make_cell(&g_fx, root, 100u, 4u, &child, &diag);
    m4_check(&g_ctx, "setup_roots_parent_child", err == LV_OK, "err=%s detail=%s",
             lvmps_err_name(err), m4_diag_detail(&diag));
    if (err != LV_OK) return m4_finish(&g_ctx);
    check_unrestricted_cell(root, LV_MODE_RESTRICTED);
    check_unrestricted_cell(parent, LV_MODE_RESTRICTED);

    /* M0 cell_core_add still rejects unrestricted. */
    {
        lv_cell_spec spec;
        lv_cell_id badid;
        memset(&spec, 0, sizeof(spec));
        spec.parent = root; spec.mode = LV_MODE_UNRESTRICTED;
        spec.max_inflight = 4u; spec.quota_units = 100u;
        memset(&badid, 0, sizeof(badid));
        before = child_count(root);
        err = lvmps_cell_core_add(g_fx.cells, &spec, &badid);
        m4_check(&g_ctx, "m0_cell_core_add_still_rejects_unrestricted",
                 err == LV_E_OUT_OF_SCOPE && cell_is_zero(&badid) && child_count(root) == before,
                 "err=%s reason=%s children=%u->%u", lvmps_err_name(err), lvmps_reason_name(LV_REASON_MODE_VIOLATION),
                 before, child_count(root));
    }
    /* Restricted cell_add needs no grant and works unchanged. */
    {
        lv_cell_spec spec;
        lv_cell_id cid;
        memset(&spec, 0, sizeof(spec));
        spec.parent = root; spec.mode = LV_MODE_RESTRICTED;
        spec.max_inflight = 4u; spec.quota_units = 100u;
        memset(&cid, 0, sizeof(cid));
        err = g_fx.mode->cell_add(g_fx.mode->ctx, g_fx.cells, &spec, NULL, 0u, &cid, &diag);
        m4_check(&g_ctx, "restricted_cell_add_without_grant_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            lv_cell_info ci;
            memset(&ci, 0, sizeof(ci));
            lv_err g = lvmps_cell_core_get(g_fx.cells, &cid, &ci);
            m4_check(&g_ctx, "restricted_cell_added_mode_restricted",
                     g == LV_OK && ci.mode == LV_MODE_RESTRICTED, "err=%s mode=%u",
                     lvmps_err_name(g), ci.mode);
        }
    }
    /* Unrestricted cell_add without grant -> grant_missing, zero cell. */
    {
        lv_cell_spec spec;
        lv_cell_id cid;
        memset(&spec, 0, sizeof(spec));
        spec.parent = root; spec.mode = LV_MODE_UNRESTRICTED;
        spec.max_inflight = 4u; spec.quota_units = 100u;
        memset(&cid, 0, sizeof(cid));
        before = child_count(root);
        err = g_fx.mode->cell_add(g_fx.mode->ctx, g_fx.cells, &spec, NULL, 0u, &cid, &diag);
        m4_check(&g_ctx, "unrestricted_cell_add_without_grant_refused",
                 err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_MODE_VIOLATION
                 && diag.detail != NULL && strcmp(diag.detail, "mode.grant_missing") == 0
                 && cell_is_zero(&cid) && child_count(root) == before,
                 "err=%s reason=%s detail=%s children=%u->%u", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag), before, child_count(root));
    }

    kdom_root = m4_key_domain(M4_FX_REALM, root.instance);
    kdom_k = m4_key_domain(M4_FX_REALM, 0u);
    kcell_u = m4_key_cell(child, 0u);
    kkern = m4_key_kernel_component(M4_FX_REALM, 0u, UINT64_C(0xCC01), 1u);

    /* ---- B. grant authority acceptance/rejection ---- */
    /* B1: kernel material grant via kernel path. */
    memset(&ms, 0, sizeof(ms));
    ms.key = kkern;
    ms.authority = LV_BINDING_AUTHORITY_KERNEL_PATH;
    ms.flags = LV_BINDING_FLAG_KERNEL_MATERIAL;
    ms.grantor_hash = M4_ISSUER_HASH;
    err = issue_mode(&ms, &out, &diag);
    m4_check(&g_ctx, "grant_kernel_component_by_kernel_path_ok",
             err == LV_OK && out.record_generation != 0u && out.content_hash != 0u
             && out.u.mode.mode == LV_MODE_UNRESTRICTED
             && out.flags == LV_BINDING_FLAG_KERNEL_MATERIAL,
             "err=%s gen=%llu detail=%s", lvmps_err_name(err),
             (unsigned long long)out.record_generation, m4_diag_detail(&diag));

    /* B2: kernel component with user authority -> kernel_path_required. */
    memset(&ms, 0, sizeof(ms));
    ms.key = m4_key_kernel_component(M4_FX_REALM, 0u, UINT64_C(0xCC02), 1u);
    ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
    ms.grantor_cell = root;
    err = issue_mode(&ms, NULL, &diag);
    m4_check(&g_ctx, "grant_kernel_component_requires_kernel_path",
             err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
             && strcmp(diag.detail, "mode.kernel_path_required") == 0,
             "err=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag));

    /* B3: user domain grant by root domain owner. */
    memset(&ms, 0, sizeof(ms));
    ms.key = kdom_root;
    ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
    ms.grantor_cell = root;
    err = issue_mode(&ms, &out, &diag);
    m4_check(&g_ctx, "grant_user_domain_by_root_domain_owner_ok",
             err == LV_OK && out.record_generation != 0u,
             "err=%s gen=%llu detail=%s", lvmps_err_name(err),
             (unsigned long long)out.record_generation, m4_diag_detail(&diag));
    gen = out.record_generation;

    /* B4: domain owner grant from a non-root cell -> user_authority_required. */
    memset(&ms, 0, sizeof(ms));
    ms.key = kdom_root;
    ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
    ms.grantor_cell = parent;
    err = issue_mode(&ms, NULL, &diag);
    m4_check(&g_ctx, "grant_by_non_root_cell_refused",
             err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
             && strcmp(diag.detail, "mode.user_authority_required") == 0,
             "err=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag));

    /* B5: kernel path on user domain without KERNEL_MATERIAL -> user_authority_required. */
    memset(&ms, 0, sizeof(ms));
    ms.key = kdom_root;
    ms.authority = LV_BINDING_AUTHORITY_KERNEL_PATH;
    ms.grantor_hash = M4_ISSUER_HASH;
    err = issue_mode(&ms, NULL, &diag);
    m4_check(&g_ctx, "kernel_path_user_domain_without_material_refused",
             err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
             && strcmp(diag.detail, "mode.user_authority_required") == 0,
             "err=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag));

    /* B6: KERNEL_MATERIAL with non-kernel authority -> kernel_path_required. */
    memset(&ms, 0, sizeof(ms));
    ms.key = kdom_root;
    ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    ms.flags = LV_BINDING_FLAG_KERNEL_MATERIAL;
    ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
    ms.grantor_cell = root;
    err = issue_mode(&ms, NULL, &diag);
    m4_check(&g_ctx, "kernel_material_without_kernel_path_refused",
             err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
             && strcmp(diag.detail, "mode.kernel_path_required") == 0,
             "err=%s reason=%s detail=%s", lvmps_err_name(err),
             lvmps_reason_name(diag.reason), m4_diag_detail(&diag));

    /* B7: restricted mode grant refused. */
    {
        lv_binding_record rq;
        memset(&rq, 0, sizeof(rq));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.kind = LV_BINDING_KIND_MODE_GRANT;
        rq.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
        rq.key = kdom_root;
        rq.u.mode.mode = LV_MODE_RESTRICTED;
        rq.u.mode.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        rq.u.mode.grantor_id_hash = M4_DOMAIN_OWNER_HASH;
        rq.u.mode.grantor_cell = root;
        memset(&out2, 0, sizeof(out2));
        err = g_fx.mode->grant_issue(g_fx.mode->ctx, &rq, &out2, &diag);
        m4_check(&g_ctx, "grant_for_restricted_mode_refused",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                 && strcmp(diag.detail, "mode.restricted_not_granted") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    }
    /* B8: checker/type plugin authority refused distinctly. */
    {
        memset(&ms, 0, sizeof(ms));
        ms.key = m4_key_domain(M4_FX_REALM, UINT64_C(0x8888));
        ms.authority = LV_BINDING_AUTHORITY_CHECKER_PLUGIN;
        ms.grantor_hash = UINT64_C(0xC4EC4E12);
        err = issue_mode(&ms, NULL, &diag);
        m4_check(&g_ctx, "grant_checker_plugin_authority_refused",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                 && strcmp(diag.detail, "mode.plugin_declares") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        ms.authority = LV_BINDING_AUTHORITY_TYPE_PLUGIN;
        err = issue_mode(&ms, NULL, &diag);
        m4_check(&g_ctx, "grant_type_plugin_authority_refused",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                 && strcmp(diag.detail, "mode.plugin_declares") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    }
    /* B9: self-grant refused (grantor == subject cell; subject_relation SELF). */
    {
        memset(&ms, 0, sizeof(ms));
        ms.key = kcell_u;
        ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
        ms.grantor_cell = child;
        err = issue_mode(&ms, NULL, &diag);
        m4_check(&g_ctx, "grant_self_grantor_cell_refused",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                 && strcmp(diag.detail, "mode.self_grant") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        memset(&ms, 0, sizeof(ms));
        ms.key = kdom_root;
        ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
        ms.grantor_cell = root;
        ms.subject_relation = LV_MODE_SUBJECT_REL_SELF;
        err = issue_mode(&ms, NULL, &diag);
        m4_check(&g_ctx, "grant_subject_relation_self_refused",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                 && strcmp(diag.detail, "mode.self_grant") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
    }

    /* ---- C. create unrestricted cell with valid grant ---- */
    /* Direct parent is the restricted intermediate cell `parent`; the grantor is
     * the root domain owner (parent != grantor), so the independent grant is
     * valid under a restricted parent. */
    err = m4_fx_make_unrestricted(&g_fx, parent, 100u, 4u, &kdom_root, gen, &u, &diag);
    m4_check(&g_ctx, "cell_add_unrestricted_with_valid_grant_ok", err == LV_OK && !cell_is_zero(&u),
             "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
    if (err == LV_OK) check_unrestricted_cell(u, LV_MODE_UNRESTRICTED);
    /* cell_mode for restricted default and unrestricted grant. */
    {
        lv_binding_key kp = m4_key_cell(parent, 0u);
        memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
        err = g_fx.mode->cell_mode(g_fx.mode->ctx, &parent, &mc, &diag);
        m4_check(&g_ctx, "cell_mode_restricted_default_absent",
                 err == LV_OK && mc.state == LV_BINDING_STATE_ABSENT && mc.mode == LV_MODE_RESTRICTED,
                 "err=%s state=%u mode=%u detail=%s", lvmps_err_name(err), mc.state, mc.mode,
                 m4_diag_detail(&diag));
        (void)kp;
        memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
        err = g_fx.mode->cell_mode(g_fx.mode->ctx, &u, &mc, &diag);
        m4_check(&g_ctx, "cell_mode_unrestricted_active_grant",
                 err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE && mc.mode == LV_MODE_UNRESTRICTED
                 && mc.grant_generation != 0u,
                 "err=%s state=%u mode=%u gen=%llu detail=%s", lvmps_err_name(err), mc.state,
                 mc.mode, (unsigned long long)mc.grant_generation, m4_diag_detail(&diag));
    }
    /* grant_check on domain grant with explicit now. */
    {
        memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
        err = check_mode(&kdom_root, &now, &mc, &diag);
        m4_check(&g_ctx, "grant_check_active_unrestricted",
                 err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE && mc.mode == LV_MODE_UNRESTRICTED,
                 "err=%s state=%u mode=%u detail=%s", lvmps_err_name(err), mc.state, mc.mode,
                 m4_diag_detail(&diag));
    }

    /* ---- D. restricted parent + independent grant (ruling 6.3) ---- */
    /* child is under root (restricted); issue explicit independent grant by root for child's domain. */
    {
        lv_cell_id uc;
        memset(&ms, 0, sizeof(ms));
        ms.key = kdom_root;
        ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
        ms.grantor_cell = root;
        ms.parent_grant_generation = 0u;
        err = issue_mode(&ms, &out, &diag);
        m4_check(&g_ctx, "independent_grant_for_child_domain_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            err = m4_fx_make_unrestricted(&g_fx, child, 100u, 4u, &kdom_root, out.record_generation, &uc, &diag);
            m4_check(&g_ctx, "restricted_parent_independent_grant_creates_unrestricted_child",
                     err == LV_OK && !cell_is_zero(&uc),
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            if (err == LV_OK) {
                check_unrestricted_cell(uc, LV_MODE_UNRESTRICTED);
                check_unrestricted_cell(child, LV_MODE_RESTRICTED);
            }
        }
    }
    /* Derived grant under restricted parent must never create a child. */
    {
        lv_cell_id uc;
        lv_err ierr;
        memset(&ms, 0, sizeof(ms));
        ms.key = kdom_root;
        ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
        ms.grantor_cell = root;
        ms.parent_grant_generation = 1u;
        memset(&stored, 0, sizeof(stored));
        memset(&uc, 0, sizeof(uc));
        before = child_count(child);
        ierr = issue_mode(&ms, &stored, &diag);
        if (ierr != LV_OK) {
            m4_check(&g_ctx, "derived_grant_under_restricted_parent_refused_at_issue",
                     diag.detail != NULL && strcmp(diag.detail, "mode.restricted_parent") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(ierr),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        } else {
            lv_err cerr = m4_fx_make_unrestricted(&g_fx, child, 100u, 4u, &kdom_root,
                                                  stored.record_generation, &uc, &diag);
            m4_check(&g_ctx, "derived_grant_under_restricted_parent_never_creates_child",
                     cerr == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && strcmp(diag.detail, "mode.restricted_parent") == 0
                     && cell_is_zero(&uc) && child_count(child) == before,
                     "issue=ok cell_add=%s reason=%s detail=%s children=%u->%u",
                     lvmps_err_name(cerr), lvmps_reason_name(diag.reason),
                     m4_diag_detail(&diag), before, child_count(child));
        }
    }
    /* Root creation via kernel path grant with domain 0. */
    {
        memset(&ms, 0, sizeof(ms));
        ms.key = kdom_k;
        ms.authority = LV_BINDING_AUTHORITY_KERNEL_PATH;
        ms.flags = LV_BINDING_FLAG_KERNEL_MATERIAL;
        ms.grantor_hash = M4_ISSUER_HASH;
        err = issue_mode(&ms, &out2, &diag);
        m4_check(&g_ctx, "kernel_path_root_domain_grant_ok", err == LV_OK,
                 "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            err = m4_fx_make_unrestricted(&g_fx, zero, 100u, 4u, &kdom_k,
                                          out2.record_generation, &uroot, &diag);
            m4_check(&g_ctx, "unrestricted_root_created_by_kernel_path_grant",
                     err == LV_OK && !cell_is_zero(&uroot),
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            if (err == LV_OK) check_unrestricted_cell(uroot, LV_MODE_UNRESTRICTED);
        }
    }
    /* Grant scope mismatch: wrong domain for a non-root child. */
    {
        lv_cell_id uc;
        before = child_count(root);
        memset(&uc, 0, sizeof(uc));
        err = m4_fx_make_unrestricted(&g_fx, root, 100u, 4u, &kdom_k, 0u, &uc, &diag);
        m4_check(&g_ctx, "cell_add_grant_domain_scope_mismatch_refused",
                 err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                 && strcmp(diag.detail, "mode.grant_scope") == 0
                 && cell_is_zero(&uc) && child_count(root) == before,
                 "err=%s reason=%s detail=%s children=%u->%u", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag), before, child_count(root));
    }

    /* ---- E. domain auth plugin participation (CAP_MODE_GRANT) ---- */
    {
        m4_prov pmode, pnov;
        lv_binding_key kd;
        lv_binding_record ab;
        uint64_t ddomain;
        static const uint8_t proof[] = {0x51, 0x52, 0x53};
        lv_cell_id r3;
        err = m4_fx_make_root(&g_fx, 1000u, 8u, &r3, &diag);
        m4_check(&g_ctx, "domain_auth_plugin_root_created", err == LV_OK, "err=%s", lvmps_err_name(err));
        ddomain = r3.instance;
        kd = m4_key_domain(M4_FX_REALM, ddomain);
        m4_prov_init(&pmode, "user.m4v.auth.mode", 7u, LV_AUTH_FAST, M4_PROV_MODE_ALLOW, 1, LV_AUTH_M4_CAP_MODE_GRANT);
        {
            lv_binding_record rq = m4_prov_binding(&pmode, kd, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                   M4_DOMAIN_OWNER_HASH, NULL, 0u);
            memset(&ab, 0, sizeof(ab));
            err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pmode.v1, &pmode.m4, &ab, &diag);
            m4_check(&g_ctx, "bind_domain_auth_plugin_with_mode_cap", err == LV_OK,
                     "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
        }
        /* valid DOMAIN_AUTH_PLUGIN grant: ALLOW from provider -> issued */
        {
            memset(&ms, 0, sizeof(ms));
            ms.key = kd;
            ms.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
            ms.grantor_hash = pmode.v1.provider_id_hash;
            ms.grantor_cell = (lv_cell_id){0,0,0};
            ms.authority_binding_hash = ab.content_hash;
            ms.proof = proof;
            ms.proof_len = sizeof(proof);
            ms.parent_grant_generation = 0u;
            err = issue_mode(&ms, &out, &diag);
            m4_check(&g_ctx, "domain_auth_plugin_mode_grant_allowed_by_provider",
                     err == LV_OK && out.record_generation != 0u && pmode.state.m4_calls >= 1u,
                     "err=%s m4_calls=%u detail=%s", lvmps_err_name(err), pmode.state.m4_calls,
                     m4_diag_detail(&diag));
        }
        /* provider denies -> no grant, never transformed into grant */
        {
            m4_prov pdeny;
            lv_binding_record ab2;
            lv_binding_key kd2;
            lv_cell_id r4;
            err = m4_fx_make_root(&g_fx, 1000u, 8u, &r4, &diag);
            kd2 = m4_key_domain(M4_FX_REALM, r4.instance);
            m4_prov_init(&pdeny, "user.m4v.auth.modedeny", 8u, LV_AUTH_FAST, M4_PROV_MODE_DENY, 1, LV_AUTH_M4_CAP_MODE_GRANT);
            {
                lv_binding_record rq = m4_prov_binding(&pdeny, kd2, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                       M4_DOMAIN_OWNER_HASH, NULL, 0u);
                memset(&ab2, 0, sizeof(ab2));
                err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pdeny.v1, &pdeny.m4, &ab2, &diag);
            }
            if (err == LV_OK) {
                memset(&ms, 0, sizeof(ms));
                ms.key = kd2;
                ms.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
                ms.grantor_hash = pdeny.v1.provider_id_hash;
                ms.authority_binding_hash = ab2.content_hash;
                ms.proof = proof;
                ms.proof_len = sizeof(proof);
                memset(&out2, 0, sizeof(out2));
                err = issue_mode(&ms, &out2, &diag);
                m4_check(&g_ctx, "domain_auth_plugin_denial_blocks_grant",
                         err != LV_OK && pdeny.state.m4_calls >= 1u,
                         "err=%s m4_calls=%u reason=%s detail=%s", lvmps_err_name(err),
                         pdeny.state.m4_calls, lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            } else {
                m4_check(&g_ctx, "domain_auth_plugin_denial_blocks_grant", false,
                         "setup bind failed err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            }
        }
        /* provider without CAP_MODE_GRANT -> plugin_unsupported, never grant */
        {
            lv_binding_record ab3;
            lv_binding_key kd3;
            lv_cell_id r5;
            err = m4_fx_make_root(&g_fx, 1000u, 8u, &r5, &diag);
            kd3 = m4_key_domain(M4_FX_REALM, r5.instance);
            m4_prov_init(&pnov, "user.m4v.auth.nomodecap", 9u, LV_AUTH_FAST, M4_PROV_ALLOW, 1, 0u);
            {
                lv_binding_record rq = m4_prov_binding(&pnov, kd3, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                       M4_DOMAIN_OWNER_HASH, NULL, 0u);
                memset(&ab3, 0, sizeof(ab3));
                err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pnov.v1, &pnov.m4, &ab3, &diag);
            }
            if (err == LV_OK) {
                memset(&ms, 0, sizeof(ms));
                ms.key = kd3;
                ms.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
                ms.grantor_hash = pnov.v1.provider_id_hash;
                ms.authority_binding_hash = ab3.content_hash;
                ms.proof = proof;
                ms.proof_len = sizeof(proof);
                memset(&out2, 0, sizeof(out2));
                err = issue_mode(&ms, &out2, &diag);
                m4_check(&g_ctx, "domain_auth_plugin_without_mode_cap_refused",
                         err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                         && strcmp(diag.detail, "mode.plugin_unsupported") == 0,
                         "err=%s reason=%s detail=%s", lvmps_err_name(err),
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            } else {
                m4_check(&g_ctx, "domain_auth_plugin_without_mode_cap_refused", false,
                         "setup bind failed err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            }
        }
        /* host binding hash mismatch -> owner_basis */
        {
            memset(&ms, 0, sizeof(ms));
            ms.key = kd;
            ms.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
            ms.grantor_hash = pmode.v1.provider_id_hash;
            ms.authority_binding_hash = ab.content_hash ^ 0x1u;
            ms.proof = proof;
            ms.proof_len = sizeof(proof);
            memset(&out2, 0, sizeof(out2));
            err = issue_mode(&ms, &out2, &diag);
            m4_check(&g_ctx, "domain_auth_plugin_binding_hash_mismatch_refused",
                     err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && strcmp(diag.detail, "mode.owner_basis") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
        /* missing proof -> owner_basis */
        {
            memset(&ms, 0, sizeof(ms));
            ms.key = kd;
            ms.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
            ms.grantor_hash = pmode.v1.provider_id_hash;
            ms.authority_binding_hash = ab.content_hash;
            memset(&out2, 0, sizeof(out2));
            err = issue_mode(&ms, &out2, &diag);
            m4_check(&g_ctx, "domain_auth_plugin_without_proof_refused",
                     err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && strcmp(diag.detail, "mode.owner_basis") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
        /* installed-by-grantor relation -> self_grant */
        {
            memset(&ms, 0, sizeof(ms));
            ms.key = kd;
            ms.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
            ms.grantor_hash = pmode.v1.provider_id_hash;
            ms.authority_binding_hash = ab.content_hash;
            ms.proof = proof;
            ms.proof_len = sizeof(proof);
            ms.subject_relation = LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR;
            memset(&out2, 0, sizeof(out2));
            err = issue_mode(&ms, &out2, &diag);
            m4_check(&g_ctx, "domain_auth_plugin_installed_relation_refused",
                     err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                     && strcmp(diag.detail, "mode.self_grant") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        }
    }

    /* ---- E2. L0-M4-09: DOMAIN_AUTH_PLUGIN ModeGrant dies with its AuthBinding;
     * removal/replacement fails closed and recovery/rebind never auto-revives. ---- */
    {
        lv_binding_record cur, abnew, gplug, gnew2, gx;
        lv_binding_key kd;
        lv_cell_id r9, rp3, uc9, uc10;
        lv_mono_time tnow;
        m4_prov pinit, pnew, palt;
        static const uint8_t proof[] = {0x61, 0x62, 0x63};
        uint32_t c0;
        err = m4_fx_make_root(&g_fx, 1000u, 8u, &r9, &diag);
        kd = m4_key_domain(M4_FX_REALM, r9.instance);
        m4_prov_init(&pinit, "user.m4v.auth.mode.init", 10u, LV_AUTH_FAST, M4_PROV_MODE_ALLOW,
                     1, LV_AUTH_M4_CAP_MODE_GRANT);
        memset(&cur, 0, sizeof(cur)); cur.struct_size = (uint32_t)sizeof(cur);
        if (err == LV_OK) {
            lv_binding_record rq = m4_prov_binding(&pinit, kd, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                   M4_DOMAIN_OWNER_HASH, NULL, 0u);
            err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pinit.v1, &pinit.m4, &cur, &diag);
        }
        m4_check(&g_ctx, "l0_m4_09_current_domain_binding", err == LV_OK && cur.content_hash != 0u,
                 "err=%s hash=%llx detail=%s", lvmps_err_name(err),
                 (unsigned long long)cur.content_hash, m4_diag_detail(&diag));
        (void)m4_fx_now(&g_fx, &tnow);
        /* valid DOMAIN_AUTH_PLUGIN grant under current binding */
        memset(&ms, 0, sizeof(ms));
        ms.key = kd;
        ms.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
        ms.grantor_hash = cur.u.auth.provider_id_hash;
        ms.authority_binding_hash = cur.content_hash;
        ms.proof = proof;
        ms.proof_len = sizeof(proof);
        ms.parent_grant_generation = 0u;
        err = issue_mode(&ms, &gplug, &diag);
        m4_check(&g_ctx, "l0_m4_09_plugin_grant_issued", err == LV_OK && gplug.record_generation != 0u,
                 "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)gplug.record_generation, m4_diag_detail(&diag));
        if (err == LV_OK) {
            err = m4_fx_make_cell(&g_fx, r9, 100u, 4u, &rp3, &diag);
            if (err == LV_OK) {
                err = m4_fx_make_unrestricted(&g_fx, rp3, 100u, 4u, &kd,
                                              gplug.record_generation, &uc9, &diag);
            }
            m4_check(&g_ctx, "l0_m4_09_cell_created_under_plugin_grant",
                     err == LV_OK && !cell_is_zero(&uc9), "err=%s detail=%s",
                     lvmps_err_name(err), m4_diag_detail(&diag));
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = check_mode(&kd, &tnow, &mc, &diag);
            m4_check(&g_ctx, "l0_m4_09_grant_check_active_before_removal",
                     err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE,
                     "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state, m4_diag_detail(&diag));

            /* removal: unbind the governing AuthBinding */
            {
                lv_binding_revoke_spec rs;
                memset(&rs, 0, sizeof(rs));
                rs.struct_size = (uint32_t)sizeof(rs);
                rs.revoker_cell = r9;
                rs.revoker_id_hash = M4_DOMAIN_OWNER_HASH;
                rs.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
                rs.reason = LV_REASON_AUTH_DENIED;
                err = g_fx.model->unbind_provider(g_fx.model->ctx, &kd, cur.record_generation, &rs, &diag);
                m4_check(&g_ctx, "l0_m4_09_unbind_domain_binding_ok", err == LV_OK,
                         "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            }
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = check_mode(&kd, &tnow, &mc, &diag);
            m4_check(&g_ctx, "l0_m4_09_grant_check_fails_after_binding_removal",
                     !(err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE),
                     "err=%s state=%u reason=%s detail=%s", lvmps_err_name(err), mc.state,
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = g_fx.mode->cell_mode(g_fx.mode->ctx, &uc9, &mc, &diag);
            m4_check(&g_ctx, "l0_m4_09_cell_mode_fails_after_binding_removal",
                     err != LV_OK, "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state,
                     m4_diag_detail(&diag));
            {
                lv_cell_id uz;
                c0 = child_count(rp3);
                memset(&uz, 0, sizeof(uz));
                memset(&diag, 0, sizeof(diag));
                err = m4_fx_make_unrestricted(&g_fx, rp3, 100u, 4u, &kd,
                                              gplug.record_generation, &uz, &diag);
                m4_check(&g_ctx, "l0_m4_09_cell_add_fails_after_binding_removal",
                         err != LV_OK && cell_is_zero(&uz) && child_count(rp3) == c0,
                         "err=%s reason=%s detail=%s children=%u->%u", lvmps_err_name(err),
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag), c0, child_count(rp3));
            }

            /* replacement/restore: bind a new allow provider; old grant must NOT auto-revive */
            m4_prov_init(&pnew, "user.m4v.auth.mode.new", 11u, LV_AUTH_FAST, M4_PROV_MODE_ALLOW,
                         1, LV_AUTH_M4_CAP_MODE_GRANT);
            {
                lv_binding_record rq = m4_prov_binding(&pnew, kd, LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                                                       M4_DOMAIN_OWNER_HASH, NULL, 0u);
                memset(&abnew, 0, sizeof(abnew)); abnew.struct_size = (uint32_t)sizeof(abnew);
                err = g_fx.model->bind_provider(g_fx.model->ctx, &rq, &pnew.v1, &pnew.m4, &abnew, &diag);
                m4_check(&g_ctx, "l0_m4_09_rebind_new_provider_ok", err == LV_OK,
                         "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            }
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = check_mode(&kd, &tnow, &mc, &diag);
            m4_check(&g_ctx, "l0_m4_09_old_grant_not_revived_by_rebind",
                     !(err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE),
                     "err=%s state=%u reason=%s detail=%s", lvmps_err_name(err), mc.state,
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = g_fx.mode->cell_mode(g_fx.mode->ctx, &uc9, &mc, &diag);
            m4_check(&g_ctx, "l0_m4_09_old_cell_not_revived_by_rebind",
                     err != LV_OK, "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state,
                     m4_diag_detail(&diag));
            {
                lv_cell_id uz;
                c0 = child_count(rp3);
                memset(&uz, 0, sizeof(uz));
                memset(&diag, 0, sizeof(diag));
                err = m4_fx_make_unrestricted(&g_fx, rp3, 100u, 4u, &kd,
                                              gplug.record_generation, &uz, &diag);
                m4_check(&g_ctx, "l0_m4_09_old_grant_not_usable_after_rebind",
                         err != LV_OK && cell_is_zero(&uz) && child_count(rp3) == c0,
                         "err=%s reason=%s detail=%s children=%u->%u", lvmps_err_name(err),
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag), c0, child_count(rp3));
            }
            /* explicit re-grant under the new binding: works again */
            memset(&ms, 0, sizeof(ms));
            ms.key = kd;
            ms.authority = LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN;
            ms.grantor_hash = pnew.v1.provider_id_hash;
            ms.authority_binding_hash = abnew.content_hash;
            ms.proof = proof;
            ms.proof_len = sizeof(proof);
            ms.parent_grant_generation = 0u;
            err = issue_mode(&ms, &gnew2, &diag);
            m4_check(&g_ctx, "l0_m4_09_explicit_regrant_under_new_binding_ok",
                     err == LV_OK && gnew2.record_generation > gplug.record_generation,
                     "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                     (unsigned long long)gnew2.record_generation, m4_diag_detail(&diag));
            if (err == LV_OK) {
                memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
                err = check_mode(&kd, &tnow, &mc, &diag);
                m4_check(&g_ctx, "l0_m4_09_regrant_check_active",
                         err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE,
                         "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state, m4_diag_detail(&diag));
                err = m4_fx_make_unrestricted(&g_fx, rp3, 100u, 4u, &kd,
                                              gnew2.record_generation, &uc10, &diag);
                m4_check(&g_ctx, "l0_m4_09_regrant_creates_new_cell", err == LV_OK,
                         "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
                memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
                err = g_fx.mode->cell_mode(g_fx.mode->ctx, &uc10, &mc, &diag);
                m4_check(&g_ctx, "l0_m4_09_new_cell_mode_active",
                         err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE,
                         "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state, m4_diag_detail(&diag));
            }
            (void)gx; (void)palt;
        }
    }

    /* ---- F. expiry boundary / boot-generation / non-expiring recovery ---- */
    {
        lv_cell_id r6, rp6, u6;
        lv_binding_key kd6;
        lv_binding_record out6;
        lv_mono_time t;
        err = m4_fx_make_root(&g_fx, 1000u, 8u, &r6, &diag);
        if (err == LV_OK) err = m4_fx_make_cell(&g_fx, r6, 100u, 4u, &rp6, &diag);
        kd6 = m4_key_domain(M4_FX_REALM, r6.instance);
        /* time-bound grant: expires at now + 1h, boot_generation = current */
        memset(&ms, 0, sizeof(ms));
        ms.key = kd6;
        ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
        ms.grantor_cell = r6;
        ms.expires_ns = now.ns + 300000000ull; /* +300ms: become expired at service clock */
        ms.boot_generation = now.boot_generation;
        err = issue_mode(&ms, &out6, &diag);
        m4_check(&g_ctx, "time_bound_grant_issued", err == LV_OK && out6.expires_at_ns == ms.expires_ns,
                 "err=%s exp=%llu detail=%s", lvmps_err_name(err),
                 (unsigned long long)out6.expires_at_ns, m4_diag_detail(&diag));
        if (err == LV_OK) {
            t = now;
            t.ns = out6.expires_at_ns - 1u;
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = check_mode(&kd6, &t, &mc, &diag);
            m4_check(&g_ctx, "grant_check_before_expiry_active",
                     err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE,
                     "err=%s state=%u detail=%s", lvmps_err_name(err), mc.state, m4_diag_detail(&diag));
            t.ns = out6.expires_at_ns;
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = check_mode(&kd6, &t, &mc, &diag);
            m4_check(&g_ctx, "grant_check_at_expiry_boundary_expired",
                     err == LV_E_LEASE_EXPIRED && diag.reason == LV_REASON_LEASE_EXPIRED
                     && diag.detail != NULL && strcmp(diag.detail, "mode.grant_expired") == 0,
                     "err=%s state=%u reason=%s detail=%s", lvmps_err_name(err), mc.state,
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            /* boot generation mismatch -> expired */
            t = now;
            t.boot_generation = now.boot_generation + 1u;
            memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
            err = check_mode(&kd6, &t, &mc, &diag);
            m4_check(&g_ctx, "time_bound_grant_cross_boot_generation_expired",
                     err == LV_E_LEASE_EXPIRED && diag.detail != NULL
                     && strcmp(diag.detail, "mode.grant_expired") == 0,
                     "err=%s reason=%s detail=%s", lvmps_err_name(err),
                     lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            /* cell_add with a grant expired at the service clock refused, zero cell */
            {
                struct timespec ts;
                lv_cell_id uc;
                uint32_t c0 = child_count(rp6);
                ts.tv_sec = 0; ts.tv_nsec = 400000000L; /* 400ms > 300ms expiry */
                (void)nanosleep(&ts, NULL);
                memset(&uc, 0, sizeof(uc));
                memset(&diag, 0, sizeof(diag));
                lv_err ce = m4_fx_make_unrestricted(&g_fx, rp6, 100u, 4u, &kd6,
                                                    out6.record_generation, &uc, &diag);
                m4_check(&g_ctx, "cell_add_with_expired_grant_refused",
                         ce == LV_E_LEASE_EXPIRED && diag.reason == LV_REASON_LEASE_EXPIRED
                         && diag.detail != NULL && strcmp(diag.detail, "mode.grant_expired") == 0
                         && cell_is_zero(&uc) && child_count(rp6) == c0,
                         "err=%s reason=%s detail=%s children=%u->%u", lvmps_err_name(ce),
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag), c0, child_count(rp6));
            }
        }
        /* non-expiring grant: same mode survives a different boot generation */
        {
            memset(&ms, 0, sizeof(ms));
            ms.key = kd6;
            ms.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
            ms.grantor_hash = M4_DOMAIN_OWNER_HASH;
            ms.grantor_cell = r6;
            ms.expires_ns = 0u;
            ms.boot_generation = 0u;
            err = issue_mode(&ms, &out6, &diag);
            m4_check(&g_ctx, "non_expiring_grant_issued_new_generation", err == LV_OK,
                     "err=%s gen=%llu detail=%s", lvmps_err_name(err),
                     (unsigned long long)out6.record_generation, m4_diag_detail(&diag));
            if (err == LV_OK) {
                lv_mono_time t2;
                t2.ns = 12345u;
                t2.boot_generation = now.boot_generation + 7u;
                memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
                err = check_mode(&kd6, &t2, &mc, &diag);
                m4_check(&g_ctx, "non_expiring_grant_restores_same_mode_across_boot",
                         err == LV_OK && mc.state == LV_BINDING_STATE_ACTIVE
                         && mc.mode == LV_MODE_UNRESTRICTED,
                         "err=%s state=%u mode=%u detail=%s", lvmps_err_name(err), mc.state,
                         mc.mode, m4_diag_detail(&diag));
                err = m4_fx_make_unrestricted(&g_fx, rp6, 100u, 4u, &kd6,
                                              out6.record_generation, &u6, &diag);
                m4_check(&g_ctx, "unrestricted_cell_from_non_expiring_grant", err == LV_OK,
                         "err=%s detail=%s", lvmps_err_name(err), m4_diag_detail(&diag));
            }
        }
    }

    /* ---- G. revocation: fail closed for new grants/cells; mode tag not rewritten ---- */
    {
        lv_binding_record rev;
        lv_binding_revoke_spec rs;
        lv_cell_id uc;
        uint32_t c0;
        m4_mode_grant_spec ms2;
        lv_cell_id r7, rp7;
        lv_binding_key kd7;
        err = m4_fx_make_root(&g_fx, 1000u, 8u, &r7, &diag);
        if (err == LV_OK) err = m4_fx_make_cell(&g_fx, r7, 100u, 4u, &rp7, &diag);
        kd7 = m4_key_domain(M4_FX_REALM, r7.instance);
        memset(&ms2, 0, sizeof(ms2));
        ms2.key = kd7;
        ms2.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
        ms2.grantor_hash = M4_DOMAIN_OWNER_HASH;
        ms2.grantor_cell = r7;
        err = issue_mode(&ms2, &rev, &diag);
        m4_check(&g_ctx, "revocation_target_grant_issued", err == LV_OK, "err=%s detail=%s",
                 lvmps_err_name(err), m4_diag_detail(&diag));
        if (err == LV_OK) {
            err = m4_fx_make_unrestricted(&g_fx, rp7, 100u, 4u, &kd7, rev.record_generation, &uc, &diag);
            m4_check(&g_ctx, "revocation_target_cell_created", err == LV_OK, "err=%s detail=%s",
                     lvmps_err_name(err), m4_diag_detail(&diag));
            memset(&rs, 0, sizeof(rs));
            rs.struct_size = (uint32_t)sizeof(rs);
            rs.revoker_cell = r7;
            rs.revoker_id_hash = M4_DOMAIN_OWNER_HASH;
            rs.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
            rs.reason = LV_REASON_AUTH_DENIED;
            err = g_fx.mode->grant_revoke(g_fx.mode->ctx, &kd7, rev.record_generation, &rs, &diag);
            m4_check(&g_ctx, "grant_revoke_authorized_ok", err == LV_OK, "err=%s detail=%s",
                     lvmps_err_name(err), m4_diag_detail(&diag));
            /* cell mode tag is not rewritten by revocation */
            if (!cell_is_zero(&uc)) check_unrestricted_cell(uc, LV_MODE_UNRESTRICTED);
            /* grant_get reports revoked */
            {
                lv_binding_record g;
                memset(&g, 0, sizeof(g));
                err = g_fx.mode->grant_get(g_fx.mode->ctx, &kd7, &g, &diag);
                m4_check(&g_ctx, "grant_get_reports_revoked",
                         err == LV_E_OUT_OF_SCOPE && diag.detail != NULL
                         && strcmp(diag.detail, "binding.revoked") == 0,
                         "err=%s reason=%s detail=%s", lvmps_err_name(err),
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            }
            /* grant_check / cell_mode fail closed */
            {
                memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
                err = check_mode(&kd7, &now, &mc, &diag);
                m4_check(&g_ctx, "grant_check_revoked_fail_closed",
                         err != LV_OK && (diag.detail != NULL
                         && strcmp(diag.detail, "mode.grant_revoked") == 0),
                         "err=%s state=%u reason=%s detail=%s", lvmps_err_name(err), mc.state,
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
                memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
                err = g_fx.mode->cell_mode(g_fx.mode->ctx, &uc, &mc, &diag);
                m4_check(&g_ctx, "cell_mode_revoked_fail_closed",
                         err != LV_OK, "err=%s state=%u reason=%s detail=%s", lvmps_err_name(err),
                         mc.state, lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
            }
            /* new cell_add with revoked grant refused, zero cell */
            {
                lv_cell_id uc2;
                c0 = child_count(r7);
                memset(&uc2, 0, sizeof(uc2));
                err = m4_fx_make_unrestricted(&g_fx, rp7, 100u, 4u, &kd7, rev.record_generation, &uc2, &diag);
                m4_check(&g_ctx, "cell_add_with_revoked_grant_refused",
                         err != LV_OK && cell_is_zero(&uc2) && child_count(r7) == c0,
                         "err=%s reason=%s detail=%s children=%u->%u", lvmps_err_name(err),
                         lvmps_reason_name(diag.reason), m4_diag_detail(&diag), c0, child_count(r7));
            }
        }
    }

    /* ---- H. unknown cell; stats increments ---- */
    {
        lv_cell_id fake = {M4_FX_REALM, UINT64_C(0xDEAD), 1u};
        memset(&mc, 0, sizeof(mc)); mc.struct_size = (uint32_t)sizeof(mc);
        err = g_fx.mode->cell_mode(g_fx.mode->ctx, &fake, &mc, &diag);
        m4_check(&g_ctx, "cell_mode_unknown_cell_rejected",
                 err == LV_E_STALE_HANDLE && diag.reason == LV_REASON_HANDLE_STALE
                 && diag.detail != NULL && strcmp(diag.detail, "mode.cell_unknown") == 0,
                 "err=%s reason=%s detail=%s", lvmps_err_name(err),
                 lvmps_reason_name(diag.reason), m4_diag_detail(&diag));
        memset(&st1, 0, sizeof(st1));
        st1.struct_size = (uint32_t)sizeof(st1);
        err = g_fx.mode->stats(g_fx.mode->ctx, &st1, &diag);
        m4_check(&g_ctx, "mode_stats_increments",
                 err == LV_OK && st1.grants_issued > st0.grants_issued
                 && st1.cells_created_unrestricted > st0.cells_created_unrestricted
                 && st1.self_grants_denied > st0.self_grants_denied
                 && st1.plugin_declares_denied > st0.plugin_declares_denied
                 && st1.grants_revoked > st0.grants_revoked
                 && st1.checks > st0.checks,
                 "err=%s issued=%llu->%llu cells=%llu->%llu self=%llu->%llu plug=%llu->%llu rev=%llu->%llu checks=%llu->%llu",
                 lvmps_err_name(err),
                 (unsigned long long)st0.grants_issued, (unsigned long long)st1.grants_issued,
                 (unsigned long long)st0.cells_created_unrestricted, (unsigned long long)st1.cells_created_unrestricted,
                 (unsigned long long)st0.self_grants_denied, (unsigned long long)st1.self_grants_denied,
                 (unsigned long long)st0.plugin_declares_denied, (unsigned long long)st1.plugin_declares_denied,
                 (unsigned long long)st0.grants_revoked, (unsigned long long)st1.grants_revoked,
                 (unsigned long long)st0.checks, (unsigned long long)st1.checks);
    }

    ok = 0;
    (void)ok; (void)dummy;
    return m4_finish(&g_ctx);
}