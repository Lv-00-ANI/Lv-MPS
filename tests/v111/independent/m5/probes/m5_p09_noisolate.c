/* M5-P09 independent probe: revocation configured WITHOUT the optional isolate
 * hook: ISOLATE policy (unproven independence) and shared-write ISOLATE must
 * fail closed (FAILED, basis isolate_unavailable), never claim ISOLATED and
 * never dispose as a substitute. */
#define _POSIX_C_SOURCE 200809L
#include "m5_probe_common.h"
#include "m5_model.h"
#include "m5_rev_fixture.h"

#include <lvmps/kernel/revocation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DOMAIN_ID UINT64_C(8000)
#define EXECGEN UINT64_C(7)

static lv_err add_item(m5_rev *rv, uint64_t id, uint32_t flags) {
    m5_ed_item_spec s;
    memset(&s, 0, sizeof(s));
    s.id = id;
    s.domain_id = DOMAIN_ID;
    s.execgen = EXECGEN;
    s.domain = m5_cell(600u, 10u, 1u);
    s.instance = s.domain;
    s.resource_owner = s.domain;
    s.template_id = UINT64_C(1000);
    s.template_version = 1u;
    s.op = m5_op(UINT64_C(0x4d355713), id);
    s.target = "m5v-target";
    s.dedup = "m5v-dedup";
    s.flags = flags;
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

    m5_init(&c, "M5-P09", backend != NULL ? backend : "real-abi");
    m5_rev_init(&rv);
    if (rv.ops == NULL) {
        m5_blocked(&c, "p09.ops", "lvmps_revocation_ops_v1 absent");
        return m5_finish(&c);
    }
    err = m5_rev_configure_custom(&rv, 8u, 16u, 0u, 8u, 7);
    m5_check(&c, "noiso.configure_without_isolate_hook", err == LV_OK,
             "err=%u detail=%s", err,
             rv.diag.detail != NULL ? rv.diag.detail : "");
    if (err != LV_OK) {
        return m5_finish(&c);
    }
    m5_check(&c, "noiso.template",
             m5_ed_add_template(&rv.ed, 1000u, 1u, LV_EFFECT_IN_BOUND,
                                LV_EFFECT_DISPOSAL_INVERSE, LV_EFFECT_STATE,
                                m5_cell(0u, 0u, 0u)) == LV_OK,
             "in-bound template");
    m5_check(&c, "noiso.items",
             add_item(&rv, 1u, 0u) == LV_OK && add_item(&rv, 2u, 0u) == LV_OK &&
                 add_item(&rv, 3u, LV_CONTRIBUTION_FLAG_SHARED_WRITE) == LV_OK,
             "selected 1, unselected 2, shared-write 3");
    /* ISOLATE policy with unproven independence and no isolate hook */
    {
        uint64_t sel[1] = {1u};
        lv_revocation_policy iso = m5_rev_policy(
            (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE,
            (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE, 0u);
        lv_revocation_item it;
        int r;
        memset(rv.indep, 0, sizeof(rv.indep));
        m5_ev_set(&rv.indep[0], 1u, 2u, DOMAIN_ID, EXECGEN);
        rv.indep[0].status = (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
        rv.indep_n = 1u;
        rv.indep_out_count = 1u;
        rv.indep_remaining = 1u;
        rv.indep_required = 1u;
        rv.indep_covered = 1u;
        {
            lv_revocation_request req;
            m5_rev_req_init(&rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, 9601u);
            req.contributions = sel;
            req.contribution_count = 1u;
            req.policy = &iso;
            err = m5_rev_begin(&rv, &req, &rep, &d);
        }
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            r = report_item(&rv, rep.revocation_id, 1u, &it);
            m5_check(&c, "noiso.independence_isolate_unavailable_failed",
                     err == LV_OK && (re == LV_OK || re == LV_E_NOT_READY) &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_FAILED &&
                         pr.complete == 0u && pr.undone == 0u &&
                         m5_ed_calls(&rv.ed, 1u) == 0 &&
                         r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                         it.basis != NULL &&
                         strcmp(it.basis, LVMPS_REVOCATION_BASIS_ISOLATE_UNAVAILABLE) == 0,
                     "re=%u phase=%u verdict=%u complete=%u calls1=%d cat=%u basis=%s",
                     re, pr.phase, pr.verdict, pr.complete, m5_ed_calls(&rv.ed, 1u),
                     r == 0 ? it.category : 0u,
                     r == 0 && it.basis != NULL ? it.basis : "N/A");
        }
    }
    /* shared-write ISOLATE with no isolate hook */
    {
        uint64_t sel[1] = {3u};
        lv_revocation_policy iso = m5_rev_policy(
            (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY,
            (uint32_t)LV_REVOCATION_SHARED_WRITE_ISOLATE, 0u);
        lv_revocation_item it;
        int r;
        lv_revocation_request req;
        memset(&it, 0, sizeof(it));
        rv.indep_n = 0u;
        rv.indep_out_count = 0u;
        rv.indep_remaining = 0u;
        rv.indep_required = 0u;
        rv.indep_covered = 0u;
        m5_rev_req_init(&rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, 9602u);
        req.contributions = sel;
        req.contribution_count = 1u;
        req.policy = &iso;
        err = m5_rev_begin(&rv, &req, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            r = report_item(&rv, rep.revocation_id, 3u, &it);
            m5_check(&c, "noiso.shared_write_isolate_unavailable_failed",
                     err == LV_OK && (re == LV_OK || re == LV_E_NOT_READY) &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_FAILED &&
                         pr.complete == 0u && pr.undone == 0u &&
                         m5_ed_calls(&rv.ed, 3u) == 0 &&
                         r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                         it.basis != NULL &&
                         strcmp(it.basis, LVMPS_REVOCATION_BASIS_ISOLATE_UNAVAILABLE) == 0,
                     "re=%u phase=%u verdict=%u complete=%u calls3=%d cat=%u basis=%s",
                     re, pr.phase, pr.verdict, pr.complete, m5_ed_calls(&rv.ed, 3u),
                     r == 0 ? it.category : 0u,
                     r == 0 && it.basis != NULL ? it.basis : "N/A");
        }
    }
    return m5_finish(&c);
}
