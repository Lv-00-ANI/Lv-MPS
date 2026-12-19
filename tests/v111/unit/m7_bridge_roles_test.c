/* M7 unit: Python slow-path role adapters (checker / auth / disposal).
 *
 * Verifies: forced SLOW path class and rejection of fast claims; checker
 * tri-state/fail-closed/budget enforcement; auth allow/deny/undecided and
 * fail-closed normalization (never ALLOW on failure); disposal outcome
 * mapping (never allow/exempt/delete) and fallback; observe hook; and a real
 * gate strict-hot rejection that never invokes Python.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>

#include "internal/bridge/bridge_service.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_checks = 0;
static int g_fail = 0;

#define CHECK(cond, ...) \
    do { \
        g_checks += 1; \
        if (!(cond)) { \
            g_fail += 1; \
            (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__); \
            (void)fprintf(stderr, "\n"); \
        } \
    } while (0)

static const char *example_dir(void)
{
    const char *d = getenv("LVMPS_M7_EXAMPLE_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return "examples/v111/python";
}

static char g_trace[256];
static char g_knobs[256];
static char g_knob_names[16][64];
static char g_knob_vals[16][128];
static int g_knob_n = 0;

static void knob_write(void)
{
    FILE *f = fopen(g_knobs, "w");
    int i;

    if (f == NULL) {
        return;
    }
    for (i = 0; i < g_knob_n; ++i) {
        (void)fprintf(f, "%s=%s\n", g_knob_names[i], g_knob_vals[i]);
    }
    (void)fclose(f);
}

static void knob_set(const char *name, const char *value)
{
    int i;

    for (i = 0; i < g_knob_n; ++i) {
        if (strcmp(g_knob_names[i], name) == 0) {
            (void)snprintf(g_knob_vals[i], sizeof(g_knob_vals[i]), "%s", value);
            knob_write();
            return;
        }
    }
    if (g_knob_n < 16) {
        (void)snprintf(g_knob_names[g_knob_n], sizeof(g_knob_names[0]), "%s",
                       name);
        (void)snprintf(g_knob_vals[g_knob_n], sizeof(g_knob_vals[0]), "%s",
                       value);
        g_knob_n += 1;
        knob_write();
    }
}

static void knob_clear(void)
{
    g_knob_n = 0;
    knob_write();
}

static int trace_count(const char *word)
{
    FILE *f = fopen(g_trace, "r");
    char line[128];
    int n = 0;

    if (f == NULL) {
        return 0;
    }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[len - 1u] = '\0';
            len -= 1u;
        }
        if (strcmp(line, word) == 0) {
            n += 1;
        }
    }
    (void)fclose(f);
    return n;
}

static void trace_reset(void)
{
    (void)unlink(g_trace);
}

static lv_cell_id test_cell(void)
{
    lv_cell_id c;
    c.realm = 0x7001u;
    c.instance = 0x7002u;
    c.generation = 1u;
    return c;
}

static lv_err load_role(lv_bridge_ops *ops, const char *file, const char *id,
                        uint32_t version, uint32_t timeout_ms,
                        lv_bridge_python_plugin **out, lv_diag *diag)
{
    lv_bridge_python_plugin_spec spec;
    char path[512];

    (void)snprintf(path, sizeof(path), "%s/%s", example_dir(), file);
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.plugin_id = id;
    spec.plugin_version = version;
    spec.timeout_ms = timeout_ms;
    spec.cell = test_cell();
    return lvmps_bridge_python_plugin_load(ops, &spec, out, diag);
}

static void make_checker_query(lv_checker_query *q, uint64_t steps,
                               uint32_t depth)
{
    memset(q, 0, sizeof(*q));
    q->op.issuance_domain = 11u;
    q->op.boot_generation = 22u;
    q->op.sequence = 33u;
    q->subject = test_cell();
    q->type_id = 0x3001u;
    q->type_version = 1u;
    q->content_hash = UINT64_C(0x51A7E5C0DE123401);
    q->mode = (uint32_t)LV_MODE_RESTRICTED;
    q->facts_codec = 0u;
    q->view_epoch = 5u;
    q->budget.steps = steps;
    q->budget.bytes = 1024u;
    q->budget.depth = depth;
}

static void test_checker_role(lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_err err;
    const lv_checker_ops *cops = NULL;
    lv_checker_query q;
    lv_verdict v;

    knob_clear();
    trace_reset();

    /* fast-path claim rejected at load */
    err = load_role(ops, "py_checker_fast.py", "example.py.checker.fast", 1u,
                    1000u, &p, &diag);
    CHECK(err == LV_E_TYPE_MISMATCH && p == NULL,
          "python checker declaring fast path rejected (err=%u)", err);

    err = load_role(ops, "py_checker.py", "example.py.checker", 1u, 2000u, &p,
                    &diag);
    CHECK(err == LV_OK && p != NULL, "checker load (err=%u)", err);
    if (p == NULL) {
        return;
    }
    err = lvmps_bridge_python_plugin_checker_ops(p, &cops, &diag);
    CHECK(err == LV_OK && cops != NULL, "checker ops getter (err=%u)", err);
    if (cops == NULL) {
        return;
    }
    CHECK(cops->api_version == LVMPS_CHECKER_API_VERSION &&
              cops->path_class == (uint32_t)LV_CHECKER_SLOW,
          "python checker is always SLOW (path=%u)", cops->path_class);
    CHECK(strcmp(cops->checker_id, "example.py.checker") == 0 &&
              cops->checker_id_hash ==
                  lvmps_fnv1a64(cops->checker_id, strlen(cops->checker_id)),
          "checker identity/hash");
    CHECK(cops->type_id == 0x3001u && cops->type_version == 1u &&
              cops->content_hash == UINT64_C(0x51A7E5C0DE123401) &&
              cops->version == 1u,
          "checker type binding");
    CHECK(cops->budget.steps == 300u && cops->budget.bytes == 1024u &&
              cops->budget.depth == 8u && cops->dependency_count == 0u,
          "checker budget/deps");
    {
        const lv_auth_ops *aops = NULL;
        err = lvmps_bridge_python_plugin_auth_ops(p, &aops, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH, "wrong role getter rejected (err=%u)",
              err);
    }

    /* D-M7-02: declared checker dependencies must survive into lv_checker_ops. */
    {
        lv_bridge_python_plugin *dp = NULL;
        lv_bridge_python_plugin *bp = NULL;
        const lv_checker_ops *dcops = NULL;
        lv_bridge_stats sb;
        lv_bridge_stats sa;

        err = load_role(ops, "py_checker_deps.py", "example.py.checker.deps", 1u,
                        2000u, &dp, &diag);
        CHECK(err == LV_OK && dp != NULL, "checker deps plugin load (err=%u)", err);
        if (dp != NULL) {
            err = lvmps_bridge_python_plugin_checker_ops(dp, &dcops, &diag);
            CHECK(err == LV_OK && dcops != NULL &&
                      dcops->path_class == (uint32_t)LV_CHECKER_SLOW,
                  "checker deps ops obtained and slow");
            if (dcops != NULL) {
                CHECK(dcops->dependency_count == 2u &&
                          dcops->dependencies != NULL &&
                          dcops->dependencies[0].checker_id != NULL &&
                          strcmp(dcops->dependencies[0].checker_id,
                                 "kplug.base_checkers") == 0 &&
                          dcops->dependencies[0].checker_id_hash ==
                              lvmps_fnv1a64("kplug.base_checkers", strlen("kplug.base_checkers")) &&
                          dcops->dependencies[0].min_version == 1u &&
                          dcops->dependencies[1].checker_id != NULL &&
                          strcmp(dcops->dependencies[1].checker_id,
                                 "example.user.checker.extra") == 0 &&
                          dcops->dependencies[1].checker_id_hash ==
                              lvmps_fnv1a64("example.user.checker.extra", strlen("example.user.checker.extra")) &&
                          dcops->dependencies[1].min_version == 2u,
                      "checker declared dependencies preserved (count=%u deps=%p m0=%llu m1=%llu)",
                      dcops->dependency_count,
                      (const void *)dcops->dependencies,
                      (unsigned long long)dcops->dependencies[0].min_version,
                      (unsigned long long)dcops->dependencies[1].min_version);
            }
            err = lvmps_bridge_python_plugin_unload(dp, &diag);
            CHECK(err == LV_OK, "checker deps plugin unload (err=%u)", err);
        }
        /* malformed dependency metadata is rejected before init; no plugin left */
        memset(&sb, 0, sizeof(sb));
        (void)lvmps_bridge_session_stats(ops, &sb);
        trace_reset();
        err = load_role(ops, "py_checker_bad_dep.py",
                        "example.py.checker.baddep", 1u, 2000u, &bp, &diag);
        memset(&sa, 0, sizeof(sa));
        (void)lvmps_bridge_session_stats(ops, &sa);
        CHECK(err == LV_E_TYPE_MISMATCH && bp == NULL &&
                  diag.reason == LV_REASON_TYPE_MISMATCH &&
                  sa.active_plugins == sb.active_plugins &&
                  trace_count("checker.init") == 0 && trace_count("checker.fini") == 0,
              "malformed checker dependency rejected before init (err=%u active=%u trace=%d)",
              err, sa.active_plugins, trace_count("checker.init"));
    }

    make_checker_query(&q, 300u, 8u);
    memset(&v, 0, sizeof(v));
    err = cops->check(cops->ctx, &q, &v);
    CHECK(err == LV_OK && v.verdict == LV_TRI_LEGAL && v.status == LV_OK &&
              v.reason == LV_REASON_NONE,
          "legal checker (err=%u verdict=%d status=%u)", err, (int)v.verdict,
          v.status);
    CHECK(v.evidence.kind == (uint32_t)LV_EVIDENCE_VERDICT &&
              v.evidence.digest != 0u && v.evidence.data == NULL &&
              v.evidence.len == 0u,
          "checker evidence is a digest");

    knob_set("LVMPS_M7_PY_CHECK_MODE", "problem");
    memset(&v, 0, sizeof(v));
    err = cops->check(cops->ctx, &q, &v);
    CHECK(err == LV_OK && v.verdict == LV_TRI_PROBLEM && v.status == LV_OK &&
              v.reason == LV_REASON_OUT_OF_SCOPE,
          "problem checker (err=%u verdict=%d reason=%u)", err,
          (int)v.verdict, v.reason);

    knob_set("LVMPS_M7_PY_CHECK_MODE", "undecidable");
    memset(&v, 0, sizeof(v));
    err = cops->check(cops->ctx, &q, &v);
    CHECK(err == LV_OK && v.verdict == LV_TRI_UNDECIDABLE &&
              v.status == LV_OK && v.reason == LV_REASON_UNDECIDABLE,
          "undecidable checker verdict with OK status (err=%u verdict=%d reason=%u)",
          err, (int)v.verdict, v.reason);

    knob_set("LVMPS_M7_PY_CHECK_MODE", "raise");
    {
        lv_bridge_stats sb;
        lv_bridge_stats sa;
        memset(&sb, 0, sizeof(sb));
        (void)lvmps_bridge_session_stats(ops, &sb);
        memset(&v, 0, sizeof(v));
        err = cops->check(cops->ctx, &q, &v);
        memset(&sa, 0, sizeof(sa));
        (void)lvmps_bridge_session_stats(ops, &sa);
        CHECK(sa.failures == sb.failures + 1u,
              "checker exception increments session failures (before=%llu after=%llu)",
              (unsigned long long)sb.failures, (unsigned long long)sa.failures);
    }
    CHECK(err == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE &&
              v.status == LV_E_UNJUDGED && v.reason == LV_REASON_UNDECIDABLE &&
              v.diag.detail != NULL &&
              strstr(v.diag.detail, "RuntimeError") != NULL,
          "checker exception fails closed (err=%u verdict=%d detail=%s)", err,
          (int)v.verdict, v.diag.detail != NULL ? v.diag.detail : "(null)");

    knob_set("LVMPS_M7_PY_CHECK_MODE", "malformed");
    memset(&v, 0, sizeof(v));
    err = cops->check(cops->ctx, &q, &v);
    CHECK(err == LV_E_TYPE_MISMATCH && v.verdict == LV_TRI_UNDECIDABLE &&
              v.status == LV_E_TYPE_MISMATCH,
          "malformed checker result fails closed (err=%u verdict=%d)", err,
          (int)v.verdict);

    knob_set("LVMPS_M7_PY_CHECK_MODE", "bad_verdict");
    memset(&v, 0, sizeof(v));
    err = cops->check(cops->ctx, &q, &v);
    CHECK(err == LV_E_TYPE_MISMATCH && v.verdict == LV_TRI_UNDECIDABLE,
          "invalid checker verdict fails closed (err=%u verdict=%d)", err,
          (int)v.verdict);

    knob_set("LVMPS_M7_PY_CHECK_MODE", "status_undecidable");
    memset(&v, 0, sizeof(v));
    err = cops->check(cops->ctx, &q, &v);
    CHECK(err == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE &&
              v.reason == LV_REASON_UNDECIDABLE,
          "non-OK status with LEGAL verdict becomes UNDECIDABLE (err=%u verdict=%d)",
          err, (int)v.verdict);

    knob_set("LVMPS_M7_PY_CHECK_MODE", "budget_steps");
    make_checker_query(&q, 100u, 8u);
    memset(&v, 0, sizeof(v));
    err = cops->check(cops->ctx, &q, &v);
    CHECK(err == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE &&
              v.reason == LV_REASON_BUDGET_EXHAUSTED &&
              v.diag.budget_kind == (uint32_t)LV_BUDGET_STEPS,
          "step budget exceeded fails closed (err=%u reason=%u bk=%u)", err,
          v.reason, v.diag.budget_kind);

    knob_set("LVMPS_M7_PY_CHECK_MODE", "budget_depth");
    make_checker_query(&q, 100000u, 8u);
    memset(&v, 0, sizeof(v));
    err = cops->check(cops->ctx, &q, &v);
    CHECK(err == LV_E_UNJUDGED && v.verdict == LV_TRI_UNDECIDABLE &&
              v.reason == LV_REASON_BUDGET_EXHAUSTED &&
              v.diag.budget_kind == (uint32_t)LV_BUDGET_DEPTH,
          "depth budget exceeded fails closed (err=%u reason=%u bk=%u)", err,
          v.reason, v.diag.budget_kind);

    /* time budget via a slow checker and a short plugin timeout */
    knob_clear();
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_OK, "unload checker for slow test (err=%u)", err);
    err = load_role(ops, "py_checker.py", "example.py.checker", 1u, 100u, &p,
                    &diag);
    CHECK(err == LV_OK && p != NULL, "load slow checker (err=%u)", err);
    if (p != NULL) {
        const lv_checker_ops *cops2 = NULL;
        knob_set("LVMPS_M7_PY_CHECK_SLEEP", "0.25");
        err = lvmps_bridge_python_plugin_checker_ops(p, &cops2, &diag);
        CHECK(err == LV_OK && cops2 != NULL, "slow checker ops");
        if (cops2 != NULL) {
            make_checker_query(&q, 300u, 8u);
            memset(&v, 0, sizeof(v));
            err = cops2->check(cops2->ctx, &q, &v);
            CHECK(err == LV_E_UNJUDGED &&
                      v.verdict == LV_TRI_UNDECIDABLE &&
                      v.reason == LV_REASON_BUDGET_EXHAUSTED &&
                      v.diag.budget_kind == (uint32_t)LV_BUDGET_TIME_NS,
                  "slow checker time budget fails closed (err=%u reason=%u bk=%u)",
                  err, v.reason, v.diag.budget_kind);
        }
        knob_clear();
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        CHECK(err == LV_OK, "unload slow checker (err=%u)", err);
        err = lvmps_bridge_python_plugin_checker_ops(p, &cops, &diag);
        CHECK(err == LV_E_STALE_HANDLE,
              "checker ops after unload is stale (err=%u)", err);
    }
}

static void test_auth_role(lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_err err;
    const lv_auth_ops *aops = NULL;
    lv_auth_query q;
    lv_auth_result r;

    knob_clear();
    trace_reset();
    err = load_role(ops, "py_auth.py", "example.py.auth", 1u, 2000u, &p, &diag);
    CHECK(err == LV_OK && p != NULL, "auth load (err=%u)", err);
    if (p == NULL) {
        return;
    }
    err = lvmps_bridge_python_plugin_auth_ops(p, &aops, &diag);
    CHECK(err == LV_OK && aops != NULL, "auth ops getter (err=%u)", err);
    if (aops == NULL) {
        return;
    }
    CHECK(aops->api_version == LVMPS_AUTH_API_VERSION &&
              aops->path_class == (uint32_t)LV_AUTH_SLOW,
          "python auth is always SLOW (path=%u)", aops->path_class);
    CHECK(strcmp(aops->provider_id, "example.py.auth") == 0 &&
              aops->provider_id_hash ==
                  lvmps_fnv1a64(aops->provider_id, strlen(aops->provider_id)) &&
              aops->version == 1u && aops->decide != NULL &&
              aops->observe != NULL,
          "auth identity/observe");
    {
        const lv_disposal_ops *dops = NULL;
        err = lvmps_bridge_python_plugin_disposal_ops(p, &dops, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH, "wrong role getter rejected (err=%u)",
              err);
    }

    memset(&q, 0, sizeof(q));
    q.op.issuance_domain = 11u;
    q.op.boot_generation = 22u;
    q.op.sequence = 33u;
    q.subject = test_cell();
    q.owner = test_cell();
    q.kind = 1u;
    q.mode = (uint32_t)LV_MODE_RESTRICTED;
    q.binding_gen = 3u;
    q.task_gen = 4u;
    q.view_epoch = 5u;
    q.policy_version = 7u;
    q.deadline.ns = UINT64_C(999999999999);
    q.deadline.boot_generation = lvmps_boot_generation();
    q.now.ns = 1u;
    q.now.boot_generation = lvmps_boot_generation();
    q.budget.steps = 5000u;
    q.budget.bytes = 4096u;
    q.budget.depth = 16u;

    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_OK && r.status == LV_OK && r.verdict == LV_TRI_LEGAL &&
              r.action == (uint32_t)LV_AUTH_ALLOW &&
              r.policy_version == 7u &&
              r.evidence.kind == (uint32_t)LV_EVIDENCE_POLICY &&
              r.evidence.digest != 0u,
          "auth allow (err=%u verdict=%d action=%u pv=%llu)", err,
          (int)r.verdict, r.action, (unsigned long long)r.policy_version);

    knob_set("LVMPS_M7_PY_AUTH_MODE", "policy");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_OK && r.verdict == LV_TRI_LEGAL &&
              r.action == (uint32_t)LV_AUTH_ALLOW && r.policy_version == 8u,
          "auth policy_version propagated (pv=%llu)",
          (unsigned long long)r.policy_version);

    knob_set("LVMPS_M7_PY_AUTH_MODE", "deny");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_OK && r.verdict == LV_TRI_PROBLEM &&
              r.action == (uint32_t)LV_AUTH_DENY && r.reason == LV_REASON_AUTH_DENIED,
          "auth deny (err=%u verdict=%d action=%u)", err, (int)r.verdict,
          r.action);

    knob_set("LVMPS_M7_PY_AUTH_MODE", "undecided");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_OK && r.status == LV_OK &&
              r.verdict == LV_TRI_UNDECIDABLE &&
              r.action == (uint32_t)LV_AUTH_UNDECIDED,
          "auth undecided verdict with OK status (err=%u verdict=%d)",
          err, (int)r.verdict);

    knob_set("LVMPS_M7_PY_AUTH_MODE", "allow_nonok");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_E_TYPE_MISMATCH && r.status == LV_E_TYPE_MISMATCH &&
              r.verdict == LV_TRI_UNDECIDABLE &&
              r.action != (uint32_t)LV_AUTH_ALLOW,
          "non-OK ALLOW is normalized fail-closed (err=%u verdict=%d action=%u)",
          err, (int)r.verdict, r.action);

    knob_set("LVMPS_M7_PY_AUTH_MODE", "problem_allow");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(r.verdict == LV_TRI_PROBLEM && r.action != (uint32_t)LV_AUTH_ALLOW,
          "PROBLEM+ALLOW cannot allow (verdict=%d action=%u)", (int)r.verdict,
          r.action);

    knob_set("LVMPS_M7_PY_AUTH_MODE", "legal_deny");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_E_UNJUDGED && r.verdict == LV_TRI_UNDECIDABLE &&
              r.action == (uint32_t)LV_AUTH_UNDECIDED,
          "LEGAL+DENY contradiction fails closed (err=%u verdict=%d action=%u)",
          err, (int)r.verdict, r.action);

    knob_set("LVMPS_M7_PY_AUTH_MODE", "raise");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_E_UNJUDGED && r.verdict == LV_TRI_UNDECIDABLE &&
              r.action == (uint32_t)LV_AUTH_UNDECIDED &&
              r.diag.detail != NULL &&
              strstr(r.diag.detail, "RuntimeError") != NULL,
          "auth exception fails closed (err=%u verdict=%d detail=%s)", err,
          (int)r.verdict, r.diag.detail != NULL ? r.diag.detail : "(null)");

    knob_set("LVMPS_M7_PY_AUTH_MODE", "invalid");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_E_TYPE_MISMATCH && r.verdict == LV_TRI_UNDECIDABLE &&
              r.action == (uint32_t)LV_AUTH_UNDECIDED,
          "non-dict auth result fails closed (err=%u)", err);

    knob_set("LVMPS_M7_PY_AUTH_MODE", "wait");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_OK && r.action == (uint32_t)LV_AUTH_WAIT,
          "auth WAIT preserved (action=%u)", r.action);
    knob_set("LVMPS_M7_PY_AUTH_MODE", "rebind");
    memset(&r, 0, sizeof(r));
    err = aops->decide(aops->ctx, &q, &r);
    CHECK(err == LV_OK && r.action == (uint32_t)LV_AUTH_REBIND,
          "auth REBIND preserved (action=%u)", r.action);

    /* observe hook */
    {
        lv_auth_observe ev;
        char evbytes[2] = {1, 2};
        memset(&ev, 0, sizeof(ev));
        ev.kind = (uint32_t)LV_AUTH_OBSERVE_BOUND;
        ev.version = 1u;
        ev.domain = test_cell();
        ev.evidence.ptr = (const uint8_t *)evbytes;
        ev.evidence.len = sizeof(evbytes);
        trace_reset();
        err = aops->observe(aops->ctx, &ev);
        CHECK(err == LV_OK && trace_count("observe") == 1,
              "auth observe invoked (err=%u count=%d)", err,
              trace_count("observe"));
    }
    knob_clear();
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_OK, "unload auth (err=%u)", err);
}

static void test_disposal_role(lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_err err;
    const lv_disposal_ops *dops = NULL;
    lv_disposal_request q;
    lv_disposal_result r;
    uint8_t evdata[4] = {1u, 2u, 3u, 4u};

    knob_clear();
    err = load_role(ops, "py_disposal.py", "example.py.disposal", 1u, 2000u,
                    &p, &diag);
    CHECK(err == LV_OK && p != NULL, "disposal load (err=%u)", err);
    if (p == NULL) {
        return;
    }
    err = lvmps_bridge_python_plugin_disposal_ops(p, &dops, &diag);
    CHECK(err == LV_OK && dops != NULL, "disposal ops getter (err=%u)", err);
    if (dops == NULL) {
        return;
    }
    CHECK(dops->api_version == LVMPS_DISPOSAL_API_VERSION &&
              dops->path_class == (uint32_t)LV_DISPOSAL_SLOW,
          "python disposal is always SLOW (path=%u)", dops->path_class);
    CHECK(strcmp(dops->plugin_id, "example.py.disposal") == 0 &&
              dops->plugin_id_hash ==
                  lvmps_fnv1a64(dops->plugin_id, strlen(dops->plugin_id)) &&
              dops->categories == 3u && dops->max_retries == 2u &&
              dops->version == 1u,
          "disposal metadata");

    memset(&q, 0, sizeof(q));
    q.op.issuance_domain = 11u;
    q.op.boot_generation = 22u;
    q.op.sequence = 33u;
    q.subject = test_cell();
    q.mode = (uint32_t)LV_MODE_RESTRICTED;
    q.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
    q.reason = (uint32_t)LV_REASON_AUTH_DENIED;
    q.categories = 1u;
    q.fault_ref = 77u;
    q.commit_ref = 0u;
    q.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    q.evidence.version = 1u;
    q.evidence.data = evdata;
    q.evidence.len = sizeof(evdata);
    q.evidence.digest = lvmps_fnv1a64(evdata, sizeof(evdata));
    q.detail.ptr = (const uint8_t *)"blocked";
    q.detail.len = 7u;
    q.detail_codec = (uint32_t)LVMPS_CODEC_VERSION;
    q.budget_steps = 500u;

    memset(&r, 0, sizeof(r));
    err = dops->dispose(dops->ctx, &q, &r);
    CHECK(err == LV_OK && r.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
              r.status == LV_OK && r.verdict == LV_TRI_UNDECIDABLE &&
              r.evidence.kind == (uint32_t)LV_EVIDENCE_DISPOSAL &&
              r.evidence.digest != 0u,
          "disposal handled (err=%u outcome=%u verdict=%d)", err, r.outcome,
          (int)r.verdict);

    knob_set("LVMPS_M7_PY_DISP_MODE", "deferred");
    memset(&r, 0, sizeof(r));
    err = dops->dispose(dops->ctx, &q, &r);
    CHECK(err == LV_OK && r.outcome == (uint32_t)LV_DISPOSAL_DEFERRED,
          "disposal deferred (err=%u outcome=%u)", err, r.outcome);

    knob_set("LVMPS_M7_PY_DISP_MODE", "failed");
    memset(&r, 0, sizeof(r));
    err = dops->dispose(dops->ctx, &q, &r);
    CHECK(err == LV_E_UNJUDGED &&
              r.outcome == (uint32_t)LV_DISPOSAL_FAILED &&
              r.status == LV_E_UNJUDGED && r.verdict == LV_TRI_UNDECIDABLE,
          "disposal failed -> fallback signal (err=%u outcome=%u)", err,
          r.outcome);

    knob_set("LVMPS_M7_PY_DISP_MODE", "nonok");
    memset(&r, 0, sizeof(r));
    err = dops->dispose(dops->ctx, &q, &r);
    CHECK(err == LV_E_UNJUDGED &&
              r.outcome == (uint32_t)LV_DISPOSAL_FAILED &&
              r.status == LV_E_UNJUDGED,
          "disposal non-OK status -> FAILED (err=%u outcome=%u)", err,
          r.outcome);

    knob_set("LVMPS_M7_PY_DISP_MODE", "invalid");
    memset(&r, 0, sizeof(r));
    err = dops->dispose(dops->ctx, &q, &r);
    CHECK(err == LV_E_TYPE_MISMATCH &&
              r.outcome == (uint32_t)LV_DISPOSAL_FAILED,
          "disposal malformed result -> FAILED (err=%u outcome=%u)", err,
          r.outcome);

    knob_set("LVMPS_M7_PY_DISP_MODE", "raise");
    memset(&r, 0, sizeof(r));
    err = dops->dispose(dops->ctx, &q, &r);
    CHECK(err == LV_E_UNJUDGED &&
              r.outcome == (uint32_t)LV_DISPOSAL_FAILED &&
              r.diag.detail != NULL &&
              strstr(r.diag.detail, "RuntimeError") != NULL,
          "disposal exception -> FAILED (err=%u outcome=%u)", err, r.outcome);

    knob_set("LVMPS_M7_PY_DISP_MODE", "legal");
    memset(&r, 0, sizeof(r));
    err = dops->dispose(dops->ctx, &q, &r);
    CHECK(err == LV_OK && r.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
              r.verdict == LV_TRI_UNDECIDABLE,
          "informational LEGAL is not an allow (verdict=%d)", (int)r.verdict);

    /* invalid request is rejected before Python runs */
    {
        lv_disposal_request bad = q;
        bad.phase = 99u;
        memset(&r, 0, sizeof(r));
        err = dops->dispose(dops->ctx, &bad, &r);
        CHECK(err == LV_E_INTERNAL &&
                  r.outcome == (uint32_t)LV_DISPOSAL_FAILED,
              "invalid disposal request rejected (err=%u)", err);
    }
    knob_clear();
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_OK, "unload disposal (err=%u)", err);
}

/* ------------------------------------------------ real gate strict-hot check */

typedef struct checker_hook_ctx {
    const lv_checker_ops *cops;
    int calls;
} checker_hook_ctx;

static lv_err checker_hook_eval(void *ctx, const lv_gate_request *request,
                                lv_hook_decision *out)
{
    checker_hook_ctx *hc = (checker_hook_ctx *)ctx;
    lv_checker_query q;
    lv_verdict v;
    lv_err err;

    hc->calls += 1;
    memset(&q, 0, sizeof(q));
    q.op = request->op;
    q.subject = request->actor;
    q.type_id = 0x3001u;
    q.type_version = 1u;
    q.content_hash = UINT64_C(0x51A7E5C0DE123401);
    q.target = request->target;
    q.mode = request->mode;
    q.view_epoch = request->versions.view_epoch;
    q.budget.steps = 300u;
    q.budget.bytes = 1024u;
    q.budget.depth = 8u;
    memset(&v, 0, sizeof(v));
    err = hc->cops->check(hc->cops->ctx, &q, &v);
    memset(out, 0, sizeof(*out));
    out->verdict = v.verdict;
    out->status = v.status;
    out->reason = v.reason;
    out->evidence = v.evidence;
    return err;
}

typedef struct gate_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_cell_id cell;
    lv_handle target;
} gate_env;

static lv_err gate_env_start(gate_env *e)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_cell_spec cspec;
    lv_handle_spec hspec;
    lv_err err;

    memset(e, 0, sizeof(*e));
    e->arena_mem = aligned_alloc(64u, 1024u * 1024u);
    if (e->arena_mem == NULL) {
        return LV_E_INTERNAL;
    }
    if (lvmps_arena_create(e->arena_mem, 1024u * 1024u, &e->arena) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 0x7777u;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 16u;
    if (lvmps_handle_table_create(e->arena, &hcfg, &e->handles) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = 0x8888u;
    ccfg.max_cells = 8u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&cspec, 0, sizeof(cspec));
    cspec.parent = (lv_cell_id){0, 0, 0};
    cspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    cspec.max_inflight = 4u;
    cspec.quota_units = 100u;
    if (lvmps_cell_core_add(e->cells, &cspec, &e->cell) != LV_OK) {
        return LV_E_INTERNAL;
    }
    err = lvmps_cell_core_transition(e->cells, &e->cell,
                                     (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &e->cell,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &e->cell,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 32u;
    fcfg.reserved = 8u;
    if (lvmps_fault_log_create(e->arena, &fcfg, &e->faults) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = e->cell;
    hspec.type = 0x3001u;
    hspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    if (lvmps_handle_issue(e->handles, &hspec, &e->target) != LV_OK) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static void gate_env_stop(gate_env *e)
{
    free(e->arena_mem);
    e->arena_mem = NULL;
}

static lv_err gate_target_noop(void *ctx, const lv_ticket *ticket,
                               const lv_gate_request *request,
                               lv_finish_report *report)
{
    (void)ctx;
    (void)ticket;
    (void)request;
    if (report != NULL) {
        report->outcome = (uint32_t)LV_FINISH_NOT_PERFORMED;
        report->flags = 0u;
        report->target_status = LV_OK;
    }
    return LV_OK;
}

static void test_gate_strict_hot(lv_bridge_ops *ops)
{
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_err err;
    const lv_checker_ops *cops = NULL;
    gate_env ge;
    lv_gate_config gcfg;
    lv_gate *gate = NULL;
    lv_gate_hook hook;
    checker_hook_ctx hc;
    lv_gate_versions vers;
    lv_gate_request req;
    lv_finish_report rep;
    lv_mono_time now;
    lv_err aerr;

    knob_clear();
    trace_reset();
    err = load_role(ops, "py_checker.py", "example.py.checker", 1u, 2000u, &p,
                    &diag);
    CHECK(err == LV_OK && p != NULL, "checker load for gate (err=%u)", err);
    if (p == NULL) {
        return;
    }
    err = lvmps_bridge_python_plugin_checker_ops(p, &cops, &diag);
    CHECK(err == LV_OK && cops != NULL, "checker ops for gate (err=%u)", err);
    if (cops == NULL) {
        (void)lvmps_bridge_python_plugin_unload(p, &diag);
        return;
    }
    err = gate_env_start(&ge);
    CHECK(err == LV_OK, "gate env start (err=%u)", err);
    if (err != LV_OK) {
        (void)lvmps_bridge_python_plugin_unload(p, &diag);
        return;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = ge.arena;
    gcfg.handles = ge.handles;
    gcfg.cells = ge.cells;
    gcfg.faults = ge.faults;
    gcfg.issuance_domain = 0x7777u;
    gcfg.max_hooks = 4u;
    gcfg.max_tickets = 16u;
    gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
    gcfg.flags = LV_GATE_FLAG_STRICT_HOT;
    err = lvmps_gate_create(&gcfg, &gate);
    CHECK(err == LV_OK, "strict-hot gate create (err=%u)", err);
    memset(&hc, 0, sizeof(hc));
    hc.cops = cops;
    memset(&hook, 0, sizeof(hook));
    hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
    hook.kind = (uint32_t)LV_GATE_HOOK_CHECK;
    hook.path_class = (uint32_t)LV_HOOK_PATH_SLOW;
    hook.id = "py.checker.hook";
    hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
    hook.version = 1u;
    hook.ctx = &hc;
    hook.evaluate = checker_hook_eval;
    err = lvmps_gate_add_hook(gate, &hook, &diag);
    CHECK(err == LV_OK, "add slow checker hook (err=%u)", err);

    memset(&vers, 0, sizeof(vers));
    vers.view_epoch = 1u;
    vers.service_gen = 1u;
    vers.binding_gen = 1u;
    vers.task_gen = 1u;
    vers.type_version = 1u;
    vers.auth_version = 0u;
    vers.constraint_version = 0u;
    vers.disposal_version = 0u;
    err = lvmps_gate_set_versions(gate, &ge.cell, &vers, &diag);
    CHECK(err == LV_OK, "set versions (err=%u)", err);

    (void)lvmps_clock_mono(&now);
    memset(&req, 0, sizeof(req));
    err = lvmps_gate_op_id(gate, &req.op);
    req.actor = ge.cell;
    req.target = ge.target;
    req.target_type = 0x3001u;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.effect_kind = 0u;
    req.reserved_units = 0u;
    req.versions = vers;
    req.deadline.ns = now.ns + UINT64_C(5000000000);
    req.deadline.boot_generation = now.boot_generation;

    memset(&rep, 0, sizeof(rep));
    trace_reset();
    aerr = lvmps_gate_invoke(gate, &req, gate_target_noop, NULL, &rep, &diag);
    CHECK(aerr == LV_E_NOT_READY &&
              diag.reason == LV_REASON_SLOW_PATH_DISALLOWED,
          "strict-hot gate rejects slow Python hook before evaluation (err=%u reason=%u)",
          aerr, diag.reason);
    CHECK(hc.calls == 0 && trace_count("check") == 0,
          "strict-hot rejection invoked no Python checker (calls=%d trace=%d)",
          hc.calls, trace_count("check"));

    gate_env_stop(&ge);
    err = lvmps_bridge_python_plugin_unload(p, &diag);
    CHECK(err == LV_OK, "unload checker after gate test (err=%u)", err);
}

int main(void)
{
    lv_bridge_ops *ops = NULL;
    lv_err err;
    const char *dir = example_dir();

    (void)setenv("PYTHONPATH", dir, 1);
    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m7-roles-trace-%ld.txt",
                   (long)getpid());
    (void)snprintf(g_knobs, sizeof(g_knobs), "/var/tmp/m7-roles-knobs-%ld.txt",
                   (long)getpid());
    (void)unlink(g_trace);
    (void)setenv("LVMPS_M7_TRACE_FILE", g_trace, 1);
    (void)setenv("LVMPS_M7_KNOB_FILE", g_knobs, 1);
    knob_clear();

    err = lvmps_bridge_python_session_open(&ops);
    CHECK(err == LV_OK && ops != NULL, "session open (err=%u)", err);
    if (err != LV_OK || ops == NULL) {
        return 1;
    }
    err = ops->init(ops->ctx);
    CHECK(err == LV_OK, "session init (err=%u)", err);

    test_checker_role(ops);
    test_auth_role(ops);
    test_disposal_role(ops);
    test_gate_strict_hot(ops);

    err = ops->fini(ops->ctx);
    CHECK(err == LV_OK, "session fini (err=%u)", err);
    err = lvmps_bridge_python_session_close(ops);
    CHECK(err == LV_OK, "session close (err=%u)", err);
    (void)unlink(g_trace);
    (void)unlink(g_knobs);

    (void)printf("m7 bridge python roles checks: %d checks, %d failed\n",
                 g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
