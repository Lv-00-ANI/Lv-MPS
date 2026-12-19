/* M5-P05 independent probe: revocation dependency ordering/pause/cycles,
 * cross-domain compensation-only routing, four-column report/verdict mapping,
 * unknown-not-done, export/resume integrity and real deps drain barrier (O5). */
#define _POSIX_C_SOURCE 200809L
#include "m5_probe_common.h"
#include "m5_model.h"
#include "m5_rev_fixture.h"
#include "m5_deps_fixture.h"

#include <lvmps/kernel/revocation.h>
#include <lvmps/kernel/effect.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DOMAIN_ID UINT64_C(8000)
#define EXECGEN UINT64_C(7)
#define T_IN UINT64_C(1000)
#define T_OOB UINT64_C(1001)
#define T_FOREIGN UINT64_C(1002)
#define T_EXTERNAL UINT64_C(1003)

static lv_cell_id g_dom;
static lv_cell_id g_other;

static lv_err add_item(m5_rev *rv, uint64_t id, uint64_t tmpl, lv_cell_id owner,
                       uint32_t state, uint32_t flags, uint64_t handover) {
    m5_ed_item_spec s;
    memset(&s, 0, sizeof(s));
    s.id = id;
    s.domain_id = DOMAIN_ID;
    s.execgen = EXECGEN;
    s.domain = g_dom;
    s.task = m5_cell(0u, 0u, 0u);
    s.instance = g_dom;
    s.resource_owner = owner;
    s.template_id = tmpl;
    s.template_version = 1u;
    s.op = m5_op(UINT64_C(0x4d355711), id);
    s.target = "m5v-target";
    s.dedup = "m5v-dedup";
    s.flags = flags;
    s.state = state;
    s.handover_ref = handover;
    return m5_ed_add_item(&rv->ed, &s);
}

static int report_item(m5_rev *rv, uint64_t rev_id, uint64_t cid,
                       lv_revocation_item *out) {
    lv_revocation_item arr[96];
    uint32_t n = 0u;
    lv_diag d;
    lv_err err;
    memset(arr, 0, sizeof(arr));
    for (int i = 0; i < 96; i++) {
        arr[i].struct_size = (uint32_t)sizeof(arr[i]);
    }
    lvmps_diag_clear(&d);
    err = rv->ops->list_report_items(rv->ops->ctx, rev_id, arr, 96u, &n, &d);
    if (err != LV_OK) {
        return -2;
    }
    for (uint32_t i = 0u; i < n && i < 96u; i++) {
        if (arr[i].contribution_id == cid) {
            *out = arr[i];
            return 0;
        }
    }
    return -1;
}

static lv_err begin_sel(m5_rev *rv, const uint64_t *sel, uint32_t n,
                        const lv_revocation_policy *pol, uint64_t seq,
                        lv_revocation_report *rep, lv_diag *d) {
    lv_revocation_request req;
    m5_rev_req_init(rv, &req, (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS, seq);
    req.contributions = sel;
    req.contribution_count = n;
    req.policy = pol;
    return m5_rev_begin(rv, &req, rep, d);
}

static bool has_u64(const uint64_t *arr, uint32_t n, uint64_t v) {
    for (uint32_t i = 0u; i < n; i++) {
        if (arr[i] == v) {
            return true;
        }
    }
    return false;
}

static int pos_of(const m5_ed *ed, uint64_t id) {
    for (int i = 0; i < ed->dispose_order_n; i++) {
        if (ed->dispose_order[i] == id) {
            return i;
        }
    }
    return -1;
}

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}
static uint64_t rd_u64(const uint8_t *p) {
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}

int main(void) {
    const char *backend = getenv("M5_BACKEND");
    m5_ctx c;
    m5_rev rv;
    m5_deps_fx dfx;
    lv_revocation_report rep, pr;
    lv_diag d, pd;
    lv_err err;
    bool deps_ok = false;
    int base_comp;
    int base_query;

    m5_init(&c, "M5-P05", backend != NULL ? backend : "real-abi");
    m5_rev_init(&rv);
    g_dom = m5_cell(600u, 10u, 1u);
    g_other = m5_cell(700u, 999u, 1u);
    if (rv.ops == NULL) {
        m5_blocked(&c, "p05.ops", "lvmps_revocation_ops_v1 absent");
        return m5_finish(&c);
    }
    if (m5_deps_open(&dfx, 64u, 32u, 32u) == 0) {
        deps_ok = true;
    }
    err = m5_rev_configure(&rv);
    m5_check(&c, "p05.configure", err == LV_OK, "err=%u detail=%s", err,
             rv.diag.detail != NULL ? rv.diag.detail : "");
    if (err != LV_OK) {
        return m5_finish(&c);
    }
    m5_check(&c, "fx.templates",
             m5_ed_add_template(&rv.ed, T_IN, 1u, LV_EFFECT_IN_BOUND,
                                LV_EFFECT_DISPOSAL_INVERSE, LV_EFFECT_STATE,
                                m5_cell(0u, 0u, 0u)) == LV_OK &&
                 m5_ed_add_template(&rv.ed, T_OOB, 1u, LV_EFFECT_OUT_OF_BOUND,
                                    LV_EFFECT_DISPOSAL_COMPENSATION, LV_EFFECT_STATE,
                                    m5_cell(0u, 0u, 0u)) == LV_OK &&
                 m5_ed_add_template(&rv.ed, T_FOREIGN, 1u, LV_EFFECT_IN_BOUND,
                                    LV_EFFECT_DISPOSAL_INVERSE, LV_EFFECT_STATE,
                                    g_other) == LV_OK &&
                 m5_ed_add_template(&rv.ed, T_EXTERNAL, 1u, LV_EFFECT_OUT_OF_BOUND,
                                    LV_EFFECT_DISPOSAL_COMPENSATION, LV_EFFECT_EXTERNAL,
                                    m5_cell(0u, 0u, 0u)) == LV_OK,
             "four templates");
    {
        struct { uint64_t id; uint64_t tmpl; lv_cell_id owner; uint32_t flags; } items[] = {
            {30u, T_IN, g_dom, 0u}, {31u, T_IN, g_dom, 0u}, {32u, T_IN, g_dom, 0u},
            {33u, T_IN, g_dom, 0u}, {34u, T_IN, g_dom, 0u}, {35u, T_IN, g_dom, 0u},
            {36u, T_IN, g_dom, 0u}, {37u, T_IN, g_dom, 0u},
            {40u, T_IN, g_dom, 0u}, {41u, T_IN, g_dom, 0u},
            {42u, T_IN, g_dom, 0u}, {43u, T_IN, g_dom, 0u},
            {44u, T_IN, g_dom, 0u}, {45u, T_IN, g_dom, 0u},
            {50u, T_IN, g_other, 0u}, {51u, T_FOREIGN, g_dom, 0u},
            {52u, T_EXTERNAL, g_dom, 0u}, {53u, T_IN, g_other, 0u},
            {54u, T_IN, g_other, 0u}, {55u, T_IN, g_other, 0u},
            {56u, T_IN, g_other, 0u}, {57u, T_OOB, g_dom, 0u},
            {58u, T_OOB, g_dom, 0u}, {59u, T_IN, g_other, 0u},
            {60u, T_IN, g_dom, LV_CONTRIBUTION_FLAG_TRANSFERRED},
            {61u, T_IN, g_dom, 0u}, {62u, T_IN, g_dom, 0u},
            {63u, T_IN, g_dom, 0u}, {64u, T_IN, g_dom, 0u}, {65u, T_IN, g_dom, 0u},
            {66u, T_IN, g_dom, 0u}, {67u, T_IN, g_dom, 0u}, {68u, T_IN, g_dom, 0u},
            {69u, T_IN, g_dom, 0u}, {70u, T_IN, g_dom, 0u}, {71u, T_IN, g_dom, 0u},
            {80u, T_IN, g_other, 0u}, {90u, T_IN, g_dom, 0u}, {91u, T_IN, g_dom, 0u},
        };
        bool all = true;
        for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
            uint32_t st = LV_CONTRIBUTION_APPLIED;
            uint64_t ho = 0u;
            if (items[i].id == 60u) { ho = 77u; }
            if (items[i].id == 61u) { st = LV_CONTRIBUTION_UNDONE; }
            if (items[i].id == 62u) { st = LV_CONTRIBUTION_REGISTERED; }
            if (add_item(&rv, items[i].id, items[i].tmpl, items[i].owner, st,
                         items[i].flags, ho) != LV_OK) {
                all = false;
            }
        }
        m5_check(&c, "fx.items_created", all, "%zu items", sizeof(items) / sizeof(items[0]));
    }

    /* ---- A1. dependency ordering: dependent before dependency ---- */
    {
        uint64_t sel[3] = {30u, 31u, 32u};
        lv_contribution_dep dx = {31u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
        lv_contribution_dep dy = {32u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
        m5_ed_set_deps(&rv.ed, 30u, &dx, 1);
        m5_ed_set_deps(&rv.ed, 31u, &dy, 1);
        err = begin_sel(&rv, sel, 3u, NULL, 9401u, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            int p30 = pos_of(&rv.ed, 30u), p31 = pos_of(&rv.ed, 31u), p32 = pos_of(&rv.ed, 32u);
            m5_check(&c, "order.dependent_first_topological",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         pr.complete == 1u && pr.undone == 3u &&
                         p30 >= 0 && p31 >= 0 && p32 >= 0 && p30 < p31 && p31 < p32,
                     "re=%u phase=%u complete=%u undone=%u pos=%d,%d,%d", re, pr.phase,
                     pr.complete, pr.undone, p30, p31, p32);
        }
    }
    /* ---- A2. dependency pause on unknown; external evidence continues ---- */
    {
        uint64_t sel[3] = {33u, 34u, 35u};
        lv_contribution_dep dx = {34u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
        m5_ed_set_deps(&rv.ed, 33u, &dx, 1);
        m5_ed_set_mode(&rv.ed, 33u, M5_ED_UNKNOWN);
        err = begin_sel(&rv, sel, 3u, NULL, 9402u, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            lv_revocation_item i33, i34, i35;
            int r33 = report_item(&rv, rep.revocation_id, 33u, &i33);
            int r34 = report_item(&rv, rep.revocation_id, 34u, &i34);
            int r35 = report_item(&rv, rep.revocation_id, 35u, &i35);
            m5_check(&c, "pause.dependency_pending_blocks_dependency",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_PENDING &&
                         pr.complete == 0u && pr.undone == 1u && pr.pending >= 2u &&
                         m5_ed_calls(&rv.ed, 33u) == 1 && m5_ed_calls(&rv.ed, 34u) == 0 &&
                         m5_ed_calls(&rv.ed, 35u) == 1 &&
                         r33 == 0 && i33.category == (uint32_t)LV_REVOCATION_CAT_PENDING &&
                         r34 == 0 && i34.category == (uint32_t)LV_REVOCATION_CAT_PENDING &&
                         i34.basis != NULL &&
                         strcmp(i34.basis, LVMPS_REVOCATION_BASIS_DEPENDENCY_PENDING) == 0 &&
                         r35 == 0 && i35.category == (uint32_t)LV_REVOCATION_CAT_UNDONE,
                     "re=%u phase=%u complete=%u undone=%u pending=%u calls33/34/35=%d/%d/%d i34cat=%u i34basis=%s",
                     re, pr.phase, pr.complete, pr.undone, pr.pending,
                     m5_ed_calls(&rv.ed, 33u), m5_ed_calls(&rv.ed, 34u),
                     m5_ed_calls(&rv.ed, 35u), r34 == 0 ? i34.category : 0u,
                     r34 == 0 && i34.basis != NULL ? i34.basis : "N/A");
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "pause.unknown_not_retried_blindly",
                     re == LV_OK && pr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                         pr.complete == 0u && m5_ed_calls(&rv.ed, 33u) == 1 &&
                         m5_ed_calls(&rv.ed, 34u) == 0 && m5_ed_calls(&rv.ed, 35u) == 1,
                     "re=%u phase=%u calls33/34/35=%d/%d/%d", re, pr.phase,
                     m5_ed_calls(&rv.ed, 33u), m5_ed_calls(&rv.ed, 34u),
                     m5_ed_calls(&rv.ed, 35u));
            m5_ed_set_mode(&rv.ed, 33u, M5_ED_OK);
            m5_ed_set_state(&rv.ed, 33u, LV_CONTRIBUTION_APPLIED);
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "pause.resolved_unknown_continues_and_settles",
                     re == LV_OK && pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         pr.complete == 1u && m5_ed_calls(&rv.ed, 33u) == 2 &&
                         m5_ed_calls(&rv.ed, 34u) == 1 && m5_ed_calls(&rv.ed, 35u) == 1 &&
                         pr.undone == 3u && pr.skipped == 0u,
                     "re=%u phase=%u complete=%u undone=%u skipped=%u calls33/34/35=%d/%d/%d",
                     re, pr.phase, pr.complete, pr.undone, pr.skipped,
                     m5_ed_calls(&rv.ed, 33u), m5_ed_calls(&rv.ed, 34u),
                     m5_ed_calls(&rv.ed, 35u));
            {
                lv_revocation_item i35b;
                int rb = report_item(&rv, rep.revocation_id, 35u, &i35b);
                m5_check(&c, "run.terminal_item_stays_undone_no_reexecution",
                         rb == 0 && i35b.category == (uint32_t)LV_REVOCATION_CAT_UNDONE &&
                             m5_ed_calls(&rv.ed, 35u) == 1,
                         "rb=%d cat=%u calls35=%d", rb,
                         rb == 0 ? i35b.category : 0u, m5_ed_calls(&rv.ed, 35u));
            }
        }
    }
    /* ---- A3. refused dependency propagates ---- */
    {
        uint64_t sel[2] = {36u, 37u};
        lv_contribution_dep dx = {37u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
        m5_ed_set_deps(&rv.ed, 36u, &dx, 1);
        m5_ed_set_mode(&rv.ed, 36u, M5_ED_REFUSED);
        err = begin_sel(&rv, sel, 2u, NULL, 9403u, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            lv_revocation_item i36, i37;
            int r36 = report_item(&rv, rep.revocation_id, 36u, &i36);
            int r37 = report_item(&rv, rep.revocation_id, 37u, &i37);
            m5_check(&c, "pause.refused_dependency_refuses_dependent",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                         pr.complete == 0u && m5_ed_calls(&rv.ed, 37u) == 0 &&
                         r36 == 0 && i36.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                         r37 == 0 && i37.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                         i37.basis != NULL &&
                         strcmp(i37.basis, LVMPS_REVOCATION_BASIS_DEPENDENCY_NOT_RESTORED) == 0,
                     "re=%u phase=%u complete=%u calls37=%d i37cat=%u basis=%s", re,
                     pr.phase, pr.complete, m5_ed_calls(&rv.ed, 37u),
                     r37 == 0 ? i37.category : 0u,
                     r37 == 0 && i37.basis != NULL ? i37.basis : "N/A");
        }
    }
    /* ---- A4. dependency cycle: DENY refuses with chain; ISOLATE isolates ---- */
    {
        uint64_t sel[2] = {40u, 41u};
        lv_contribution_dep dp = {41u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
        lv_contribution_dep dq = {40u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
        m5_ed_set_deps(&rv.ed, 40u, &dp, 1);
        m5_ed_set_deps(&rv.ed, 41u, &dq, 1);
        err = begin_sel(&rv, sel, 2u, NULL, 9404u, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            lv_revocation_item i40;
            int r = report_item(&rv, rep.revocation_id, 40u, &i40);
            m5_check(&c, "cycle.deny_refused_with_chain",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED &&
                         pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_REFUSED &&
                         pr.complete == 0u && pr.undone == 0u &&
                         pr.cycle_len == 2u && has_u64(pr.cycle_ids, pr.cycle_len, 40u) &&
                         has_u64(pr.cycle_ids, pr.cycle_len, 41u) &&
                         m5_ed_calls(&rv.ed, 40u) == 0 && m5_ed_calls(&rv.ed, 41u) == 0 &&
                         r == 0 && i40.basis != NULL &&
                         strcmp(i40.basis, LVMPS_REVOCATION_BASIS_DEPENDENCY_CYCLE) == 0,
                     "re=%u phase=%u verdict=%u cycle_len=%u ids=%llu,%llu basis=%s",
                     re, pr.phase, pr.verdict, pr.cycle_len,
                     (unsigned long long)pr.cycle_ids[0],
                     (unsigned long long)pr.cycle_ids[1],
                     r == 0 && i40.basis != NULL ? i40.basis : "N/A");
        }
        {
            uint64_t sel2[2] = {42u, 43u};
            lv_contribution_dep dp2 = {43u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
            lv_contribution_dep dq2 = {42u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
            lv_revocation_policy iso = m5_rev_policy(
                (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE,
                (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE, 0u);
            uint64_t iso_before = rv.isolate_calls;
            m5_ed_set_deps(&rv.ed, 42u, &dp2, 1);
            m5_ed_set_deps(&rv.ed, 43u, &dq2, 1);
            err = begin_sel(&rv, sel2, 2u, &iso, 9405u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                m5_check(&c, "cycle.isolate_policy_isolates_no_dispose",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_ISOLATED &&
                             pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_ISOLATED &&
                             pr.complete == 0u && pr.undone == 0u &&
                             rv.isolate_calls == iso_before + 1u &&
                             rv.isolate_mode == LV_REVOCATION_ISOLATE_COMBINATION &&
                             has_u64(rv.isolate_ids, rv.isolate_n, 42u) &&
                             has_u64(rv.isolate_ids, rv.isolate_n, 43u) &&
                             m5_ed_calls(&rv.ed, 42u) == 0 && m5_ed_calls(&rv.ed, 43u) == 0,
                         "re=%u phase=%u verdict=%u iso_calls=%llu mode=%u n=%u",
                         re, pr.phase, pr.verdict,
                         (unsigned long long)rv.isolate_calls, rv.isolate_mode,
                         rv.isolate_n);
            }
        }
        {
            uint64_t sel3[1] = {44u};
            lv_contribution_dep dout = {45u, (uint32_t)LV_EFFECT_DEP_DEPENDS_ON, 0u};
            m5_ed_set_deps(&rv.ed, 44u, &dout, 1);
            err = begin_sel(&rv, sel3, 1u, NULL, 9406u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                m5_check(&c, "order.dependency_outside_selected_allowed",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.complete == 1u && pr.undone == 1u &&
                             m5_ed_calls(&rv.ed, 44u) == 1 &&
                             m5_ed_calls(&rv.ed, 45u) == 0,
                         "re=%u phase=%u complete=%u calls44/45=%d/%d", re, pr.phase,
                         pr.complete, m5_ed_calls(&rv.ed, 44u),
                         m5_ed_calls(&rv.ed, 45u));
            }
        }
    }

    /* ---- B. cross-domain/external compensation only ---- */
    {
        struct { uint64_t cid; uint64_t seq; const char *tag; } cases[] = {
            {50u, 9410u, "cross.foreign_owner_compensates_without_dispose"},
            {51u, 9411u, "cross.foreign_template_compensates_without_dispose"},
            {52u, 9412u, "cross.external_effect_compensates_without_dispose"},
        };
        rv.comp_mode = 0;
        rv.comp_evidence = 1;
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            uint64_t sel[1] = {cases[i].cid};
            int cb = (int)rv.comp_calls;
            err = begin_sel(&rv, sel, 1u, NULL, cases[i].seq, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                lv_revocation_item it;
                int r = report_item(&rv, rep.revocation_id, cases[i].cid, &it);
                uint32_t est = m5_ed_get_state(&rv.ed, cases[i].cid);
                m5_check(&c, cases[i].tag,
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_COMPLETE &&
                             pr.complete == 1u && pr.compensated == 1u &&
                             pr.undone == 0u && pr.items_total == 1u &&
                             m5_ed_calls(&rv.ed, cases[i].cid) == 0 &&
                             (int)rv.comp_calls > cb && r == 0 &&
                             it.category == (uint32_t)LV_REVOCATION_CAT_COMPENSATED &&
                             it.evidence.len > 0u && est == (uint32_t)LV_CONTRIBUTION_APPLIED,
                         "re=%u phase=%u verdict=%u complete=%u comp=%u undone=%u calls=%d compCalls=%d->%llu cat=%u est=%u",
                         re, pr.phase, pr.verdict, pr.complete, pr.compensated,
                         pr.undone, m5_ed_calls(&rv.ed, cases[i].cid), cb,
                         (unsigned long long)rv.comp_calls,
                         r == 0 ? it.category : 0u, est);
            }
        }
        /* compensated without evidence -> PENDING, never complete */
        {
            uint64_t sel[1] = {53u};
            rv.comp_mode = 0;
            rv.comp_evidence = 0;
            err = begin_sel(&rv, sel, 1u, NULL, 9413u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                lv_revocation_item it;
                int r = report_item(&rv, rep.revocation_id, 53u, &it);
                m5_check(&c, "cross.compensated_without_evidence_stays_pending",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                             pr.complete == 0u && pr.compensated == 0u &&
                             pr.pending == 1u && pr.verdict == (uint32_t)LV_REVOCATION_VERDICT_PENDING &&
                             r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_PENDING &&
                             it.basis != NULL &&
                             strcmp(it.basis, LVMPS_REVOCATION_BASIS_COMPENSATION_PENDING) == 0 &&
                             m5_ed_calls(&rv.ed, 53u) == 0,
                         "re=%u phase=%u complete=%u compensated=%u pending=%u basis=%s",
                         re, pr.phase, pr.complete, pr.compensated, pr.pending,
                         r == 0 && it.basis != NULL ? it.basis : "N/A");
            }
            rv.comp_evidence = 1;
        }
        /* pending then external query confirms COMPENSATED with evidence */
        {
            uint64_t sel[1] = {54u};
            lv_revocation_policy rpol = m5_rev_policy(
                (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY,
                (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE, 2u);
            rv.comp_mode = 1;
            err = begin_sel(&rv, sel, 1u, &rpol, 9414u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                m5_check(&c, "cross.adapter_pending_retains_responsibility",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                             pr.complete == 0u && pr.pending == 1u && pr.compensated == 0u &&
                             m5_ed_calls(&rv.ed, 54u) == 0,
                         "re=%u phase=%u complete=%u pending=%u", re, pr.phase,
                         pr.complete, pr.pending);
                base_comp = (int)rv.comp_calls;
                base_query = (int)rv.query_calls;
                rv.query_mode = 0;
                rv.query_evidence = 1;
                re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                m5_check(&c, "cross.query_confirmed_compensated_completes_without_retry",
                         re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.complete == 1u && pr.compensated == 1u &&
                             pr.pending == 0u && (int)rv.query_calls > base_query &&
                             (int)rv.comp_calls == base_comp &&
                             m5_ed_calls(&rv.ed, 54u) == 0,
                         "re=%u phase=%u complete=%u compensated=%u pending=%u q=%d->%llu comp=%d->%llu",
                         re, pr.phase, pr.complete, pr.compensated, pr.pending,
                         base_query, (unsigned long long)rv.query_calls, base_comp,
                         (unsigned long long)rv.comp_calls);
            }
        }
        /* refuted / failed adapter outcomes */
        {
            uint64_t sel[1] = {55u};
            rv.comp_mode = 2;
            err = begin_sel(&rv, sel, 1u, NULL, 9415u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                lv_revocation_item it;
                int r = report_item(&rv, rep.revocation_id, 55u, &it);
                m5_check(&c, "cross.adapter_refused_reports_failed",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                             pr.complete == 0u && pr.refused == 1u && pr.undone == 0u &&
                             r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                             it.basis != NULL &&
                             strcmp(it.basis, LVMPS_REVOCATION_BASIS_COMPENSATION_REFUSED) == 0,
                         "re=%u phase=%u complete=%u refused=%u cat=%u basis=%s", re,
                         pr.phase, pr.complete, pr.refused,
                         r == 0 ? it.category : 0u,
                         r == 0 && it.basis != NULL ? it.basis : "N/A");
            }
        }
        {
            uint64_t sel[1] = {56u};
            rv.comp_mode = 3;
            err = begin_sel(&rv, sel, 1u, NULL, 9416u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                lv_revocation_item it;
                int r = report_item(&rv, rep.revocation_id, 56u, &it);
                m5_check(&c, "cross.adapter_failed_reports_residual",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                             pr.complete == 0u && pr.residual == 1u && pr.undone == 0u &&
                             r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_RESIDUAL &&
                             it.basis != NULL &&
                             strcmp(it.basis, LVMPS_REVOCATION_BASIS_RESIDUAL) == 0,
                         "re=%u phase=%u complete=%u residual=%u cat=%u basis=%s", re,
                         pr.phase, pr.complete, pr.residual,
                         r == 0 ? it.category : 0u,
                         r == 0 && it.basis != NULL ? it.basis : "N/A");
            }
        }
        /* pending with unconfirmed query: bounded, never blind re-compensate */
        {
            uint64_t sel[1] = {59u};
            lv_revocation_policy pol = m5_rev_policy(
                (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY,
                (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE, 1u);
            int cb, qb;
            rv.comp_mode = 1;
            rv.query_mode = 2;
            err = begin_sel(&rv, sel, 1u, &pol, 9417u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                cb = (int)rv.comp_calls;
                re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                qb = (int)rv.query_calls;
                m5_check(&c, "cross.pending_unknown_query_never_blind_recompensates",
                         err == LV_OK && re == LV_OK && cb >= 1 &&
                             (int)rv.comp_calls == cb &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                             pr.complete == 0u && pr.pending == 1u && qb >= 1,
                         "re=%u phase=%u complete=%u comp_calls=%d->%llu queries=%d",
                         re, pr.phase, pr.complete, cb,
                         (unsigned long long)rv.comp_calls, qb);
            }
        }
        /* same-domain OOB -> effects->dispose forward compensation, never undone */
        {
            uint64_t sel[1] = {57u};
            rv.comp_mode = 0;
            base_comp = (int)rv.comp_calls;
            err = begin_sel(&rv, sel, 1u, NULL, 9420u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                lv_revocation_item it;
                int r = report_item(&rv, rep.revocation_id, 57u, &it);
                m5_check(&c, "oob.same_domain_forward_compensation_not_undone",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.complete == 1u && pr.compensated == 1u && pr.undone == 0u &&
                             m5_ed_calls(&rv.ed, 57u) == 1 &&
                             (int)rv.comp_calls == base_comp && r == 0 &&
                             it.category == (uint32_t)LV_REVOCATION_CAT_COMPENSATED &&
                             it.evidence.len > 0u,
                         "re=%u phase=%u complete=%u compensated=%u undone=%u calls57=%d compHook=%d->%llu cat=%u",
                         re, pr.phase, pr.complete, pr.compensated, pr.undone,
                         m5_ed_calls(&rv.ed, 57u), base_comp,
                         (unsigned long long)rv.comp_calls,
                         r == 0 ? it.category : 0u);
            }
        }
        /* same-domain OOB forward entry unavailable -> reroute to adapter */
        {
            uint64_t sel[1] = {58u};
            rv.comp_mode = 0;
            rv.comp_evidence = 1;
            m5_ed_set_mode(&rv.ed, 58u, M5_ED_EXTERNAL_FORWARD);
            base_comp = (int)rv.comp_calls;
            err = begin_sel(&rv, sel, 1u, NULL, 9421u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                lv_revocation_item it;
                int r = report_item(&rv, rep.revocation_id, 58u, &it);
                m5_check(&c, "oob.forward_unavailable_reroutes_to_adapter",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.complete == 1u && pr.compensated == 1u && pr.undone == 0u &&
                             m5_ed_calls(&rv.ed, 58u) == 1 &&
                             (int)rv.comp_calls > base_comp && r == 0 &&
                             it.category == (uint32_t)LV_REVOCATION_CAT_COMPENSATED,
                         "re=%u phase=%u complete=%u compensated=%u undone=%u calls58=%d compHook=%d->%llu cat=%u",
                         re, pr.phase, pr.complete, pr.compensated, pr.undone,
                         m5_ed_calls(&rv.ed, 58u), base_comp,
                         (unsigned long long)rv.comp_calls,
                         r == 0 ? it.category : 0u);
            }
        }
    }

    /* ---- C. skip bases: takeover / already settled / unpublished ---- */
    {
        uint64_t sel[3] = {60u, 61u, 62u};
        rv.comp_mode = 0;
        err = begin_sel(&rv, sel, 3u, NULL, 9430u, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            lv_revocation_item i60, i61, i62;
            int r60 = report_item(&rv, rep.revocation_id, 60u, &i60);
            int r61 = report_item(&rv, rep.revocation_id, 61u, &i61);
            int r62 = report_item(&rv, rep.revocation_id, 62u, &i62);
            m5_check(&c, "skip.takeover_settled_unpublished_no_dispose",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         pr.complete == 1u && pr.undone == 0u && pr.skipped == 3u &&
                         m5_ed_calls(&rv.ed, 60u) == 0 && m5_ed_calls(&rv.ed, 61u) == 0 &&
                         m5_ed_calls(&rv.ed, 62u) == 0 && r60 == 0 && r61 == 0 && r62 == 0 &&
                         i60.category == (uint32_t)LV_REVOCATION_CAT_SKIPPED &&
                         i60.basis != NULL &&
                         strcmp(i60.basis, LVMPS_REVOCATION_BASIS_TAKEOVER) == 0 &&
                         i61.category == (uint32_t)LV_REVOCATION_CAT_SKIPPED &&
                         i61.basis != NULL &&
                         strcmp(i61.basis, LVMPS_REVOCATION_BASIS_ALREADY_SETTLED) == 0 &&
                         i62.category == (uint32_t)LV_REVOCATION_CAT_SKIPPED &&
                         i62.basis != NULL &&
                         strcmp(i62.basis, LVMPS_REVOCATION_BASIS_UNPUBLISHED) == 0 &&
                         i60.evidence.len > 0u && i61.evidence.len > 0u && i62.evidence.len > 0u,
                     "re=%u phase=%u complete=%u skipped=%u bases=%s/%s/%s calls=%d/%d/%d",
                     re, pr.phase, pr.complete, pr.skipped,
                     r60 == 0 && i60.basis != NULL ? i60.basis : "N/A",
                     r61 == 0 && i61.basis != NULL ? i61.basis : "N/A",
                     r62 == 0 && i62.basis != NULL ? i62.basis : "N/A",
                     m5_ed_calls(&rv.ed, 60u), m5_ed_calls(&rv.ed, 61u),
                     m5_ed_calls(&rv.ed, 62u));
        }
    }

    /* ---- D. effect outcome mapping / verification gates ---- */
    {
        struct { uint64_t cid; uint64_t seq; int mode; const char *tag; } claims[] = {
            {63u, 9440u, M5_ED_CLAIM_UNVERIFIED, "verify.unverified_claim_not_undone"},
            {64u, 9441u, M5_ED_CLAIM_NO_EVIDENCE, "verify.missing_evidence_not_undone"},
            {65u, 9442u, M5_ED_STATE_NOT_UPDATED, "verify.state_not_updated_not_undone"},
        };
        for (size_t i = 0; i < sizeof(claims) / sizeof(claims[0]); i++) {
            uint64_t sel[1] = {claims[i].cid};
            m5_ed_set_mode(&rv.ed, claims[i].cid, claims[i].mode);
            err = begin_sel(&rv, sel, 1u, NULL, claims[i].seq, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                lv_revocation_item it;
                int r = report_item(&rv, rep.revocation_id, claims[i].cid, &it);
                m5_check(&c, claims[i].tag,
                         err == LV_OK && re == LV_OK &&
                             pr.complete == 0u && pr.undone == 0u &&
                             pr.phase != (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             m5_ed_calls(&rv.ed, claims[i].cid) == 1 && r == 0 &&
                             it.category != (uint32_t)LV_REVOCATION_CAT_UNDONE &&
                             it.category != (uint32_t)LV_REVOCATION_CAT_SKIPPED,
                         "re=%u phase=%u complete=%u undone=%u cat=%u calls=%d",
                         re, pr.phase, pr.complete, pr.undone,
                         r == 0 ? it.category : 0u, m5_ed_calls(&rv.ed, claims[i].cid));
            }
        }
        /* ALREADY_DONE -> SKIPPED(already_done) with evidence; complete */
        {
            uint64_t sel[1] = {66u};
            lv_revocation_item it;
            m5_ed_set_mode(&rv.ed, 66u, M5_ED_ALREADY_DONE);
            err = begin_sel(&rv, sel, 1u, NULL, 9443u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                int r = report_item(&rv, rep.revocation_id, 66u, &it);
                m5_check(&c, "map.already_done_skipped_with_basis",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.complete == 1u && pr.skipped == 1u && pr.undone == 0u &&
                             r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_SKIPPED &&
                             it.basis != NULL &&
                             strcmp(it.basis, LVMPS_REVOCATION_BASIS_ALREADY_DONE) == 0 &&
                             it.evidence.len > 0u,
                         "phase=%u complete=%u skipped=%u cat=%u basis=%s ev=%zu", pr.phase,
                         pr.complete, pr.skipped, r == 0 ? it.category : 0u,
                         r == 0 && it.basis != NULL ? it.basis : "N/A",
                         r == 0 ? it.evidence.len : 0u);
            }
        }
        /* SKIPPED without evidence -> REFUSED(skip_unverified), failed */
        {
            uint64_t sel[1] = {67u};
            lv_revocation_item it;
            m5_ed_set_mode(&rv.ed, 67u, M5_ED_SKIPPED_NO_EVIDENCE);
            err = begin_sel(&rv, sel, 1u, NULL, 9444u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                int r = report_item(&rv, rep.revocation_id, 67u, &it);
                m5_check(&c, "map.unverified_skip_becomes_refused_failed",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                             pr.complete == 0u && pr.undone == 0u &&
                             pr.unverified_skipped >= 1u && pr.refused >= 1u &&
                             r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_REFUSED &&
                             it.basis != NULL &&
                             strcmp(it.basis, LVMPS_REVOCATION_BASIS_SKIP_UNVERIFIED) == 0,
                         "phase=%u complete=%u unverified=%u refused=%u cat=%u basis=%s",
                         pr.phase, pr.complete, pr.unverified_skipped, pr.refused,
                         r == 0 ? it.category : 0u,
                         r == 0 && it.basis != NULL ? it.basis : "N/A");
            }
        }
        /* FAILED with residual -> RESIDUAL; failed */
        {
            uint64_t sel[1] = {68u};
            lv_revocation_item it;
            m5_ed_set_mode(&rv.ed, 68u, M5_ED_FAILED_RESIDUAL);
            err = begin_sel(&rv, sel, 1u, NULL, 9445u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                int r = report_item(&rv, rep.revocation_id, 68u, &it);
                m5_check(&c, "map.failed_with_residual_is_residual_failed",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                             pr.complete == 0u && pr.residual == 1u && pr.undone == 0u &&
                             r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_RESIDUAL &&
                             it.basis != NULL &&
                             strcmp(it.basis, LVMPS_REVOCATION_BASIS_RESIDUAL) == 0,
                         "phase=%u complete=%u residual=%u cat=%u basis=%s", pr.phase,
                         pr.complete, pr.residual, r == 0 ? it.category : 0u,
                         r == 0 && it.basis != NULL ? it.basis : "N/A");
            }
        }
        {
            uint64_t sel[1] = {69u};
            lv_revocation_item it;
            m5_ed_set_mode(&rv.ed, 69u, M5_ED_PARTIAL);
            err = begin_sel(&rv, sel, 1u, NULL, 9446u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                int r = report_item(&rv, rep.revocation_id, 69u, &it);
                m5_check(&c, "map.partial_is_residual_failed",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_FAILED &&
                             pr.complete == 0u && pr.residual == 1u &&
                             r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_RESIDUAL,
                         "phase=%u complete=%u residual=%u cat=%u", pr.phase,
                         pr.complete, pr.residual, r == 0 ? it.category : 0u);
            }
        }
        /* UNKNOWN: no blind retry; after external evidence (state APPLIED) completes */
        {
            uint64_t sel[1] = {70u};
            m5_ed_set_mode(&rv.ed, 70u, M5_ED_UNKNOWN);
            err = begin_sel(&rv, sel, 1u, NULL, 9447u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                m5_check(&c, "unknown.not_reported_complete",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                             pr.complete == 0u && pr.pending == 1u && pr.undone == 0u &&
                             m5_ed_calls(&rv.ed, 70u) == 1,
                         "phase=%u complete=%u pending=%u calls70=%d", pr.phase,
                         pr.complete, pr.pending, m5_ed_calls(&rv.ed, 70u));
                re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                m5_check(&c, "unknown.no_blind_retry_stays_pending",
                         re == LV_OK && pr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                             pr.complete == 0u && m5_ed_calls(&rv.ed, 70u) == 1,
                         "phase=%u complete=%u calls70=%d", pr.phase, pr.complete,
                         m5_ed_calls(&rv.ed, 70u));
                m5_ed_set_mode(&rv.ed, 70u, M5_ED_OK);
                m5_ed_set_state(&rv.ed, 70u, LV_CONTRIBUTION_APPLIED);
                re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                m5_check(&c, "unknown.after_evidence_disposes_once",
                         re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.complete == 1u && pr.undone == 1u &&
                             m5_ed_calls(&rv.ed, 70u) == 2,
                         "phase=%u complete=%u undone=%u calls70=%d", pr.phase,
                         pr.complete, pr.undone, m5_ed_calls(&rv.ed, 70u));
            }
        }
        /* previously UNDONE reappearing APPLIED -> residual/FAILED, never silent redo */
        {
            uint64_t sel[1] = {71u};
            err = begin_sel(&rv, sel, 1u, NULL, 9448u, &rep, &d);
            {
                lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                lv_revocation_item it;
                int r;
                m5_check(&c, "reapplied.first_undo_complete",
                         err == LV_OK && re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.complete == 1u && pr.undone == 1u &&
                             m5_ed_calls(&rv.ed, 71u) == 1,
                         "phase=%u complete=%u calls71=%d", pr.phase, pr.complete,
                         m5_ed_calls(&rv.ed, 71u));
                /* run on a terminal record returns the report without re-execution */
                m5_ed_set_state(&rv.ed, 71u, LV_CONTRIBUTION_APPLIED);
                re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
                r = report_item(&rv, rep.revocation_id, 71u, &it);
                m5_check(&c, "terminal.run_returns_report_without_reexecution",
                         re == LV_OK &&
                             pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             pr.complete == 1u && m5_ed_calls(&rv.ed, 71u) == 1 &&
                             r == 0 && it.category == (uint32_t)LV_REVOCATION_CAT_UNDONE,
                         "phase=%u complete=%u calls71=%d cat=%u", pr.phase, pr.complete,
                         m5_ed_calls(&rv.ed, 71u), r == 0 ? it.category : 0u);
            }
        }
    }

    /* ---- E. export / resume integrity, idempotency, conflict ---- */
    {
        uint64_t sel[1] = {80u};
        lv_revocation_report r0;
        uint8_t *snap = NULL;
        size_t snap_len = 0u;
        uint32_t n_corrupt = 0u;
        lv_revocation_stats s_before, s_after;
        lv_revocation_policy rpol = m5_rev_policy(
            (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY,
            (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE, 2u);
        rv.comp_mode = 1;
        rv.query_mode = 1;
        err = begin_sel(&rv, sel, 1u, &rpol, 9450u, &rep, &d);
        {
            lv_err re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "export.pending_record_ready",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                         pr.pending == 1u && pr.complete == 0u,
                     "re=%u phase=%u pending=%u", re, pr.phase, pr.pending);
        }
        {
            lv_bytes_out o;
            memset(&o, 0, sizeof(o));
            lvmps_diag_clear(&d);
            err = rv.ops->export_state(rv.ops->ctx, rep.revocation_id, &o, &d);
            m5_check(&c, "export.short_buffer_reports_required_len",
                     err == LV_E_ARENA_FULL && d.reason == LV_REASON_CAPACITY &&
                         m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_LIST) && o.len > 48u,
                     "err=%u reason=%u detail=%s len=%zu", err, d.reason,
                     d.detail != NULL ? d.detail : "", o.len);
            snap_len = o.len;
            snap = (uint8_t *)malloc(snap_len);
            o.buf = snap;
            o.cap = snap_len;
            o.len = 0u;
            lvmps_diag_clear(&d);
            err = rv.ops->export_state(rv.ops->ctx, rep.revocation_id, &o, &d);
            m5_check(&c, "export.canonical_snapshot_header",
                     err == LV_OK && o.len == snap_len &&
                         memcmp(snap, LVMPS_REVOCATION_STATE_MAGIC, 8u) == 0 &&
                         rd_u32(snap + 8) == LVMPS_REVOCATION_STATE_FORMAT_V1 &&
                         rd_u32(snap + 12) == LVMPS_REVOCATION_STATE_CODEC_V1 &&
                         rd_u32(snap + 16) == 48u && rd_u32(snap + 20) == 0u &&
                         rd_u64(snap + 24) == (uint64_t)snap_len &&
                         rd_u64(snap + 32) == (uint64_t)(snap_len - 48u),
                     "err=%u len=%zu fmt=%u codec=%u hdr=%u total=%llu payload=%llu",
                     err, o.len, rd_u32(snap + 8), rd_u32(snap + 12),
                     rd_u32(snap + 16), (unsigned long long)rd_u64(snap + 24),
                     (unsigned long long)rd_u64(snap + 32));
        }
        (void)m5_rev_stats(&rv, &s_before);
        {
            struct { int kind; size_t off; const char *tag; } muts[] = {
                {0, 0u, "export.resume_truncated_rejected"},
                {1, (size_t)-1, "export.resume_payload_flip_rejected"},
                {2, 0u, "export.resume_bad_magic_rejected"},
                {2, 8u, "export.resume_bad_format_rejected"},
                {2, 12u, "export.resume_bad_codec_rejected"},
                {2, 16u, "export.resume_bad_header_size_rejected"},
                {2, 24u, "export.resume_bad_total_len_rejected"},
                {2, 40u, "export.resume_bad_content_hash_rejected"},
            };
            for (size_t i = 0; i < sizeof(muts) / sizeof(muts[0]); i++) {
                uint8_t *bad = (uint8_t *)malloc(snap_len);
                size_t bad_len = snap_len;
                lv_bytes_in bin;
                lv_revocation_report rr;
                memcpy(bad, snap, snap_len);
                if (muts[i].kind == 0) {
                    bad_len -= 1u;
                } else if (muts[i].kind == 1) {
                    bad[snap_len - 1u] ^= 0x5Au;
                } else {
                    bad[muts[i].off] ^= 0x01u;
                }
                bin.ptr = bad;
                bin.len = bad_len;
                memset(&rr, 0, sizeof(rr));
                rr.struct_size = (uint32_t)sizeof(rr);
                lvmps_diag_clear(&d);
                err = rv.ops->resume(rv.ops->ctx, &bin, &rr, &d);
                m5_check(&c, muts[i].tag,
                         err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
                             m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_RECOVERY_MISSING),
                         "err=%u reason=%u detail=%s", err, d.reason,
                         d.detail != NULL ? d.detail : "");
                n_corrupt += 1u;
                free(bad);
            }
        }
        (void)m5_rev_stats(&rv, &s_after);
        err = m5_rev_get(&rv, rep.revocation_id, &r0, &d);
        m5_check(&c, "export.corrupt_resume_zero_change",
                 err == LV_OK && r0.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                     r0.pending == 1u &&
                     s_after.recovery_missing == s_before.recovery_missing + n_corrupt &&
                     s_after.resumes == s_before.resumes &&
                     m5_ed_calls(&rv.ed, 80u) == 0,
                 "reget=%u phase=%u pending=%u missing=%llu->%llu resumes=%llu->%llu",
                 err, r0.phase, r0.pending,
                 (unsigned long long)s_before.recovery_missing,
                 (unsigned long long)s_after.recovery_missing,
                 (unsigned long long)s_before.resumes,
                 (unsigned long long)s_after.resumes);
        {
            lv_bytes_in bin;
            lv_revocation_report rr;
            lv_revocation_stats sb, sa;
            bin.ptr = snap;
            bin.len = snap_len;
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = (uint32_t)sizeof(rr);
            (void)m5_rev_stats(&rv, &sb);
            base_comp = (int)rv.comp_calls;
            err = rv.ops->resume(rv.ops->ctx, &bin, &rr, &d);
            (void)m5_rev_stats(&rv, &sa);
            m5_check(&c, "resume.same_active_snapshot_idempotent",
                     err == LV_OK && rr.revocation_id == rep.revocation_id &&
                         rr.phase == (uint32_t)LV_REVOCATION_PHASE_PENDING &&
                         rr.pending == 1u && sa.resumes == sb.resumes + 1u &&
                         (int)rv.comp_calls == base_comp &&
                         m5_ed_calls(&rv.ed, 80u) == 0,
                     "err=%u phase=%u pending=%u resumes=%llu->%llu comp=%d->%llu",
                     err, rr.phase, rr.pending, (unsigned long long)sb.resumes,
                     (unsigned long long)sa.resumes, base_comp,
                     (unsigned long long)rv.comp_calls);
        }
        {
            lv_err re2;
            rv.query_mode = 0;
            rv.query_evidence = 1;
            re2 = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "resume.advanced_record_completed",
                     re2 == LV_OK && pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         pr.complete == 1u && pr.compensated == 1u,
                     "re=%u phase=%u complete=%u compensated=%u", re2, pr.phase,
                     pr.complete, pr.compensated);
            {
                lv_bytes_in bin;
                lv_revocation_report rr;
                lv_revocation_stats sb, sa;
                bin.ptr = snap;
                bin.len = snap_len;
                memset(&rr, 0, sizeof(rr));
                rr.struct_size = (uint32_t)sizeof(rr);
                (void)m5_rev_stats(&rv, &sb);
                err = rv.ops->resume(rv.ops->ctx, &bin, &rr, &d);
                (void)m5_rev_stats(&rv, &sa);
                m5_check(&c, "resume.stale_snapshot_conflicts_no_rollback",
                         (err == LV_E_TYPE_MISMATCH || err == LV_E_CONSTRAINT_CHANGED) &&
                             m5_detail_is(&d, LVMPS_REVOCATION_DETAIL_RECOVERY_CONFLICT) &&
                             sa.recovery_conflict == sb.recovery_conflict + 1u,
                         "err=%u detail=%s conflicts=%llu->%llu", err,
                         d.detail != NULL ? d.detail : "",
                         (unsigned long long)sb.recovery_conflict,
                         (unsigned long long)sa.recovery_conflict);
                (void)m5_rev_get(&rv, rep.revocation_id, &r0, &d);
                m5_check(&c, "resume.conflict_leaves_record_unchanged",
                         r0.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             r0.complete == 1u && r0.compensated == 1u,
                         "phase=%u complete=%u compensated=%u", r0.phase,
                         r0.complete, r0.compensated);
            }
            {
                lv_bytes_out o;
                uint8_t *snap2;
                size_t len2;
                lv_bytes_in bin;
                lv_revocation_report rr;
                int cc = (int)rv.comp_calls;
                memset(&o, 0, sizeof(o));
                lvmps_diag_clear(&d);
                err = rv.ops->export_state(rv.ops->ctx, rep.revocation_id, &o, &d);
                len2 = o.len;
                snap2 = (uint8_t *)malloc(len2);
                o.buf = snap2;
                o.cap = len2;
                o.len = 0u;
                err = rv.ops->export_state(rv.ops->ctx, rep.revocation_id, &o, &d);
                bin.ptr = snap2;
                bin.len = o.len;
                memset(&rr, 0, sizeof(rr));
                rr.struct_size = (uint32_t)sizeof(rr);
                err = rv.ops->resume(rv.ops->ctx, &bin, &rr, &d);
                m5_check(&c, "resume.completed_snapshot_idempotent_no_execution",
                         err == LV_OK && rr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                             rr.complete == 1u && (int)rv.comp_calls == cc,
                         "err=%u phase=%u complete=%u comp=%d->%llu", err, rr.phase,
                         rr.complete, cc, (unsigned long long)rv.comp_calls);
                free(snap2);
            }
        }
        free(snap);
    }

    /* ---- F. real deps actual_refs drives freeze barrier (retiring old generation) ---- */
    if (!deps_ok) {
        m5_blocked(&c, "deps.barrier", "kplug_deps.so not loadable");
    } else {
        const lv_cell_id PP1 = m5_cell(600u, 60u, 1u);
        const lv_cell_id PP2 = m5_cell(600u, 61u, 1u);
        const lv_cell_id CC = m5_cell(600u, 62u, 1u);
        uint64_t ce = 0u;
        uint64_t H = UINT64_C(0x1111);
        lv_view_publish_result pubr;
        lv_dep_provider_publication pout;
        lv_dep_refresh_result rrf;
        lv_dep_actual_ref ar[8];
        size_t acnt = 0u;
        lv_err e;
        rv.probe_use_deps = 1;
        rv.deps_fx = &dfx;
        rv.deps_provider = PP1;
        rv.deps_provider_gen = 1u;
        rv.probe_inflight = 0u;
        rv.probe_delayed = 0u;
        rv.probe_background = 0u;
        e = m5_deps_announce_direct(&dfx, 600u, "svc", "p1", H, PP1, 1u, 1u, &pout);
        {
            lv_dep_edge de = m5_edge(CC, 600u, "svc", "r", "p1", H,
                                     LV_DEP_EDGE_FLAG_REQUIRED);
            lv_dep_edge deo;
            memset(&deo, 0, sizeof(deo));
            deo.struct_size = (uint32_t)sizeof(deo);
            e = dfx.ops->declare_edge(dfx.ops->ctx, &de, &deo, &dfx.diag);
            ce = deo.edge_id;
            (void)ce;
            e = m5_deps_refresh_all(&dfx, &rrf);
            e = m5_deps_publish(&dfx, CC, 0u, 0u, &pubr);
            e = m5_deps_announce_direct(&dfx, 600u, "svc", "p1", H, PP2, 2u, 2u, &pout);
            e = m5_deps_refresh_all(&dfx, &rrf);
            e = m5_deps_publish(&dfx, CC, 1u, 0u, &pubr);
        }
        m5_check(&c, "deps.barrier_setup_old_gen_retiring",
                 e == LV_OK && pubr.published == 1u && pubr.new_epoch == 2u &&
                     pubr.retired_added >= 1u,
                 "err=%u pub=%u ep=%llu retired=%u", e, pubr.published,
                 (unsigned long long)pubr.new_epoch, pubr.retired_added);
        e = m5_deps_actual(&dfx, PP1, 1u, ar, 8u, &acnt);
        m5_check(&c, "deps.barrier_actual_refs_has_retiring",
                 e == LV_OK && acnt >= 1u &&
                     ar[0].placement == (uint32_t)LV_VIEW_KIND_RETIRING &&
                     ar[0].provider_gen == 1u && m5_cell_eq(ar[0].provider, PP1),
                 "err=%u cnt=%zu placement=%u", e, acnt,
                 acnt > 0u ? ar[0].placement : 0u);
        rv.collect_ids[0] = 90u;
        rv.collect_ids[1] = 91u;
        rv.collect_n = 2u;
        rv.collect_complete = 1u;
        {
            lv_revocation_request req;
            m5_rev_req_init(&rv, &req, (uint32_t)LV_REVOCATION_SCOPE_TASK, 9460u);
            err = m5_rev_begin(&rv, &req, &rep, &d);
        }
        {
            lv_err re;
            uint64_t collect_base = rv.collect_calls;
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "barrier.deps_retiring_ref_blocks_freeze",
                     err == LV_OK && re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_FREEZING &&
                         pr.complete == 0u && pr.drain_counts.in_flight >= 1u &&
                         rv.collect_calls == collect_base &&
                         m5_ed_calls(&rv.ed, 90u) == 0 &&
                         m5_ed_calls(&rv.ed, 91u) == 0,
                     "re=%u phase=%u in_flight=%llu collect=%llu->%llu calls90/91=%d/%d",
                     re, pr.phase, (unsigned long long)pr.drain_counts.in_flight,
                     (unsigned long long)collect_base,
                     (unsigned long long)rv.collect_calls,
                     m5_ed_calls(&rv.ed, 90u), m5_ed_calls(&rv.ed, 91u));
            {
                lv_deps_release_retiring rq;
                memset(&rq, 0, sizeof(rq));
                rq.struct_size = (uint32_t)sizeof(rq);
                rq.flags = LV_DEPS_RELEASE_CLEANUP_VERIFIED;
                rq.cell = CC;
                rq.resolution_id = ar[0].resolution_id;
                rq.expected_binding_gen = ar[0].binding_gen;
                rq.op = m5_op(UINT64_C(0x4d355606), 5u);
                rq.actor = CC;
                rq.evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-cleanup");
                lvmps_diag_clear(&dfx.diag);
                e = dfx.ops->release_retiring(dfx.ops->ctx, &rq, &dfx.diag);
                m5_check(&c, "deps.barrier_release_retiring", e == LV_OK,
                         "err=%u detail=%s", e,
                         dfx.diag.detail != NULL ? dfx.diag.detail : "");
            }
            re = m5_rev_run(&rv, rep.revocation_id, &pr, &pd);
            m5_check(&c, "barrier.deps_zero_after_cleanup_collects_and_completes",
                     re == LV_OK &&
                         pr.phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED &&
                         pr.complete == 1u && pr.undone == 2u &&
                         rv.collect_calls == collect_base + 1u &&
                         m5_ed_calls(&rv.ed, 90u) == 1 &&
                         m5_ed_calls(&rv.ed, 91u) == 1,
                     "re=%u phase=%u complete=%u undone=%u collect=%llu->%llu calls90/91=%d/%d",
                     re, pr.phase, pr.complete, pr.undone,
                     (unsigned long long)collect_base,
                     (unsigned long long)rv.collect_calls,
                     m5_ed_calls(&rv.ed, 90u), m5_ed_calls(&rv.ed, 91u));
        }
    }

    return m5_finish(&c);
}
