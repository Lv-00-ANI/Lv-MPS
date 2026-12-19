/* M7 independent probe P02: Python plugin/role slow-path fail-closed checks.
 *
 * Uses the documented M7 service surface (bridge_service.h) plus the public
 * user/checker/auth/disposal ABIs. Verifies independently of implementation
 * tests: business outcome mapping and state transfer, handle echo, unload
 * stale/draining, slow path classes, checker/auth/disposal failure modes and
 * the "never LEGAL/ALLOW on failure" invariants.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/plugin/plugin.h>
#include "internal/bridge/bridge_service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_checks = 0;
static int g_fail = 0;
#define CHECK(cond, ...) \
    do { g_checks += 1; if (!(cond)) { g_fail += 1; \
        (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        (void)fprintf(stderr, __VA_ARGS__); (void)fprintf(stderr, "\n"); \
    } } while (0)

static char g_knobs[256];
static char g_names[16][64];
static char g_vals[16][128];
static int g_n = 0;

static void kwrite(void)
{
    FILE *f = fopen(g_knobs, "w");
    int i;
    if (f == NULL) { return; }
    for (i = 0; i < g_n; ++i) { (void)fprintf(f, "%s=%s\n", g_names[i], g_vals[i]); }
    (void)fclose(f);
}
static void kset(const char *n, const char *v)
{
    int i;
    for (i = 0; i < g_n; ++i) {
        if (strcmp(g_names[i], n) == 0) {
            (void)snprintf(g_vals[i], sizeof(g_vals[i]), "%s", v);
            kwrite();
            return;
        }
    }
    if (g_n < 16) {
        (void)snprintf(g_names[g_n], sizeof(g_names[0]), "%s", n);
        (void)snprintf(g_vals[g_n], sizeof(g_vals[0]), "%s", v);
        g_n += 1;
        kwrite();
    }
}
static void kclear(void) { g_n = 0; kwrite(); }

static lv_err load(lv_bridge_ops *ops, const char *file, const char *id,
                   uint32_t timeout_ms, lv_bridge_python_plugin **out,
                   lv_diag *diag)
{
    lv_bridge_python_plugin_spec spec;
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/%s", "examples/v111/python", file);
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.plugin_id = id;
    spec.plugin_version = 1u;
    spec.timeout_ms = timeout_ms;
    spec.cell.realm = 1u;
    spec.cell.instance = 2u;
    spec.cell.generation = 1u;
    return lvmps_bridge_python_plugin_load(ops, &spec, out, diag);
}

static lv_err call_int(lv_bridge_python_plugin *p, int64_t delta,
                       int64_t *got, uint32_t *outcome, uint32_t *flags,
                       lv_diag *diag)
{
    uint8_t arg[16];
    uint8_t out[32];
    lv_bytes_out enc;
    lv_user_call call;
    lv_user_call_result res;
    lv_err err;

    memset(&enc, 0, sizeof(enc));
    enc.buf = arg;
    enc.cap = sizeof(arg);
    (void)lvmps_bridge_value_encode_int(delta, &enc);
    memset(&call, 0, sizeof(call));
    call.struct_size = (uint32_t)sizeof(call);
    call.mode = (uint32_t)LV_MODE_RESTRICTED;
    call.op.issuance_domain = 1u;
    call.op.boot_generation = 2u;
    call.op.sequence = 3u;
    call.subject = (lv_cell_id){1u, 2u, 1u};
    call.args.ptr = arg;
    call.args.len = enc.len;
    call.args_codec = (uint32_t)LVMPS_CODEC_VERSION;
    call.out.buf = out;
    call.out.cap = sizeof(out);
    memset(&res, 0, sizeof(res));
    err = lvmps_bridge_python_plugin_call(p, &call, &res, diag);
    if (outcome != NULL) { *outcome = res.outcome; }
    if (flags != NULL) { *flags = res.flags; }
    if (got != NULL && err == LV_OK && call.out.len == 9u) {
        (void)lvmps_bridge_value_decode_int((lv_bytes_in){out, call.out.len}, got);
    }
    return err;
}

int main(void)
{
    lv_bridge_ops *ops = NULL;
    lv_bridge_python_plugin *p = NULL;
    lv_diag diag;
    lv_err err;
    int64_t v = 0;
    uint32_t outcome = 0u;
    uint32_t flags = 0u;
    const char *dir = getenv("LVMPS_M7_EXAMPLE_DIR");

    if (dir == NULL || dir[0] == '\0') { dir = "examples/v111/python"; }
    (void)setenv("PYTHONPATH", dir, 1);
    (void)snprintf(g_knobs, sizeof(g_knobs), "/var/tmp/m7v-knobs-%ld.txt", (long)getpid());
    (void)setenv("LVMPS_M7_KNOB_FILE", g_knobs, 1);
    kclear();
    memset(&diag, 0, sizeof(diag));
    if (lvmps_bridge_python_session_open(&ops) != LV_OK || ops == NULL ||
        ops->init(ops->ctx) != LV_OK) {
        return 2;
    }

    /* business plugin: outcome/state/handle echo/unload */
    err = load(ops, "py_business.py", "example.py.business", 2000u, &p, &diag);
    CHECK(err == LV_OK && p != NULL, "business load (err=%u)", err);
    if (p != NULL) {
        err = call_int(p, 10, &v, &outcome, NULL, &diag);
        CHECK(err == LV_OK && v == 10 &&
                  outcome == (uint32_t)LV_USER_OUTCOME_PERFORMED,
              "business 0+10=10 (err=%u v=%lld outcome=%u)", err, (long long)v,
              outcome);
        kset("LVMPS_M7_PY_CALL_RAISE", "1");
        err = call_int(p, 1, NULL, &outcome, &flags, &diag);
        CHECK(err == LV_E_UNJUDGED &&
                  outcome == (uint32_t)LV_USER_OUTCOME_UNKNOWN &&
                  (flags & LV_DIAG_FLAG_EFFECT_UNKNOWN) != 0u,
              "business exception -> UNKNOWN (err=%u outcome=%u)", err, outcome);
        kclear();
        {
            uint8_t state[32];
            uint8_t raw[8];
            lv_bytes_out so;
            lv_bytes_in si;
            lv_bytes_out ds;
            memset(&so, 0, sizeof(so));
            so.buf = state;
            so.cap = sizeof(state);
            err = lvmps_bridge_python_plugin_export_state(p, &so, &diag);
            CHECK(err == LV_OK && so.len > 0u, "state export (err=%u)", err);
            memset(&ds, 0, sizeof(ds));
            ds.buf = raw;
            ds.cap = sizeof(raw);
            err = lvmps_bridge_value_decode_bytes((lv_bytes_in){state, so.len}, &ds);
            CHECK(err == LV_OK && ds.len == 8u, "state is BYTES(8)");
            si.ptr = state;
            si.len = so.len;
            err = lvmps_bridge_python_plugin_import_state(p, si, &diag);
            CHECK(err == LV_OK, "state re-import (err=%u)", err);
            err = call_int(p, 2, &v, &outcome, NULL, &diag);
            CHECK(err == LV_OK && v == 12, "state continues 10+2=12 (v=%lld)",
                  (long long)v);
        }
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        CHECK(err == LV_OK, "business unload (err=%u)", err);
        err = call_int(p, 1, NULL, &outcome, NULL, &diag);
        CHECK(err == LV_E_STALE_HANDLE &&
                  outcome == (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
              "stale plugin rejected (err=%u)", err);
    }

    /* checker */
    p = NULL;
    err = load(ops, "py_checker.py", "example.py.checker", 2000u, &p, &diag);
    CHECK(err == LV_OK && p != NULL, "checker load (err=%u)", err);
    if (p != NULL) {
        const lv_checker_ops *cops = NULL;
        lv_checker_query q;
        lv_verdict vd;
        err = lvmps_bridge_python_plugin_checker_ops(p, &cops, &diag);
        CHECK(err == LV_OK && cops != NULL &&
                  cops->path_class == (uint32_t)LV_CHECKER_SLOW,
              "checker is slow-path");
        if (cops != NULL) {
            memset(&q, 0, sizeof(q));
            q.op.issuance_domain = 1u;
            q.op.boot_generation = 2u;
            q.op.sequence = 3u;
            q.subject = (lv_cell_id){1u, 2u, 1u};
            q.type_id = 0x3001u;
            q.type_version = 1u;
            q.content_hash = UINT64_C(0x51A7E5C0DE123401);
            q.mode = (uint32_t)LV_MODE_RESTRICTED;
            q.budget.steps = 300u;
            q.budget.bytes = 1024u;
            q.budget.depth = 8u;
            memset(&vd, 0, sizeof(vd));
            err = cops->check(cops->ctx, &q, &vd);
            CHECK(err == LV_OK && vd.verdict == LV_TRI_LEGAL,
                  "checker legal (err=%u verdict=%d)", err, (int)vd.verdict);
            kset("LVMPS_M7_PY_CHECK_MODE", "raise");
            memset(&vd, 0, sizeof(vd));
            err = cops->check(cops->ctx, &q, &vd);
            CHECK(vd.verdict == LV_TRI_UNDECIDABLE &&
                      vd.status != LV_OK && err != LV_OK,
                  "checker exception fails closed (err=%u verdict=%d status=%u)",
                  err, (int)vd.verdict, vd.status);
            kset("LVMPS_M7_PY_CHECK_MODE", "status_undecidable");
            memset(&vd, 0, sizeof(vd));
            err = cops->check(cops->ctx, &q, &vd);
            CHECK(vd.verdict != LV_TRI_LEGAL,
                  "non-OK LEGAL verdict cannot stay LEGAL (verdict=%d)",
                  (int)vd.verdict);
            kclear();
        }
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        CHECK(err == LV_OK, "checker unload (err=%u)", err);
    }

    /* checker declared dependencies must be preserved in ops (D-M7-02) */
    p = NULL;
    err = load(ops, "py_checker_deps.py", "example.py.checker.deps", 2000u,
               &p, &diag);
    CHECK(err == LV_OK && p != NULL, "checker deps load (err=%u)", err);
    if (p != NULL) {
        const lv_checker_ops *dcops = NULL;
        err = lvmps_bridge_python_plugin_checker_ops(p, &dcops, &diag);
        CHECK(err == LV_OK && dcops != NULL &&
                  dcops->dependency_count == 2u &&
                  dcops->dependencies != NULL &&
                  dcops->dependencies[0].checker_id != NULL &&
                  strcmp(dcops->dependencies[0].checker_id,
                         "kplug.base_checkers") == 0 &&
                  dcops->dependencies[0].checker_id_hash ==
                      lvmps_fnv1a64("kplug.base_checkers",
                                    strlen("kplug.base_checkers")) &&
                  dcops->dependencies[0].min_version == 1u &&
                  dcops->dependencies[1].checker_id != NULL &&
                  strcmp(dcops->dependencies[1].checker_id,
                         "example.user.checker.extra") == 0 &&
                  dcops->dependencies[1].min_version == 2u,
              "checker dependencies preserved (count=%u deps=%p)",
              dcops != NULL ? dcops->dependency_count : 0u,
              dcops != NULL ? (const void *)dcops->dependencies : NULL);
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        CHECK(err == LV_OK, "checker deps unload (err=%u)", err);
    }

    /* auth */
    p = NULL;
    err = load(ops, "py_auth.py", "example.py.auth", 2000u, &p, &diag);
    CHECK(err == LV_OK && p != NULL, "auth load (err=%u)", err);
    if (p != NULL) {
        const lv_auth_ops *aops = NULL;
        lv_auth_query q;
        lv_auth_result r;
        err = lvmps_bridge_python_plugin_auth_ops(p, &aops, &diag);
        CHECK(err == LV_OK && aops != NULL &&
                  aops->path_class == (uint32_t)LV_AUTH_SLOW,
              "auth is slow-path");
        if (aops != NULL) {
            memset(&q, 0, sizeof(q));
            q.op.issuance_domain = 1u;
            q.op.boot_generation = 2u;
            q.op.sequence = 3u;
            q.subject = (lv_cell_id){1u, 2u, 1u};
            q.kind = 1u;
            q.mode = (uint32_t)LV_MODE_RESTRICTED;
            q.policy_version = 5u;
            q.budget.steps = 5000u;
            q.budget.bytes = 4096u;
            q.budget.depth = 16u;
            memset(&r, 0, sizeof(r));
            err = aops->decide(aops->ctx, &q, &r);
            CHECK(err == LV_OK && r.verdict == LV_TRI_LEGAL &&
                      r.action == (uint32_t)LV_AUTH_ALLOW,
                  "auth allow (err=%u)", err);
            kset("LVMPS_M7_PY_AUTH_MODE", "allow_nonok");
            memset(&r, 0, sizeof(r));
            err = aops->decide(aops->ctx, &q, &r);
            CHECK(err != LV_OK && r.status != LV_OK &&
                      r.action != (uint32_t)LV_AUTH_ALLOW &&
                      r.verdict != LV_TRI_LEGAL,
                  "non-OK ALLOW normalized fail-closed (err=%u action=%u verdict=%d)",
                  err, r.action, (int)r.verdict);
            {
                lv_bridge_stats sb;
                lv_bridge_stats sa;
                memset(&sb, 0, sizeof(sb));
                (void)lvmps_bridge_session_stats(ops, &sb);
                kset("LVMPS_M7_PY_AUTH_MODE", "raise");
                memset(&r, 0, sizeof(r));
                err = aops->decide(aops->ctx, &q, &r);
                memset(&sa, 0, sizeof(sa));
                (void)lvmps_bridge_session_stats(ops, &sa);
                CHECK(err != LV_OK && r.action != (uint32_t)LV_AUTH_ALLOW &&
                          sa.failures == sb.failures + 1u,
                      "auth exception never allows and increments failures (err=%u action=%u failures=%llu)",
                      err, r.action, (unsigned long long)sa.failures);
            }
            kclear();
        }
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        CHECK(err == LV_OK, "auth unload (err=%u)", err);
    }

    /* disposal */
    p = NULL;
    err = load(ops, "py_disposal.py", "example.py.disposal", 2000u, &p, &diag);
    CHECK(err == LV_OK && p != NULL, "disposal load (err=%u)", err);
    if (p != NULL) {
        const lv_disposal_ops *dops = NULL;
        lv_disposal_request q;
        lv_disposal_result r;
        err = lvmps_bridge_python_plugin_disposal_ops(p, &dops, &diag);
        CHECK(err == LV_OK && dops != NULL &&
                  dops->path_class == (uint32_t)LV_DISPOSAL_SLOW &&
                  dops->max_retries <= 16u,
              "disposal is slow-path/bounded");
        if (dops != NULL) {
            memset(&q, 0, sizeof(q));
            q.op.issuance_domain = 1u;
            q.op.boot_generation = 2u;
            q.op.sequence = 3u;
            q.subject = (lv_cell_id){1u, 2u, 1u};
            q.mode = (uint32_t)LV_MODE_RESTRICTED;
            q.phase = (uint32_t)LV_FAULT_PHASE_BLOCKED;
            q.reason = (uint32_t)LV_REASON_AUTH_DENIED;
            q.budget_steps = 500u;
            memset(&r, 0, sizeof(r));
            err = dops->dispose(dops->ctx, &q, &r);
            CHECK(err == LV_OK && r.outcome == (uint32_t)LV_DISPOSAL_HANDLED,
                  "disposal handled (err=%u outcome=%u)", err, r.outcome);
            kset("LVMPS_M7_PY_DISP_MODE", "raise");
            memset(&r, 0, sizeof(r));
            err = dops->dispose(dops->ctx, &q, &r);
            CHECK(err != LV_OK &&
                      r.outcome == (uint32_t)LV_DISPOSAL_FAILED,
                  "disposal exception -> FAILED fallback (err=%u outcome=%u)",
                  err, r.outcome);
            kset("LVMPS_M7_PY_DISP_MODE", "nonok");
            memset(&r, 0, sizeof(r));
            err = dops->dispose(dops->ctx, &q, &r);
            CHECK(r.outcome == (uint32_t)LV_DISPOSAL_FAILED,
                  "disposal non-OK -> FAILED (outcome=%u)", r.outcome);
            kclear();
        }
        err = lvmps_bridge_python_plugin_unload(p, &diag);
        CHECK(err == LV_OK, "disposal unload (err=%u)", err);
    }

    CHECK(ops->fini(ops->ctx) == LV_OK, "session fini");
    CHECK(lvmps_bridge_python_session_close(ops) == LV_OK, "session close");
    (void)unlink(g_knobs);
    (void)printf("m7v_p02_plugin_roles: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
