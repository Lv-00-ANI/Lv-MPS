/* M3-P01 protocol definitions / canonical hashes / compatibility / implementation
 * declarations / module groups (EU1; MPS-04/25/26). Independent public-ABI
 * probe. Oracle: O1, D13 5.1-5.3, frozen public headers. No implementation
 * expected table.
 */
#include "m3_build.h"
#include "m3_proto_model.h"

#include <stdio.h>
#include <string.h>

static m3_fixture g_fx;
static m3_services g_svc;
static lv_cell_id g_ctrl;
static lv_cell_id g_sys;
static lv_cell_id g_actor;

static int rej(lv_err err, lv_reason rs, lv_err e, lv_reason r) {
    return err == e && (r == LV_REASON_NONE || rs == r);
}

static int tok(const lv_diag *d, const char *t) {
    return d->detail != NULL && strncmp(d->detail, t, strlen(t)) == 0;
}

static lv_protocol_governance gv(void) {
    lv_protocol_governance g;
    lv_op_id op;
    m3_op(&g_fx, &op);
    m3_gov_init(&g, M3_FX_REALM, op, g_actor, 1u, g_ctrl, 1u);
    return g;
}

static lv_protocol_definition mk_two(uint32_t flags, const char *timing,
                                     int cap_reverse) {
    static lv_protocol_method m[2];
    static lv_protocol_capability c[2];
    static lv_protocol_semantics s;
    lv_protocol_definition d;
    m[0] = m3_method("a", "a(x)->x", 0u, LV_PROTOCOL_EFFECT_NONE);
    m[1] = m3_method("b", "b(x)->x", flags, LV_PROTOCOL_EFFECT_STATE);
    c[0] = m3_cap("alpha");
    c[1] = m3_cap("beta");
    m3_sem_default(&s);
    if (timing != NULL) s.timing = timing;
    if (cap_reverse) {
        lv_protocol_method tm = m[0];
        lv_protocol_capability tc = c[0];
        m[0] = m[1];
        m[1] = tm;
        c[0] = c[1];
        c[1] = tc;
    }
    m3_def_init(&d, "m3v.two", 1u, LV_PROTOCOL_HANDOVER_STATELESS,
                m, 2u, c, 2u, &s);
    return d;
}

int main(void) {
    m3_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    m3_init(&ctx, "M3-P01", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    lvmps_diag_clear(&diag);

    err = m3_fx_start(&g_fx, m3_plugin_dir(), &diag);
    m3_check(&ctx, "boot_initial_group_committed", err == LV_OK,
             "start err=%u (%s) %s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    err = m3_svc_load(&g_fx, &g_svc, &diag);
    m3_check(&ctx, "m3_kernel_plugins_loaded_and_ops_resolved", err == LV_OK,
             "load err=%u (%s) %s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    if (err != LV_OK) {
        m3_blocked(&ctx, "m3_services_available",
                   "M3 kernel plugins/ops not available: %s",
                   diag.detail ? diag.detail : "unknown");
        return m3_finish(&ctx);
    }
    err = m3_svc_cfg_protocol(&g_svc, &diag);
    m3_check(&ctx, "protocol_system_configured", err == LV_OK,
             "cfg err=%u (%s) %s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    /* cells */
    err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_ctrl);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_sys);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_actor);
    m3_check(&ctx, "probe_cells_created", err == LV_OK, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    /* ---- domain initial root ---- */
    {
        lv_protocol_domain_spec ds;
        lv_protocol_domain_record dr;
        memset(&ds, 0, sizeof(ds));
        ds.struct_size = (uint32_t)sizeof(ds);
        ds.flags = LV_PROTOCOL_DOMAIN_INITIAL_ROOT;
        ds.realm = M3_FX_REALM;
        ds.domain_name = "m3v.protocol.domain";
        ds.system_cell = g_sys;
        ds.controller = g_ctrl;
        ds.control_gen = 1u;
        ds.evidence = m3_evidence();
        memset(&dr, 0, sizeof(dr));
        err = g_svc.proto->register_domain(g_svc.proto->ctx, &ds, &dr, &diag);
        rs = diag.reason;
        m3_check(&ctx, "domain_initial_root_registered",
                 err == LV_OK && dr.realm == M3_FX_REALM &&
                 dr.controller.instance == g_ctrl.instance &&
                 dr.control_gen == 1u,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
                 (int)rs, diag.detail ? diag.detail : "");
        if (err != LV_OK) return m3_finish(&ctx);
        /* duplicate / second INITIAL_ROOT for same realm must be rejected */
        memset(&dr, 0, sizeof(dr));
        err = g_svc.proto->register_domain(g_svc.proto->ctx, &ds, &dr, &diag);
        rs = diag.reason;
        m3_check(&ctx, "domain_duplicate_registration_rejected",
                 err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
    }

    /* ---- A. worked example vector (protocol.h pinned) ---- */
    {
        static lv_protocol_method wm[1];
        static lv_protocol_capability wc[1];
        static const lv_protocol_semantics wsem = {
            "demo realm", "bytes in; bytes out",
            "caller authorized; success means returned",
            "idempotent by op id", "none", "borrow during call",
            "content equality; re-resolve on failure"};
        lv_protocol_definition wd;
        lv_protocol_record rec, rec2;
        lv_protocol_governance gov = gv();
        uint64_t iface, cont;
        wm[0] = m3_method("echo", "echo(bytes)->bytes", 0u, LV_PROTOCOL_EFFECT_NONE);
        wc[0] = m3_cap("notify");
        m3_def_init(&wd, "demo.echo", 1u, LV_PROTOCOL_HANDOVER_STATELESS,
                    wm, 1u, wc, 1u, &wsem);
        wd.major = 1u;
        wd.minor = 0u;
        iface = m3_pm_interface_hash(&wd);
        cont = m3_pm_content_hash(&wd);
        m3_check(&ctx, "vector_name_hash_and_model_constants",
                 m3_fnv1a64("notify", 6u) == 0xa8c0303dbbba6c3cull &&
                 iface == 0xf8981fd328e72666ull && cont == 0xcb94d434eaa05c25ull,
                 "name_hash=%llx iface=%llx content=%llx",
                 (unsigned long long)m3_fnv1a64("notify", 6u),
                 (unsigned long long)iface, (unsigned long long)cont);
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->register_definition(g_svc.proto->ctx, &wd, &gov, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "worked_example_registered_hashes_match_independent_model",
                 err == LV_OK && rec.content_hash == cont && rec.interface_hash == iface,
                 "err=%u (%s) reason=%d hash=%llx iface=%llx detail=%s", err,
                 lvmps_err_name(err), (int)rs,
                 (unsigned long long)rec.content_hash,
                 (unsigned long long)rec.interface_hash,
                 diag.detail ? diag.detail : "");
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->get_definition(g_svc.proto->ctx, "demo.echo", 1u, &rec2, &diag);
        m3_check(&ctx, "get_definition_by_id_version_returns_record",
                 err == LV_OK && rec2.content_hash == cont &&
                 rec2.protocol_id != NULL && strcmp(rec2.protocol_id, "demo.echo") == 0 &&
                 rec2.method_count == 1u && rec2.capability_count == 1u,
                 "err=%u hash=%llx", err, (unsigned long long)rec2.content_hash);
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->get_definition_by_hash(g_svc.proto->ctx, cont, &rec2, &diag);
        m3_check(&ctx, "get_definition_by_hash_returns_record",
                 err == LV_OK && rec2.content_hash == cont, "err=%u", err);
        /* repeat same content idempotent */
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->register_definition(g_svc.proto->ctx, &wd, &gov, &rec2, &diag);
        m3_check(&ctx, "same_definition_reregistration_idempotent",
                 err == LV_OK && rec2.content_hash == cont,
                 "err=%u hash=%llx", err, (unsigned long long)rec2.content_hash);
    }

    /* ---- B. independent vector, permutation, conflict, malformed ---- */
    {
        lv_protocol_definition d = mk_two(0u, NULL, 0);
        lv_protocol_definition drv = mk_two(0u, NULL, 1);
        lv_protocol_record rec, rec2;
        lv_protocol_governance gov = gv();
        uint64_t cont = m3_pm_content_hash(&d);
        uint64_t iface = m3_pm_interface_hash(&d);
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->register_definition(g_svc.proto->ctx, &d, &gov, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "independent_two_method_vector_hash_matches",
                 err == LV_OK && rec.content_hash == cont && rec.interface_hash == iface &&
                 rec.content_hash != 0u && rec.content_hash != 0xcb94d434eaa05c25ull,
                 "err=%u (%s) reason=%d hash=%llx want=%llx iface=%llx want=%llx detail=%s",
                 err, lvmps_err_name(err), (int)rs,
                 (unsigned long long)rec.content_hash, (unsigned long long)cont,
                 (unsigned long long)rec.interface_hash, (unsigned long long)iface,
                 diag.detail ? diag.detail : "");
        /* reversed input order => same canonical content => idempotent */
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->register_definition(g_svc.proto->ctx, &drv, &gov, &rec2, &diag);
        m3_check(&ctx, "method_and_capability_permutation_same_hash_idempotent",
                 err == LV_OK && rec2.content_hash == cont && rec2.interface_hash == iface,
                 "err=%u hash=%llx want=%llx", err,
                 (unsigned long long)rec2.content_hash, (unsigned long long)cont);

        /* same key different content => protocol.duplicate; old retained */
        lv_protocol_definition dconf = mk_two(0u, "different timing text", 0);
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->register_definition(g_svc.proto->ctx, &dconf, &gov, &rec2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "same_key_different_content_conflict_rejected",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH) &&
                 tok(&diag, "protocol.duplicate"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->get_definition(g_svc.proto->ctx, "m3v.two", 1u, &rec2, &diag);
        m3_check(&ctx, "conflict_left_old_definition_unchanged",
                 err == LV_OK && rec2.content_hash == cont, "err=%u hash=%llx",
                 err, (unsigned long long)rec2.content_hash);

        /* new version with changed flags => new content hash, old version kept */
        lv_protocol_definition d2 = mk_two(LV_PROTOCOL_METHOD_MUTATING, NULL, 0);
        d2.protocol_version = 2u;
        d2.major = 2u;
        d2.minor = 0u;
        uint64_t cont2 = m3_pm_content_hash(&d2);
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->register_definition(g_svc.proto->ctx, &d2, &gov, &rec2, &diag);
        m3_check(&ctx, "new_version_different_content_new_hash_and_both_retained",
                 err == LV_OK && rec2.content_hash == cont2 && cont2 != cont,
                 "err=%u hash=%llx want=%llx old=%llx", err,
                 (unsigned long long)rec2.content_hash, (unsigned long long)cont2,
                 (unsigned long long)cont);
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->get_definition(g_svc.proto->ctx, "m3v.two", 1u, &rec2, &diag);
        m3_check(&ctx, "old_version_retained_after_new_version",
                 err == LV_OK && rec2.content_hash == cont, "err=%u", err);

        /* malformed: no methods */
        {
            lv_protocol_definition bad = mk_two(0u, NULL, 0);
            lv_protocol_semantics s;
            m3_sem_default(&s);
            bad.method_count = 0u;
            bad.methods = NULL;
            bad.protocol_id = "m3v.nomethods";
            memset(&rec2, 0, sizeof(rec2));
            err = g_svc.proto->register_definition(g_svc.proto->ctx, &bad, &gov, &rec2, &diag);
            rs = diag.reason;
            m3_check(&ctx, "definition_without_methods_rejected",
                     rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH) &&
                     tok(&diag, "protocol.definition"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* malformed: empty semantic clause */
        {
            lv_protocol_definition bad = mk_two(0u, NULL, 0);
            bad.protocol_id = "m3v.badsem";
            bad.semantics.timing = "";
            memset(&rec2, 0, sizeof(rec2));
            err = g_svc.proto->register_definition(g_svc.proto->ctx, &bad, &gov, &rec2, &diag);
            rs = diag.reason;
            m3_check(&ctx, "definition_with_empty_semantic_clause_rejected",
                     rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH) &&
                     tok(&diag, "protocol.definition"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* malformed: capability hash wrong */
        {
            lv_protocol_definition bad = mk_two(0u, NULL, 0);
            lv_protocol_capability bc[1];
            bad.protocol_id = "m3v.badcap";
            bc[0] = m3_cap("notify");
            bc[0].name_hash = 1u;
            bad.capabilities = bc;
            bad.capability_count = 1u;
            memset(&rec2, 0, sizeof(rec2));
            err = g_svc.proto->register_definition(g_svc.proto->ctx, &bad, &gov, &rec2, &diag);
            rs = diag.reason;
            m3_check(&ctx, "definition_with_bad_capability_hash_rejected",
                     rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH) &&
                     tok(&diag, "protocol.definition"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* unsupported definition format */
        {
            lv_protocol_definition bad = mk_two(0u, NULL, 0);
            bad.protocol_id = "m3v.badfmt";
            bad.definition_format = 99u;
            memset(&rec2, 0, sizeof(rec2));
            err = g_svc.proto->register_definition(g_svc.proto->ctx, &bad, &gov, &rec2, &diag);
            rs = diag.reason;
            m3_check(&ctx, "definition_with_unsupported_format_rejected",
                     rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH) &&
                     tok(&diag, "protocol.version"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* bad args: NULL def */
        err = g_svc.proto->register_definition(g_svc.proto->ctx, NULL, &gov, &rec2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "definition_null_args_rejected_internal",
                 rej(err, rs, LV_E_INTERNAL, LV_REASON_INTERNAL) &&
                 tok(&diag, "protocol.args"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* unknown lookups */
        err = g_svc.proto->get_definition(g_svc.proto->ctx, "m3v.missing", 1u, &rec2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "unknown_definition_lookup_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
                 tok(&diag, "protocol.unknown"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        err = g_svc.proto->get_definition_by_hash(g_svc.proto->ctx, 0x123456789abcdefull,
                                                  &rec2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "unknown_definition_hash_lookup_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
                 tok(&diag, "protocol.unknown"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }

    /* ---- C. compare_definitions truth table ---- */
    {
        lv_protocol_record rc, rp;
        lv_protocol_compat cmp;
        lv_protocol_governance gov = gv();
        /* definitions for compare */
        lv_protocol_method m0[1], m_extra[2], m_other[1];
        lv_protocol_capability c_base[1], c_added[2], c_none[1];
        lv_protocol_semantics s_alt;
        lv_protocol_definition defs[8];
        lv_protocol_record recs[8];
        uint64_t h[8];
        int i;
        m3_sem_default(&s_alt);
        s_alt.timing = "a different timing clause";
        m0[0] = m3_method("echo", "echo(bytes)->bytes", 0u, LV_PROTOCOL_EFFECT_NONE);
        m_extra[0] = m0[0];
        m_extra[1] = m3_method("extra", "extra(bytes)->bytes", 0u, LV_PROTOCOL_EFFECT_NONE);
        m_other[0] = m3_method("other", "other(bytes)->bytes", 0u, LV_PROTOCOL_EFFECT_NONE);
        c_base[0] = m3_cap("notify");
        c_added[0] = c_base[0];
        c_added[1] = m3_cap("extra_cap");
        c_none[0] = m3_cap("zzz");
        memset(defs, 0, sizeof(defs));
        m3_def_init(&defs[0], "m3v.cmp", 1u, LV_PROTOCOL_HANDOVER_STATELESS, m0, 1u, c_base, 1u, NULL); /* base */
        m3_def_init(&defs[1], "m3v.cmp", 2u, LV_PROTOCOL_HANDOVER_STATELESS, m0, 1u, c_base, 1u, NULL); /* SAME */
        m3_def_init(&defs[2], "m3v.cmp", 3u, LV_PROTOCOL_HANDOVER_STATELESS, m0, 1u, c_added, 2u, NULL); /* cap added */
        m3_def_init(&defs[3], "m3v.cmp", 4u, LV_PROTOCOL_HANDOVER_STATELESS, m_extra, 2u, c_base, 1u, NULL); /* superset */
        m3_def_init(&defs[4], "m3v.cmp", 5u, LV_PROTOCOL_HANDOVER_STATELESS, m_other, 1u, c_base, 1u, NULL); /* surface bad */
        m3_def_init(&defs[5], "m3v.cmp", 6u, LV_PROTOCOL_HANDOVER_STATELESS, m0, 1u, c_none, 1u, NULL); /* cap bad */
        m3_def_init(&defs[6], "m3v.cmp", 7u, LV_PROTOCOL_HANDOVER_STATELESS, m0, 1u, c_base, 1u, &s_alt); /* semantics */
        m3_def_init(&defs[7], "m3v.cmp", 8u, LV_PROTOCOL_HANDOVER_SERIALIZABLE, m0, 1u, c_base, 1u, NULL); /* serial */
        for (i = 0; i < 8; i++) {
            memset(&recs[i], 0, sizeof(recs[i]));
            err = g_svc.proto->register_definition(g_svc.proto->ctx, &defs[i], &gov,
                                                   &recs[i], &diag);
            h[i] = recs[i].content_hash;
            if (err != LV_OK) break;
        }
        m3_check(&ctx, "compare_fixture_definitions_registered", err == LV_OK,
                 "i=%d err=%u", i, err);
        if (err == LV_OK) {
            uint32_t purpose;
            for (purpose = 0; purpose < 2; purpose++) {
                uint32_t pf = purpose == 0 ? LV_PROTOCOL_COMPARE_REQUIREMENT
                                           : LV_PROTOCOL_COMPARE_HANDOVER;
                /* SAME */
                memset(&cmp, 0, sizeof(cmp));
                err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[0], h[1], pf, &cmp, &diag);
                m3_check(&ctx, purpose == 0 ? "compare_same_requirement_legal"
                                            : "compare_same_handover_legal",
                         err == LV_OK && cmp.verdict == LV_TRI_LEGAL &&
                         cmp.kind == LV_PROTOCOL_COMPAT_SAME && cmp.reclassify_required == 0u,
                         "err=%u verdict=%d kind=%u", err, (int)cmp.verdict, cmp.kind);
                /* CAPABILITY_ADDED */
                memset(&cmp, 0, sizeof(cmp));
                err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[0], h[2], pf, &cmp, &diag);
                m3_check(&ctx, purpose == 0 ? "compare_capability_added_requirement_legal"
                                            : "compare_capability_added_handover_legal",
                         err == LV_OK && cmp.verdict == LV_TRI_LEGAL &&
                         cmp.kind == LV_PROTOCOL_COMPAT_CAPABILITY_ADDED,
                         "err=%u verdict=%d kind=%u", err, (int)cmp.verdict, cmp.kind);
                /* PROVIDER_SUPERSET */
                memset(&cmp, 0, sizeof(cmp));
                err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[0], h[3], pf, &cmp, &diag);
                if (purpose == 0) {
                    m3_check(&ctx, "compare_provider_superset_requirement_legal_reclassify",
                             err == LV_OK && cmp.verdict == LV_TRI_LEGAL &&
                             cmp.kind == LV_PROTOCOL_COMPAT_PROVIDER_SUPERSET &&
                             cmp.reclassify_required == 1u,
                             "err=%u verdict=%d kind=%u reclass=%u", err,
                             (int)cmp.verdict, cmp.kind, cmp.reclassify_required);
                } else {
                    m3_check(&ctx, "compare_provider_superset_handover_problem",
                             err == LV_OK && cmp.verdict == LV_TRI_PROBLEM &&
                             cmp.kind == LV_PROTOCOL_COMPAT_INCOMPATIBLE_SURFACE,
                             "err=%u verdict=%d kind=%u", err, (int)cmp.verdict, cmp.kind);
                }
                /* INCOMPATIBLE_SURFACE */
                memset(&cmp, 0, sizeof(cmp));
                err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[0], h[4], pf, &cmp, &diag);
                m3_check(&ctx, purpose == 0 ? "compare_missing_method_requirement_problem"
                                            : "compare_missing_method_handover_problem",
                         err == LV_OK && cmp.verdict == LV_TRI_PROBLEM &&
                         cmp.kind == LV_PROTOCOL_COMPAT_INCOMPATIBLE_SURFACE,
                         "err=%u verdict=%d kind=%u", err, (int)cmp.verdict, cmp.kind);
                /* INCOMPATIBLE_CAPABILITY */
                memset(&cmp, 0, sizeof(cmp));
                err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[0], h[5], pf, &cmp, &diag);
                m3_check(&ctx, purpose == 0 ? "compare_missing_capability_requirement_problem"
                                            : "compare_missing_capability_handover_problem",
                         err == LV_OK && cmp.verdict == LV_TRI_PROBLEM &&
                         cmp.kind == LV_PROTOCOL_COMPAT_INCOMPATIBLE_CAPABILITY,
                         "err=%u verdict=%d kind=%u", err, (int)cmp.verdict, cmp.kind);
                /* SEMANTICS_CHANGED => UNDECIDABLE */
                memset(&cmp, 0, sizeof(cmp));
                err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[0], h[6], pf, &cmp, &diag);
                m3_check(&ctx, purpose == 0 ? "compare_semantics_changed_requirement_undecidable"
                                            : "compare_semantics_changed_handover_undecidable",
                         err == LV_OK && cmp.verdict == LV_TRI_UNDECIDABLE &&
                         cmp.kind == LV_PROTOCOL_COMPAT_SEMANTICS_CHANGED,
                         "err=%u verdict=%d kind=%u", err, (int)cmp.verdict, cmp.kind);
            }
            /* handover class downgrade SERIALIZABLE -> STATELESS? use SERIALIZABLE(7) consumer vs base STATELESS(0) provider => weakened => PROBLEM */
            memset(&cmp, 0, sizeof(cmp));
            err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[7], h[0],
                                                   LV_PROTOCOL_COMPARE_HANDOVER, &cmp, &diag);
            m3_check(&ctx, "compare_handover_class_downgrade_problem",
                     err == LV_OK && cmp.verdict == LV_TRI_PROBLEM &&
                     cmp.kind == LV_PROTOCOL_COMPAT_INCOMPATIBLE_HANDOVER,
                     "err=%u verdict=%d kind=%u", err, (int)cmp.verdict, cmp.kind);
            /* reverse upgrade STATELESS -> SERIALIZABLE legal */
            memset(&cmp, 0, sizeof(cmp));
            err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[0], h[7],
                                                   LV_PROTOCOL_COMPARE_HANDOVER, &cmp, &diag);
            m3_check(&ctx, "compare_handover_class_upgrade_legal",
                     err == LV_OK && cmp.verdict == LV_TRI_LEGAL,
                     "err=%u verdict=%d kind=%u", err, (int)cmp.verdict, cmp.kind);
            /* unknown hash => error */
            memset(&cmp, 0, sizeof(cmp));
            err = g_svc.proto->compare_definitions(g_svc.proto->ctx, h[0], 0xbadbeefull,
                                                   LV_PROTOCOL_COMPARE_REQUIREMENT, &cmp, &diag);
            rs = diag.reason;
            m3_check(&ctx, "compare_unknown_hash_rejected",
                     rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
                     tok(&diag, "protocol.unknown"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        (void)rc; (void)rp;
    }

    /* ---- D. implementation declarations: protocol before implementation ---- */
    {
        lv_cell_id cand1, cand2, cand3, cand4, cand5, cand6;
        lv_protocol_impl_decl decl;
        lv_protocol_impl_record rec, rec2;
        lv_protocol_impl_ref ref;
        lv_protocol_governance gov;
        lv_protocol_definition gdef;
        lv_protocol_record grec;
        lv_protocol_method gm[1];
        lv_protocol_capability gc[2];
        static const char *const caps2[] = {"cap1", "cap2"};
        static const char *const caps1[] = {"cap1"};
        static const char *const capbad[] = {"not_declared"};
        static lv_type_pin pin_mem;
        lv_type_record memrec;
        uint64_t unreg_hash, ghash;
        memset(&memrec, 0, sizeof(memrec));
        memrec.struct_size = (uint32_t)sizeof(memrec);
        err = g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                                  LV_BASE_TYPE_MEMORY, 1u, &memrec, &diag);
        m3_check(&ctx, "base_memory_type_record_available_for_pins", err == LV_OK,
                 "err=%u", err);
        memset(&pin_mem, 0, sizeof(pin_mem));
        pin_mem.struct_size = (uint32_t)sizeof(pin_mem);
        pin_mem.format = LVMPS_TYPE_PIN_FORMAT_V1;
        pin_mem.type_id = memrec.type_id;
        pin_mem.type_version = memrec.type_version;
        pin_mem.content_hash = memrec.content_hash;

        for (int i = 0; i < 6; i++) {
            lv_cell_id *cp = i == 0 ? &cand1 : i == 1 ? &cand2 : i == 2 ? &cand3 :
                             i == 3 ? &cand4 : i == 4 ? &cand5 : &cand6;
            err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 500u, cp);
            if (err != LV_OK) break;
        }
        m3_check(&ctx, "candidate_cells_created", err == LV_OK, "err=%u", err);

        /* unregistered definition => protocol.phase, no record */
        memset(&decl, 0, sizeof(decl));
        decl.struct_size = (uint32_t)sizeof(decl);
        decl.cell = cand1;
        decl.load_id = 0u;
        decl.plugin_id = "m3v.p01.plugin";
        decl.plugin_id_hash = m3_fnv1a64(decl.plugin_id, strlen(decl.plugin_id));
        decl.plugin_version = 1u;
        decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
        ref = m3_impl_ref("m3v.notreg", 1u, 0x1122334455667788ull, 0u, NULL, 0u);
        decl.impl_count = 1u;
        decl.impls = &ref;
        decl.declaration_evidence = m3_evidence();
        gov = gv();
                decl.gov = gv();
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "implementation_before_definition_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) &&
                 tok(&diag, "protocol.phase"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        err = g_svc.proto->get_implementation(g_svc.proto->ctx, cand1, &rec, &diag);
        m3_check(&ctx, "rejected_implementation_leaves_no_record", err != LV_OK,
                 "get err=%u", err);

        /* register group/candidate protocol m3v.grp with caps cap1,cap2 */
        gm[0] = m3_method("op", "op(bytes)->bytes", 0u, LV_PROTOCOL_EFFECT_NONE);
        gc[0] = m3_cap("cap1");
        gc[1] = m3_cap("cap2");
        m3_def_init(&gdef, "m3v.grp", 1u, LV_PROTOCOL_HANDOVER_STATELESS, gm, 1u, gc, 2u, NULL);
        ghash = m3_pm_content_hash(&gdef);
        memset(&grec, 0, sizeof(grec));
        gov = gv();
        err = g_svc.proto->register_definition(g_svc.proto->ctx, &gdef, &gov, &grec, &diag);
        m3_check(&ctx, "group_candidate_protocol_registered",
                 err == LV_OK && grec.content_hash == ghash, "err=%u", err);
        (void)unreg_hash;

        /* valid declaration for cand1 */
        memset(&decl, 0, sizeof(decl));
        decl.struct_size = (uint32_t)sizeof(decl);
        decl.cell = cand1;
        decl.plugin_id = "m3v.p01.plugin";
        decl.plugin_id_hash = m3_fnv1a64(decl.plugin_id, strlen(decl.plugin_id));
        decl.plugin_version = 1u;
        decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
        ref = m3_impl_ref("m3v.grp", 1u, ghash, 0u, caps2, 2u);
        decl.impl_count = 1u;
        decl.impls = &ref;
        decl.type_pin_count = 1u;
        decl.type_pins = &pin_mem;
        decl.declaration_evidence = m3_evidence();
        gov = gv();
                decl.gov = gv();
        memset(&rec, 0, sizeof(rec));
        err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec, &diag);
        rs = diag.reason;
        m3_check(&ctx, "valid_implementation_declaration_registered",
                 err == LV_OK && rec.cell.instance == cand1.instance &&
                 rec.impl_count == 1u && rec.type_pin_count == 1u,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* idempotent repeat */
                decl.gov = gv();
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec2, &diag);
        m3_check(&ctx, "same_implementation_declaration_idempotent", err == LV_OK,
                 "err=%u", err);
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->get_implementation(g_svc.proto->ctx, cand1, &rec2, &diag);
        m3_check(&ctx, "get_implementation_returns_declaration",
                 err == LV_OK && rec2.impl_count == 1u &&
                 rec2.impls != NULL && rec2.impls[0].content_hash == ghash,
                 "err=%u impl_count=%u", err, rec2.impl_count);
        /* conflicting repeat: different plugin version */
        decl.plugin_version = 2u;
                decl.gov = gv();
        memset(&rec2, 0, sizeof(rec2));
        err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec2, &diag);
        rs = diag.reason;
        m3_check(&ctx, "conflicting_implementation_declaration_rejected",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH) &&
                 tok(&diag, "protocol.conflict"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        decl.plugin_version = 1u;
        /* wrong interface_hash non-zero */
        decl.cell = cand2;
        {
            lv_protocol_impl_ref badref = m3_impl_ref("m3v.grp", 1u, ghash, 0xdeadbeefull, caps2, 2u);
            decl.impls = &badref;
                        decl.gov = gv();
            memset(&rec2, 0, sizeof(rec2));
            err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec2, &diag);
            rs = diag.reason;
            m3_check(&ctx, "implementation_with_wrong_interface_hash_rejected",
                     err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
            /* undeclared capability */
            badref = m3_impl_ref("m3v.grp", 1u, ghash, 0u, capbad, 1u);
                        decl.gov = gv();
            memset(&rec2, 0, sizeof(rec2));
            err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec2, &diag);
            rs = diag.reason;
            m3_check(&ctx, "implementation_with_undeclared_capability_rejected",
                     err != LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        }
        /* unknown cell */
        {
            lv_protocol_impl_ref okref = m3_impl_ref("m3v.grp", 1u, ghash, 0u, caps2, 2u);
            lv_cell_id ghost = {M3_FX_REALM, 0xABCDEF01ull, 1u};
            decl.cell = ghost;
            decl.impls = &okref;
                        decl.gov = gv();
            memset(&rec2, 0, sizeof(rec2));
            err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec2, &diag);
            rs = diag.reason;
            m3_check(&ctx, "implementation_unknown_cell_rejected",
                     rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_NONE) &&
                     tok(&diag, "protocol.candidate"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* build more candidates: cand2 (cap1 only => NOT_MEMBER), cand3 (implements forbidden => CONFLICT),
         * cand4 (no declaration => UNDECIDABLE), cand5 (no type pins => NOT_MEMBER). */
        {
            lv_protocol_definition fdef;
            lv_protocol_record frec;
            lv_protocol_impl_ref refs2[2];
            static const char *const caps_forbid[] = {"cap1", "cap2"};
            m3_def_init(&fdef, "m3v.forbidden", 1u, LV_PROTOCOL_HANDOVER_STATELESS,
                        gm, 1u, gc, 2u, NULL);
            gov = gv();
            memset(&frec, 0, sizeof(frec));
            frec.struct_size = (uint32_t)sizeof(frec);
            err = g_svc.proto->register_definition(g_svc.proto->ctx, &fdef, &gov, &frec, &diag);
            m3_check(&ctx, "conflict_protocol_registered", err == LV_OK, "err=%u", err);
            /* cand2: cap1 only */
            memset(&decl, 0, sizeof(decl));
            decl.struct_size = (uint32_t)sizeof(decl);
            decl.cell = cand2;
            decl.plugin_id = "m3v.p01.plugin2";
            decl.plugin_id_hash = m3_fnv1a64(decl.plugin_id, strlen(decl.plugin_id));
            decl.plugin_version = 1u;
            decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
            ref = m3_impl_ref("m3v.grp", 1u, ghash, 0u, caps1, 1u);
            decl.impl_count = 1u;
            decl.impls = &ref;
            decl.type_pin_count = 1u;
            decl.type_pins = &pin_mem;
            decl.declaration_evidence = m3_evidence();
            gov = gv();

            decl.gov = gov;
            err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec, &diag);
            m3_check(&ctx, "cand2_impl_registered_cap1_only", err == LV_OK, "err=%u", err);
            /* cand3: implements grp AND forbidden */
            memset(&decl, 0, sizeof(decl));
            decl.struct_size = (uint32_t)sizeof(decl);
            decl.cell = cand3;
            decl.plugin_id = "m3v.p01.plugin3";
            decl.plugin_id_hash = m3_fnv1a64(decl.plugin_id, strlen(decl.plugin_id));
            decl.plugin_version = 1u;
            decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
            refs2[0] = m3_impl_ref("m3v.grp", 1u, ghash, 0u, caps2, 2u);
            refs2[1] = m3_impl_ref("m3v.forbidden", 1u, frec.content_hash, 0u, caps_forbid, 2u);
            decl.impl_count = 2u;
            decl.impls = refs2;
            decl.type_pin_count = 1u;
            decl.type_pins = &pin_mem;
            decl.declaration_evidence = m3_evidence();
            gov = gv();

            decl.gov = gov;
            err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec, &diag);
            m3_check(&ctx, "cand3_impl_registered_with_forbidden", err == LV_OK, "err=%u", err);
            /* cand5: grp cap1+cap2 but no type pins */
            memset(&decl, 0, sizeof(decl));
            decl.struct_size = (uint32_t)sizeof(decl);
            decl.cell = cand5;
            decl.plugin_id = "m3v.p01.plugin5";
            decl.plugin_id_hash = m3_fnv1a64(decl.plugin_id, strlen(decl.plugin_id));
            decl.plugin_version = 1u;
            decl.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
            ref = m3_impl_ref("m3v.grp", 1u, ghash, 0u, caps2, 2u);
            decl.impl_count = 1u;
            decl.impls = &ref;
            decl.declaration_evidence = m3_evidence();
            gov = gv();

            decl.gov = gov;
            err = g_svc.proto->register_implementation(g_svc.proto->ctx, &decl, &rec, &diag);
            m3_check(&ctx, "cand5_impl_registered_without_type_pins", err == LV_OK, "err=%u", err);
            (void)cand4; (void)cand6;
        }

        /* ---- E. module group predicate ---- */
        {
            lv_group_protocol_req reqs[2];
            static const char *const reqcaps1[] = {"cap1", "cap2"};
            static const char *const conflicts[] = {"m3v.forbidden"};
            lv_module_group grp;
            lv_module_group_record grprec, grprec2;
            uint64_t ghash_local;
            lv_group_member_eval ev;
            lv_protocol_attestation att;
            size_t cnt = 0, cnt2 = 0;
            lv_group_member_eval rows[16];
            memset(reqs, 0, sizeof(reqs));
            reqs[0].protocol_id = "m3v.grp";
            reqs[0].protocol_version = 1u;
            reqs[0].content_hash = ghash;
            reqs[0].required_capability_count = 2u;
            reqs[0].required_capabilities = reqcaps1;
            memset(&grp, 0, sizeof(grp));
            grp.struct_size = (uint32_t)sizeof(grp);
            grp.group_id = "m3v.group";
            grp.group_version = 1u;
            grp.match_mode = LV_GROUP_MATCH_ALL;
            grp.protocol_count = 1u;
            grp.protocols = reqs;
            grp.required_type_count = 1u;
            grp.required_types = &pin_mem;
            grp.conflict_count = 1u;
            grp.conflict_protocol_ids = conflicts;
            ghash_local = m3_pm_group_hash(&grp);
            memset(&grprec, 0, sizeof(grprec));
            gov = gv();
            err = g_svc.proto->register_group(g_svc.proto->ctx, &grp, &gov, &grprec, &diag);
            rs = diag.reason;
            m3_check(&ctx, "module_group_registered_hash_matches_independent_model",
                     err == LV_OK && grprec.content_hash == ghash_local && ghash_local != 0u,
                     "err=%u (%s) reason=%d hash=%llx want=%llx detail=%s", err,
                     lvmps_err_name(err), (int)rs,
                     (unsigned long long)grprec.content_hash,
                     (unsigned long long)ghash_local, diag.detail ? diag.detail : "");
            if (err != LV_OK) return m3_finish(&ctx);

            memset(&ev, 0, sizeof(ev));
            err = g_svc.proto->evaluate_member(g_svc.proto->ctx, "m3v.group", 1u, cand1, &ev, &diag);
            rs = diag.reason;
            m3_check(&ctx, "group_member_cand1_all_requirements_met",
                     err == LV_OK && ev.state == LV_MEMBER_MEMBER,
                     "err=%u (%s) state=%u reason=%d detail=%s", err, lvmps_err_name(err),
                     ev.state, (int)rs, diag.detail ? diag.detail : "");
            memset(&ev, 0, sizeof(ev));
            err = g_svc.proto->evaluate_member(g_svc.proto->ctx, "m3v.group", 1u, cand2, &ev, &diag);
            m3_check(&ctx, "group_member_cand2_missing_capability_not_member",
                     err == LV_OK && ev.state == LV_MEMBER_NOT_MEMBER,
                     "err=%u state=%u", err, ev.state);
            memset(&ev, 0, sizeof(ev));
            err = g_svc.proto->evaluate_member(g_svc.proto->ctx, "m3v.group", 1u, cand3, &ev, &diag);
            m3_check(&ctx, "group_member_cand3_conflicting_protocol_conflict",
                     err == LV_OK && ev.state == LV_MEMBER_CONFLICT,
                     "err=%u state=%u", err, ev.state);
            memset(&ev, 0, sizeof(ev));
            err = g_svc.proto->evaluate_member(g_svc.proto->ctx, "m3v.group", 1u, cand4, &ev, &diag);
            m3_check(&ctx, "group_member_cand4_no_declaration_not_member",
                     err == LV_OK && ev.state == LV_MEMBER_NOT_MEMBER,
                     "err=%u state=%u", err, ev.state);
            /* UNDECIDABLE: group requires a protocol whose definition is not
             * registered -> material insufficient, not a proven candidate. */
            {
                lv_group_protocol_req ureq[1];
                lv_module_group ugrp;
                lv_module_group_record urec2;
                lv_group_member_eval uev;
                memset(ureq, 0, sizeof(ureq));
                ureq[0].protocol_id = "m3v.ghost";
                ureq[0].protocol_version = 1u;
                ureq[0].content_hash = 0xFEEDC0DEull;
                memset(&ugrp, 0, sizeof(ugrp));
                ugrp.struct_size = (uint32_t)sizeof(ugrp);
                ugrp.group_id = "m3v.group.undecidable";
                ugrp.group_version = 1u;
                ugrp.match_mode = LV_GROUP_MATCH_ALL;
                ugrp.protocol_count = 1u;
                ugrp.protocols = ureq;
                memset(&urec2, 0, sizeof(urec2));
                lv_protocol_governance ugov = gv();
                lv_err uerr = g_svc.proto->register_group(g_svc.proto->ctx, &ugrp, &ugov, &urec2, &diag);
                memset(&uev, 0, sizeof(uev));
                lv_err uerr2 = g_svc.proto->evaluate_member(g_svc.proto->ctx,
                                                            "m3v.group.undecidable", 1u,
                                                            cand1, &uev, &diag);
                m3_check(&ctx, "group_member_unknown_requirement_material_undecidable",
                         uerr == LV_OK && uerr2 == LV_OK && uev.state == LV_MEMBER_UNDECIDABLE,
                         "register=%u eval=%u state=%u", uerr, uerr2, uev.state);
            }
            memset(&ev, 0, sizeof(ev));
            err = g_svc.proto->evaluate_member(g_svc.proto->ctx, "m3v.group", 1u, cand5, &ev, &diag);
            m3_check(&ctx, "group_member_cand5_missing_required_type_pin_not_member",
                     err == LV_OK && ev.state == LV_MEMBER_NOT_MEMBER,
                     "err=%u state=%u", err, ev.state);

            /* unknown group/candidate */
            memset(&ev, 0, sizeof(ev));
            err = g_svc.proto->evaluate_member(g_svc.proto->ctx, "m3v.nogroup", 1u, cand1, &ev, &diag);
            rs = diag.reason;
            m3_check(&ctx, "evaluate_unknown_group_rejected",
                     rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
                     tok(&diag, "protocol.unknown"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");

            /* classify list convention */
            memset(rows, 0, sizeof(rows));
            err = g_svc.proto->classify(g_svc.proto->ctx, "m3v.group", 1u, M3_FX_REALM,
                                        rows, 16u, &cnt, &diag);
            m3_check(&ctx, "classify_returns_member_and_nonmember_rows",
                     err == LV_OK && cnt >= 4u && rows[0].struct_size == (uint32_t)sizeof(rows[0]),
                     "err=%u count=%zu", err, cnt);
            memset(rows, 0, sizeof(rows));
            err = g_svc.proto->classify(g_svc.proto->ctx, "m3v.group", 1u, M3_FX_REALM,
                                        rows, 1u, &cnt2, &diag);
            m3_check(&ctx, "classify_short_buffer_returns_arena_full_with_total",
                     err == LV_E_ARENA_FULL && cnt2 == cnt && cnt > 1u,
                     "err=%u count=%zu total=%zu", err, cnt2, cnt);

            /* remove_group requires attestation when a published instance
             * relates to the group; removal does not destroy definitions,
             * implementations or the instance. */
            lv_cell_id icell;
            lv_protocol_instance_record irec;
            uint32_t old_state = 0;
            uint64_t ginst_id = 0;
            lv_err ierr = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0},
                                       LVMPS_ROLE_PROTOCOL_INSTANCE, 4u, 500u, &icell);
            if (ierr == LV_OK) {
                lv_protocol_instance_spec ispec;
                memset(&ispec, 0, sizeof(ispec));
                ispec.struct_size = (uint32_t)sizeof(ispec);
                ispec.gov = gv();
                ispec.realm = M3_FX_REALM;
                ispec.cell = icell;
                ispec.protocol_id = "m3v.grp";
                ispec.protocol_version = 1u;
                ispec.content_hash = ghash;
                ispec.handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
                memset(&irec, 0, sizeof(irec));
                ierr = g_svc.proto->create_instance(g_svc.proto->ctx, &ispec, &irec, &diag);
                ginst_id = irec.instance_id;
            }
            if (ierr == LV_OK) {
                lv_protocol_governance pgov = gv();
                ierr = g_svc.proto->publish_instance(g_svc.proto->ctx, irec.instance_id,
                                                     &pgov, &irec, &diag);
                old_state = irec.state;
            }
            m3_check(&ctx, "group_related_instance_published_for_attestation_test",
                     ierr == LV_OK && old_state == LV_PROTOCOL_INSTANCE_PUBLISHED,
                     "err=%u state=%u", ierr, old_state);
            memset(&att, 0, sizeof(att));
            gov = gv();
            err = g_svc.proto->remove_group(g_svc.proto->ctx, "m3v.group", 1u, &gov, NULL, &diag);
            rs = diag.reason;
            m3_check(&ctx, "remove_group_without_attestation_rejected",
                     rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) &&
                     tok(&diag, "protocol.relation"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
            m3_attest_init(&att, LV_PROTOCOL_ATTEST_NO_BINDINGS, gv().op);
            gov = gv();
            err = g_svc.proto->remove_group(g_svc.proto->ctx, "m3v.group", 1u, &gov, &att, &diag);
            rs = diag.reason;
            m3_check(&ctx, "remove_group_with_attestation_removes_classification_only",
                     err == LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                     lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
            memset(&grprec2, 0, sizeof(grprec2));
            err = g_svc.proto->get_group(g_svc.proto->ctx, "m3v.group", 1u, &grprec2, &diag);
            m3_check(&ctx, "removed_group_not_found", err != LV_OK, "err=%u", err);
            memset(&rec2, 0, sizeof(rec2));
            err = g_svc.proto->get_implementation(g_svc.proto->ctx, cand1, &rec2, &diag);
            m3_check(&ctx, "remove_group_keeps_implementation_declarations", err == LV_OK,
                     "err=%u", err);
            memset(&irec, 0, sizeof(irec));
            err = g_svc.proto->get_instance(g_svc.proto->ctx, ginst_id, &irec, &diag);
            m3_check(&ctx, "remove_group_keeps_related_published_instance",
                     err == LV_OK && irec.state == LV_PROTOCOL_INSTANCE_PUBLISHED,
                     "err=%u state=%u", err, irec.state);
        }
    }

    /* ---- F. stats / selfcheck ---- */
    {
        lv_protocol_system_stats st;
        lv_meta_selfcheck_report sc;
        lv_protocol_system_info si;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.proto->stats(g_svc.proto->ctx, &st, &diag);
        m3_check(&ctx, "stats_nonzero_and_consistent",
                 err == LV_OK && st.definitions >= 8u && st.implementations >= 4u &&
                 st.groups >= 1u && st.rejected_operations > 0u,
                 "err=%u defs=%llu impls=%llu groups=%llu rejected=%llu", err,
                 (unsigned long long)st.definitions,
                 (unsigned long long)st.implementations,
                 (unsigned long long)st.groups,
                 (unsigned long long)st.rejected_operations);
        memset(&sc, 0, sizeof(sc));
        sc.struct_size = (uint32_t)sizeof(sc);
        err = g_svc.proto->selfcheck(g_svc.proto->ctx, M3_FX_REALM, LV_META_SELFCHECK_ALL, &sc, &diag);
        m3_check(&ctx, "selfcheck_clean_on_consistent_state",
                 err == LV_OK && sc.failed == 0u && sc.definition_count >= 8u,
                 "err=%u failed=%u defs=%llu", err, sc.failed,
                 (unsigned long long)sc.definition_count);
        memset(&si, 0, sizeof(si));
        si.struct_size = (uint32_t)sizeof(si);
        err = g_svc.proto->get_system_info(g_svc.proto->ctx, M3_FX_REALM, &si, &diag);
        m3_check(&ctx, "system_info_matches_domain_controller_and_counts",
                 err == LV_OK && si.control_gen == 1u &&
                 si.controller.instance == g_ctrl.instance &&
                 si.definition_count == st.definitions,
                 "err=%u gen=%llu defs=%llu", err, (unsigned long long)si.control_gen,
                 (unsigned long long)si.definition_count);
    }

    return m3_finish(&ctx);
}
