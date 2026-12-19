/* M5 independent verification revocation fixture: real lv_revocation_ops with
 * probe-configured lifecycle/authority/independence/compensation hooks and the
 * probe-side effect boundary double. Helps O4/O5 probes; not implementation code. */
#ifndef M5_REV_FIXTURE_H
#define M5_REV_FIXTURE_H

#include "m5_effect_double.h"
#include <lvmps/kernel/revocation.h>
#include <lvmps/kernel/effect.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M5_REV_MAX_IDS 32u

typedef struct m5_rev {
    m5_ed ed;
    const lv_revocation_ops *ops;
    lv_diag diag;
    lv_mono_time now;
    /* authorization */
    lv_tri auth_verdict;
    lv_err auth_status;
    lv_reason auth_reason;
    lv_err auth_hook_err;
    uint32_t auth_calls;
    /* freeze/probe/collect */
    uint64_t freeze_calls, probe_calls, collect_calls;
    lv_err freeze_err, probe_err, collect_err;
    uint64_t probe_inflight, probe_delayed, probe_background;
    uint64_t collect_ids[M5_REV_MAX_IDS];
    uint32_t collect_n;
    uint32_t collect_complete;
    int collect_fail_detail;
    /* independence */
    uint64_t independence_calls;
    lv_err independence_err;
    lv_independence_evidence indep[M5_REV_MAX_IDS];
    uint32_t indep_n;
    uint32_t indep_out_count;
    uint32_t indep_remaining;
    uint32_t indep_required;
    uint32_t indep_covered;
    uint64_t last_selected[M5_REV_MAX_IDS];
    uint32_t last_selected_n;
    /* isolate */
    uint64_t isolate_calls;
    lv_err isolate_err;
    uint32_t isolate_mode;
    uint32_t isolate_empty_ev;
    uint64_t isolate_ids[M5_REV_MAX_IDS];
    uint32_t isolate_n;
    /* compensate/query */
    uint64_t comp_calls, query_calls;
    int comp_mode; /* 0 OK COMPENSATED, 1 PENDING, 2 REFUSED, 3 FAILED,
                      4 non-OK with pending result, 5 non-OK no result */
    int comp_evidence; /* 1 default */
    int query_mode; /* 0 COMPENSATED+ev, 1 NOT_APPLIED, 2 UNKNOWN, 3 COMPENSATED no ev, 4 non-OK claiming COMPENSATED */
    int query_evidence;
    lv_err query_err;
    lv_err comp_force_err;
    uint64_t last_comp_contrib;
    uint64_t last_comp_expected_version;
    uint32_t last_comp_op_seq;
    /* optional deps integration: probe counts from real deps actual_refs */
    void *deps_fx;
    uint64_t deps_provider_gen;
    lv_cell_id deps_provider;
    int probe_use_deps;
} m5_rev;

void m5_rev_init(m5_rev *rv);
lv_err m5_rev_configure(m5_rev *rv);
lv_err m5_rev_configure_custom(m5_rev *rv, uint32_t max_revocations,
                               uint32_t max_items, uint32_t max_retries,
                               uint32_t max_pairs, int omit);
void m5_rev_advance(m5_rev *rv, uint64_t nanos);
void m5_rev_req_init(m5_rev *rv, lv_revocation_request *req, uint32_t scope,
                     uint64_t seq);
lv_revocation_policy m5_rev_policy(uint32_t indep_mode, uint32_t shared_mode,
                                   uint32_t retry_limit);
lv_err m5_rev_begin(m5_rev *rv, const lv_revocation_request *req,
                    lv_revocation_report *rep, lv_diag *out_diag);
lv_err m5_rev_run(m5_rev *rv, uint64_t rev_id, lv_revocation_report *rep,
                  lv_diag *out_diag);
lv_err m5_rev_get(m5_rev *rv, uint64_t rev_id, lv_revocation_report *rep,
                  lv_diag *out_diag);
lv_err m5_rev_stats(m5_rev *rv, lv_revocation_stats *st);

#ifdef __cplusplus
}
#endif

#endif /* M5_REV_FIXTURE_H */
