/* M1-P08 restricted task end-to-end: admission, rejection classes with zero
 * callback/effect and fault facts, settlement/quota, stop and parent-stop.
 * Real public ABI only; target is a probe-built C user plugin.
 */
#include "m1_fixture.h"
#include "m1_helpers.h"
#include "m1_probe_common.h"
#include <lvmps/plugin/plugin.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

static lv_err load_business(m1_fixture *fx, const char *trace, uint64_t *out_load,
                            lv_diag *diag) {
    lv_user_plugin_load spec;
    lv_user_plugin_record rec;
    char path[1024];
    (void)snprintf(path, sizeof(path), "%s/m1_user_business.so", fixture_dir());
    (void)setenv("M1V_USER_TRACE", trace, 1);
    (void)unsetenv("M1V_USER_INIT_FAIL");
    (void)unsetenv("M1V_USER_FINI_FAIL");
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.path = path;
    spec.expected_id = "user.m1v.business";
    spec.expected_id_hash = lvmps_fnv1a64(spec.expected_id, strlen(spec.expected_id));
    spec.expected_version = 1u;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lv_err e = fx->services.meta_loader->load_user(fx->services.meta_loader->ctx, &spec, &rec, diag);
    if (e == LV_OK) *out_load = rec.load_id;
    return e;
}

/* Invoke the loaded user plugin target with the given request adjustments. */
static lv_err task_invoke(m1_fixture *fx, uint64_t load_id, const m1_bound_task *bt,
                          uint32_t tag, uint32_t units, int expire, int mode_unrestricted,
                          lv_finish_report *rep, lv_diag *diag) {
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_handle target;
    lv_gate_request req;
    lv_err e = fx->services.meta_loader->get_target(fx->services.meta_loader->ctx,
                                                    load_id, &fn, &ctx, diag);
    if (e != LV_OK) return e;
    e = m1_fx_issue_target(fx, bt->task, tag, mode_unrestricted ? LV_MODE_UNRESTRICTED
                                                                : LV_MODE_RESTRICTED,
                           &target, diag);
    if (e != LV_OK) return e;
    e = m1_fx_request(fx, bt->task, target, tag, LV_EFFECT_NONE, units, &req, diag);
    if (e != LV_OK) return e;
    fill_versions(&req, bt);
    if (mode_unrestricted) req.mode = LV_MODE_UNRESTRICTED;
    if (expire) {
        lv_mono_time now;
        (void)lvmps_clock_mono(&now);
        req.deadline = now; /* now >= deadline => expired */
    }
    memset(rep, 0, sizeof(*rep));
    return lvmps_gate_invoke(fx->gate, &req, fn, ctx, rep, diag);
}

typedef struct fobs {
    int before;
} fobs;

static int fault_after(m1_fixture *fx, int fbefore, lv_fault_record *fr, lv_cell_id subj) {
    uint32_t n = 0u;
    memset(fr, 0, sizeof(*fr));
    if (lvmps_fault_count(fx->faults, &n) != LV_OK) return 0;
    if ((int)n <= fbefore || n == 0u) return 0;
    if (lvmps_fault_get(fx->faults, n - 1u, fr) != LV_OK) return 0;
    return fr->phase == LV_FAULT_PHASE_BLOCKED && fr->subject.instance == subj.instance &&
           fr->subject.realm == subj.realm && fr->mode == LV_MODE_RESTRICTED &&
           fr->default_disposition != 0u && fr->actual_disposition != 0u;
}

static int fault_count(m1_fixture *fx) {
    uint32_t n = 0u;
    (void)lvmps_fault_count(fx->faults, &n);
    return (int)n;
}

/* slow target for the task quota race round */
typedef struct slow_obs { int calls; int sleep_ms; } slow_obs;
static lv_err slow_target(void *ctx, const lv_ticket *ticket,
                          const lv_gate_request *request, lv_finish_report *report) {
    slow_obs *o = (slow_obs *)ctx;
    (void)ticket; (void)request;
    if (o->sleep_ms > 0) {
        struct timespec ts = {0, (long)o->sleep_ms * 1000000L};
        (void)nanosleep(&ts, NULL);
    }
    __atomic_add_fetch(&o->calls, 1, __ATOMIC_SEQ_CST);
    report->outcome = LV_FINISH_PERFORMED;
    report->target_status = LV_OK;
    return LV_OK;
}
typedef struct race_arg {
    m1_fixture *fx;
    lv_gate_request req;
    pthread_barrier_t *bar;
    slow_obs *obs;
    lv_err err;
    lv_finish_report rep;
    lv_diag diag;
} race_arg;
static void *race_worker(void *p) {
    race_arg *a = (race_arg *)p;
    pthread_barrier_wait(a->bar);
    a->err = lvmps_gate_invoke(a->fx->gate, &a->req, slow_target, a->obs, &a->rep, &a->diag);
    return NULL;
}

int main(void) {
    m1_ctx tc;
    m1_fixture fx;
    lv_diag diag;
    lv_err err;
    char trace[128];
    m1_init(&tc, "M1-P08", "real-abi");
    lvmps_diag_clear(&diag);
    (void)snprintf(trace, sizeof(trace), "/var/tmp/m1v-p08-%ld-trace.txt", (long)getpid());
    (void)unlink(trace);

    err = m1_fx_start(&fx, m1_plugin_dir(), &diag);
    m1_check(&tc, "fixture_start", err == LV_OK && fx.services.meta_loader != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    uint64_t biz = 0u;
    err = load_business(&fx, trace, &biz, &diag);
    m1_check(&tc, "business_plugin_loaded", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    m1_user_pair pair;
    err = m1_setup_user_pair(&fx, 0x2600u, 0x2600u, "p08", m1_check_legal, NULL, &pair, &diag);
    m1_check(&tc, "user_pair_registers", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m1_finish(&tc);

    lv_allow_entry allow = m1_allow(LV_EFFECT_NONE, 0x2600u, 0u);
    /* parent task + child restricted task (quota 2, max_inflight 4) */
    lv_cell_id parent;
    err = m1_fx_make_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 8u, &parent, &diag);
    m1_bound_task bt;
    if (err == LV_OK) err = m1_setup_task(&fx, parent, 2u, 4u, &allow, 1u, 1u, 1u, &bt, &diag);
    lv_cell_info cinfo;
    memset(&cinfo, 0, sizeof(cinfo));
    lv_err ci = err == LV_OK ? lvmps_cell_core_get(fx.cells, &bt.task, &cinfo) : err;
    m1_check(&tc, "restricted_task_is_child_cell",
             err == LV_OK && ci == LV_OK && cinfo.mode == LV_MODE_RESTRICTED &&
             cinfo.state == LV_CELL_RUNNING && cinfo.parent.instance == parent.instance &&
             cinfo.quota_units == 2u,
             "err=%s mode=%u state=%u quota=%llu", lvmps_err_name(err), cinfo.mode,
             cinfo.state, (unsigned long long)cinfo.quota_units);
    if (err != LV_OK) return m1_finish(&tc);

    /* --- allowed operations: admitted once, settled, quota conserved ----- */
    {
        lv_finish_report rep;
        int c0 = trace_count(trace, "call");
        lv_err e1 = task_invoke(&fx, biz, &bt, 0x2600u, 1u, 0, 0, &rep, &diag);
        lv_gate_stats s1;
        memset(&s1, 0, sizeof(s1));
        (void)lvmps_gate_stats(fx.gate, &s1);
        m1_check(&tc, "allowed_op_executes_once_and_settles",
                 e1 == LV_OK && rep.outcome == LV_FINISH_PERFORMED &&
                 trace_count(trace, "call") == c0 + 1 &&
                 s1.in_flight == 0u && s1.reserved_units == 0u,
                 "err=%s outcome=%u call_trace=%d->%d in_flight=%llu reserved=%llu",
                 lvmps_err_name(e1), rep.outcome, c0, trace_count(trace, "call"),
                 (unsigned long long)s1.in_flight, (unsigned long long)s1.reserved_units);
        /* second allowed op within quota after settlement */
        lv_err e2 = task_invoke(&fx, biz, &bt, 0x2600u, 2u, 0, 0, &rep, &diag);
        m1_check(&tc, "second_allowed_op_after_settlement",
                 e2 == LV_OK && trace_count(trace, "call") == c0 + 2,
                 "err=%s call_trace=%d", lvmps_err_name(e2), trace_count(trace, "call"));
        /* quota overrun: units=3 on quota 2 -> E_POOL_FULL, zero call */
        int cc = trace_count(trace, "call");
        int fb = fault_count(&fx);
        lv_err e3 = task_invoke(&fx, biz, &bt, 0x2600u, 3u, 0, 0, &rep, &diag);
        lv_fault_record fr;
        m1_check(&tc, "quota_overrun_rejected_zero_call",
                 e3 == LV_E_POOL_FULL && trace_count(trace, "call") == cc &&
                 rep.outcome == LV_FINISH_NOT_PERFORMED &&
                 fault_after(&fx, fb, &fr, bt.task),
                 "err=%s call_trace=%d->%d fault_ok=%d", lvmps_err_name(e3), cc,
                 trace_count(trace, "call"), fault_after(&fx, fb, &fr, bt.task));
    }

    /* --- rejection classes on independent restricted tasks --------------- */
    struct rej {
        const char *name;
        lv_allow_entry entry;
        int empty;
        uint32_t units;
        int expire;
        int mode_unrestricted;
        lv_err expect;
        int reason;
    };
    struct rej rejs[4] = {
        {"empty", m1_allow(LV_EFFECT_NONE, 0x2600u, 0u), 1, 0u, 0, 0, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE},
        {"deny", m1_deny(LV_EFFECT_NONE, 0x2600u, 0u), 0, 0u, 0, 0, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE},
        {"over_max", m1_allow(LV_EFFECT_NONE, 0x2600u, 2u), 0, 3u, 0, 0, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE},
        {"expired", m1_allow(LV_EFFECT_NONE, 0x2600u, 0u), 0, 0u, 1, 0, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED},
    };
    for (uint32_t i = 0; i < 4u; i++) {
        m1_bound_task rt;
        lv_finish_report rep;
        lv_fault_record fr;
        char cname[96];
        lv_err e = rejs[i].empty
            ? m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, NULL, 0u, 1u, 1u, &rt, &diag)
            : m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, &rejs[i].entry, 1u, 1u, 1u, &rt, &diag);
        (void)snprintf(cname, sizeof(cname), "reject_%s", rejs[i].name);
        if (e != LV_OK) {
            m1_check(&tc, cname, 0, "setup err=%s", lvmps_err_name(e));
            continue;
        }
        int cc = trace_count(trace, "call");
        int fb = fault_count(&fx);
        lv_err e2 = task_invoke(&fx, biz, &rt, 0x2600u, rejs[i].units, rejs[i].expire,
                                rejs[i].mode_unrestricted, &rep, &diag);
        m1_check(&tc, cname,
                 e2 == rejs[i].expect && diag.reason == (lv_reason)rejs[i].reason &&
                 trace_count(trace, "call") == cc &&
                 rep.outcome == LV_FINISH_NOT_PERFORMED &&
                 fault_after(&fx, fb, &fr, rt.task),
                 "err=%s(want %s) reason=%s(want %d) call_trace=%d->%d fault_ok=%d",
                 lvmps_err_name(e2), lvmps_err_name(rejs[i].expect),
                 lvmps_reason_name(diag.reason), rejs[i].reason, cc,
                 trace_count(trace, "call"), fault_after(&fx, fb, &fr, rt.task));
    }

    /* missing key on a task with a non-empty allow set for another type */
    {
        lv_allow_entry other = m1_allow(LV_EFFECT_NONE, 0x2699u, 0u);
        m1_bound_task mt;
        lv_finish_report rep;
        lv_fault_record fr;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, &other, 1u, 1u, 1u, &mt, &diag);
        int cc = trace_count(trace, "call");
        int fb = fault_count(&fx);
        lv_err e2 = err == LV_OK ? task_invoke(&fx, biz, &mt, 0x2600u, 0u, 0, 0, &rep, &diag) : err;
        m1_check(&tc, "reject_missing_key",
                 e2 == LV_E_UNJUDGED && diag.reason == LV_REASON_MISSING_COVERAGE &&
                 trace_count(trace, "call") == cc &&
                 rep.outcome == LV_FINISH_NOT_PERFORMED &&
                 fault_after(&fx, fb, &fr, mt.task),
                 "err=%s reason=%s call_trace=%d->%d", lvmps_err_name(e2),
                 lvmps_reason_name(diag.reason), cc, trace_count(trace, "call"));
    }
    /* undecidable type check on a restricted task */
    {
        m1_user_pair up;
        lv_allow_entry ua = m1_allow(LV_EFFECT_NONE, 0x2601u, 0u);
        m1_bound_task ut;
        lv_finish_report rep;
        lv_fault_record fr;
        err = m1_setup_user_pair(&fx, 0x2601u, 0x2601u, "p08undec", m1_check_undecidable, NULL, &up, &diag);
        if (err == LV_OK) err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, &ua, 1u, 1u, 1u, &ut, &diag);
        int cc = trace_count(trace, "call");
        int fb = fault_count(&fx);
        lv_err e2 = err == LV_OK ? task_invoke(&fx, biz, &ut, 0x2601u, 0u, 0, 0, &rep, &diag) : err;
        m1_check(&tc, "reject_undecidable_type",
                 err == LV_OK && e2 == LV_E_UNJUDGED && trace_count(trace, "call") == cc &&
                 rep.outcome == LV_FINISH_NOT_PERFORMED &&
                 fault_after(&fx, fb, &fr, ut.task),
                 "setup=%s err=%s call_trace=%d->%d", lvmps_err_name(err),
                 lvmps_err_name(e2), cc, trace_count(trace, "call"));
    }
    /* missing authorization on a restricted task */
    {
        m1_bound_task nt;
        lv_finish_report rep;
        err = m1_fx_make_task(&fx, (lv_cell_id){0, 0, 0}, 4u, 4u, &nt.task, &diag);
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
        int cc = trace_count(trace, "call");
        lv_err e2 = e1 == LV_OK ? task_invoke(&fx, biz, &nt, 0x2600u, 0u, 0, 0, &rep, &diag) : e1;
        m1_check(&tc, "reject_missing_authorization",
                 e1 == LV_OK && e2 == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING &&
                 trace_count(trace, "call") == cc &&
                 rep.outcome == LV_FINISH_NOT_PERFORMED,
                 "setup=%s err=%s reason=%s call_trace=%d->%d", lvmps_err_name(e1),
                 lvmps_err_name(e2), lvmps_reason_name(diag.reason), cc,
                 trace_count(trace, "call"));
    }
    /* cross-mode capability into the restricted task is rejected */
    {
        lv_finish_report rep;
        int cc = trace_count(trace, "call");
        lv_err e2 = task_invoke(&fx, biz, &bt, 0x2600u, 0u, 0, 1, &rep, &diag);
        m1_check(&tc, "reject_cross_mode_capability",
                 e2 == LV_E_OUT_OF_SCOPE && trace_count(trace, "call") == cc &&
                 rep.outcome == LV_FINISH_NOT_PERFORMED,
                 "err=%s reason=%s call_trace=%d->%d", lvmps_err_name(e2),
                 lvmps_reason_name(diag.reason), cc, trace_count(trace, "call"));
    }

    /* --- task quota race: quota=1, two concurrent admits ---------------- */
    {
        m1_bound_task qt;
        slow_obs so;
        memset(&so, 0, sizeof(so));
        so.sleep_ms = 120;
        err = m1_setup_task(&fx, (lv_cell_id){0, 0, 0}, 1u, 1u, &allow, 1u, 1u, 1u, &qt, &diag);
        if (err == LV_OK) {
            pthread_barrier_t bar;
            race_arg a[2];
            pthread_t th[2];
            memset(a, 0, sizeof(a));
            (void)pthread_barrier_init(&bar, NULL, 2u);
            lv_handle target;
            lv_err e0 = m1_fx_issue_target(&fx, qt.task, 0x2600u, LV_MODE_RESTRICTED, &target, &diag);
            for (int i = 0; i < 2 && e0 == LV_OK; i++) {
                a[i].fx = &fx; a[i].obs = &so; a[i].bar = &bar;
                e0 = m1_fx_request(&fx, qt.task, target, 0x2600u, LV_EFFECT_NONE, 1u, &a[i].req, &a[i].diag);
                fill_versions(&a[i].req, &qt);
            }
            if (e0 == LV_OK) {
                (void)pthread_create(&th[0], NULL, race_worker, &a[0]);
                (void)pthread_create(&th[1], NULL, race_worker, &a[1]);
                (void)pthread_join(th[0], NULL);
                (void)pthread_join(th[1], NULL);
            }
            (void)pthread_barrier_destroy(&bar);
            int ok = 0, full = 0, other = 0;
            for (int i = 0; i < 2; i++) {
                if (a[i].err == LV_OK) ok++;
                else if (a[i].err == LV_E_POOL_FULL) full++;
                else other++;
            }
            lv_gate_stats st;
            memset(&st, 0, sizeof(st));
            (void)lvmps_gate_stats(fx.gate, &st);
            m1_check(&tc, "task_quota_last_unit_exactly_one_winner",
                     e0 == LV_OK && ok == 1 && full == 1 && other == 0 &&
                     so.calls == 1 && st.in_flight == 0u && st.reserved_units == 0u,
                     "success=%d full=%d other=%d target_calls=%d in_flight=%llu reserved=%llu",
                     ok, full, other, so.calls, (unsigned long long)st.in_flight,
                     (unsigned long long)st.reserved_units);
        } else {
            m1_check(&tc, "task_quota_last_unit_exactly_one_winner", 0, "setup err=%s",
                     lvmps_err_name(err));
        }
    }

    /* --- parent stop blocks child admission; task stop ends admission ----- */
    {
        lv_cell_id p2;
        m1_bound_task child;
        lv_finish_report rep;
        lv_fault_record fr;
        err = m1_fx_make_task(&fx, (lv_cell_id){0, 0, 0}, 8u, 8u, &p2, &diag);
        if (err == LV_OK) err = m1_setup_task(&fx, p2, 4u, 4u, &allow, 1u, 1u, 1u, &child, &diag);
        if (err == LV_OK) {
            /* parent draining -> child admission rejected (ancestor check) */
            lv_err ed = lvmps_cell_core_transition(fx.cells, &p2, LV_CELL_DRAINING);
            int cc = trace_count(trace, "call");
            int fb = fault_count(&fx);
            lv_err e2 = task_invoke(&fx, biz, &child, 0x2600u, 0u, 0, 0, &rep, &diag);
            m1_check(&tc, "parent_stop_blocks_child_admission",
                     ed == LV_OK && (e2 == LV_E_DRAINING || e2 == LV_E_DESTROYED) &&
                     trace_count(trace, "call") == cc &&
                     rep.outcome == LV_FINISH_NOT_PERFORMED &&
                     fault_after(&fx, fb, &fr, child.task),
                     "drain=%s err=%s reason=%s call_trace=%d->%d", lvmps_err_name(ed),
                     lvmps_err_name(e2), lvmps_reason_name(diag.reason), cc,
                     trace_count(trace, "call"));
        } else {
            m1_check(&tc, "parent_stop_blocks_child_admission", 0, "setup err=%s",
                     lvmps_err_name(err));
        }
    }
    {
        /* stop the main child task: DRAINING/DRAINED/DESTROYED stop admission */
        lv_err d1 = lvmps_cell_core_transition(fx.cells, &bt.task, LV_CELL_DRAINING);
        lv_finish_report rep;
        int cc = trace_count(trace, "call");
        lv_err e1 = task_invoke(&fx, biz, &bt, 0x2600u, 0u, 0, 0, &rep, &diag);
        lv_err d2 = lvmps_cell_core_transition(fx.cells, &bt.task, LV_CELL_DRAINED);
        lv_err d3 = lvmps_cell_core_transition(fx.cells, &bt.task, LV_CELL_DESTROYED);
        lv_err e2 = task_invoke(&fx, biz, &bt, 0x2600u, 0u, 0, 0, &rep, &diag);
        m1_check(&tc, "stopped_task_never_admits_new_ops",
                 d1 == LV_OK && (e1 == LV_E_DRAINING || e1 == LV_E_DESTROYED) &&
                 d2 == LV_OK && d3 == LV_OK &&
                 (e2 == LV_E_DESTROYED || e2 == LV_E_STALE_HANDLE) &&
                 trace_count(trace, "call") == cc &&
                 rep.outcome == LV_FINISH_NOT_PERFORMED,
                 "drain=%s during=%s destroy=%s after=%s call_trace=%d->%d",
                 lvmps_err_name(d1), lvmps_err_name(e1), lvmps_err_name(d3),
                 lvmps_err_name(e2), cc, trace_count(trace, "call"));
    }

    return m1_finish(&tc);
}