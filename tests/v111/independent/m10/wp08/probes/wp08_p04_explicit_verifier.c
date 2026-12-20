/* M10-WP08-P04: configured explicit verifier contract + lying-verifier
 * normalization (all_ready recomputation, nonzero observed versions, expected
 * version cross-checks, NOT_APPLICABLE only for undeclared dimensions, named
 * verifier failure propagation, gate tuple taken from the report, and stored
 * report observability). Independent public-ABI probe; no implementation
 * expected table. Oracle: assembly.h M10 C2 verifier ops + normalization
 * clauses, contract review D-4/D-5. */
#define _GNU_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "wp08_env.h"
#include <stdio.h>
#include <string.h>

static wp08_ctx g_ctx;

typedef struct v_item_cfg {
    uint32_t state;
    lv_err status;
    lv_reason reason;
    uint64_t obs;
    uint64_t exp;
    uint32_t flags;
} v_item_cfg;

typedef struct v_cfg {
    int auto_fill;
    uint64_t auth_obs;
    int all_ready;
    uint32_t rep_flags;
    uint32_t rep_struct_bad;
    int swap_dims;
    lv_err ret_error;
    const char *err_detail;
    v_item_cfg it[5];
} v_cfg;

static v_cfg g_v;

static void v_auto_items(const lv_assembly_admission *adm)
{
    uint32_t i;
    memset(&g_v, 0, sizeof(g_v));
    g_v.all_ready = 1u;
    g_v.auth_obs = 42u;
    for (i = 0u; i < 5u; ++i) {
        g_v.it[i].state = (uint32_t)LV_ASSEMBLY_VERIFY_READY;
        g_v.it[i].status = LV_OK;
        g_v.it[i].reason = LV_REASON_NONE;
    }
    g_v.it[0].obs = adm->type_pin.type_id != 0u ? adm->type_pin.type_version : 0u;
    g_v.it[0].exp = adm->type_pin.type_id != 0u ? adm->type_pin.type_version : 0u;
    if (adm->type_pin.type_id == 0u) g_v.it[0].state = (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE;
    g_v.it[1].obs = 42u;
    g_v.it[1].exp = adm->auth_version;
    g_v.it[2].obs = adm->disposal_version;
    g_v.it[2].exp = adm->disposal_version;
    if (adm->disposal_version == 0u) g_v.it[2].state = (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE;
    g_v.it[3].obs = adm->mode == (uint32_t)LV_MODE_UNRESTRICTED ? 9u : 0u;
    g_v.it[3].exp = adm->mode;
    g_v.it[4].obs = 7u;
    g_v.it[4].exp = 0u;
}

static lv_err probe_verify(void *ctx, const lv_assembly_admission *admission,
                           lv_assembly_verify_report *out, lv_diag *diag)
{
    uint32_t i;
    (void)ctx;
    if (g_v.ret_error != LV_OK) {
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = g_v.ret_error;
            diag->reason = LV_REASON_NOT_READY;
            diag->component = "wp08.probe.verifier";
            diag->detail = g_v.err_detail != NULL ? g_v.err_detail : "wp08.verifier.error";
            diag->location = "wp08.verify";
        }
        return g_v.ret_error;
    }
    if (g_v.auto_fill) {
        v_cfg saved = g_v;
        v_auto_items(admission);
        g_v.all_ready = saved.all_ready;
        g_v.auth_obs = saved.auth_obs;
        g_v.it[1].obs = saved.auth_obs;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = g_v.rep_struct_bad != 0u ? 7u : (uint32_t)sizeof(*out);
    out->flags = g_v.rep_flags;
    out->all_ready = g_v.all_ready;
    for (i = 0u; i < 5u; ++i) {
        lv_assembly_verify_item *it = &out->items[i];
        uint32_t dim = i + 1u;
        if (g_v.swap_dims) {
            if (i == 0u) dim = 2u;
            else if (i == 1u) dim = 1u;
        }
        it->struct_size = (uint32_t)sizeof(*it);
        it->dimension = dim;
        it->state = g_v.it[i].state;
        it->status = g_v.it[i].status;
        it->reason = g_v.it[i].reason;
        it->expected_version = g_v.it[i].exp;
        it->observed_version = g_v.it[i].obs;
        it->flags = g_v.it[i].flags;
    }
    return LV_OK;
}

static lv_err verify_adm(wp08_env *e, const lv_assembly_admission *adm,
                         lv_assembly_verify_report *rep, lv_diag *d) {
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(d);
    return e->as->verify_admission(e->as->ctx, adm, rep, d);
}

static int is_ready_item(const lv_assembly_verify_report *r, uint32_t dim) {
    const lv_assembly_verify_item *it = wp08_item(r, dim);
    return it != NULL && it->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY && it->status == LV_OK;
}

int main(void) {
    wp08_env e;
    lv_assembly_verifier ver;
    lv_diag diag, d2;
    lv_type_pin pin;
    lv_type_record trec;
    wp08_proto proto, proto_lie, proto_err;
    wp08_bundle b;
    wp08_proto *pl[1];
    lv_cell_id root, dummy, P1, P2, P3;
    uint64_t root_auth = 0u, dummy_auth = 0u, p1_auth = 0u, p2_auth = 0u, p3_auth = 0u;
    lv_assembly_admission adm;
    lv_assembly_verify_report rep, stored;
    lv_assembly_stage_record sr;
    lv_gate_versions gv;
    lv_allow_binding binding;
    uint64_t aid = 0u, aid_lie = 0u, aid_err = 0u;
    uint32_t fail_stage = 0u;
    lv_err err;
    int i;

    wp08_init(&g_ctx, "M10-WP08-P04");
    memset(&diag, 0, sizeof(diag));
    memset(&d2, 0, sizeof(d2));
    memset(&g_v, 0, sizeof(g_v));
    memset(&ver, 0, sizeof(ver));
    ver.api_version = LVMPS_ASSEMBLY_VERIFIER_API_VERSION;
    ver.struct_size = (uint32_t)sizeof(ver);
    ver.ctx = NULL;
    ver.verify = probe_verify;
    lvmps_diag_clear(&diag);
    lvmps_diag_clear(&d2);

    err = wp08_env_start(&e, &ver, &diag);
    wp08_check(&g_ctx, "setup_explicit_verifier_configured", err == LV_OK,
               "err=%u detail=%s", err, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);

    err = wp08_make_cell(&e, (lv_cell_id){0,0,0}, 0u, 8u, 4000u, &root);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, root, &root_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 4u, 1000u, &dummy);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, dummy, &dummy_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &P1);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, P1, &p1_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &P2);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, P2, &p2_auth);
    if (err == LV_OK) err = wp08_make_cell(&e, root, 0u, 8u, 2000u, &P3);
    if (err == LV_OK) err = wp08_bind_auth_m1(&e, P3, &p3_auth);
    if (err == LV_OK) err = wp08_register_domain(&e, root, &diag);
    if (err == LV_OK) err = wp08_base_memory_pin(&e, &pin, &trec);
    wp08_proto_init(&proto, "wp08.p04.alpha", P1);
    if (err == LV_OK) err = wp08_proto_register(&e, &proto, root, root_auth, &diag);
    wp08_check(&g_ctx, "setup_cells_pin_domain_definition", err == LV_OK && pin.type_id != 0u,
               "err=%u detail=%s", err, wp08_detail(&diag));
    if (err != LV_OK) return wp08_finish(&g_ctx);
    pl[0] = &proto;
    wp08_bundle_build(&e, &b, root, pl, 1u);
    b.adm[0].type_pin = pin;
    b.adm[0].disposal_version = 4u;
    b.adm[0].auth_version = 0u;
    adm = b.adm[0];

    /* ---- valid report: normalization keeps all READY, summary values taken */
    v_auto_items(&adm);
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "verify_admission_valid_explicit_report_all_ready",
               err == LV_OK && rep.all_ready == 1u && rep.auth_version == 42u &&
               rep.type_version == pin.type_version && rep.disposal_version == 4u &&
               rep.constraint_version == 7u &&
               is_ready_item(&rep, 1u) && is_ready_item(&rep, 2u) &&
               is_ready_item(&rep, 3u) && is_ready_item(&rep, 4u) &&
               is_ready_item(&rep, 5u),
               "err=%s all=%u auth=%llu type=%llu disp=%llu con=%llu", lvmps_err_name(err),
               rep.all_ready, (unsigned long long)rep.auth_version,
               (unsigned long long)rep.type_version,
               (unsigned long long)rep.disposal_version,
               (unsigned long long)rep.constraint_version);

    /* ---- normalize recomputes all_ready in both directions */
    v_auto_items(&adm); g_v.all_ready = 0u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_all_ready_recomputed_from_items_underreport",
               err == LV_OK && rep.all_ready == 1u && rep.first_failed_dimension == 0u,
               "err=%s all=%u first=%u", lvmps_err_name(err), rep.all_ready,
               rep.first_failed_dimension);
    v_auto_items(&adm);
    g_v.it[1].state = (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT;
    g_v.it[1].status = LV_E_NOT_READY;
    g_v.it[1].reason = LV_REASON_AUTH_MISSING;
    g_v.it[1].obs = 0u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_overreported_all_ready_with_failed_item",
               err == LV_OK && rep.all_ready == 0u &&
               rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
               rep.first_status == LV_E_NOT_READY && rep.first_reason == LV_REASON_AUTH_MISSING &&
               wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT &&
               wp08_item(&rep,2u)->status == LV_E_NOT_READY &&
               wp08_item(&rep,2u)->reason == LV_REASON_AUTH_MISSING,
               "all=%u first=%u status=%s reason=%s detail=%s", rep.all_ready,
               rep.first_failed_dimension, lvmps_err_name(rep.first_status),
               lvmps_reason_name(rep.first_reason), wp08_detail(&wp08_item(&rep,2u)->diag));

    /* ---- nonzero observed versions required / expected values cross-checked */
    v_auto_items(&adm); g_v.it[1].obs = 0u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_auth_ready_observed_zero_fail_closed",
               err == LV_OK && rep.all_ready == 0u &&
               rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
               rep.first_status == LV_E_NOT_READY && rep.first_reason == LV_REASON_AUTH_MISSING &&
               rep.auth_version == 0u,
               "all=%u first=%u status=%s reason=%s auth=%llu", rep.all_ready,
               rep.first_failed_dimension, lvmps_err_name(rep.first_status),
               lvmps_reason_name(rep.first_reason), (unsigned long long)rep.auth_version);
    v_auto_items(&adm); g_v.it[1].obs = 43u; adm.auth_version = 42u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_auth_observed_version_vs_admission_mismatch",
               err == LV_OK && rep.all_ready == 0u &&
               rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_AUTH &&
               rep.first_status == LV_E_CONSTRAINT_CHANGED &&
               rep.first_reason == LV_REASON_VERSION_MISMATCH,
               "all=%u first=%u status=%s reason=%s", rep.all_ready,
               rep.first_failed_dimension, lvmps_err_name(rep.first_status),
               lvmps_reason_name(rep.first_reason));
    adm.auth_version = 0u;
    v_auto_items(&adm); g_v.it[0].obs = pin.type_version + 1u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_type_observed_version_vs_pin_mismatch",
               err == LV_OK && rep.all_ready == 0u &&
               rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE &&
               rep.first_status == LV_E_CONSTRAINT_CHANGED &&
               rep.first_reason == LV_REASON_VERSION_MISMATCH,
               "all=%u first=%u status=%s reason=%s", rep.all_ready,
               rep.first_failed_dimension, lvmps_err_name(rep.first_status),
               lvmps_reason_name(rep.first_reason));
    v_auto_items(&adm); g_v.it[0].obs = 0u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_type_ready_observed_zero_fail_closed",
               err == LV_OK && rep.all_ready == 0u &&
               rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_TYPE &&
               rep.first_status == LV_E_CONSTRAINT_CHANGED &&
               rep.first_reason == LV_REASON_VERSION_MISMATCH,
               "all=%u first=%u status=%s reason=%s", rep.all_ready,
               rep.first_failed_dimension, lvmps_err_name(rep.first_status),
               lvmps_reason_name(rep.first_reason));
    v_auto_items(&adm); g_v.it[2].obs = 5u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_disposal_observed_version_vs_declared_mismatch",
               err == LV_OK && rep.all_ready == 0u &&
               rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL &&
               rep.first_status == LV_E_CONSTRAINT_CHANGED &&
               rep.first_reason == LV_REASON_VERSION_MISMATCH,
               "all=%u first=%u status=%s reason=%s", rep.all_ready,
               rep.first_failed_dimension, lvmps_err_name(rep.first_status),
               lvmps_reason_name(rep.first_reason));
    v_auto_items(&adm); g_v.it[4].obs = 0u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_constraint_ready_observed_zero_fail_closed",
               err == LV_OK && rep.all_ready == 0u &&
               rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_CONSTRAINT &&
               rep.first_status == LV_E_NOT_READY && rep.first_reason == LV_REASON_NOT_READY &&
               rep.constraint_version == 0u,
               "all=%u first=%u status=%s reason=%s con=%llu", rep.all_ready,
               rep.first_failed_dimension, lvmps_err_name(rep.first_status),
               lvmps_reason_name(rep.first_reason), (unsigned long long)rep.constraint_version);
    /* undeclared dimensions: a correct verifier reports NOT_APPLICABLE with
     * status OK / reason NONE / zero observations; normalization drops the
     * REQUIRED flag and records the explicit criterion in diag.location. */
    {
        lv_assembly_admission a2 = adm;
        a2.type_pin = (lv_type_pin){0};
        a2.disposal_version = 0u;
        v_auto_items(&a2);
        g_v.it[0].flags = (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED;
        g_v.it[2].flags = (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED;
        err = verify_adm(&e, &a2, &rep, &diag);
        wp08_check(&g_ctx, "normalize_legal_not_applicable_undeclared_dims_ok_with_location",
                   err == LV_OK && rep.all_ready == 1u &&
                   wp08_item(&rep,1u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                   wp08_item(&rep,1u)->observed_version == 0u &&
                   wp08_item(&rep,1u)->expected_version == 0u &&
                   (wp08_item(&rep,1u)->flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED) == 0u &&
                   wp08_item(&rep,1u)->diag.location != NULL &&
                   strcmp(wp08_item(&rep,1u)->diag.location, "not_applicable.type_pin_absent") == 0 &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                   wp08_item(&rep,3u)->observed_version == 0u &&
                   (wp08_item(&rep,3u)->flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED) == 0u &&
                   wp08_item(&rep,3u)->diag.location != NULL &&
                   strcmp(wp08_item(&rep,3u)->diag.location, "not_applicable.disposal_undeclared") == 0 &&
                   rep.type_version == 0u && rep.disposal_version == 0u,
                   "all=%u type_state=%u type_loc=%s disp_state=%u disp_loc=%s",
                   rep.all_ready, wp08_item(&rep,1u)->state,
                   wp08_item(&rep,1u)->diag.location ? wp08_item(&rep,1u)->diag.location : "(null)",
                   wp08_item(&rep,3u)->state,
                   wp08_item(&rep,3u)->diag.location ? wp08_item(&rep,3u)->diag.location : "(null)");
        /* a lying verifier claiming READY for an undeclared dimension is
         * inconsistent with the admission and must fail closed (not coerced) */
        v_auto_items(&a2);
        g_v.it[0].state = (uint32_t)LV_ASSEMBLY_VERIFY_READY;
        g_v.it[0].obs = 5u;
        g_v.it[2].state = (uint32_t)LV_ASSEMBLY_VERIFY_READY;
        g_v.it[2].obs = 5u;
        err = verify_adm(&e, &a2, &rep, &diag);
        wp08_check(&g_ctx, "lie_ready_for_undeclared_type_disposal_fail_closed",
                   err == LV_OK && rep.all_ready == 0u &&
                   wp08_item(&rep,1u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   wp08_item(&rep,3u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH &&
                   rep.type_version == 0u && rep.disposal_version == 0u,
                   "all=%u type_state=%u disp_state=%u", rep.all_ready,
                   wp08_item(&rep,1u)->state, wp08_item(&rep,3u)->state);
    }
    /* MODE actual Cell mode mismatch is enforced by the engine */
    {
        lv_assembly_admission a2 = adm;
        a2.mode = (uint32_t)LV_MODE_UNRESTRICTED;
        v_auto_items(&a2);
        err = verify_adm(&e, &a2, &rep, &diag);
        wp08_check(&g_ctx, "normalize_mode_admission_vs_actual_cell_mismatch_engine",
                   err == LV_OK && rep.all_ready == 0u &&
                   rep.first_failed_dimension == (uint32_t)LV_ASSEMBLY_VERIFY_MODE &&
                   rep.first_status == LV_E_OUT_OF_SCOPE &&
                   rep.first_reason == LV_REASON_MODE_VIOLATION,
                   "all=%u first=%u status=%s reason=%s", rep.all_ready,
                   rep.first_failed_dimension, lvmps_err_name(rep.first_status),
                   lvmps_reason_name(rep.first_reason));
    }

    /* ---- malformed reports fail closed (E_INTERNAL) */
    v_auto_items(&adm); g_v.rep_struct_bad = 1u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_bad_report_struct_size_internal_fail_closed",
               err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL,
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(diag.reason), wp08_detail(&diag));
    v_auto_items(&adm); g_v.rep_flags = 1u;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_bad_report_flags_internal_fail_closed",
               err == LV_E_INTERNAL, "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));
    v_auto_items(&adm); g_v.swap_dims = 1;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_wrong_dimension_order_internal_fail_closed",
               err == LV_E_INTERNAL, "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));
    v_auto_items(&adm); g_v.it[2].state = (uint32_t)LV_ASSEMBLY_VERIFY_NONE;
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "normalize_state_none_internal_fail_closed",
               err == LV_E_INTERNAL, "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));

    /* ---- verifier callback failure propagation */
    v_auto_items(&adm);
    g_v.ret_error = LV_E_NOT_READY;
    g_v.err_detail = "wp08.verifier.error";
    err = verify_adm(&e, &adm, &rep, &diag);
    wp08_check(&g_ctx, "verify_admission_verifier_error_propagated_with_diag",
               err == LV_E_NOT_READY && diag.detail != NULL &&
               strcmp(diag.detail, "wp08.verifier.error") == 0,
               "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));
    g_v.ret_error = LV_OK;

    /* ---- lying verifier: required dimensions claimed NOT_APPLICABLE.
     * Contract: NOT_APPLICABLE only for undeclared type pin/disposal; AUTH,
     * MODE and CONSTRAINT are required, and a declared pin/disposal must be
     * verified. all_ready must be 0 for these claims. */
    {
        static const uint32_t dims[5] = {2u, 1u, 3u, 4u, 5u};
        static const char *names[5] = {
            "lie_auth_not_applicable_required_dimension_all_ready_zero",
            "lie_type_not_applicable_with_declared_pin_all_ready_zero",
            "lie_disposal_not_applicable_with_declared_version_all_ready_zero",
            "lie_mode_not_applicable_required_dimension_all_ready_zero",
            "lie_constraint_not_applicable_required_dimension_all_ready_zero"
        };
        for (i = 0; i < 5; ++i) {
            uint32_t dim = dims[i];
            v_auto_items(&adm);
            g_v.it[dim - 1u].state = (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE;
            g_v.it[dim - 1u].obs = 0u;
            g_v.it[dim - 1u].flags = (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED;
            err = verify_adm(&e, &adm, &rep, &diag);
            wp08_check(&g_ctx, names[i], err == LV_OK && rep.all_ready == 0u,
                       "err=%s all_ready=%u first=%u dim_state=%u obs=%llu flags=%x",
                       lvmps_err_name(err), rep.all_ready, rep.first_failed_dimension,
                       wp08_item(&rep, dim)->state,
                       (unsigned long long)wp08_item(&rep, dim)->observed_version,
                       wp08_item(&rep, dim)->flags);
        }
        /* NOT_APPLICABLE with a non-OK status is coerced to READY by the
         * normalizer; contract says status is OK iff READY/NOT_APPLICABLE,
         * but required dimensions must still not pass as NOT_APPLICABLE. */
        v_auto_items(&adm);
        g_v.it[1].state = (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE;
        g_v.it[1].status = LV_E_NOT_READY;
        g_v.it[1].reason = LV_REASON_AUTH_MISSING;
        g_v.it[1].obs = 0u;
        err = verify_adm(&e, &adm, &rep, &diag);
        wp08_check(&g_ctx, "lie_auth_not_applicable_with_error_status_not_coerced_ready",
                   err == LV_OK && rep.all_ready == 0u,
                   "err=%s all_ready=%u item_status=%s item_state=%u",
                   lvmps_err_name(err), rep.all_ready,
                   lvmps_err_name(wp08_item(&rep,2u)->status),
                   wp08_item(&rep,2u)->state);
    }

    /* ---- full positive assembly with explicit verifier: tuple from report */
    v_auto_items(&adm); g_v.auto_fill = 1; g_v.auth_obs = 42u; g_v.all_ready = 1u;
    {
        lv_assembly_info info;
        memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
        lvmps_diag_clear(&diag);
        err = e.as->begin(e.as->ctx, &b.req, &info, &diag);
        aid = info.assembly_id;
        if (err == LV_OK) err = wp08_advance(&e, aid, 9u, &sr, &fail_stage, &diag);
        wp08_check(&g_ctx, "stage8_9_explicit_verifier_ready_publishes", err == LV_OK && fail_stage == 0u,
                   "err=%s fail_stage=%u detail=%s", lvmps_err_name(err), fail_stage, wp08_detail(&diag));
        if (err == LV_OK) {
            memset(&gv, 0, sizeof(gv));
            memset(&binding, 0, sizeof(binding)); binding.struct_size = (uint32_t)sizeof(binding);
            lvmps_diag_clear(&d2);
            {
                lv_err ge = lvmps_gate_get_versions(e.fx.gate, &P1, &gv, &d2);
                lv_err ce = e.fx.services.constraint->get_binding(e.fx.services.constraint->ctx, &P1, &binding, &d2);
                memset(&stored, 0, sizeof(stored)); stored.struct_size = (uint32_t)sizeof(stored);
                lv_err re = e.as->get_verification(e.as->ctx, aid, &P1, &stored, &d2);
                wp08_check(&g_ctx, "stage8_gate_tuple_uses_explicit_report_observed_values",
                           ge == LV_OK && ce == LV_OK && gv.auth_version == 42u &&
                           gv.type_version == pin.type_version && gv.disposal_version == 4u &&
                           gv.constraint_version == binding.constraint_version &&
                           gv.view_epoch == binding.view_epoch,
                           "ge=%s ce=%s auth=%llu type=%llu disp=%llu cver=%llu/%llu epoch=%llu/%llu",
                           lvmps_err_name(ge), lvmps_err_name(ce),
                           (unsigned long long)gv.auth_version,
                           (unsigned long long)gv.type_version,
                           (unsigned long long)gv.disposal_version,
                           (unsigned long long)gv.constraint_version,
                           (unsigned long long)binding.constraint_version,
                           (unsigned long long)gv.view_epoch, (unsigned long long)binding.view_epoch);
                wp08_check(&g_ctx, "stored_report_after_install_reflects_real_installed_constraint",
                           re == LV_OK && stored.all_ready == 1u && stored.auth_version == 42u &&
                           stored.disposal_version == 4u &&
                           stored.constraint_version == binding.constraint_version &&
                           wp08_item(&stored,5u)->observed_version == binding.constraint_version &&
                           stored.view_epoch == binding.view_epoch,
                           "re=%s all=%u auth=%llu disp=%llu cver=%llu/%llu", lvmps_err_name(re),
                           stored.all_ready, (unsigned long long)stored.auth_version,
                           (unsigned long long)stored.disposal_version,
                           (unsigned long long)stored.constraint_version,
                           (unsigned long long)binding.constraint_version);
            }
        }
    }

    /* ---- lying explicit verifier through stage 8: TYPE NOT_APPLICABLE with a
     * declared pin must not be accepted/published with type_version 0. */
    wp08_proto_init(&proto_lie, "wp08.p04.lie", P2);
    err = wp08_proto_register(&e, &proto_lie, root, root_auth, &diag);
    if (err == LV_OK) {
        wp08_proto *pl2[1]; pl2[0] = &proto_lie;
        wp08_bundle b2;
        lv_assembly_info info;
        wp08_bundle_build(&e, &b2, root, pl2, 1u);
        b2.adm[0].type_pin = pin;
        b2.adm[0].disposal_version = 0u;
        b2.adm[0].auth_version = 0u;
        v_auto_items(&b2.adm[0]);
        g_v.it[0].state = (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE;
        g_v.it[0].obs = 0u;
        memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
        lvmps_diag_clear(&diag);
        err = e.as->begin(e.as->ctx, &b2.req, &info, &diag);
        aid_lie = info.assembly_id;
        if (err == LV_OK) err = wp08_advance(&e, aid_lie, 8u, &sr, &fail_stage, &diag);
        if (err == LV_OK) {
            memset(&gv, 0, sizeof(gv));
            lvmps_diag_clear(&d2);
            if (lvmps_gate_get_versions(e.fx.gate, &P2, &gv, &d2) == LV_OK) {
                wp08_check(&g_ctx, "stage8_lie_type_not_applicable_declared_pin_rejected",
                           gv.type_version != 0u,
                           "stage8 accepted lying TYPE NOT_APPLICABLE for declared pin: gate tuple type_version=%llu (expected fail closed or real pin version %llu)",
                           (unsigned long long)gv.type_version,
                           (unsigned long long)pin.type_version);
            } else {
                wp08_check(&g_ctx, "stage8_lie_type_not_applicable_declared_pin_rejected", false,
                           "stage8 success but no gate tuple: %s", wp08_detail(&d2));
            }
        } else {
            wp08_check(&g_ctx, "stage8_lie_type_not_applicable_declared_pin_rejected",
                       err != LV_OK && fail_stage == 8u,
                       "rejected at stage=%u err=%s detail=%s", fail_stage,
                       lvmps_err_name(err), wp08_detail(&diag));
        }
    }

    /* ---- verifier callback error through stage 8: named failure, stored report */
    wp08_proto_init(&proto_err, "wp08.p04.err", P3);
    err = wp08_proto_register(&e, &proto_err, root, root_auth, &diag);
    if (err == LV_OK) {
        wp08_proto *pl3[1]; pl3[0] = &proto_err;
        wp08_bundle b3;
        lv_assembly_info info;
        wp08_bundle_build(&e, &b3, root, pl3, 1u);
        b3.adm[0].type_pin = pin;
        v_auto_items(&b3.adm[0]);
        g_v.auto_fill = 0;
        g_v.ret_error = LV_E_NOT_READY;
        g_v.err_detail = "wp08.verifier.error";
        memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
        lvmps_diag_clear(&diag);
        {
            lv_err be = e.as->begin(e.as->ctx, &b3.req, &info, &diag);
            aid_err = info.assembly_id;
            if (be == LV_OK) err = wp08_advance(&e, aid_err, 8u, &sr, &fail_stage, &diag);
            else err = be;
        }
        wp08_check(&g_ctx, "stage8_verifier_error_fails_closed_named",
                   err == LV_E_NOT_READY && fail_stage == 8u &&
                   sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED &&
                   sr.last_error == LV_E_NOT_READY &&
                   sr.diag.detail != NULL &&
                   strcmp(sr.diag.detail, LVMPS_DETAIL_ASSEMBLY_BINDING) == 0,
                   "err=%s fail_stage=%u outcome=%u last=%s detail=%s", lvmps_err_name(err),
                   fail_stage, sr.outcome, lvmps_err_name(sr.last_error),
                   wp08_detail(&sr.diag));
        memset(&stored, 0, sizeof(stored)); stored.struct_size = (uint32_t)sizeof(stored);
        lvmps_diag_clear(&d2);
        {
            lv_err re = e.as->get_verification(e.as->ctx, aid_err, &P3, &stored, &d2);
            wp08_check(&g_ctx, "stage8_verifier_error_stored_report_observable",
                       re == LV_OK && stored.all_ready == 0u &&
                       stored.first_status == LV_E_NOT_READY &&
                       stored.first_reason == LV_REASON_NOT_READY,
                       "re=%s all=%u first_status=%s first_reason=%s", lvmps_err_name(re),
                       stored.all_ready, lvmps_err_name(stored.first_status),
                       lvmps_reason_name(stored.first_reason));
        }
        /* old version (P1 positive attempt) retained */
        memset(&gv, 0, sizeof(gv));
        lvmps_diag_clear(&d2);
        {
            lv_err ge = lvmps_gate_get_versions(e.fx.gate, &P1, &gv, &d2);
            wp08_check(&g_ctx, "failed_verifier_attempt_old_version_tuple_retained",
                       ge == LV_OK && gv.auth_version == 42u &&
                       gv.type_version == pin.type_version && gv.disposal_version == 4u,
                       "ge=%s auth=%llu type=%llu disp=%llu", lvmps_err_name(ge),
                       (unsigned long long)gv.auth_version,
                       (unsigned long long)gv.type_version,
                       (unsigned long long)gv.disposal_version);
        }
        g_v.ret_error = LV_OK;
    }

    (void)p2_auth; (void)p3_auth; (void)p1_auth; (void)aid;
    return wp08_finish(&g_ctx);
}