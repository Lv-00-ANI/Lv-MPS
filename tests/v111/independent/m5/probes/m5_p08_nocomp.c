/* M5-P08 independent probe: revocation configured WITHOUT the optional
 * compensate hook: cross-domain/external items must fail closed with
 * compensation_unavailable and never call an in-bound inverse; in-bound
 * items still work. Covers the remaining O5 branch. */
#define _POSIX_C_SOURCE 200809L
#include "m5_probe_common.h"
#include "m5_model.h"
#include "m5_rev_fixture.h"

#include <lvmps/kernel/revocation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_err add_item(m5_rev *rv, uint64_t id, lv_cell_id owner) {
    m5_ed_item_spec s;
    memset(&s, 0, sizeof(s));
    s.id = id;
    s.domain_id = UINT64_C(8000);
    s.execgen = UINT64_C(7);
    s.domain = m5_cell(600u, 10u, 1u);
    s.instance = s.domain;
    s.resource_owner = owner;
    s.template_id = UINT64_C(1000);
    s.template_version = 1u;
    s.op = m5_op(UINT64_C(0x4d355712), id);
    s.target = "m5v-target";
    s.dedup = "m5v-dedup";
    s.state = LV_CONTRIBUTION_APPLIED;
    return m5_ed_add_item(&rv->ed, &s);
}

static int report_item(m5_rev *rv, uint64_t rev_id, uint64_t cid,
                       lv_revocation_item *out) {
    lv_revocation_item arr[16];
    uint32_t n = 0u;
    lv_diag d;
    lv_err err;
    memset(arr, 0, sizeof(arr));
    for (int i = 0; i < 16; i++) {
        arr[i].struct_size = (uint32_t)sizeof(arr[i]);
    }
    lvmps_diag_clear(&d);
    err = rv->ops->list_report_items(rv->ops->ctx, rev_id, arr, 16u, &n, &d);
    if (err != LV_OK) {
        return -2;
    }
    for (uint32_t i = 0u; i < n && i < 16u; i++) {
        if (arr[i].contribution_id == cid) {
            *out = arr[i];
            return 0;
        }
    }
    return -1;
}

int main(void) {
    const char *backend = getenv("M5_BACKEND");
    m5_ctx c;
    m5_rev rv;
    lv_revocation_report rep, pr;
    lv_diag d, pd;
    lv_err err;

    m5_init(&c, "M5-P08", backend != NULL ? backend : "real-abi");
    m5_rev_init(&rv);
    if (rv.ops == NULL) {
        m5_blocked(&c, "p08.ops", "lvmps_revocation_ops_v1 absent");
        return m5_finish(&c);
    }
    err = m5_rev_configure_custom(&rv, 8u, 16u, 0u, 8u, 9);
    m5_check(&c, "nocomp.configure_without_compensate_hook", err == LV_OK,
             "err=%u detail=%s", err,
             rv.diag.detail != NULL ? rv.diag.detail : "");
    if (err != LV_OK) {
        return m5_finish(&c);
    }
    m5_check(&c, "nocomp.template",
             m5_ed_add_template(&rv.ed, 1000u, 1u, LV_EFFECT_IN_BOUND,
                                LV_EFFECT_DISPOSAL_INVERSE, LV_EFFECT_STATE,
                                m5_cell(0u, 0u, 0u)) == LV_OK,
             "in-bound template");
    m5_check(&c, "nocomp.items",
             add_item(&rv, 1u, m5_cell(700u, 999u, 1u)) == LV_OK &&
                 add_item(&rv, 2u, m5_cell(600u, 10u, 1u)) == LV_OK,
             "foreign item 1 + in-bound item 2");
    /* foreign item, no compensate hook -> REFUSED compensation_unavailable, zero dispose */
    {
        uint64_t sel[1] = {1u};
        lv_revocation_request req;
        lv_revocation_item it;
        int r;
        memset(&it, 0, sizeof(it));
        m5_rev_req_init(&rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, 9501u);
        req.contributions = sel;
        req.contribution_count = 1u;
        err = m5_rev_begin(&rv, &req, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            r = report_item(&rv, rep.revocation_id, 1u, &it);
            m5_check(&c, "nocomp.foreign_refused_compensation_unavailable",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_FAILED &&
                         pr.complete == 0u && pr.undone == 0u && pr.refused == 1u &&
                         m5_ed_calls(&rv.ed, 1u) == 0 && rv.comp_calls == 0u &&
                         r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                         it.basis != NULL &&
                         strcmp(it.basis, LVMPS_REVOCATION_BASIS_COMPENSATION_UNAVAILABLE) == 0,
                     "re=%u phase=%u complete=%u refused=%u calls1=%d compHook=%llu cat=%u basis=%s",
                     re, pr.phase, pr.complete, pr.refused, m5_ed_calls(&rv.ed, 1u),
                     (unsigned long long)rv.comp_calls, r == 0 ? it.category : 0u,
                     r == 0 && it.basis != NULL ? it.basis : "N/A");
        }
    }
    /* in-bound item still works without the optional compensate hook */
    {
        uint64_t sel[1] = {2u};
        lv_revocation_request req;
        m5_rev_req_init(&rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, 9502u);
        req.contributions = sel;
        req.contribution_count = 1u;
        err = m5_rev_begin(&rv, &req, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "nocomp.inbound_still_disposes_and_completes",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         pr.complete == 1u && pr.undone == 1u &&
                         m5_ed_calls(&rv.ed, 2u) == 1,
                     "re=%u phase=%u complete=%u undone=%u calls2=%d", re, pr.phase,
                     pr.complete, pr.undone, m5_ed_calls(&rv.ed, 2u));
        }
    }
    return m5_finish(&c);
}
