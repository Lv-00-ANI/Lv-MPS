/* M1-P06 check+reserve in one commit boundary, concurrency, zero-callback
 * rejection and version revalidation. Real public ABI only.
 */
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "m1_probe_common.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static void fill_versions(lv_gate_request *req, const m1_bound_task *bt,
                          uint64_t service_gen) {
    req->versions.view_epoch = bt->binding.view_epoch;
    req->versions.service_gen = service_gen;
    req->versions.binding_gen = bt->auth.binding_gen;
    req->versions.task_gen = bt->auth.task_gen;
    req->versions.type_version = 1u;
    req->versions.auth_version = bt->auth.auth_version;
    req->versions.constraint_version = bt->binding.constraint_version;
    req->versions.disposal_version = 0u;
}

/* --- slow target for contention rounds ---------------------------------- */
typedef struct slow_obs {
    pthread_mutex_t mu;
    int calls;
    int effects;
    int sleep_ms;
} slow_obs;

static void slow_init(slow_obs *o, int sleep_ms) {
    memset(o, 0, sizeof(*o));
    pthread_mutex_init(&o->mu, NULL);
    o->sleep_ms = sleep_ms;
}

static lv_err slow_target(void *ctx, const lv_ticket *ticket,
                          const lv_gate_request *request, lv_finish_report *report) {
    slow_obs *o = (slow_obs *)ctx;
    (void)ticket;
    (void)request;
    if (o->sleep_ms > 0) {
        struct timespec ts;
        ts.tv_sec = o->sleep_ms / 1000;
        ts.tv_nsec = (long)(o->sleep_ms % 1000) * 1000000L;
        (void)nanosleep(&ts, NULL);
    }
    pthread_mutex_lock(&o->mu);
    o->calls++;
    o->effects++;
    pthread_mutex_unlock(&o->mu);
    report->outcome = LV_FINISH_PERFORMED;
    report->target_status = LV_OK;
    return LV_OK;
}

/* --- version-changing probe hook (armed only for one case) -------------- */
typedef struct vchange_ctx {
    m1_fixture *fx;
    lv_cell_id task;
    lv_gate_versions current;
    int armed;
    int calls;
} vchange_ctx;

static lv_err vchange_eval(void *ctx, const lv_gate_request *request,
                           lv_hook_decision *out) {
    vchange_ctx *vc = (vchange_ctx *)ctx;
    (void)request;
    vc->calls++;
    if (vc->armed) {
        lv_gate_versions gv = vc->current;
        gv.view_epoch = vc->current.view_epoch + 1u;
        (void)lvmps_gate_set_versions(vc->fx->gate, &vc->task, &gv, NULL);
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

/* --- concurrency round --------------------------------------------------- */
typedef struct round_arg {
    m1_fixture *fx;
    lv_gate_request req;
    pthread_barrier_t *bar;
    slow_obs *obs;
    lv_err err;
    lv_finish_report report;
    lv_diag diag;
} round_arg;

static void *round_worker(void *p) {
    round_arg *a = (round_arg *)p;
    pthread_barrier_wait(a->bar);
    a->err = lvmps_gate_invoke(a->fx->gate, &a->req, slow_target, a->obs,
                               &a->report, &a->diag);
    return NULL;
}

static int run_round(m1_fixture *fx, m1_ctx *tc, const char *cname,
                     m1_bound_task *bt, uint32_t tag, uint64_t units,
                     uint64_t svc_gen, slow_obs *obs) {
    pthread_barrier_t bar;
    round_arg a[2];
    pthread_t th[2];
    memset(a, 0, sizeof(a));
    int calls_before = obs->calls;
    lv_gate_stats cb_st;
    memset(&cb_st, 0, sizeof(cb_st));
    (void)lvmps_gate_stats(fx->gate, &cb_st);
    if (pthread_barrier_init(&bar, NULL, 2u) != 0) return 0;
    lv_handle target;
    if (m1_fx_issue_target(fx, bt->task, tag, LV_MODE_RESTRICTED, &target, &a[0].diag) != LV_OK) {
        pthread_barrier_destroy(&bar);
        m1_check(tc, cname, 0, "issue target failed");
        return 0;
    }
    for (int i = 0; i < 2; i++) {
        a[i].fx = fx;
        a[i].obs = obs;
        a[i].bar = &bar;
        if (m1_fx_request(fx, bt->task, target, tag, LV_EFFECT_NONE, (uint32_t)units,
                          &a[i].req, &a[i].diag) != LV_OK) {
            pthread_barrier_destroy(&bar);
            m1_check(tc, cname, 0, "request build failed");
            return 0;
        }
        fill_versions(&a[i].req, bt, svc_gen);
    }
    for (int i = 0; i < 2; i++) {
        if (pthread_create(&th[i], NULL, round_worker, &a[i]) != 0) {
            pthread_barrier_destroy(&bar);
            m1_check(tc, cname, 0, "thread create failed");
            return 0;
        }
    }
    for (int i = 0; i < 2; i++) pthread_join(th[i], NULL);
    pthread_barrier_destroy(&bar);
    int ok = 0, pool_full = 0, other = 0;
    for (int i = 0; i < 2; i++) {
        if (a[i].err == LV_OK) ok++;
        else if (a[i].err == LV_E_POOL_FULL) pool_full++;
        else other++;
    }
    lv_gate_stats st;
    memset(&st, 0, sizeof(st));
    (void)lvmps_gate_stats(fx->gate, &st);
    int passed = (ok == 1 && pool_full == 1 && other == 0 && st.in_flight == 0u &&
                  st.reserved_units == 0u &&
                  obs->calls == calls_before + 1 &&
                  st.callbacks_invoked == cb_st.callbacks_invoked + 1u);
    m1_check(tc, cname, passed,
             "success=%d pool_full=%d other=%d in_flight=%llu reserved=%llu target_calls=%d gate_callbacks=%llu",
             ok, pool_full, other, (unsigned long long)st.in_flight,
             (unsigned long long)st.reserved_units, obs->calls,
             (unsigned long long)st.callbacks_invoked);
    return passed;
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    lv_diag diag;
    lv_err err;
    m1_init(&tc, "M1-P06", "real-abi");
    lvmps_diag_clear(&diag);

    err = m1_fx_start(&fx, m1_plugin_dir(), &diag);
    m1_check(&tc, "fixture_start", err == LV_OK && fx.services.constraint != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    m1_user_pair pair;
    err = m1_setup_user_pair(&fx, 0x2400u, 0x2400u, "p06", m1_check_legal, NULL, &pair, &diag);
    m1_check(&tc, "user_pair_registers", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    lv_allow_entry allow = m1_allow(LV_EFFECT_NONE, 0x2400u, 0u);
    m1_bound_task bt;
    err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 2u, 4u, &allow, 1u, 1u, 1u, &bt, &diag);
    m1_check(&tc, "task_bound_quota2", err == LV_OK && bt.binding.view_epoch != 0u,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    /* --- probe hook: version changes between hook evaluation and commit --- */
    vchange_ctx vc;
    memset(&vc, 0, sizeof(vc));
    vc.fx = &fx;
    vc.task = bt.task;
    vc.current.view_epoch = bt.binding.view_epoch;
    vc.current.service_gen = 1u;
    vc.current.binding_gen = bt.auth.binding_gen;
    vc.current.task_gen = bt.auth.task_gen;
    vc.current.type_version = 1u;
    vc.current.auth_version = bt.auth.auth_version;
    vc.current.constraint_version = bt.binding.constraint_version;
    vc.current.disposal_version = 0u;
    lv_gate_hook hook;
    memset(&hook, 0, sizeof(hook));
    hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
    hook.kind = LV_GATE_HOOK_CHECK;
    hook.path_class = LV_HOOK_PATH_FAST;
    hook.flags = 0u;
    hook.id = "m1v.probe.versionchanger";
    hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
    hook.version = 1u;
    hook.ctx = &vc;
    hook.evaluate = vchange_eval;
    err = lvmps_gate_add_hook(fx.gate, &hook, &diag);
    m1_check(&tc, "probe_hook_added", err == LV_OK, "err=%s", lvmps_err_name(err));

    {
        slow_obs obs;
        slow_init(&obs, 0);
        lv_handle target;
        lv_gate_request req;
        lv_finish_report report;
        lv_fault_record fr;
        uint32_t fbefore = 0u;
        lv_gate_stats before, after;
        memset(&before, 0, sizeof(before));
        memset(&after, 0, sizeof(after));
        memset(&report, 0, sizeof(report));
        (void)lvmps_gate_stats(fx.gate, &before);
        err = m1_fx_issue_target(&fx, bt.task, 0x2400u, LV_MODE_RESTRICTED, &target, &diag);
        if (err == LV_OK) err = m1_fx_request(&fx, bt.task, target, 0x2400u, LV_EFFECT_NONE, 0u, &req, &diag);
        if (err == LV_OK) fill_versions(&req, &bt, 1u);
        vc.armed = 1;
        (void)lvmps_fault_count(fx.faults, &fbefore);
        lv_err e2 = err == LV_OK ? lvmps_gate_invoke(fx.gate, &req, slow_target, &obs, &report, &diag) : err;
        vc.armed = 0;
        (void)lvmps_gate_stats(fx.gate, &after);
        uint32_t fn = 0u;
        (void)lvmps_fault_count(fx.faults, &fn);
        if (fn > 0u) (void)lvmps_fault_get(fx.faults, fn - 1u, &fr);
        m1_check(&tc, "version_change_in_hook_rejected_at_commit",
                 err == LV_OK && e2 == LV_E_CONSTRAINT_CHANGED && vc.calls == 1 &&
                 obs.calls == 0 && report.outcome == LV_FINISH_NOT_PERFORMED &&
                 after.admitted == before.admitted && after.in_flight == 0u &&
                 after.reserved_units == 0u && fn > fbefore &&
                 fr.phase == LV_FAULT_PHASE_BLOCKED,
                 "invoke=%s calls=%d target_calls=%d admitted=%llu->%llu in_flight=%llu reserved=%llu fault_phase=%u",
                 lvmps_err_name(e2), vc.calls, obs.calls,
                 (unsigned long long)before.admitted, (unsigned long long)after.admitted,
                 (unsigned long long)after.in_flight,
                 (unsigned long long)after.reserved_units, fr.phase);
        /* restore the original tuple */
        err = lvmps_gate_set_versions(fx.gate, &bt.task, &vc.current, &diag);
        m1_check(&tc, "restore_versions_after_hook_test", err == LV_OK, "err=%s", lvmps_err_name(err));
    }

    /* --- allowed path: executes once; quota conserved; no leak ------------ */
    {
        slow_obs obs;
        slow_init(&obs, 0);
        lv_handle target;
        lv_gate_request req;
        lv_finish_report report;
        lv_gate_stats s0, s1, s2;
        memset(&s0, 0, sizeof(s0)); memset(&s1, 0, sizeof(s1)); memset(&s2, 0, sizeof(s2));
        memset(&report, 0, sizeof(report));
        (void)lvmps_gate_stats(fx.gate, &s0);
        err = m1_fx_issue_target(&fx, bt.task, 0x2400u, LV_MODE_RESTRICTED, &target, &diag);
        if (err == LV_OK) err = m1_fx_request(&fx, bt.task, target, 0x2400u, LV_EFFECT_NONE, 1u, &req, &diag);
        if (err == LV_OK) fill_versions(&req, &bt, 1u);
        if (err == LV_OK) err = lvmps_gate_invoke(fx.gate, &req, slow_target, &obs, &report, &diag);
        (void)lvmps_gate_stats(fx.gate, &s1);
        m1_check(&tc, "allow_executes_once_releases_reservation",
                 err == LV_OK && obs.calls == 1 && obs.effects == 1 &&
                 report.outcome == LV_FINISH_PERFORMED &&
                 s1.callbacks_invoked == s0.callbacks_invoked + 1u &&
                 s1.finished == s0.finished + 1u &&
                 s1.in_flight == 0u && s1.reserved_units == 0u,
                 "err=%s calls=%d callbacks=%llu->%llu in_flight=%llu reserved=%llu",
                 lvmps_err_name(err), obs.calls,
                 (unsigned long long)s0.callbacks_invoked,
                 (unsigned long long)s1.callbacks_invoked,
                 (unsigned long long)s1.in_flight, (unsigned long long)s1.reserved_units);

        /* quota exhausted: reserved_units=3 > quota 2 */
        lv_ticket tk;
        req.reserved_units = 3u;
        lv_err eq = lvmps_gate_admit(fx.gate, &req, &tk, &diag);
        (void)lvmps_gate_stats(fx.gate, &s2);
        m1_check(&tc, "quota_exceeded_rejected",
                 eq == LV_E_POOL_FULL && s2.in_flight == 0u && s2.reserved_units == 0u &&
                 s2.callbacks_invoked == s1.callbacks_invoked,
                 "err=%s reason=%s in_flight=%llu reserved=%llu",
                 lvmps_err_name(eq), lvmps_reason_name(diag.reason),
                 (unsigned long long)s2.in_flight, (unsigned long long)s2.reserved_units);

        /* after a full-size reservation+settle, quota is available again */
        req.reserved_units = 2u;
        lv_err e3 = lvmps_gate_invoke(fx.gate, &req, slow_target, &obs, &report, &diag);
        m1_check(&tc, "quota_conserved_after_settlement",
                 e3 == LV_OK && obs.calls == 2 &&
                 report.outcome == LV_FINISH_PERFORMED,
                 "err=%s calls=%d", lvmps_err_name(e3), obs.calls);
    }

    /* --- rejection classes: zero callback, zero reservation --------------- */
    {
        lv_allow_entry deny = m1_deny(LV_EFFECT_NONE, 0x2400u, 0u);
        m1_bound_task dt;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 2u, 2u, &deny, 1u, 1u, 1u, &dt, &diag);
        slow_obs obs;
        slow_init(&obs, 0);
        lv_handle target;
        lv_gate_request req;
        lv_finish_report report;
        lv_gate_stats s0, s1;
        memset(&s0, 0, sizeof(s0)); memset(&s1, 0, sizeof(s1));
        memset(&report, 0, sizeof(report));
        (void)lvmps_gate_stats(fx.gate, &s0);
        lv_err e = m1_fx_issue_target(&fx, dt.task, 0x2400u, LV_MODE_RESTRICTED, &target, &diag);
        if (e == LV_OK) e = m1_fx_request(&fx, dt.task, target, 0x2400u, LV_EFFECT_NONE, 1u, &req, &diag);
        if (e == LV_OK) fill_versions(&req, &dt, 1u);
        if (e == LV_OK) e = lvmps_gate_invoke(fx.gate, &req, slow_target, &obs, &report, &diag);
        (void)lvmps_gate_stats(fx.gate, &s1);
        m1_check(&tc, "deny_zero_callback_zero_reserve",
                 e == LV_E_OUT_OF_SCOPE && obs.calls == 0 && report.outcome == LV_FINISH_NOT_PERFORMED &&
                 s1.callbacks_invoked == s0.callbacks_invoked &&
                 s1.in_flight == 0u && s1.reserved_units == 0u &&
                 s1.rejected == s0.rejected + 1u,
                 "err=%s target_calls=%d rejected=%llu->%llu",
                 lvmps_err_name(e), obs.calls,
                 (unsigned long long)s0.rejected, (unsigned long long)s1.rejected);
    }

    /* --- concurrency: last quota unit, 5 rounds --------------------------- */
    {
        m1_user_pair p2;
        lv_allow_entry al2 = m1_allow(LV_EFFECT_NONE, 0x2401u, 0u);
        m1_bound_task qt;
        slow_obs obs;
        slow_init(&obs, 250);
        err = m1_setup_user_pair(&fx, 0x2401u, 0x2401u, "p06race", m1_check_legal, NULL, &p2, &diag);
        if (err == LV_OK) err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 1u, 1u, &al2, 1u, 1u, 1u, &qt, &diag);
        int rounds_ok = 0;
        for (int r = 0; r < 5 && err == LV_OK; r++) {
            char cname[80];
            (void)snprintf(cname, sizeof(cname), "last_unit_race_round_%d", r);
            if (run_round(&fx, &tc, cname, &qt, 0x2401u, 1u, 1u, &obs)) rounds_ok++;
            /* control: after settlement the unit is available again */
            slow_obs ctrl;
            slow_init(&ctrl, 0);
            lv_handle target;
            lv_gate_request req;
            lv_finish_report report;
            lv_err ec = m1_fx_issue_target(&fx, qt.task, 0x2401u, LV_MODE_RESTRICTED, &target, &diag);
            if (ec == LV_OK) ec = m1_fx_request(&fx, qt.task, target, 0x2401u, LV_EFFECT_NONE, 1u, &req, &diag);
            if (ec == LV_OK) fill_versions(&req, &qt, 1u);
            if (ec == LV_OK) ec = lvmps_gate_invoke(fx.gate, &req, slow_target, &ctrl, &report, &diag);
            if (r == 0) {
                m1_check(&tc, "post_settlement_control_allowed",
                         ec == LV_OK && ctrl.calls == 1,
                         "err=%s calls=%d", lvmps_err_name(ec), ctrl.calls);
            }
        }
        m1_check(&tc, "last_unit_race_five_rounds_exact_one_winner", rounds_ok == 5,
                 "rounds_with_exactly_one_winner=%d/5 target_calls=%d", rounds_ok, obs.calls);
    }

    /* --- concurrency: in-flight limit (quota ample, max_inflight=1) -------- */
    {
        m1_user_pair p3;
        lv_allow_entry al3 = m1_allow(LV_EFFECT_NONE, 0x2402u, 0u);
        m1_bound_task it;
        slow_obs obs;
        slow_init(&obs, 250);
        err = m1_setup_user_pair(&fx, 0x2402u, 0x2402u, "p06inflight", m1_check_legal, NULL, &p3, &diag);
        if (err == LV_OK) err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 1u, &al3, 1u, 1u, 1u, &it, &diag);
        if (err == LV_OK) {
            run_round(&fx, &tc, "inflight_limit_one_winner", &it, 0x2402u, 1u, 1u, &obs);
        } else {
            m1_check(&tc, "inflight_limit_one_winner", 0, "setup err=%s", lvmps_err_name(err));
        }
    }

    return m1_finish(&tc);
}