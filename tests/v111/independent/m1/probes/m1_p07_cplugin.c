/* M1-P07 C direct user plugin: governed load/call, type/authorization/
 * constraint enforcement, lifecycle and fail-closed. Real public ABI only;
 * user plugins are probe-built real C .so fixtures.
 */
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "m1_model.h"
#include "m1_probe_common.h"
#include <lvmps/plugin/plugin.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *fixture_dir(void) {
    const char *d = getenv("LVMPS_M1_USER_FIXTURE_DIR");
    return d != NULL && d[0] != '\0' ? d : "/var/tmp/m1v-user-fixtures";
}

static int trace_count(const char *path, const char *word) {
    FILE *f = fopen(path, "r");
    char line[256];
    int n = 0;
    if (f == NULL) return 0;
    while (fgets(line, sizeof(line), f) != NULL) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (strcmp(line, word) == 0) n++;
    }
    (void)fclose(f);
    return n;
}

static void write_verdict(const char *path, const char *v) {
    FILE *f = fopen(path, "w");
    if (f != NULL) {
        (void)fprintf(f, "%s\n", v);
        (void)fclose(f);
    }
}

static lv_err load_user(m1_fixture *fx, const char *path, const char *exp_id,
                        uint32_t exp_ver, lv_cell_id parent,
                        lv_user_plugin_record *rec, lv_diag *diag) {
    lv_user_plugin_load spec;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.flags = 0u;
    spec.path = path;
    spec.expected_id = exp_id;
    spec.expected_id_hash = exp_id ? lvmps_fnv1a64(exp_id, strlen(exp_id)) : 0u;
    spec.expected_version = exp_ver;
    spec.parent = parent;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    return fx->services.meta_loader->load_user(fx->services.meta_loader->ctx, &spec, rec, diag);
}

static void fill_versions(lv_gate_request *req, const m1_bound_task *bt) {
    req->versions.view_epoch = bt->binding.view_epoch;
    req->versions.service_gen = 1u;
    req->versions.binding_gen = bt->auth.binding_gen;
    req->versions.task_gen = bt->auth.task_gen;
    req->versions.type_version = 1u;
    req->versions.auth_version = bt->auth.auth_version;
    req->versions.constraint_version = bt->binding.constraint_version;
    req->versions.disposal_version = 0u;
}

/* Invoke the loaded user plugin target through the gate and return the error. */
static lv_err invoke_user(m1_fixture *fx, m1_bound_task *bt, uint32_t tag,
                          uint64_t load_id, lv_finish_report *report,
                          lv_diag *diag) {
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_handle target;
    lv_gate_request req;
    lv_err e = fx->services.meta_loader->get_target(
        fx->services.meta_loader->ctx, load_id, &fn, &ctx, diag);
    if (e != LV_OK) return e;
    e = m1_fx_issue_target(fx, bt->task, tag, LV_MODE_RESTRICTED, &target, diag);
    if (e != LV_OK) return e;
    e = m1_fx_request(fx, bt->task, target, tag, LV_EFFECT_NONE, 0u, &req, diag);
    if (e != LV_OK) return e;
    fill_versions(&req, bt);
    memset(report, 0, sizeof(*report));
    return lvmps_gate_invoke(fx->gate, &req, fn, ctx, report, diag);
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    lv_diag diag;
    lv_err err;
    char trace[128], verdict[128], path[1024];
    m1_init(&tc, "M1-P07", "real-abi");
    lvmps_diag_clear(&diag);
    (void)snprintf(trace, sizeof(trace), "/var/tmp/m1v-p07-%ld-trace.txt", (long)getpid());
    (void)snprintf(verdict, sizeof(verdict), "/var/tmp/m1v-p07-%ld-verdict.txt", (long)getpid());
    (void)unlink(trace);
    (void)unlink(verdict);
    (void)setenv("M1V_USER_TRACE", trace, 1);
    (void)setenv("M1V_USER_VERDICT_FILE", verdict, 1);
    (void)unsetenv("M1V_USER_INIT_FAIL");
    (void)unsetenv("M1V_USER_FINI_FAIL");
    (void)unsetenv("M1V_USER_CALL_FAIL");
    (void)unsetenv("M1V_USER_CALL_UNKNOWN");
    (void)unsetenv("M1V_USER_CALL_NOTPERF");

    err = m1_fx_start(&fx, m1_plugin_dir(), &diag);
    m1_check(&tc, "fixture_start", err == LV_OK && fx.services.meta_loader != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    /* user type 0x2500 + base bindings */
    m1_user_pair pair;
    err = m1_setup_user_pair(&fx, 0x2500u, 0x2500u, "p07", m1_check_legal, NULL, &pair, &diag);
    lv_allow_entry allow = m1_allow(LV_EFFECT_NONE, 0x2500u, 0u);
    m1_bound_task bt;
    if (err == LV_OK) err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 4u, &allow, 1u, 1u, 1u, &bt, &diag);
    m1_check(&tc, "type_and_bound_task", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    /* --- load and governed invoke of a real C business plugin ------------- */
    lv_user_plugin_record urec;
    (void)snprintf(path, sizeof(path), "%s/m1_user_business.so", fixture_dir());
    err = load_user(&fx, path, "user.m1v.business", 1u, (lv_cell_id){0, 0, 0}, &urec, &diag);
    m1_check(&tc, "load_business_plugin",
             err == LV_OK && urec.state == LV_PLUGIN_ACTIVE &&
             urec.hooks == LV_PLUGIN_HOOK_BUSINESS && urec.load_id != 0u &&
             urec.cell.instance != 0u &&
             strcmp(urec.plugin_id, "user.m1v.business") == 0 &&
             trace_count(trace, "init") == 1,
             "err=%s state=%u hooks=0x%x init_trace=%d", lvmps_err_name(err),
             urec.state, urec.hooks, trace_count(trace, "init"));
    uint64_t biz_load = urec.load_id;
    if (err != LV_OK) return m1_finish(&tc);
    {
        lv_finish_report rep;
        lv_err e2 = invoke_user(&fx, &bt, 0x2500u, biz_load, &rep, &diag);
        m1_check(&tc, "governed_call_executes_once",
                 e2 == LV_OK && rep.outcome == LV_FINISH_PERFORMED &&
                 rep.target_status == LV_OK && trace_count(trace, "call") == 1,
                 "err=%s outcome=%u status=%s call_trace=%d", lvmps_err_name(e2),
                 rep.outcome, lvmps_err_name(rep.target_status), trace_count(trace, "call"));
    }
    /* rejection by constraint: same plugin target, task whose allow view does
     * not cover the target tag -> zero call, zero effect, fault recorded */
    {
        lv_allow_entry other = m1_allow(LV_EFFECT_NONE, 0x2599u, 0u);
        m1_bound_task nt;
        lv_finish_report rep;
        lv_fault_record fr;
        uint32_t fbefore = 0u;
        int calls_before = trace_count(trace, "call");
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 4u, &other, 1u, 1u, 1u, &nt, &diag);
        if (err == LV_OK) {
            (void)lvmps_fault_count(fx.faults, &fbefore);
            lv_err e2 = invoke_user(&fx, &nt, 0x2500u, biz_load, &rep, &diag);
            uint32_t fn = 0u;
            (void)lvmps_fault_count(fx.faults, &fn);
            if (fn > 0u) (void)lvmps_fault_get(fx.faults, fn - 1u, &fr);
            m1_check(&tc, "constraint_reject_zero_call",
                     e2 == LV_E_UNJUDGED && rep.outcome == LV_FINISH_NOT_PERFORMED &&
                     trace_count(trace, "call") == calls_before && fn > fbefore &&
                     fr.phase == LV_FAULT_PHASE_BLOCKED,
                     "err=%s outcome=%u call_trace=%d->%d fault_inc=%d",
                     lvmps_err_name(e2), rep.outcome, calls_before,
                     trace_count(trace, "call"), fn > fbefore);
        } else {
            m1_check(&tc, "constraint_reject_zero_call", 0, "setup err=%s", lvmps_err_name(err));
        }
    }
    /* rejection by missing authorization: task with allow view but no auth */
    {
        m1_bound_task nt;
        lv_finish_report rep;
        int calls_before = trace_count(trace, "call");
        err = m1_fx_make_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 4u, &nt.task, &diag);
        lv_allow_view_info vi;
        lv_allow_view_spec vs;
        memset(&vs, 0, sizeof(vs));
        vs.struct_size = (uint32_t)sizeof(vs);
        vs.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        vs.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        vs.entry_count = 1u;
        vs.entry_size = (uint32_t)sizeof(lv_allow_entry);
        vs.entries = &allow;
        memset(&vi, 0, sizeof(vi));
        lv_err e1 = err == LV_OK ? fx.services.constraint->compile(fx.services.constraint->ctx, &vs, &vi, &diag) : err;
        if (e1 == LV_OK) e1 = fx.services.constraint->install(fx.services.constraint->ctx, &nt.task, vi.view_id, vi.view_version, &nt.binding, &diag);
        if (e1 == LV_OK) {
            lv_gate_versions gv;
            nt.auth.binding_gen = 1u;
            nt.auth.task_gen = 1u;
            nt.auth.auth_version = 0u;
            memset(&gv, 0, sizeof(gv));
            gv.view_epoch = nt.binding.view_epoch;
            gv.service_gen = 1u;
            gv.binding_gen = 1u;
            gv.task_gen = 1u;
            gv.type_version = 1u;
            gv.auth_version = 0u;
            gv.constraint_version = nt.binding.constraint_version;
            e1 = lvmps_gate_set_versions(fx.gate, &nt.task, &gv, &diag);
        }
        if (e1 == LV_OK) {
            lv_err e2 = invoke_user(&fx, &nt, 0x2500u, biz_load, &rep, &diag);
            m1_check(&tc, "missing_auth_reject_zero_call",
                     e2 == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING &&
                     trace_count(trace, "call") == calls_before,
                     "err=%s reason=%s call_trace=%d->%d", lvmps_err_name(e2),
                     lvmps_reason_name(diag.reason), calls_before, trace_count(trace, "call"));
        } else {
            m1_check(&tc, "missing_auth_reject_zero_call", 0, "setup err=%s", lvmps_err_name(e1));
        }
    }

    /* --- C user checker plugin: rooted registration and tri-state via gate - */
    lv_checker_dep root_dep;
    err = m1_root_dep(&fx, &root_dep, NULL, NULL, &diag);
    char envbuf[64];
    (void)snprintf(envbuf, sizeof(envbuf), "%llu", (unsigned long long)0x2501u);
    (void)setenv("M1V_USER_TYPE_ID", envbuf, 1);
    (void)setenv("M1V_USER_TYPE_VERSION", "1", 1);
    (void)setenv("M1V_BASE_CHECKER_ID", root_dep.checker_id ? root_dep.checker_id : "", 1);
    (void)snprintf(envbuf, sizeof(envbuf), "%llu", (unsigned long long)root_dep.checker_id_hash);
    (void)setenv("M1V_BASE_CHECKER_HASH", envbuf, 1);
    (void)snprintf(envbuf, sizeof(envbuf), "%u", root_dep.min_version);
    (void)setenv("M1V_BASE_CHECKER_VERSION", envbuf, 1);
    write_verdict(verdict, "legal");
    (void)snprintf(path, sizeof(path), "%s/m1_user_checker.so", fixture_dir());
    lv_user_plugin_record crec;
    lv_err ec = load_user(&fx, path, "user.m1v.fixture.checker", 1u, (lv_cell_id){0, 0, 0}, &crec, &diag);
    m1_check(&tc, "load_checker_plugin",
             ec == LV_OK && crec.state == LV_PLUGIN_ACTIVE &&
             crec.hooks == LV_PLUGIN_HOOK_CHECKER,
             "err=%s state=%u hooks=0x%x", lvmps_err_name(ec), crec.state, crec.hooks);
    uint64_t chk_load = crec.load_id;
    m1_user_pair cp;
    memset(&cp, 0, sizeof(cp));
    if (ec == LV_OK) {
        const lv_checker_ops *ops = NULL;
        lv_err e2 = fx.services.meta_loader->get_checker_ops(
            fx.services.meta_loader->ctx, chk_load, &ops, &diag);
        m1_check(&tc, "get_checker_ops_from_plugin",
                 e2 == LV_OK && ops != NULL && ops->checker_id != NULL &&
                 ops->type_id == 0x2501u && ops->type_version == 1u &&
                 ops->content_hash != 0u && ops->dependency_count == 1u &&
                 ops->check != NULL,
                 "err=%s", lvmps_err_name(e2));
        if (e2 == LV_OK && ops != NULL) {
            lv_checker_record ckrec;
            memset(&ckrec, 0, sizeof(ckrec));
            ckrec.struct_size = (uint32_t)sizeof(ckrec);
            lv_err e3 = m1_register_user_checker(&fx, ops, &ckrec, &diag);
            m1_user_type_spec spec;
            m1_user_type_spec_default(&spec, 0x2501u, 0x2501u, ops->checker_id,
                                      ops->checker_id_hash, 1u);
            spec.name = "user.m1v.type.p07checker";
            lv_err e4 = e3 == LV_OK ? m1_register_user_type(&fx, &spec, &cp.type, &diag) : e3;
            m1_check(&tc, "register_user_checker_and_type_from_plugin",
                     e3 == LV_OK && e4 == LV_OK && cp.type.origin == LV_TYPE_ORIGIN_USER &&
                     cp.type.checker.checker_id != NULL,
                     "checker=%s type=%s", lvmps_err_name(e3), lvmps_err_name(e4));
        }
    }

    /* tri-state matrix through the C user checker + gate */
    if (cp.type.type_id == 0x2501u) {
        struct { const char *v; lv_err expect; int reason; } vc[6] = {
            {"legal", LV_OK, -1},
            {"problem", LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE},
            {"undecidable", LV_E_UNJUDGED, -1},
            {"budget", LV_E_UNJUDGED, LV_REASON_BUDGET_EXHAUSTED},
            {"error", LV_E_INTERNAL, -1},
            {"invalid", LV_E_UNJUDGED, -1},
        };
        lv_allow_entry ca = m1_allow(LV_EFFECT_NONE, 0x2501u, 0u);
        m1_bound_task ct;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 4u, &ca, 1u, 1u, 1u, &ct, &diag);
        if (err == LV_OK) {
            for (uint32_t i = 0; i < 6u; i++) {
                char cname[96];
                lv_finish_report rep;
                int calls_before = trace_count(trace, "call");
                write_verdict(verdict, vc[i].v);
                lv_err e2 = invoke_user(&fx, &ct, 0x2501u, biz_load, &rep, &diag);
                (void)snprintf(cname, sizeof(cname), "user_checker_%s_via_gate", vc[i].v);
                if (vc[i].expect == LV_OK) {
                    m1_check(&tc, cname,
                             e2 == LV_OK && rep.outcome == LV_FINISH_PERFORMED &&
                             trace_count(trace, "call") == calls_before + 1,
                             "err=%s outcome=%u call_trace=%d->%d", lvmps_err_name(e2),
                             rep.outcome, calls_before, trace_count(trace, "call"));
                } else {
                    int reason_ok = vc[i].reason < 0 || diag.reason == (lv_reason)vc[i].reason;
                    m1_check(&tc, cname,
                             e2 == vc[i].expect && reason_ok &&
                             trace_count(trace, "call") == calls_before &&
                             rep.outcome == LV_FINISH_NOT_PERFORMED,
                             "err=%s(want %s) reason=%s call_trace=%d->%d",
                             lvmps_err_name(e2), lvmps_err_name(vc[i].expect),
                             lvmps_reason_name(diag.reason), calls_before,
                             trace_count(trace, "call"));
                }
            }
        } else {
            m1_check(&tc, "user_checker_tristate_setup", 0, "err=%s", lvmps_err_name(err));
        }
    }

    /* --- lifecycle: unload, stale target, init/fini failure -------------- */
    {
        lv_gate_target_fn fn = NULL;
        void *ctx = NULL;
        lv_err eu = fx.services.meta_loader->unload_user(fx.services.meta_loader->ctx, chk_load, &diag);
        lv_err et = fx.services.meta_loader->get_target(fx.services.meta_loader->ctx, chk_load, &fn, &ctx, &diag);
        m1_check(&tc, "unload_checker_and_stale_target",
                 (eu == LV_OK && et == LV_E_STALE_HANDLE) || eu == LV_E_DRAINING,
                 "unload=%s target=%s", lvmps_err_name(eu), lvmps_err_name(et));
    }
    {
        lv_gate_target_fn fn = NULL;
        void *ctx = NULL;
        lv_err eu = fx.services.meta_loader->unload_user(fx.services.meta_loader->ctx, biz_load, &diag);
        lv_err et = fx.services.meta_loader->get_target(fx.services.meta_loader->ctx, biz_load, &fn, &ctx, &diag);
        m1_check(&tc, "unload_business_fini_and_stale_target",
                 eu == LV_OK && et == LV_E_STALE_HANDLE &&
                 trace_count(trace, "fini") >= 1,
                 "unload=%s target=%s fini_trace=%d", lvmps_err_name(eu),
                 lvmps_err_name(et), trace_count(trace, "fini"));
    }
    /* ABI / metadata failures */
    {
        lv_user_plugin_record r;
        int inits_before = trace_count(trace, "init");
        (void)snprintf(path, sizeof(path), "%s/m1_user_badabi.so", fixture_dir());
        lv_err e1 = load_user(&fx, path, "user.m1v.badabi", 1u, (lv_cell_id){0, 0, 0}, &r, &diag);
        (void)snprintf(path, sizeof(path), "%s/m1_user_nocall.so", fixture_dir());
        lv_err e2 = load_user(&fx, path, "user.m1v.nocall", 1u, (lv_cell_id){0, 0, 0}, &r, &diag);
        (void)snprintf(path, sizeof(path), "%s/m1_user_business.so", fixture_dir());
        lv_err e3 = load_user(&fx, path, "user.m1v.wrongid", 1u, (lv_cell_id){0, 0, 0}, &r, &diag);
        lv_err e4 = load_user(&fx, "/nonexistent/m1v-no-such-plugin.so", "user.m1v.none", 1u,
                              (lv_cell_id){0, 0, 0}, &r, &diag);
        m1_check(&tc, "bad_abi_nocall_wrongid_missingpath_rejected",
                 e1 == LV_E_TYPE_MISMATCH && e2 == LV_E_TYPE_MISMATCH &&
                 e3 == LV_E_TYPE_MISMATCH && e4 != LV_OK &&
                 trace_count(trace, "init") == inits_before,
                 "badabi=%s nocall=%s wrongid=%s missing=%s init_trace=%d->%d",
                 lvmps_err_name(e1), lvmps_err_name(e2), lvmps_err_name(e3),
                 lvmps_err_name(e4), inits_before, trace_count(trace, "init"));
    }
    /* init failure: fini is still called, record FAILED, no ACTIVE plugin */
    {
        lv_user_plugin_record r;
        int inits_before = trace_count(trace, "init");
        int finis_before = trace_count(trace, "fini");
        (void)setenv("M1V_USER_INIT_FAIL", "1", 1);
        (void)snprintf(path, sizeof(path), "%s/m1_user_business.so", fixture_dir());
        lv_err e1 = load_user(&fx, path, "user.m1v.business", 1u, (lv_cell_id){0, 0, 0}, &r, &diag);
        (void)unsetenv("M1V_USER_INIT_FAIL");
        lv_gate_target_fn fn = NULL;
        void *ctx = NULL;
        lv_err et = fx.services.meta_loader->get_target(fx.services.meta_loader->ctx, r.load_id, &fn, &ctx, &diag);
        m1_check(&tc, "init_failure_calls_fini_and_no_active",
                 e1 == LV_E_INTERNAL && r.state == LV_PLUGIN_FAILED &&
                 trace_count(trace, "init") == inits_before + 1 &&
                 trace_count(trace, "fini") == finis_before + 1 &&
                 trace_count(trace, "init-fail") >= 1 &&
                 et != LV_OK,
                 "err=%s state=%u init_trace=%d->%d fini_trace=%d->%d target=%s",
                 lvmps_err_name(e1), r.state, inits_before, trace_count(trace, "init"),
                 finis_before, trace_count(trace, "fini"), lvmps_err_name(et));
    }
    /* fini failure: unload not reported as success; retry succeeds */
    {
        lv_user_plugin_record r;
        (void)unsetenv("M1V_USER_FINI_FAIL");
        (void)snprintf(path, sizeof(path), "%s/m1_user_business.so", fixture_dir());
        lv_err e1 = load_user(&fx, path, "user.m1v.business", 1u, (lv_cell_id){0, 0, 0}, &r, &diag);
        lv_err e2 = LV_E_INTERNAL;
        lv_err e3 = LV_E_INTERNAL;
        if (e1 == LV_OK) {
            (void)setenv("M1V_USER_FINI_FAIL", "1", 1);
            e2 = fx.services.meta_loader->unload_user(fx.services.meta_loader->ctx, r.load_id, &diag);
            (void)unsetenv("M1V_USER_FINI_FAIL");
            e3 = fx.services.meta_loader->unload_user(fx.services.meta_loader->ctx, r.load_id, &diag);
        }
        lv_user_plugin_record after;
        memset(&after, 0, sizeof(after));
        after.struct_size = (uint32_t)sizeof(after);
        lv_err e4 = fx.services.meta_loader->get_user(fx.services.meta_loader->ctx, r.load_id, &after, &diag);
        m1_check(&tc, "fini_failure_retryable_not_success",
                 e1 == LV_OK && e2 != LV_OK && e3 == LV_OK &&
                 (e4 != LV_OK || after.state == LV_PLUGIN_UNLOADED),
                 "load=%s unload1=%s unload2=%s get=%s state=%u",
                 lvmps_err_name(e1), lvmps_err_name(e2), lvmps_err_name(e3),
                 lvmps_err_name(e4), after.state);
    }

    /* --- name/C gives no implicit privilege: kplug-like user plugin -------- */
    {
        lv_user_plugin_record r;
        (void)snprintf(path, sizeof(path), "%s/m1_user_privclaim.so", fixture_dir());
        lv_err e1 = load_user(&fx, path, "kplug.privileged", 1u, (lv_cell_id){0, 0, 0}, &r, &diag);
        if (e1 == LV_OK) {
            lv_finish_report rep;
            int calls_before = trace_count(trace, "call");
            /* invoke on a task with no allow view / no auth binding */
            lv_cell_id t2;
            lv_err e2 = m1_fx_make_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 2u, &t2, &diag);
            m1_bound_task nt;
            memset(&nt, 0, sizeof(nt));
            nt.task = t2;
            lv_err e3 = e2 == LV_OK ? invoke_user(&fx, &nt, 0x2500u, r.load_id, &rep, &diag) : e2;
            m1_check(&tc, "kplug_named_c_user_plugin_still_governed",
                     e1 == LV_OK && e3 != LV_OK &&
                     trace_count(trace, "call") == calls_before &&
                     rep.outcome == LV_FINISH_NOT_PERFORMED,
                     "load=%s invoke=%s call_trace=%d->%d", lvmps_err_name(e1),
                     lvmps_err_name(e3), calls_before, trace_count(trace, "call"));
            (void)fx.services.meta_loader->unload_user(fx.services.meta_loader->ctx, r.load_id, &diag);
        } else {
            /* Rejecting a kernel-looking id at the user loader is also fail
             * closed (no user plugin may claim kernel material roles). */
            m1_check(&tc, "kplug_named_c_user_plugin_still_governed",
                     e1 == LV_E_TYPE_MISMATCH || e1 == LV_E_OUT_OF_SCOPE,
                     "loader rejected kernel-like user id: %s", lvmps_err_name(e1));
        }
    }

    /* --- cross-mode capability into a restricted domain is rejected ------ */
    {
        lv_handle ut;
        lv_err ei = m1_fx_issue_target(&fx, bt.task, 0x2500u, LV_MODE_UNRESTRICTED, &ut, &diag);
        if (ei != LV_OK) {
            m1_check(&tc, "unrestricted_target_in_restricted_domain_rejected",
                     ei == LV_E_OUT_OF_SCOPE, "issue_err=%s", lvmps_err_name(ei));
        } else {
            lv_gate_request req;
            m1_target_obs tobs;
            lv_finish_report rep;
            memset(&tobs, 0, sizeof(tobs));
            memset(&rep, 0, sizeof(rep));
            lv_err e2 = m1_fx_request(&fx, bt.task, ut, 0x2500u, LV_EFFECT_NONE, 0u, &req, &diag);
            if (e2 == LV_OK) {
                req.mode = LV_MODE_UNRESTRICTED;
                fill_versions(&req, &bt);
                e2 = lvmps_gate_invoke(fx.gate, &req, m1_target_count, &tobs, &rep, &diag);
            }
            m1_check(&tc, "unrestricted_target_in_restricted_domain_rejected",
                     e2 == LV_E_OUT_OF_SCOPE && tobs.calls == 0 &&
                     rep.outcome == LV_FINISH_NOT_PERFORMED,
                     "err=%s reason=%s calls=%d outcome=%u", lvmps_err_name(e2),
                     lvmps_reason_name(diag.reason), tobs.calls, rep.outcome);
        }
    }

    return m1_finish(&tc);
}