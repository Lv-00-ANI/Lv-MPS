/* M5 revocation fixture implementation. */
#include "m5_rev_fixture.h"
#include "m5_model.h"
#include "m5_deps_fixture.h"

#include <stdlib.h>
#include <string.h>

extern const lv_revocation_ops *lvmps_revocation_ops_v1(void);

static lv_err cb_authorize(void *ctx, const lv_revocation_request *req,
                           lv_hook_decision *out) {
    m5_rev *rv = (m5_rev *)ctx;
    (void)req;
    rv->auth_calls += 1u;
    memset(out, 0, sizeof(*out));
    out->verdict = rv->auth_verdict;
    out->status = rv->auth_status;
    out->reason = rv->auth_status == LV_OK ? LV_REASON_NONE : rv->auth_reason;
    out->evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-auth");
    if (rv->auth_hook_err != LV_OK) {
        return rv->auth_hook_err;
    }
    return rv->auth_status;
}

static lv_err cb_freeze(void *ctx, const lv_revocation_request *req,
                        lv_evidence *out, lv_diag *diag) {
    m5_rev *rv = (m5_rev *)ctx;
    (void)req;
    rv->freeze_calls += 1u;
    if (out != NULL) {
        *out = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-freeze");
    }
    if (rv->freeze_err != LV_OK) {
        if (diag != NULL) {
            diag->status = rv->freeze_err;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "m5v.freeze.err";
        }
        return rv->freeze_err;
    }
    return LV_OK;
}

static lv_err cb_probe(void *ctx, const lv_revocation_request *req,
                       lv_revocation_counts *out, lv_diag *diag) {
    m5_rev *rv = (m5_rev *)ctx;
    (void)req; (void)diag;
    rv->probe_calls += 1u;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (rv->probe_use_deps != 0 && rv->deps_fx != NULL) {
        lv_dep_actual_ref ar[16];
        size_t cnt = 0u;
        m5_deps_fx *fx = (m5_deps_fx *)rv->deps_fx;
        lv_err e = m5_deps_actual(fx, rv->deps_provider, rv->deps_provider_gen,
                                  ar, 16u, &cnt);
        out->in_flight = (e == LV_OK) ? (uint64_t)cnt : 1u;
    } else {
        out->in_flight = rv->probe_inflight;
        out->delayed_writes = rv->probe_delayed;
        out->background = rv->probe_background;
    }
    out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-probe");
    if (rv->probe_err != LV_OK) {
        return rv->probe_err;
    }
    return LV_OK;
}

static lv_err cb_collect(void *ctx, const lv_revocation_request *req,
                         uint64_t *out_ids, uint32_t cap, uint32_t *out_count,
                         uint32_t *out_complete, lv_evidence *out_evidence,
                         lv_diag *diag) {
    m5_rev *rv = (m5_rev *)ctx;
    uint32_t n;
    (void)req;
    rv->collect_calls += 1u;
    if (rv->collect_err != LV_OK) {
        if (diag != NULL) {
            diag->status = rv->collect_err;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "m5v.collect.err";
        }
        return rv->collect_err;
    }
    n = rv->collect_n;
    for (uint32_t i = 0u; i < n && i < cap && i < M5_REV_MAX_IDS; i++) {
        out_ids[i] = rv->collect_ids[i];
    }
    for (uint32_t i = M5_REV_MAX_IDS; i < n && i < cap; i++) {
        out_ids[i] = UINT64_C(9000) + i;
    }
    *out_count = n;
    *out_complete = rv->collect_complete;
    if (out_evidence != NULL) {
        *out_evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-collect");
    }
    return LV_OK;
}

static lv_err cb_collect_independence(
    void *ctx, const lv_revocation_request *req, const uint64_t *selected_ids,
    uint32_t selected_count, lv_independence_evidence *out, uint32_t cap,
    uint32_t *out_count, uint32_t *out_remaining, uint32_t *out_required_pairs,
    uint32_t *out_covered_pairs, lv_diag *diag) {
    m5_rev *rv = (m5_rev *)ctx;
    uint32_t n;
    (void)req; (void)diag;
    rv->independence_calls += 1u;
    rv->last_selected_n = selected_count < M5_REV_MAX_IDS ? selected_count : M5_REV_MAX_IDS;
    for (uint32_t i = 0u; i < rv->last_selected_n; i++) {
        rv->last_selected[i] = selected_ids[i];
    }
    if (rv->independence_err != LV_OK) {
        return rv->independence_err;
    }
    n = rv->indep_out_count;
    if (n == 0u) {
        n = rv->indep_n;
    }
    for (uint32_t i = 0u; i < rv->indep_n && i < cap; i++) {
        out[i] = rv->indep[i];
    }
    *out_count = n;
    *out_remaining = rv->indep_remaining;
    *out_required_pairs = rv->indep_required;
    *out_covered_pairs = rv->indep_covered;
    return LV_OK;
}

static lv_err cb_isolate(void *ctx, const lv_revocation_request *req,
                         uint32_t mode, const uint64_t *contribution_ids,
                         uint32_t count, lv_evidence *out, lv_diag *diag) {
    m5_rev *rv = (m5_rev *)ctx;
    (void)req; (void)diag;
    rv->isolate_calls += 1u;
    rv->isolate_mode = mode;
    rv->isolate_n = count < M5_REV_MAX_IDS ? count : M5_REV_MAX_IDS;
    for (uint32_t i = 0u; i < rv->isolate_n; i++) {
        rv->isolate_ids[i] = contribution_ids[i];
    }
    if (rv->isolate_err != LV_OK) {
        return rv->isolate_err;
    }
    if (out != NULL) {
        if (rv->isolate_empty_ev != 0) {
            memset(out, 0, sizeof(*out));
        } else {
            *out = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-isolated");
        }
    }
    return LV_OK;
}

static lv_err cb_compensate(void *ctx, const lv_compensation_request *req,
                            lv_compensation_result *out, lv_diag *diag) {
    m5_rev *rv = (m5_rev *)ctx;
    rv->comp_calls += 1u;
    rv->last_comp_contrib = req->contribution_ref;
    rv->last_comp_expected_version = req->expected_version;
    rv->last_comp_op_seq = req->op.sequence;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->status = LV_OK;
    out->observed_version = req->expected_version + 1u;
    if (rv->comp_mode == 0) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
    } else if (rv->comp_mode == 1) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_PENDING;
        out->state = (uint32_t)LV_COMPENSATION_STATE_PENDING;
    } else if (rv->comp_mode == 2) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED;
    } else if (rv->comp_mode == 3) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_FAILED;
        out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    } else if (rv->comp_mode == 4) {
        out->outcome = (uint32_t)LV_COMPENSATION_OUTCOME_PENDING;
        out->state = (uint32_t)LV_COMPENSATION_STATE_PENDING;
        out->status = LV_E_NOT_READY;
        return LV_E_NOT_READY;
    } else {
        out->struct_size = 0u;
        return LV_E_NOT_READY;
    }
    if (rv->comp_evidence != 0) {
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-compensated");
    }
    if (rv->comp_force_err != LV_OK) {
        if (diag != NULL) {
            diag->status = rv->comp_force_err;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "m5v.comp.err";
        }
        return rv->comp_force_err;
    }
    return LV_OK;
}

static lv_err cb_query_compensation(void *ctx,
                                    const lv_compensation_request *req,
                                    lv_compensation_query_result *out,
                                    lv_diag *diag) {
    m5_rev *rv = (m5_rev *)ctx;
    rv->query_calls += 1u;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->status = LV_OK;
    if (rv->query_mode == 0) {
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->observed_version = req->expected_version + 1u;
        if (rv->query_evidence != 0) {
            out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-query-compensated");
        }
    } else if (rv->query_mode == 1) {
        out->state = (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED;
    } else if (rv->query_mode == 2) {
        out->state = (uint32_t)LV_COMPENSATION_STATE_UNKNOWN;
    } else if (rv->query_mode == 3) {
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
    } else {
        out->status = LV_E_NOT_READY;
        out->state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        out->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-query-claims");
        if (diag != NULL) {
            diag->status = LV_E_NOT_READY;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "m5v.query.err";
        }
        return LV_E_NOT_READY;
    }
    if (rv->query_err != LV_OK) {
        if (diag != NULL) {
            diag->status = rv->query_err;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "m5v.query.err";
        }
        return rv->query_err;
    }
    return LV_OK;
}

void m5_rev_init(m5_rev *rv) {
    memset(rv, 0, sizeof(*rv));
    m5_ed_init(&rv->ed);
    rv->ops = lvmps_revocation_ops_v1();
    rv->auth_verdict = LV_TRI_LEGAL;
    rv->auth_status = LV_OK;
    rv->collect_complete = 1u;
    rv->comp_evidence = 1;
    rv->query_evidence = 1;
    rv->now.ns = UINT64_C(2000000000);
    rv->now.boot_generation = lvmps_boot_generation();
}

lv_err m5_rev_configure_custom(m5_rev *rv, uint32_t max_revocations,
                               uint32_t max_items, uint32_t max_retries,
                               uint32_t max_pairs, int omit) {
    lv_revocation_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.effects = omit == 5 ? NULL : &rv->ed.ops;
    cfg.effects_handle = omit == 6 ? NULL : (lv_effects *)(void *)&rv->ed;
    cfg.max_revocations = max_revocations;
    cfg.max_items = max_items;
    cfg.max_retries = max_retries;
    cfg.max_independence_pairs = max_pairs;
    if (omit != 8) {
        cfg.query_compensation = cb_query_compensation;
        cfg.query_compensation_ctx = rv;
    }
    if (omit != 7) {
        cfg.isolate = cb_isolate;
        cfg.isolate_ctx = rv;
    }
    if (omit != 9) {
        cfg.compensate = cb_compensate;
        cfg.compensate_ctx = rv;
    }
    if (omit != 4) {
        cfg.collect_independence = cb_collect_independence;
        cfg.independence_ctx = rv;
    }
    if (omit != 3) {
        cfg.collect = cb_collect;
        cfg.collect_ctx = rv;
    }
    if (omit != 2) {
        cfg.probe = cb_probe;
        cfg.probe_ctx = rv;
    }
    if (omit != 1) {
        cfg.freeze = cb_freeze;
        cfg.freeze_ctx = rv;
    }
    if (omit != 0) {
        cfg.authorize = cb_authorize;
        cfg.authorize_ctx = rv;
    }
    lvmps_diag_clear(&rv->diag);
    return rv->ops->configure(rv->ops->ctx, &cfg, &rv->diag);
}

lv_err m5_rev_configure(m5_rev *rv) {
    return m5_rev_configure_custom(rv, 32u, 64u, 4u, 16u, -1);
}

void m5_rev_advance(m5_rev *rv, uint64_t nanos) {
    rv->now.ns += nanos;
}

void m5_rev_req_init(m5_rev *rv, lv_revocation_request *req, uint32_t scope,
                     uint64_t seq) {
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->scope = scope;
    req->subject = m5_cell(600u, 1u, 1u);
    req->actor = m5_cell(600u, 2u, 1u);
    req->parent = m5_cell(600u, 3u, 1u);
    req->execution_generation = 7u;
    req->op = m5_op(UINT64_C(0x4d355700), seq);
    req->auth_version = 3u;
    req->requester = "m5v-requester";
    req->requester_id_hash = m5v_fnv1a64("m5v-requester", 13u);
    req->now = rv->now;
    req->deadline = rv->now;
    req->deadline.ns += UINT64_C(60000000000);
    req->authority_evidence = m5_evidence(LV_EVIDENCE_POLICY, "m5v-authority");
    req->evidence = m5_evidence(LV_EVIDENCE_DISPOSAL, "m5v-request");
}

lv_revocation_policy m5_rev_policy(uint32_t indep_mode, uint32_t shared_mode,
                                   uint32_t retry_limit) {
    lv_revocation_policy p;
    memset(&p, 0, sizeof(p));
    p.struct_size = (uint32_t)sizeof(p);
    p.independence_mode = indep_mode;
    p.shared_write_mode = shared_mode;
    p.retry_limit = retry_limit;
    return p;
}

lv_err m5_rev_begin(m5_rev *rv, const lv_revocation_request *req,
                    lv_revocation_report *rep, lv_diag *out_diag) {
    lv_diag local;
    lv_diag *d = out_diag != NULL ? out_diag : &local;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(d);
    return rv->ops->begin(rv->ops->ctx, req, rep, d);
}

lv_err m5_rev_run(m5_rev *rv, uint64_t rev_id, lv_revocation_report *rep,
                  lv_diag *out_diag) {
    lv_diag local;
    lv_diag *d = out_diag != NULL ? out_diag : &local;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(d);
    rv->now.ns += UINT64_C(1000000);
    lv_err e = rv->ops->run(rv->ops->ctx, rev_id, rv->now, rep, d);
    return e;
}

lv_err m5_rev_get(m5_rev *rv, uint64_t rev_id, lv_revocation_report *rep,
                  lv_diag *out_diag) {
    lv_diag local;
    lv_diag *d = out_diag != NULL ? out_diag : &local;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    lvmps_diag_clear(d);
    return rv->ops->get(rv->ops->ctx, rev_id, rep, d);
}

lv_err m5_rev_stats(m5_rev *rv, lv_revocation_stats *st) {
    memset(st, 0, sizeof(*st));
    st->struct_size = (uint32_t)sizeof(*st);
    lvmps_diag_clear(&rv->diag);
    return rv->ops->stats(rv->ops->ctx, st, &rv->diag);
}

