/* M10 WP-08 hardening regression tests for independent verification defects:
 * strict NOT_APPLICABLE normalization, failed-attempt tuple cleanup, and
 * zero-mutation verify_admission (320 consecutive calls). */
#include "unit/m10_assembly_test_util.h"

typedef struct hv_ctx {
    int na_dim; /* 1..5: report NOT_APPLICABLE on this dimension */
    int na_bad_status; /* legal N/A dimension with non-OK status */
    uint64_t auth_version;
    uint64_t type_version;
} hv_ctx;

static void hv_item(lv_assembly_verify_item *it, uint32_t dim, uint32_t state,
                    uint64_t observed) {
    memset(it, 0, sizeof(*it));
    it->struct_size = (uint32_t)sizeof(*it);
    it->dimension = dim;
    it->flags = (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED;
    it->state = state;
    it->status = LV_OK;
    it->reason = LV_REASON_NONE;
    it->observed_version = observed;
}

static lv_err hv_verify(void *c, const lv_assembly_admission *adm,
                        lv_assembly_verify_report *out, lv_diag *diag) {
    hv_ctx *x = (hv_ctx *)c;
    uint32_t d;
    (void)adm;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    hv_item(&out->items[0], 1u, (uint32_t)LV_ASSEMBLY_VERIFY_READY,
            x->type_version);
    hv_item(&out->items[1], 2u, (uint32_t)LV_ASSEMBLY_VERIFY_READY,
            x->auth_version);
    hv_item(&out->items[2], 3u, (uint32_t)LV_ASSEMBLY_VERIFY_READY, 1u);
    hv_item(&out->items[3], 4u, (uint32_t)LV_ASSEMBLY_VERIFY_READY, 0u);
    hv_item(&out->items[4], 5u, (uint32_t)LV_ASSEMBLY_VERIFY_READY, 1u);
    out->all_ready = 1u;
    out->auth_version = x->auth_version;
    out->type_version = x->type_version;
    out->disposal_version = 1u;
    out->constraint_version = 1u;
    out->view_epoch = 1u;
    if (x->na_dim >= 1 && x->na_dim <= 5) {
        d = (uint32_t)x->na_dim - 1u;
        hv_item(&out->items[d], d + 1u,
                (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE, 0u);
        if (x->na_bad_status != 0) {
            out->items[d].status = LV_E_NOT_READY;
            out->items[d].reason = LV_REASON_NOT_READY;
        }
    }
    return LV_OK;
}

static int make_explicit(m10a_env *e, hv_ctx *x, const lv_assembly_verifier *v,
                         const lv_assembly_ops **as, void **as_state) {
    lv_assembly_service_config acfg;
    void *st = NULL;
    if (lvmps_assembly_create(&st, as) != LV_OK) {
        return 0;
    }
    memset(&acfg, 0, sizeof(acfg));
    acfg.struct_size = (uint32_t)sizeof(acfg);
    acfg.arena = e->ty.arena;
    acfg.cells = e->ty.cells;
    acfg.gate = e->ty.gate;
    acfg.faults = e->ty.faults;
    acfg.max_assemblies = 4u;
    acfg.verifier = v;
    (void)x;
    if ((*as)->configure((*as)->ctx, &acfg, &e->diag) != LV_OK) {
        lvmps_assembly_destroy(st);
        *as_state = NULL;
        return 0;
    }
    *as_state = st;
    return 1;
}

static int advance_explicit(const lv_assembly_ops *as, uint64_t id,
                            uint32_t upto, lv_assembly_stage_record *out) {
    uint32_t i;
    lv_err err = LV_OK;
    for (i = 0u; i < upto; ++i) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        err = as->advance(as->ctx, id, out, NULL);
        if (err != LV_OK) {
            return (int)err;
        }
    }
    return 0;
}

static int failures;
#define HOK(cond, ...) \
    do { \
        if (!(cond)) { \
            failures += 1; \
            (void)printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)printf(__VA_ARGS__); \
            (void)printf("\n"); \
        } \
    } while (0)

static void test_precheck_idempotent(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_verify_report rep;
    lv_constraint_stats before;
    lv_constraint_stats after;
    lv_allow_binding ab;
    lv_gate_versions gv;
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_err err;
    uint32_t i;
    uint64_t id = 0u;

    if (!m10a_start(&e, 0)) {
        HOK(0, "precheck setup failed");
        return;
    }
    memset(&before, 0, sizeof(before));
    before.struct_size = (uint32_t)sizeof(before);
    HOK(e.cops->stats(e.cops->ctx, &before, NULL) == LV_OK,
        "constraint stats before");
    m10a_build(&e, &b, e.prov0);
    for (i = 0u; i < 320u; ++i) {
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        err = e.as->verify_admission(e.as->ctx, &b.adm[0], &rep, NULL);
        HOK(err == LV_OK && rep.all_ready == 1u &&
            rep.auth_version == e.auth_prov0 &&
            rep.constraint_version != 0u,
            "precheck[%u] err=%u all=%u auth=%llu cv=%llu", i, err,
            rep.all_ready, (unsigned long long)rep.auth_version,
            (unsigned long long)rep.constraint_version);
        if (err != LV_OK || rep.all_ready != 1u) {
            break;
        }
    }
    /* Legal N/A criteria/flags are observable. */
    HOK(rep.items[0].state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
        rep.items[0].status == LV_OK &&
        rep.items[0].diag.location != NULL &&
        strcmp(rep.items[0].diag.location,
               "not_applicable.type_pin_absent") == 0 &&
        (rep.items[0].flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED) == 0u,
        "legal TYPE N/A criterion/location missing");
    HOK(rep.items[2].state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
        rep.items[2].status == LV_OK &&
        rep.items[2].diag.location != NULL &&
        strcmp(rep.items[2].diag.location,
               "not_applicable.disposal_undeclared") == 0 &&
        (rep.items[2].flags & (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED) == 0u,
        "legal DISPOSAL N/A criterion/location missing");
    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    HOK(e.cops->stats(e.cops->ctx, &after, NULL) == LV_OK &&
        after.views_compiled == before.views_compiled &&
        after.installed_views == before.installed_views &&
        after.checks == before.checks,
        "verify_admission mutated constraint stats compiled %llu->%llu",
        (unsigned long long)before.views_compiled,
        (unsigned long long)after.views_compiled);
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    HOK(e.cops->get_binding(e.cops->ctx, &e.prov0, &ab, NULL) != LV_OK,
        "verify_admission installed a view");
    /* A real stage 8 still succeeds after 320 prechecks. */
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    HOK(e.as->begin(e.as->ctx, &b.req, &info, &e.diag) == LV_OK,
        "begin after prechecks");
    id = info.assembly_id;
    HOK(m10a_advance_all(&e, id, 8u, &sr) == LV_OK, "stage 8 after prechecks");
    memset(&gv, 0, sizeof(gv));
    HOK(lvmps_gate_get_versions(e.ty.gate, &e.prov0, &gv, NULL) == LV_OK &&
        gv.auth_version == e.auth_prov0, "real tuple after prechecks");
    m10a_stop(&e);
}

static void test_failed_attempt_clears_tuple(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_allow_binding ab;
    lv_gate_versions gv;
    lv_assembly_verify_report rep;
    lv_err err;
    uint64_t id = 0u;

    if (!m10a_start(&e, 0)) {
        HOK(0, "clear-tuple setup failed");
        return;
    }
    m10a_build(&e, &b, e.prov0);
    b.req.admission_count = 2u;
    b.adm[1].auth_version = e.auth_prov1 + 11u;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    HOK(e.as->begin(e.as->ctx, &b.req, &info, &e.diag) == LV_OK, "begin");
    id = info.assembly_id;
    HOK(m10a_advance_all(&e, id, 7u, &sr) == LV_OK, "advance to 7");
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    HOK(err == LV_E_CONSTRAINT_CHANGED, "second admission must fail err=%u",
        err);
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    HOK(e.cops->get_binding(e.cops->ctx, &e.prov0, &ab, NULL) != LV_OK,
        "failed attempt left first admission view");
    memset(&gv, 0, sizeof(gv));
    HOK(lvmps_gate_get_versions(e.ty.gate, &e.prov0, &gv, NULL) != LV_OK,
        "failed attempt left first admission gate tuple");
    HOK(lvmps_gate_get_versions(e.ty.gate, &e.prov1, &gv, NULL) != LV_OK,
        "failed attempt left second admission gate tuple");
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    HOK(e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) == LV_OK &&
        rep.all_ready == 1u, "first report retained");
    m10a_stop(&e);
}

static void test_na_lying_verifier(void) {
    m10a_env e;
    m10a_bundle b;
    lv_type_pin pin;
    lv_assembly_verifier v;
    const lv_assembly_ops *as = NULL;
    void *as_state = NULL;
    hv_ctx x;
    lv_assembly_verify_report rep;
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_allow_binding ab;
    lv_gate_versions gv;
    lv_err err;
    uint32_t dim;
    uint64_t id = 0u;

    memset(&x, 0, sizeof(x));
    memset(&v, 0, sizeof(v));
    if (!m10a_start(&e, 0) || m10a_pin_memory(&e, &pin) != LV_OK) {
        HOK(0, "N/A setup failed");
        return;
    }
    x.auth_version = e.auth_prov0;
    x.type_version = pin.type_version;
    v.api_version = LVMPS_ASSEMBLY_VERIFIER_API_VERSION;
    v.struct_size = (uint32_t)sizeof(v);
    v.ctx = &x;
    v.verify = hv_verify;
    HOK(make_explicit(&e, &x, &v, &as, &as_state), "explicit configure");
    m10a_build(&e, &b, e.prov0);
    b.adm[0].type_pin = pin;
    b.adm[0].disposal_version = 1u; /* all five dimensions required */
    for (dim = 1u; dim <= 5u; ++dim) {
        x.na_dim = (int)dim;
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        err = as->verify_admission(as->ctx, &b.adm[0], &rep, NULL);
        HOK(err == LV_OK && rep.all_ready == 0u &&
            rep.first_failed_dimension == dim &&
            rep.items[dim - 1u].status != LV_OK &&
            rep.items[dim - 1u].state !=
                (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE,
            "required N/A dim=%u accepted: err=%u all=%u first=%u st=%u",
            dim, err, rep.all_ready, rep.first_failed_dimension,
            rep.items[dim - 1u].status);
    }
    /* N/A on a truly not-applicable dimension with non-OK status must not
     * be coerced to OK. */
    m10a_build(&e, &b, e.prov0);
    x.na_dim = 1;
    x.na_bad_status = 1;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = as->verify_admission(as->ctx, &b.adm[0], &rep, NULL);
    HOK(err == LV_OK && rep.all_ready == 0u &&
        rep.first_failed_dimension == 1u &&
        rep.items[0].status == LV_E_NOT_READY,
        "legal N/A non-OK status coerced: err=%u all=%u st=%u", err,
        rep.all_ready, rep.items[0].status);
    /* Stage 8 must reject a verifier that lies TYPE NOT_APPLICABLE while a
     * pin is declared, and must leave no tuple/view. */
    x.na_dim = 1;
    x.na_bad_status = 0;
    m10a_build(&e, &b, e.prov0);
    b.adm[0].type_pin = pin;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    err = as->begin(as->ctx, &b.req, &info, &e.diag);
    HOK(err == LV_OK, "liar stage8 begin err=%u", err);
    id = info.assembly_id;
    err = (lv_err)advance_explicit(as, id, 7u, &sr);
    HOK(err == 0u, "liar stage8 advance to 7 err=%u", err);
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = as->advance(as->ctx, id, &sr, NULL);
    HOK(err != LV_OK && sr.outcome == (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED,
        "liar TYPE N/A stage8 accepted err=%u outcome=%u", err,
        sr.outcome);
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    memset(&gv, 0, sizeof(gv));
    HOK(e.cops->get_binding(e.cops->ctx, &e.prov0, &ab, NULL) != LV_OK &&
        lvmps_gate_get_versions(e.ty.gate, &e.prov0, &gv, NULL) != LV_OK,
        "liar TYPE N/A published view/tuple");
    lvmps_assembly_destroy(as_state);
    m10a_stop(&e);
}

int main(void) {
    test_precheck_idempotent();
    test_failed_attempt_clears_tuple();
    test_na_lying_verifier();
    (void)printf("m10_assembly_verify_hardening_test: %s failures=%d\n",
                 failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
