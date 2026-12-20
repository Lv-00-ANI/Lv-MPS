/* M10 WP-08 adversarial: a lying/partial verifier cannot make stage 8 pass. */
#include "unit/m10_assembly_test_util.h"

typedef struct liar_ctx {
    int mode;
    uint64_t auth_version;
    uint32_t type_version;
    uint32_t abort_now;
} liar_ctx;

static void li_ready(lv_assembly_verify_item *it, uint32_t dim, uint64_t v) {
    memset(it, 0, sizeof(*it));
    it->struct_size = (uint32_t)sizeof(*it);
    it->dimension = dim;
    it->flags = (uint32_t)LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED;
    it->state = (uint32_t)LV_ASSEMBLY_VERIFY_READY;
    it->status = LV_OK;
    it->reason = LV_REASON_NONE;
    it->observed_version = v;
}

static lv_err liar_verify(void *c, const lv_assembly_admission *adm,
                          lv_assembly_verify_report *out, lv_diag *diag) {
    liar_ctx *x = (liar_ctx *)c;
    uint32_t i;
    (void)adm;
    (void)diag;
    if (x->abort_now != 0u) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->all_ready = 1u;
    for (i = 0u; i < LVMPS_ASSEMBLY_VERIFY_DIM_COUNT; ++i) {
        li_ready(&out->items[i], i + 1u, 1u);
    }
    out->items[1].observed_version = x->auth_version;
    out->items[0].observed_version = x->type_version;
    out->auth_version = x->auth_version;
    out->type_version = x->type_version;
    out->constraint_version = 1u;
    if (x->mode == 1) {
        out->items[1].state = (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT;
        out->items[1].status = LV_OK;
        out->items[1].reason = LV_REASON_NONE;
    } else if (x->mode == 2) {
        out->items[1].observed_version = 0u;
    } else if (x->mode == 3) {
        out->items[0].observed_version = x->type_version + 7u;
    } else if (x->mode == 4) {
        out->items[2].state = (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT;
        out->items[2].status = LV_OK;
        out->items[2].reason = LV_REASON_NONE;
    }
    return LV_OK;
}

static int setup_explicit(m10a_env *e, liar_ctx *x, const lv_assembly_verifier *v,
                          const lv_assembly_ops **as, void **as_state) {
    lv_assembly_service_config acfg;
    if (lvmps_assembly_create(as_state, as) != LV_OK) {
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
    return (*as)->configure((*as)->ctx, &acfg, &e->diag) == LV_OK;
}

int main(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_verifier v;
    const lv_assembly_ops *as = NULL;
    void *as_state = NULL;
    liar_ctx x;
    lv_assembly_verify_report rep;
    lv_assembly_stage_record sr;
    lv_assembly_info info;
    lv_type_pin pin;
    lv_err err;
    int failed = 0;

    memset(&x, 0, sizeof(x));
    memset(&v, 0, sizeof(v));
    if (!m10a_start(&e, 0) || m10a_pin_memory(&e, &pin) != LV_OK) {
        return 1;
    }
    x.auth_version = e.auth_prov0;
    x.type_version = (uint32_t)pin.type_version;
    v.api_version = LVMPS_ASSEMBLY_VERIFIER_API_VERSION;
    v.struct_size = (uint32_t)sizeof(v);
    v.ctx = &x;
    v.verify = liar_verify;
    if (!setup_explicit(&e, &x, &v, &as, &as_state)) {
        (void)printf("FAIL explicit configure\n");
        return 1;
    }
    m10a_build(&e, &b, e.prov0);
    b.adm[0].type_pin = pin;

    /* Mode 1: all_ready=1 but AUTH item actually ABSENT with status OK. */
    x.mode = 1;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = as->verify_admission(as->ctx, &b.adm[0], &rep, NULL);
    if (err != LV_OK || rep.all_ready != 0u ||
        rep.first_failed_dimension != (uint32_t)LV_ASSEMBLY_VERIFY_AUTH ||
        rep.first_status != LV_E_NOT_READY) {
        (void)printf("FAIL liar absent: err=%u all=%u dim=%u st=%u\n", err,
                     rep.all_ready, rep.first_failed_dimension,
                     rep.first_status);
        failed++;
    }
    /* Mode 2: READY AUTH with zero observed version must not pass. */
    x.mode = 2;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = as->verify_admission(as->ctx, &b.adm[0], &rep, NULL);
    if (err != LV_OK || rep.all_ready != 0u ||
        rep.items[1].state != (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE ||
        rep.items[1].status != LV_E_NOT_READY ||
        rep.items[1].reason != (uint32_t)LV_REASON_AUTH_MISSING) {
        (void)printf("FAIL liar zero auth: all=%u st=%u state=%u\n",
                     rep.all_ready, rep.items[1].status, rep.items[1].state);
        failed++;
    }
    /* Mode 3: TYPE observed version differs from the admission pin. */
    x.mode = 3;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = as->verify_admission(as->ctx, &b.adm[0], &rep, NULL);
    if (err != LV_OK || rep.all_ready != 0u ||
        rep.first_failed_dimension != (uint32_t)LV_ASSEMBLY_VERIFY_TYPE ||
        rep.first_status != LV_E_CONSTRAINT_CHANGED ||
        rep.first_reason != (uint32_t)LV_REASON_VERSION_MISMATCH) {
        (void)printf("FAIL liar type version: all=%u dim=%u st=%u rs=%u\n",
                     rep.all_ready, rep.first_failed_dimension,
                     rep.first_status, rep.first_reason);
        failed++;
    }
    /* Mode 4: DISPOSAL claimed READY while declared absent -> normalized. */
    x.mode = 4;
    b.adm[0].disposal_version = 1u;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = as->verify_admission(as->ctx, &b.adm[0], &rep, NULL);
    if (err != LV_OK || rep.all_ready != 0u ||
        rep.first_failed_dimension != (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL ||
        rep.items[2].state != (uint32_t)LV_ASSEMBLY_VERIFY_ABSENT ||
        rep.first_status != LV_E_NOT_READY ||
        rep.first_reason != (uint32_t)LV_REASON_DISPOSAL_UNAVAILABLE) {
        (void)printf("FAIL liar disposal absent: all=%u dim=%u st=%u state=%u\n",
                     rep.all_ready, rep.first_failed_dimension,
                     rep.first_status, rep.items[2].state);
        failed++;
    }
    /* Verifier failure propagates; stage 8 aborts and leaves no view. */
    x.mode = 0;
    x.abort_now = 1;
    m10a_build(&e, &b, e.prov0);
    b.adm[0].type_pin = pin;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    err = as->begin(as->ctx, &b.req, &info, &e.diag);
    if (err != LV_OK) {
        failed++;
    } else {
        lv_allow_binding ab;
        memset(&ab, 0, sizeof(ab));
        ab.struct_size = (uint32_t)sizeof(ab);
        {
            uint32_t st;
            err = LV_OK;
            for (st = 0u; st < 7u; ++st) {
                memset(&sr, 0, sizeof(sr));
                sr.struct_size = (uint32_t)sizeof(sr);
                err = as->advance(as->ctx, info.assembly_id, &sr, NULL);
                if (err != LV_OK) {
                    break;
                }
            }
        }
        if (err != LV_OK) {
            failed++;
        }
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        err = as->advance(as->ctx, info.assembly_id, &sr, NULL);
        if (err != LV_E_INTERNAL ||
            e.cops->get_binding(e.cops->ctx, &e.prov0, &ab, NULL) == LV_OK) {
            (void)printf("FAIL verifier failure path err=%u\n", err);
            failed++;
        }
    }
    /* Invalid verifier config rejected at configure time. */
    {
        const lv_assembly_ops *bad_ops = NULL;
        void *bad_state = NULL;
        lv_assembly_verifier bad = v;
        lv_assembly_service_config acfg;
        bad.struct_size = 1u;
        if (lvmps_assembly_create(&bad_state, &bad_ops) != LV_OK) {
            failed++;
        } else {
            memset(&acfg, 0, sizeof(acfg));
            acfg.struct_size = (uint32_t)sizeof(acfg);
            acfg.arena = e.ty.arena;
            acfg.cells = e.ty.cells;
            acfg.gate = e.ty.gate;
            acfg.faults = e.ty.faults;
            acfg.max_assemblies = 2u;
            acfg.verifier = &bad;
            if (bad_ops->configure(bad_ops->ctx, &acfg, &e.diag) !=
                    LV_E_INTERNAL ||
                e.diag.detail == NULL ||
                strcmp(e.diag.detail, LVMPS_DETAIL_ASSEMBLY_ARGS) != 0) {
                (void)printf("FAIL invalid verifier config accepted\n");
                failed++;
            }
            lvmps_assembly_destroy(bad_state);
        }
    }
    lvmps_assembly_destroy(as_state);
    m10a_stop(&e);
    (void)printf("adv_m10_assembly_lying_verifier: %s failed=%d\n",
                 failed == 0 ? "PASS" : "FAIL", failed);
    return failed == 0 ? 0 : 1;
}
