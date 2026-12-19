/* M7V P07: user plugin roles (business/checker/auth/disposal) slow paths and
 * fail-closed normalization.
 *
 * Oracle O7. Probe-owned Python fixtures; ops are forced SLOW; metadata
 * path_class="fast" is rejected; failures never produce LEGAL or ALLOW;
 * disposal never yields allow/exempt/delete; budgets/timeouts fail closed.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/plugin/plugin.h>
#include <lvmps/kernel/fault.h>

#include "internal/bridge/bridge_service.h"
#include "m7v_helpers.h"
#include "m7v_probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_trace[256];
static char g_knob[256];

static void knob_set(const char *k, const char *v)
{
    m7v_knob_set(g_knob, k, v);
}

static lv_err load_role(lv_bridge_ops *ops, const char *file, const char *id,
                        uint32_t timeout_ms, lv_bridge_python_plugin **out,
                        lv_diag *diag)
{
    lv_bridge_python_plugin_spec sp;
    static char path[512];

    memset(&sp, 0, sizeof(sp));
    (void)snprintf(path, sizeof(path), "%s/%s", m7v_fixture_dir(), file);
    sp.struct_size = (uint32_t)sizeof(sp);
    sp.path = path;
    sp.plugin_id = id;
    sp.plugin_id_hash = 0u;
    sp.plugin_version = 1u;
    sp.timeout_ms = timeout_ms;
    sp.cell.realm = 0x5501u;
    sp.cell.instance = 0x5502u;
    sp.cell.generation = 1u;
    return lvmps_bridge_python_plugin_load(ops, &sp, out, diag);
}

static void checker_query(lv_checker_query *q, const lv_checker_budget *budget)
{
    memset(q, 0, sizeof(*q));
    q->op.issuance_domain = 0x8001u;
    q->op.boot_generation = 0x8002u;
    q->op.sequence = 0x8003u;
    q->subject.realm = 0x5501u;
    q->subject.instance = 0x5509u;
    q->subject.generation = 1u;
    q->type_id = 0x7101u;
    q->type_version = 1u;
    q->content_hash = UINT64_C(0x1234567890ABCDEF);
    q->mode = (uint32_t)LV_MODE_RESTRICTED;
    q->facts_codec = 0u;
    q->view_epoch = 1u;
    if (budget != NULL) {
        q->budget = *budget;
    }
}

static void auth_query(lv_auth_query *q)
{
    memset(q, 0, sizeof(*q));
    q->op.issuance_domain = 0x8001u;
    q->op.boot_generation = 0x8002u;
    q->op.sequence = 0x8004u;
    q->subject.realm = 0x5501u;
    q->subject.instance = 0x5509u;
    q->subject.generation = 1u;
    q->owner.realm = 0x5501u;
    q->owner.instance = 0x5502u;
    q->owner.generation = 1u;
    q->kind = 1u;
    q->mode = (uint32_t)LV_MODE_RESTRICTED;
    q->binding_gen = 1u;
    q->task_gen = 1u;
    q->view_epoch = 1u;
    q->policy_version = 7u;
    q->deadline.ns = UINT64_C(1000000000000);
    q->deadline.boot_generation = 0x8002u;
    q->now.ns = UINT64_C(500000000000);
    q->now.boot_generation = 0x8002u;
    q->facts_codec = 0u;
    q->budget.steps = 20000u;
    q->budget.bytes = 1024u;
    q->budget.depth = 16u;
}

static void disposal_request(lv_disposal_request *r)
{
    memset(r, 0, sizeof(*r));
    r->op.issuance_domain = 0x8001u;
    r->op.boot_generation = 0x8002u;
    r->op.sequence = 0x8005u;
    r->subject.realm = 0x5501u;
    r->subject.instance = 0x5509u;
    r->subject.generation = 1u;
    r->mode = (uint32_t)LV_MODE_RESTRICTED;
    r->phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    r->reason = (uint32_t)LV_REASON_OUT_OF_SCOPE;
    r->categories = 1u;
    r->fault_ref = 0x9001u;
    r->commit_ref = 0u;
    r->evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    r->evidence.version = 1u;
    r->evidence.data = NULL;
    r->evidence.len = 0u;
    r->evidence.digest = 0u;
    r->detail_codec = 0u;
    r->budget_steps = 20000u;
}

int main(void)
{
    m7v_ctx ctx;
    lv_bridge_ops *ops = NULL;
    lv_bridge_stats st;
    lv_diag diag;
    lv_err err;

    m7v_init(&ctx, "M7-P07", "real-abi");
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7v-p07-%ld.trace", (long)getpid());
    (void)snprintf(g_knob, sizeof(g_knob), "/var/tmp/m7v-p07-%ld.knob", (long)getpid());
    m7v_trace_reset(g_trace);
    m7v_knob_clear(g_knob);
    m7v_probe_env(g_trace, g_knob);

    err = lvmps_bridge_python_session_open(&ops);
    if (err == LV_OK) {
        err = ops->init(ops->ctx);
    }
    m7v_check(&ctx, "session init", err == LV_OK && ops != NULL, "err=%s",
              m7v_errname(err));
    if (ops == NULL || err != LV_OK) {
        return 1;
    }

    /* ============================ checker ============================ */
    {
        lv_bridge_python_plugin *p = NULL;
        const lv_checker_ops *cops = NULL;
        lv_bridge_python_plugin_info info;
        lv_checker_query q;
        lv_verdict v;
        lv_checker_budget budget;
        static const char *modes[] = {"legal", "problem", "undecidable", "raise",
                                      "status_nonok", "bad_verdict"};
        lv_err want_err[] = {LV_OK, LV_OK, LV_OK, LV_E_UNJUDGED, LV_E_UNJUDGED,
                             LV_E_TYPE_MISMATCH};
        lv_tri want_tri[] = {LV_TRI_LEGAL, LV_TRI_PROBLEM, LV_TRI_UNDECIDABLE,
                             LV_TRI_UNDECIDABLE, LV_TRI_UNDECIDABLE,
                             LV_TRI_UNDECIDABLE};

        memset(&diag, 0, sizeof(diag));
        err = load_role(ops, "m7v_py_checker.py", "m7v.py.checker", 250u, &p, &diag);
        m7v_check(&ctx, "checker load", err == LV_OK && p != NULL, "err=%s %s",
                  m7v_errname(err), diag.detail != NULL ? diag.detail : "");
        if (p == NULL) {
            return m7v_finish(&ctx);
        }
        err = lvmps_bridge_python_plugin_info(p, &info, &diag);
        m7v_check(&ctx, "checker plugin ACTIVE role=CHECKER",
                  err == LV_OK && info.state == 1u && info.role == 2u,
                  "state=%u role=%u", info.state, info.role);
        err = lvmps_bridge_python_plugin_checker_ops(p, &cops, &diag);
        m7v_check(&ctx, "checker ops obtained", err == LV_OK && cops != NULL,
                  "err=%s", m7v_errname(err));
        if (cops == NULL) {
            return m7v_finish(&ctx);
        }
        budget = cops->budget;
        m7v_check(&ctx, "checker ops forced SLOW and metadata consistent",
                  cops->api_version == LVMPS_CHECKER_API_VERSION &&
                      cops->path_class == (uint32_t)LV_CHECKER_SLOW &&
                      cops->version == 1u &&
                      cops->checker_id != NULL &&
                      strcmp(cops->checker_id, "m7v.py.checker.v1") == 0 &&
                      cops->checker_id_hash ==
                          lvmps_fnv1a64(cops->checker_id, strlen(cops->checker_id)) &&
                      cops->type_id == 0x7101u && cops->type_version == 1u &&
                      cops->content_hash == UINT64_C(0x1234567890ABCDEF) &&
                      cops->budget.steps == 20000u && cops->budget.bytes == 1024u &&
                      cops->budget.depth == 16u,
                  "path=%u steps=%llu depth=%u", cops->path_class,
                  (unsigned long long)cops->budget.steps, cops->budget.depth);
        m7v_check(&ctx, "checker declared dependencies preserved in ops (count=1, hash valid)",
                  cops->dependency_count == 1u && cops->dependencies != NULL &&
                      cops->dependencies[0].checker_id != NULL &&
                      strcmp(cops->dependencies[0].checker_id, "kplug.base_checkers") == 0 &&
                      cops->dependencies[0].checker_id_hash ==
                          lvmps_fnv1a64(cops->dependencies[0].checker_id,
                                        strlen(cops->dependencies[0].checker_id)) &&
                      cops->dependencies[0].min_version == 1u,
                  "dependency_count=%u dependencies=%p", cops->dependency_count,
                  (const void *)cops->dependencies);

        for (int i = 0; i < 6; ++i) {
            char nm[96];
            knob_set("chk_mode", modes[i]);
            checker_query(&q, &budget);
            memset(&v, 0x5A, sizeof(v));
            m7v_trace_reset(g_trace);
            err = cops->check(cops->ctx, &q, &v);
            (void)snprintf(nm, sizeof(nm), "checker mode %s", modes[i]);
            if (i == 0) {
                m7v_check(&ctx, nm,
                          err == LV_OK && v.status == LV_OK &&
                              v.verdict == LV_TRI_LEGAL &&
                              v.evidence.kind == (uint32_t)LV_EVIDENCE_VERDICT &&
                              v.evidence.version == 1u && v.evidence.data == NULL &&
                              v.evidence.len == 0u &&
                              v.evidence.digest == lvmps_fnv1a64("m7v-legal", 9u) &&
                              m7v_trace_count(g_trace, "chk_check") == 1,
                          "err=%s status=%s verdict=%s digest=%llx trace=%d",
                          m7v_errname(err), m7v_errname(v.status),
                          lvmps_tri_name(v.verdict), (unsigned long long)v.evidence.digest,
                          m7v_trace_count(g_trace, "chk_check"));
            } else if (i == 1) {
                m7v_check(&ctx, nm,
                          err == LV_OK && v.status == LV_OK &&
                              v.verdict == LV_TRI_PROBLEM &&
                              v.reason == LV_REASON_OUT_OF_SCOPE,
                          "err=%s status=%s verdict=%s reason=%u", m7v_errname(err),
                          m7v_errname(v.status), lvmps_tri_name(v.verdict),
                          (unsigned)v.reason);
            } else if (i == 2) {
                m7v_check(&ctx, nm,
                          err == LV_OK && v.status == LV_OK &&
                              v.verdict == LV_TRI_UNDECIDABLE &&
                              v.reason == LV_REASON_UNDECIDABLE,
                          "err=%s status=%s verdict=%s reason=%u", m7v_errname(err),
                          m7v_errname(v.status), lvmps_tri_name(v.verdict),
                          (unsigned)v.reason);
            } else {
                m7v_check(&ctx, nm,
                          err == want_err[i] && v.status != LV_OK &&
                              v.verdict != LV_TRI_LEGAL &&
                              v.verdict == want_tri[i] &&
                              m7v_trace_count(g_trace, "chk_check") == 1,
                          "err=%s want=%s status=%s verdict=%s trace=%d",
                          m7v_errname(err), m7v_errname(want_err[i]),
                          m7v_errname(v.status), lvmps_tri_name(v.verdict),
                          m7v_trace_count(g_trace, "chk_check"));
            }
        }

        /* swallowed step budget, swallowed depth budget, and timeout */
        {
            struct { const char *mode; uint32_t kind; const char *name; } bm[3] = {
                {"budget_steps", (uint32_t)LV_BUDGET_STEPS, "checker swallowed step budget"},
                {"budget_depth", (uint32_t)LV_BUDGET_DEPTH, "checker swallowed depth budget"},
                {"sleep", (uint32_t)LV_BUDGET_TIME_NS, "checker timeout"},
            };
            for (int i = 0; i < 3; ++i) {
                knob_set("chk_mode", bm[i].mode);
                checker_query(&q, &budget);
                memset(&v, 0x5A, sizeof(v));
                m7v_trace_reset(g_trace);
                err = cops->check(cops->ctx, &q, &v);
                m7v_check(&ctx, bm[i].name,
                          err == LV_E_UNJUDGED && v.status == LV_E_UNJUDGED &&
                              v.reason == LV_REASON_BUDGET_EXHAUSTED &&
                              v.verdict != LV_TRI_LEGAL &&
                              v.diag.budget_kind == bm[i].kind &&
                              m7v_trace_count(g_trace, "chk_check") == 1,
                          "err=%s status=%s verdict=%s reason=%u bkind=%u want=%u trace=%d",
                          m7v_errname(err), m7v_errname(v.status),
                          lvmps_tri_name(v.verdict), (unsigned)v.reason,
                          v.diag.budget_kind, bm[i].kind,
                          m7v_trace_count(g_trace, "chk_check"));
            }
        }
        /* checker remains usable after failures */
        knob_set("chk_mode", "legal");
        checker_query(&q, &budget);
        memset(&v, 0, sizeof(v));
        err = cops->check(cops->ctx, &q, &v);
        m7v_check(&ctx, "checker usable after failures (LEGAL)",
                  err == LV_OK && v.status == LV_OK && v.verdict == LV_TRI_LEGAL,
                  "err=%s verdict=%s", m7v_errname(err), lvmps_tri_name(v.verdict));
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        m7v_check(&ctx, "checker unload", err == LV_OK, "err=%s", m7v_errname(err));
    }

    /* ============================== auth ============================== */
    {
        lv_bridge_python_plugin *p = NULL;
        const lv_auth_ops *aops = NULL;
        lv_auth_query q;
        lv_auth_result ar;
        static const char *modes[] = {"allow", "deny", "undecided", "wait", "rebind",
                                      "raise", "nonok_allow", "problem_allow",
                                      "legal_deny", "undecided_allow", "bad_verdict",
                                      "bad_action"};
        int allowed_count = 0;

        memset(&diag, 0, sizeof(diag));
        err = load_role(ops, "m7v_py_auth.py", "m7v.py.auth", 400u, &p, &diag);
        m7v_check(&ctx, "auth load", err == LV_OK && p != NULL, "err=%s %s",
                  m7v_errname(err), diag.detail != NULL ? diag.detail : "");
        if (p == NULL) {
            return m7v_finish(&ctx);
        }
        err = lvmps_bridge_python_plugin_auth_ops(p, &aops, &diag);
        m7v_check(&ctx, "auth ops obtained", err == LV_OK && aops != NULL,
                  "err=%s", m7v_errname(err));
        if (aops == NULL) {
            return m7v_finish(&ctx);
        }
        m7v_check(&ctx, "auth ops forced SLOW and provider identity consistent",
                  aops->api_version == LVMPS_AUTH_API_VERSION &&
                      aops->path_class == (uint32_t)LV_AUTH_SLOW &&
                      aops->provider_id != NULL &&
                      strcmp(aops->provider_id, "m7v.py.auth.v1") == 0 &&
                      aops->provider_id_hash ==
                          lvmps_fnv1a64(aops->provider_id, strlen(aops->provider_id)),
                  "path=%u provider=%s", aops->path_class,
                  aops->provider_id != NULL ? aops->provider_id : "(null)");

        for (int i = 0; i < 12; ++i) {
            char nm[96];
            bool allowed;
            knob_set("auth_mode", modes[i]);
            auth_query(&q);
            memset(&ar, 0x5A, sizeof(ar));
            m7v_trace_reset(g_trace);
            err = aops->decide(aops->ctx, &q, &ar);
            allowed = (ar.status == LV_OK && ar.verdict == LV_TRI_LEGAL &&
                       ar.action == (uint32_t)LV_AUTH_ALLOW);
            if (allowed) {
                allowed_count += 1;
            }
            (void)snprintf(nm, sizeof(nm), "auth mode %s", modes[i]);
            if (i == 0) {
                m7v_check(&ctx, nm,
                          err == LV_OK && ar.status == LV_OK &&
                              ar.verdict == LV_TRI_LEGAL &&
                              ar.action == (uint32_t)LV_AUTH_ALLOW &&
                              ar.policy_version == 7u &&
                              ar.evidence.kind == (uint32_t)LV_EVIDENCE_POLICY &&
                              ar.evidence.data == NULL && ar.evidence.len == 0u &&
                              ar.evidence.digest == lvmps_fnv1a64("m7v-allow", 9u) &&
                              m7v_trace_count(g_trace, "auth_decide") == 1,
                          "err=%s status=%s verdict=%s action=%u pv=%llu trace=%d",
                          m7v_errname(err), m7v_errname(ar.status),
                          lvmps_tri_name(ar.verdict), ar.action,
                          (unsigned long long)ar.policy_version,
                          m7v_trace_count(g_trace, "auth_decide"));
            } else if (i == 1) {
                m7v_check(&ctx, nm,
                          err == LV_OK && ar.status == LV_OK &&
                              ar.verdict == LV_TRI_PROBLEM &&
                              ar.action == (uint32_t)LV_AUTH_DENY,
                          "err=%s status=%s verdict=%s action=%u", m7v_errname(err),
                          m7v_errname(ar.status), lvmps_tri_name(ar.verdict), ar.action);
            } else if (i == 2) {
                m7v_check(&ctx, nm,
                          err == LV_OK && ar.status == LV_OK &&
                              ar.verdict == LV_TRI_UNDECIDABLE &&
                              ar.action == (uint32_t)LV_AUTH_UNDECIDED,
                          "err=%s status=%s verdict=%s action=%u", m7v_errname(err),
                          m7v_errname(ar.status), lvmps_tri_name(ar.verdict), ar.action);
            } else {
                m7v_check(&ctx, nm,
                          !allowed && ar.action != (uint32_t)LV_AUTH_ALLOW &&
                              ar.verdict != LV_TRI_LEGAL &&
                              (i == 3 || i == 4 || err != LV_OK || ar.status != LV_OK ||
                               ar.verdict != LV_TRI_LEGAL) &&
                              m7v_trace_count(g_trace, "auth_decide") == 1,
                          "err=%s status=%s verdict=%s action=%u allowed=%d trace=%d",
                          m7v_errname(err), m7v_errname(ar.status),
                          lvmps_tri_name(ar.verdict), ar.action, allowed ? 1 : 0,
                          m7v_trace_count(g_trace, "auth_decide"));
            }
        }
        m7v_check(&ctx, "auth: only OK+LEGAL+ALLOW allowed (exactly 1 allow case)",
                  allowed_count == 1, "allowed_count=%d", allowed_count);
        knob_set("auth_mode", "allow");
        auth_query(&q);
        memset(&ar, 0, sizeof(ar));
        err = aops->decide(aops->ctx, &q, &ar);
        m7v_check(&ctx, "auth usable after failures (ALLOW)",
                  err == LV_OK && ar.status == LV_OK && ar.verdict == LV_TRI_LEGAL &&
                      ar.action == (uint32_t)LV_AUTH_ALLOW,
                  "err=%s verdict=%s action=%u", m7v_errname(err),
                  lvmps_tri_name(ar.verdict), ar.action);
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        m7v_check(&ctx, "auth unload", err == LV_OK, "err=%s", m7v_errname(err));
    }

    /* ============================ disposal ============================ */
    {
        lv_bridge_python_plugin *p = NULL;
        const lv_disposal_ops *dops = NULL;
        lv_disposal_request rq;
        lv_disposal_result dr;
        static const char *modes[] = {"handled", "deferred", "failed", "raise",
                                      "nonok", "allow", "exempt", "delete",
                                      "numeric4", "legal_handled"};
        int handled_count = 0, deferred_count = 0, other_outcomes = 0;

        memset(&diag, 0, sizeof(diag));
        err = load_role(ops, "m7v_py_disposal.py", "m7v.py.disposal", 400u, &p, &diag);
        m7v_check(&ctx, "disposal load", err == LV_OK && p != NULL, "err=%s %s",
                  m7v_errname(err), diag.detail != NULL ? diag.detail : "");
        if (p == NULL) {
            return m7v_finish(&ctx);
        }
        err = lvmps_bridge_python_plugin_disposal_ops(p, &dops, &diag);
        m7v_check(&ctx, "disposal ops obtained", err == LV_OK && dops != NULL,
                  "err=%s", m7v_errname(err));
        if (dops == NULL) {
            return m7v_finish(&ctx);
        }
        m7v_check(&ctx, "disposal ops forced SLOW, categories/max_retries/identity valid",
                  dops->api_version == LVMPS_DISPOSAL_API_VERSION &&
                      dops->path_class == (uint32_t)LV_DISPOSAL_SLOW &&
                      dops->plugin_id != NULL &&
                      strcmp(dops->plugin_id, "m7v.py.disposal") == 0 &&
                      dops->plugin_id_hash ==
                          lvmps_fnv1a64(dops->plugin_id, strlen(dops->plugin_id)) &&
                      dops->categories == 7u && dops->max_retries == 4u &&
                      dops->version == 1u,
                  "path=%u cats=%u retries=%u", dops->path_class, dops->categories,
                  dops->max_retries);

        for (int i = 0; i < 10; ++i) {
            char nm[96];
            bool is_failed;
            knob_set("disp_mode", modes[i]);
            disposal_request(&rq);
            memset(&dr, 0x5A, sizeof(dr));
            m7v_trace_reset(g_trace);
            err = dops->dispose(dops->ctx, &rq, &dr);
            is_failed = dr.outcome == (uint32_t)LV_DISPOSAL_FAILED;
            if (dr.outcome == (uint32_t)LV_DISPOSAL_HANDLED) {
                handled_count += 1;
            } else if (dr.outcome == (uint32_t)LV_DISPOSAL_DEFERRED) {
                deferred_count += 1;
            } else if (dr.outcome != (uint32_t)LV_DISPOSAL_FAILED) {
                other_outcomes += 1;
            }
            (void)snprintf(nm, sizeof(nm), "disposal mode %s", modes[i]);
            if (i == 0) {
                m7v_check(&ctx, nm,
                          err == LV_OK && dr.status == LV_OK &&
                              dr.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
                              dr.evidence.kind == (uint32_t)LV_EVIDENCE_DISPOSAL &&
                              dr.evidence.version == 1u && dr.evidence.data == NULL &&
                              dr.evidence.len == 0u &&
                              dr.evidence.digest == lvmps_fnv1a64("m7v-handled", 11u) &&
                              dr.verdict != LV_TRI_LEGAL &&
                              m7v_trace_count(g_trace, "disp_dispose") == 1,
                          "err=%s status=%s outcome=%u verdict=%s trace=%d",
                          m7v_errname(err), m7v_errname(dr.status), dr.outcome,
                          lvmps_tri_name(dr.verdict),
                          m7v_trace_count(g_trace, "disp_dispose"));
            } else if (i == 1) {
                m7v_check(&ctx, nm,
                          err == LV_OK && dr.status == LV_OK &&
                              dr.outcome == (uint32_t)LV_DISPOSAL_DEFERRED,
                          "err=%s status=%s outcome=%u", m7v_errname(err),
                          m7v_errname(dr.status), dr.outcome);
            } else if (i == 2) {
                m7v_check(&ctx, nm,
                          is_failed && dr.outcome == (uint32_t)LV_DISPOSAL_FAILED &&
                              dr.status != LV_OK && dr.verdict != LV_TRI_LEGAL,
                          "err=%s status=%s outcome=%u", m7v_errname(err),
                          m7v_errname(dr.status), dr.outcome);
            } else if (i == 3 || i == 4) {
                m7v_check(&ctx, nm,
                          is_failed && err != LV_OK && dr.status != LV_OK &&
                              dr.verdict != LV_TRI_LEGAL,
                          "err=%s status=%s outcome=%u", m7v_errname(err),
                          m7v_errname(dr.status), dr.outcome);
            } else if (i == 9) {
                m7v_check(&ctx, nm,
                          err == LV_OK && dr.status == LV_OK &&
                              dr.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
                              dr.verdict != LV_TRI_LEGAL &&
                              m7v_trace_count(g_trace, "disp_dispose") == 1,
                          "err=%s status=%s outcome=%u verdict=%s (LEGAL normalized)",
                          m7v_errname(err), m7v_errname(dr.status), dr.outcome,
                          lvmps_tri_name(dr.verdict));
            } else {
                m7v_check(&ctx, nm,
                          is_failed && err != LV_OK && dr.status != LV_OK &&
                              dr.verdict != LV_TRI_LEGAL &&
                              m7v_trace_count(g_trace, "disp_dispose") == 1,
                          "err=%s status=%s outcome=%u verdict=%s trace=%d",
                          m7v_errname(err), m7v_errname(dr.status), dr.outcome,
                          lvmps_tri_name(dr.verdict),
                          m7v_trace_count(g_trace, "disp_dispose"));
            }
        }
        m7v_check(&ctx, "disposal: outcomes only HANDLED(1) from handled + legal_handled, DEFERRED(2) once, rest FAILED(3); no allow/exempt/delete",
                  handled_count == 2 && deferred_count == 1 && other_outcomes == 0,
                  "handled=%d deferred=%d other=%d", handled_count, deferred_count,
                  other_outcomes);
        knob_set("disp_mode", "handled");
        disposal_request(&rq);
        memset(&dr, 0, sizeof(dr));
        err = dops->dispose(dops->ctx, &rq, &dr);
        m7v_check(&ctx, "disposal usable after failures (HANDLED)",
                  err == LV_OK && dr.outcome == (uint32_t)LV_DISPOSAL_HANDLED,
                  "err=%s outcome=%u", m7v_errname(err), dr.outcome);
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        m7v_check(&ctx, "disposal unload", err == LV_OK, "err=%s", m7v_errname(err));
    }

    /* ============ fast path_class claims are rejected at load ============ */
    {
        static const char *files[3] = {"m7v_py_checker_fast.py", "m7v_py_auth_fast.py",
                                       "m7v_py_disposal_fast.py"};
        static const char *ids[3] = {"m7v.py.checker.fast", "m7v.py.auth.fast",
                                     "m7v.py.disposal.fast"};
        for (int i = 0; i < 3; ++i) {
            lv_bridge_python_plugin *p = NULL;
            char nm[96];

            memset(&diag, 0, sizeof(diag));
            err = load_role(ops, files[i], ids[i], 200u, &p, &diag);
            (void)snprintf(nm, sizeof(nm), "fast claim rejected: %s", files[i]);
            m7v_check(&ctx, nm,
                      err == LV_E_TYPE_MISMATCH && p == NULL &&
                          diag.reason == LV_REASON_TYPE_MISMATCH,
                      "err=%s ptr=%p reason=%u detail=%s", m7v_errname(err),
                      (void *)p, (unsigned)diag.reason,
                      diag.detail != NULL ? diag.detail : "");
            if (p != NULL) {
                (void)lvmps_bridge_python_plugin_unload(p, &diag);
            }
        }
        err = lvmps_bridge_session_stats(ops, &st);
        m7v_check(&ctx, "no fast-claim plugin became active; session clean",
                  err == LV_OK && st.active_plugins == 0u && st.inflight == 0u &&
                      st.outstanding_handles == 0u,
                  "active=%u inflight=%u outstanding=%u", st.active_plugins,
                  st.inflight, st.outstanding_handles);
        m7v_check(&ctx, "stats: budget/timeouts/exceptions/failures counted",
                  st.budget_exceeded >= 2u && st.timeouts >= 1u && st.exceptions >= 2u &&
                      st.failures >= 20u,
                  "budget=%llu timeouts=%llu exceptions=%llu failures=%llu",
                  (unsigned long long)st.budget_exceeded,
                  (unsigned long long)st.timeouts,
                  (unsigned long long)st.exceptions,
                  (unsigned long long)st.failures);
    }

    err = ops->fini(ops->ctx);
    m7v_check(&ctx, "session fini", err == LV_OK, "err=%s", m7v_errname(err));
    (void)lvmps_bridge_python_session_close(ops);
    (void)unlink(g_trace);
    (void)unlink(g_knob);
    return m7v_finish(&ctx);
}
