/* M6c meta-process rebuild -> recovery -> publish gate (implementation-side).
 * Real store/git/recovery for COMPLETE, INCOMPLETE (pending not replayed) and
 * BLOCKED (UNVERIFIABLE instance / missing or expired AUTH binding); ISOLATED
 * report handling via a public lv_recovery_ops dependency wrapper (the report
 * shape is real but the ISOLATED state is injected at the recovery dependency
 * boundary - this exercises the control publish gate only, not recovery's own
 * material/reconcile paths). Negative phase/args paths and finish release
 * preconditions are covered too. */
#include "unit/m6b_recovery_test_util.h"
#include "internal/process/control_internal.h"
#include "internal/process/process_internal.h"

#include <lvmps/kernel/host.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const lv_recovery_ops *lvmps_recovery_ops_v1(void);
const lv_store_ops *lvmps_store_ops_v1(void);

static int g_fail;
static int g_pass;
#define CHECK(name, cond) do { if (cond) { printf("PASS %s\n", (name)); g_pass++; } else { printf("FAIL %s\n", (name)); g_fail++; } } while (0)

static lv_err tclock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}

static lv_process_identity mkid(uint32_t role, uint64_t iss, int64_t pid,
                                uint64_t start, uint64_t cg, uint64_t boot)
{
    lv_process_identity id;
    memset(&id, 0, sizeof(id));
    id.struct_size = (uint32_t)sizeof(id);
    id.role = role;
    id.issuance_domain = iss;
    id.boot_generation = boot;
    id.pid = pid;
    id.start_time = start;
    id.control_generation = cg;
    return id;
}

static void govset(lv_control_step *s, uint64_t cg, uint64_t seq)
{
    memset(&s->gov, 0, sizeof(s->gov));
    s->gov.struct_size = (uint32_t)sizeof(s->gov);
    s->gov.op.issuance_domain = 5u;
    s->gov.op.boot_generation = lvmps_boot_generation();
    s->gov.op.sequence = seq;
    s->gov.actor.realm = M6BREC_REALM;
    s->gov.actor.instance = 0x900u;
    s->gov.actor.generation = 1u;
    s->gov.auth_version = 1u;
    s->gov.control_gen = cg;
}

static int diag_is(const lv_diag *d, lv_err st, lv_reason rs, const char *tok)
{
    return d->status == st && d->reason == rs && d->detail != NULL &&
           strcmp(d->detail, tok) == 0;
}

/* Read-only pending probe used for the INCOMPLETE path. */
typedef struct gate_probe_ctx {
    int calls;
    uint32_t last_seq;
    uint32_t outcome;
} gate_probe_ctx;

static lv_err gate_probe_fn(void *ctx, const lv_recovery_probe_request *req,
                            lv_recovery_probe_result *out)
{
    gate_probe_ctx *p = (gate_probe_ctx *)ctx;
    p->calls += 1;
    p->last_seq = (uint32_t)req->op.sequence;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->outcome = p->outcome;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    out->evidence.digest = UINT64_C(0xE0);
    return LV_OK;
}

/* Dependency wrapper for the control ISOLATED publish gate: delegates to the
 * real recovery service and only rewrites the returned report shape when the
 * injection flag is set. Never used for COMPLETE/BLOCKED/INCOMPLETE cases. */
static const lv_recovery_ops *g_iso_real;
static int g_iso_force;

static lv_err gate_iso_run(lv_recovery *h, const lv_recovery_request *req,
                           lv_recovery_report *rep, lv_diag *diag)
{
    lv_err err = g_iso_real->run(h, req, rep, diag);
    if (g_iso_force != 0) {
        rep->state = (uint32_t)LV_RECOVERY_ISOLATED;
        rep->first_diff_kind = (uint32_t)LV_RECOVERY_DIFF_SNAPSHOT;
        rep->first_diff_offset = 3u;
        return LV_E_TYPE_MISMATCH;
    }
    return err;
}

typedef struct gate_case {
    m6brec_env e;
    uint8_t arena_mem[131072] __attribute__((aligned(64)));
    lv_arena *arena;
    const lv_control_ops *ops;
    const lv_recovery_ops *rops;
    lv_recovery *rec_handle;
    lv_control *ctl;
    lv_control_step base;
    lv_control_instance inst;
    lv_recovery_instance rinst;
    uint64_t g1;
    uint64_t g2;
    uint64_t sgen;
    uint64_t shash;
    lv_process_identity oldh;
    lv_process_identity newh;
} gate_case;

static void gate_down(gate_case *g)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (g->ctl != NULL && g->ops != NULL) {
        (void)g->ops->close(g->ctl, &d);
        g->ctl = NULL;
    }
    if (g->rec_handle != NULL && g->rops != NULL) {
        (void)g->rops->close(g->rec_handle, &d);
        g->rec_handle = NULL;
    }
    m6brec_stop(&g->e);
}

static int gate_setup(gate_case *g, const char *tag, int with_auth,
                      int auth_expired, int with_type, int unverifiable,
                      const lv_recovery_ops *rops)
{
    lv_control_config ccfg;
    lv_recovery_config rcfg;
    lv_binding_record rec;
    lv_diag d;
    lv_err err;
    uint64_t dig = 0u;
    uint64_t boot = lvmps_boot_generation();
    memset(g, 0, sizeof(*g));
    memset(&d, 0, sizeof(d));
    if (!m6brec_start(&g->e, tag, (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&g->e) ||
        !m6brec_publish_snapshot(&g->e, &g->sgen, &g->shash)) {
        printf("setup: store/snapshot failed\n");
        return 0;
    }
    if (with_auth != 0) {
        m6brec_auth_default_record(&g->e.domain, &rec);
        if (auth_expired != 0) {
            /* Store put stamps issued_at_ns and refuses already-expired
             * records, so register a short-lived binding and let it expire
             * (the test waits before recovery) to exercise the EXPIRED
             * binding-state mapping. */
            lv_mono_time now;
            memset(&now, 0, sizeof(now));
            if (lvmps_clock_mono(&now) != LV_OK) { return 0; }
            rec.expires_at_ns = now.ns + UINT64_C(500000000);
            rec.boot_generation = now.boot_generation;
            rec.content_hash = lvmps_binding_content_hash(&rec);
        }
        if (!m6brec_put_binding(&g->e, &rec)) { return 0; }
    }
    m6brec_mode_grant_record(&g->e.domain, &rec);
    if (!m6brec_put_binding(&g->e, &rec)) { return 0; }
    if (with_type != 0) {
        if (m6brec_type_binding_record(&g->e, &g->e.domain, &rec) != LV_OK) {
            return 0;
        }
        if (!m6brec_put_binding(&g->e, &rec)) { return 0; }
    }
    memset(&g->rinst, 0, sizeof(g->rinst));
    g->rinst.struct_size = (uint32_t)sizeof(g->rinst);
    g->rinst.cell = (lv_cell_id){M6BREC_REALM, 0x201u, 1u};
    g->rinst.instance_generation = 1u;
    g->rinst.state = unverifiable != 0
                         ? (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE
                         : (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
    g->rinst.image_commit = "0123456789abcdef0123456789abcdef01234567";
    g->rinst.image_ref = 1u;
    g->rinst.registration_name = "inst.gate";
    if (!m6brec_publish_registration(&g->e, &g->rinst, g->rinst.image_commit,
                                     NULL, 0u)) {
        return 0;
    }
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.struct_size = (uint32_t)sizeof(rcfg);
    rcfg.store = g->e.sops;
    rcfg.store_handle = g->e.store;
    rcfg.type_system = g->e.tgt.ts;
    rcfg.artifacts = NULL;
    rcfg.recovery_id = "m6c.gate.ledger";
    g->rops = rops != NULL ? rops : lvmps_recovery_ops_v1();
    memset(&d, 0, sizeof(d));
    err = g->rops->open(NULL, &rcfg, &g->rec_handle, &d);
    if (err != LV_OK) {
        printf("recovery open failed: %u %s\n", (unsigned)err,
               d.detail != NULL ? d.detail : "");
        return 0;
    }
    if (lvmps_arena_create(g->arena_mem, sizeof(g->arena_mem), &g->arena) != LV_OK) {
        return 0;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.struct_size = (uint32_t)sizeof(ccfg);
    ccfg.arena = g->arena;
    ccfg.realm = M6BREC_REALM;
    ccfg.boot_generation = boot;
    ccfg.store = g->e.sops;
    ccfg.store_handle = g->e.store;
    ccfg.recovery = g->rops;
    ccfg.recovery_handle = g->rec_handle;
    ccfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ccfg.max_instances = 16u;
    ccfg.max_txns = 8u;
    ccfg.clock = tclock;
    ccfg.clock_ctx = NULL;
    g->ops = lvmps_control_ops_v1();
    memset(&d, 0, sizeof(d));
    err = g->ops->open(NULL, &ccfg, &g->ctl, &d);
    if (err != LV_OK || g->ctl == NULL) {
        printf("control open failed: %u %s\n", (unsigned)err,
               d.detail != NULL ? d.detail : "");
        return 0;
    }
    if (g->ops->allocate_generation(g->ctl, &g->g1, &d) != LV_OK ||
        g->ops->allocate_generation(g->ctl, &g->g2, &d) != LV_OK ||
        g->g2 <= g->g1) {
        return 0;
    }
    memset(&g->inst, 0, sizeof(g->inst));
    g->inst.struct_size = (uint32_t)sizeof(g->inst);
    g->inst.cell = g->rinst.cell;
    g->inst.instance_generation = 1u;
    g->inst.execution_generation = 1u;
    g->inst.image_ref = 1u;
    g->inst.image_commit = g->rinst.image_commit;
    g->inst.process = mkid((uint32_t)LV_PROCESS_ROLE_WORKER, 0x55u, 2001, 7001u,
                           0u, boot);
    g->inst.endpoint_id = 71u;
    g->inst.control.realm = M6BREC_REALM;
    g->inst.control.boot_generation = boot;
    g->inst.control.generation = g->g1;
    g->inst.liveness = g->rinst.state;
    if (lvmps_control_takeover_digest(&g->inst, 1u, &dig) != LV_OK ||
        dig == 0u) {
        return 0;
    }
    g->oldh = mkid((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1001, 5100u,
                   g->g1, boot);
    g->newh = mkid((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1002, 5200u,
                   g->g2, boot);
    memset(&g->base, 0, sizeof(g->base));
    g->base.struct_size = (uint32_t)sizeof(g->base);
    g->base.domain = g->e.domain;
    g->base.execution_generation = 1u;
    g->base.old_control_generation = g->g1;
    g->base.new_control_generation = g->g2;
    g->base.old_image_commit = g->rinst.image_commit;
    g->base.new_image_commit = g->rinst.image_commit;
    g->base.takeover_list_ref = "persistent-registration-list";
    g->base.takeover_list_digest = dig;
    g->base.old_endpoint_id = 11u;
    g->base.new_endpoint_id = 22u;
    g->base.old_holder = g->oldh;
    g->base.new_holder = g->newh;
    g->base.instances = &g->inst;
    g->base.instance_count = 1u;
    g->base.isolation_ref = "fence:old-control-killed-reaped";
    g->base.isolation_evidence.data = (const uint8_t *)"sigkill+waitpid";
    g->base.isolation_evidence.len = 16u;
    g->base.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    g->base.evidence.data = (const uint8_t *)"confirm";
    g->base.evidence.len = 7u;
    govset(&g->base, g->g1, 1u);
    return 1;
}

static lv_err gate_begin(gate_case *g, const lv_control_step *s,
                         lv_control_txn *t, lv_diag *d)
{
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    memset(d, 0, sizeof(*d));
    return g->ops->rebuild_begin(g->ctl, s, t, d);
}

static void gate_step_classify(const gate_case *g, uint64_t tid,
                               lv_control_step *s)
{
    *s = g->base;
    s->txn_id = tid;
    govset(s, g->g2, 2u);
    s->evidence.data = (const uint8_t *)"classified-from-registration+live-facts";
    s->evidence.len = 44u;
}

static void gate_step_recover(const gate_case *g, uint64_t tid,
                              lv_control_step *s)
{
    *s = g->base;
    s->txn_id = tid;
    govset(s, g->g2, 3u);
    s->evidence.data = (const uint8_t *)"recovery:anchor+bindings+registration";
    s->evidence.len = 40u;
}

static void gate_step_publish(const gate_case *g, uint64_t tid,
                              lv_control_step *s)
{
    *s = g->base;
    s->txn_id = tid;
    govset(s, g->g2, 4u);
    s->flags = 0u;
    s->evidence.data = (const uint8_t *)"publish:recovery-gate";
    s->evidence.len = 21u;
}

static void gate_step_finish(const gate_case *g, uint64_t tid,
                             lv_control_step *s)
{
    *s = g->base;
    s->txn_id = tid;
    govset(s, g->g2, 5u);
    s->flags = 0u;
    s->evidence.data = (const uint8_t *)"new-control-serves-independently";
    s->evidence.len = 32u;
}

static lv_err gate_cmd(const gate_case *g, uint64_t gen, uint64_t endpoint,
                       const lv_process_identity *holder, uint64_t seq,
                       lv_control_command_result *out)
{
    lv_control_command cmd;
    lv_diag d;
    memset(&cmd, 0, sizeof(cmd));
    memset(out, 0, sizeof(*out));
    memset(&d, 0, sizeof(d));
    out->struct_size = (uint32_t)sizeof(*out);
    cmd.struct_size = (uint32_t)sizeof(cmd);
    cmd.control.realm = M6BREC_REALM;
    cmd.control.boot_generation = lvmps_boot_generation();
    cmd.control.generation = gen;
    cmd.endpoint_id = endpoint;
    cmd.sender = *holder;
    cmd.op.issuance_domain = 9u;
    cmd.op.boot_generation = lvmps_boot_generation();
    cmd.op.sequence = seq;
    cmd.target = g->rinst.cell;
    cmd.target_generation = 1u;
    cmd.deadline.ns = ~0ull;
    cmd.deadline.boot_generation = lvmps_boot_generation();
    return g->ops->authorize_command(g->ctl, &cmd, out, &d);
}

static void gate_get_rec(const gate_case *g, lv_control_record *rec)
{
    lv_diag d;
    memset(rec, 0, sizeof(*rec));
    rec->struct_size = (uint32_t)sizeof(*rec);
    memset(&d, 0, sizeof(d));
    (void)g->ops->get_control(g->ctl, rec, &d);
}

static void gate_get_txn(const gate_case *g, uint64_t tid, lv_control_txn *t)
{
    lv_diag d;
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    memset(&d, 0, sizeof(d));
    (void)g->ops->get_txn(g->ctl, tid, t, &d);
}

/* --------------------------------------------------- ISOLATED gate test */
static void t_isolated_gate(void)
{
    static gate_case g;
    lv_recovery_ops iso;
    lv_recovery_anchor anchor;
    lv_recovery_request rq;
    lv_recovery_report rep;
    lv_control_step s;
    lv_control_txn txn;
    lv_control_record rec;
    lv_control_command_result cr;
    lv_diag d;
    lv_err err;
    memset(&anchor, 0, sizeof(anchor));
    memset(&rq, 0, sizeof(rq));
    memset(&rep, 0, sizeof(rep));
    g_iso_real = lvmps_recovery_ops_v1();
    g_iso_force = 0;
    iso = *g_iso_real;
    iso.run = gate_iso_run;
    if (!gate_setup(&g, "iso", 1, 0, 1, 0, &iso)) {
        printf("setup iso failed\n");
        g_fail++;
        return;
    }
    err = gate_begin(&g, &g.base, &txn, &d);
    CHECK("ISOLATED: rebuild_begin fences old generation",
          err == LV_OK && txn.txn_id != 0u);
    if (err != LV_OK) { gate_down(&g); return; }
    {
        uint64_t tid = txn.txn_id;
        lv_control_instance li = g.inst;
        gate_step_classify(&g, tid, &s);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_classify(g.ctl, &s, &txn, &d);
        CHECK("ISOLATED: rebuild_classify succeeds before recovery",
              err == LV_OK && txn.alive_instances == 1u);
        gate_step_recover(&g, tid, &s);
        m6brec_request_init(&rq, &g.e, &anchor, g.sgen, g.shash,
                            (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                            (uint32_t)LV_AT1_ATOMIC_REPLACE);
        s.anchor = &anchor;
        s.recovery_instances = &g.rinst;
        s.recovery_instance_count = 1u;
        s.instances = &li;
        s.instance_count = 1u;
        g_iso_force = 1;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_recover(g.ctl, &s, &txn, &rep, &d);
        g_iso_force = 0;
        CHECK("ISOLATED: rebuild_recover reports ISOLATED and refuses (rebuild.recovery_isolated)",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_isolated") &&
              rep.state == (uint32_t)LV_RECOVERY_ISOLATED);
        if (err != LV_E_NOT_READY) {
            printf("  recover err=%u detail=%s state=%u\n", (unsigned)err,
                   d.detail != NULL ? d.detail : "(null)", rep.state);
        }
        gate_step_publish(&g, tid, &s);
        s.flags = 0u;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
        CHECK("ISOLATED: publish without flag is refused (rebuild.recovery_isolated)",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_isolated"));
        s.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
        CHECK("ISOLATED: ALLOW_BLOCKED_AFFECTED never publishes an isolated recovery",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_isolated"));
        gate_get_rec(&g, &rec);
        CHECK("ISOLATED: no new generation published; old stays fenced and unreleased",
              rec.published == 1u && rec.control.generation == g.g1 &&
              rec.old_isolated == 1u && rec.old_released == 0u &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_BLOCKED_AFFECTED) == 0u);
        memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr);
        err = gate_cmd(&g, g.g1, 11u, &g.oldh, 200u, &cr);
        CHECK("ISOLATED: old generation command still rejected after refused publish",
              err == LV_OK && cr.accepted == 0u &&
              (cr.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u);
        gate_get_txn(&g, tid, &txn);
        CHECK("ISOLATED: txn remains RECOVERED without BLOCKED_AFFECTED observation",
              txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED) == 0u);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_abort(g.ctl, &s, &txn, &d);
        CHECK("ISOLATED: abort before publish leaves old fenced (no resurrection)",
              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_ABORTED);
        err = gate_cmd(&g, g.g1, 11u, &g.oldh, 201u, &cr);
        CHECK("ISOLATED: old command rejected after abort",
              err == LV_OK && cr.accepted == 0u &&
              (cr.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u);
    }
    gate_down(&g);
}

/* ------------------------------------------------ INCOMPLETE pending test */
static void t_incomplete_pending(void)
{
    static gate_case g;
    lv_recovery_anchor anchor;
    lv_recovery_request rq;
    lv_recovery_report rep;
    lv_pending_item pend;
    lv_pending_item pitems[4];
    uint32_t pcount = 0u;
    gate_probe_ctx pctx;
    lv_recovery_probe probe;
    lv_control_step s;
    lv_control_txn txn;
    lv_control_record rec;
    lv_control_command_result cr;
    lv_diag d;
    lv_err err;
    memset(&anchor, 0, sizeof(anchor));
    memset(&rq, 0, sizeof(rq));
    memset(&rep, 0, sizeof(rep));
    memset(&pctx, 0, sizeof(pctx));
    memset(&probe, 0, sizeof(probe));
    if (!gate_setup(&g, "incomplete", 1, 0, 1, 0, NULL)) {
        printf("setup incomplete failed\n");
        g_fail++;
        return;
    }
    err = gate_begin(&g, &g.base, &txn, &d);
    CHECK("INCOMPLETE: rebuild_begin fences old generation",
          err == LV_OK && txn.txn_id != 0u);
    if (err != LV_OK) { gate_down(&g); return; }
    {
        uint64_t tid = txn.txn_id;
        gate_step_classify(&g, tid, &s);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_classify(g.ctl, &s, &txn, &d);
        CHECK("INCOMPLETE: classify ALIVE=1", err == LV_OK && txn.alive_instances == 1u);
        m6brec_pending_item(&pend, 7u, "scope.gate", "res.gate",
                            "disposition:gate", 9u, &g.rinst.cell);
        pctx.outcome = (uint32_t)LV_PROBE_INDETERMINATE;
        probe.struct_size = (uint32_t)sizeof(probe);
        probe.provider_id = "gate.probe";
        probe.provider_id_hash = 0x1234u;
        probe.ctx = &pctx;
        probe.probe = gate_probe_fn;
        gate_step_recover(&g, tid, &s);
        m6brec_request_init(&rq, &g.e, &anchor, g.sgen, g.shash,
                            (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                            (uint32_t)LV_AT1_ATOMIC_REPLACE);
        s.anchor = &anchor;
        s.recovery_instances = &g.rinst;
        s.recovery_instance_count = 1u;
        s.pending = &pend;
        s.pending_count = 1u;
        s.probes = &probe;
        s.probe_count = 1u;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_recover(g.ctl, &s, &txn, &rep, &d);
        CHECK("INCOMPLETE: rebuild_recover returns NOT_READY/rebuild.recovery_incomplete with report INCOMPLETE",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_incomplete") &&
              rep.state == (uint32_t)LV_RECOVERY_INCOMPLETE && rep.pending >= 1u &&
              rep.confirmed == 0u);
        if (err != LV_E_NOT_READY) {
            printf("  recover err=%u detail=%s state=%u pending=%u\n", (unsigned)err,
                   d.detail != NULL ? d.detail : "(null)", rep.state, rep.pending);
        }
        CHECK("INCOMPLETE: read-only probe invoked once (pending not resolved, not replayed)",
              pctx.calls == 1 && pctx.last_seq == 7u);
        memset(pitems, 0, sizeof(pitems));
        pcount = 0u; memset(&d, 0, sizeof(d));
        err = g.rops->list_pending(g.rec_handle, pitems, 4u, &pcount, &d);
        CHECK("INCOMPLETE: pending ledger retains the item as UNKNOWN/not completed",
              err == LV_OK && pcount >= 1u &&
              pitems[0].op.sequence == 7u &&
              pitems[0].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN &&
              pitems[0].action != (uint32_t)LV_RECOVERY_ACTION_CONFIRMED &&
              pitems[0].action != (uint32_t)LV_RECOVERY_ACTION_NOT_PERFORMED);
        gate_step_publish(&g, tid, &s);
        s.flags = 0u;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
        CHECK("INCOMPLETE: publish without ALLOW_BLOCKED_AFFECTED refused (rebuild.recovery_incomplete)",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_incomplete"));
        gate_get_rec(&g, &rec);
        CHECK("INCOMPLETE: refused publish leaves old generation only, unreleased",
              rec.published == 1u && rec.control.generation == g.g1 &&
              rec.old_isolated == 1u && rec.old_released == 0u);
        s.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
        CHECK("INCOMPLETE: ALLOW_BLOCKED_AFFECTED publishes new generation with blocked observation",
              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED) != 0u &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_KERNEL_BINDINGS_UNCHANGED) != 0u);
        if (err != LV_OK) {
            printf("  publish err=%u detail=%s\n", (unsigned)err,
                   d.detail != NULL ? d.detail : "(null)");
        }
        CHECK("INCOMPLETE: txn pending/residual retain unresolved work (pending counted once)",
              txn.pending_items == rep.pending && txn.pending_items >= 1u &&
              txn.residual_items == rep.residual + rep.pending && txn.residual_items >= 1u);
        gate_get_rec(&g, &rec);
        CHECK("INCOMPLETE: new gen published, BLOCKED_AFFECTED flag, old isolated not released",
              rec.published == 1u && rec.control.generation == g.g2 &&
              rec.previous_generation == g.g1 && rec.old_isolated == 1u &&
              rec.old_released == 0u &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_BLOCKED_AFFECTED) != 0u &&
              rec.kernel_bindings_changed == 0u);
        memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr);
        err = gate_cmd(&g, g.g1, 11u, &g.oldh, 210u, &cr);
        CHECK("INCOMPLETE: old generation command rejected after publish",
              err == LV_OK && cr.accepted == 0u &&
              (cr.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u);
        memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr);
        err = gate_cmd(&g, g.g2, 22u, &g.newh, 211u, &cr);
        CHECK("INCOMPLETE: new generation command accepted after publish",
              err == LV_OK && cr.accepted == 1u);
        pcount = 0u; memset(pitems, 0, sizeof(pitems)); memset(&d, 0, sizeof(d));
        err = g.rops->list_pending(g.rec_handle, pitems, 4u, &pcount, &d);
        CHECK("INCOMPLETE: pending still retained after publish (blocked != success)",
              err == LV_OK && pcount >= 1u &&
              pitems[0].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN);
        CHECK("INCOMPLETE: publish did not invoke a probe/replay", pctx.calls == 1);
        gate_step_finish(&g, tid, &s);
        s.evidence.len = 0u;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_finish(g.ctl, &s, &txn, &d);
        CHECK("finish: without evidence refused (rebuild.release_blocked), old not released",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.release_blocked"));
        gate_get_rec(&g, &rec);
        CHECK("finish: old_released stays 0 after refused finish",
              rec.old_released == 0u &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED) == 0u);
        gate_step_finish(&g, tid, &s);
        s.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_finish(g.ctl, &s, &txn, &d);
        CHECK("finish: unknown flag rejected as args",
              err == LV_E_INTERNAL &&
              diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL, "rebuild.args"));
        gate_step_finish(&g, tid, &s);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_finish(g.ctl, &s, &txn, &d);
        CHECK("finish: with independent-service/responsibility evidence releases old reference",
              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_RELEASED) != 0u);
        gate_get_rec(&g, &rec);
        CHECK("finish: record old_released=1, new generation remains the only published one",
              rec.published == 1u && rec.control.generation == g.g2 &&
              rec.old_released == 1u &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED) != 0u &&
              rec.kernel_bindings_changed == 0u);
        pcount = 0u; memset(pitems, 0, sizeof(pitems)); memset(&d, 0, sizeof(d));
        err = g.rops->list_pending(g.rec_handle, pitems, 4u, &pcount, &d);
        CHECK("finish: pending retained after release (never completed by publish/finish)",
              err == LV_OK && pcount >= 1u && pctx.calls == 1);
        memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr);
        err = gate_cmd(&g, g.g1, 11u, &g.oldh, 212u, &cr);
        CHECK("finish: old generation command still rejected",
              err == LV_OK && cr.accepted == 0u &&
              (cr.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u);
        memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr);
        err = gate_cmd(&g, g.g2, 22u, &g.newh, 213u, &cr);
        CHECK("finish: new generation command still accepted",
              err == LV_OK && cr.accepted == 1u);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_abort(g.ctl, &s, &txn, &d);
        CHECK("finish: abort after publish refused (rebuild.phase)",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.phase"));
    }
    gate_down(&g);
}

/* ------------------------------------------------- BLOCKED: UNVERIFIABLE */
static void t_blocked_unverifiable(void)
{
    static gate_case g;
    lv_recovery_anchor anchor;
    lv_recovery_request rq;
    lv_recovery_report rep;
    lv_control_step s;
    lv_control_txn txn;
    lv_control_record rec;
    lv_diag d;
    lv_err err;
    memset(&anchor, 0, sizeof(anchor));
    memset(&rq, 0, sizeof(rq));
    memset(&rep, 0, sizeof(rep));
    if (!gate_setup(&g, "unverifiable", 1, 0, 1, 1, NULL)) {
        printf("setup unverifiable failed\n");
        g_fail++;
        return;
    }
    err = gate_begin(&g, &g.base, &txn, &d);
    CHECK("BLOCKED/UNVERIFIABLE: begin fences old generation",
          err == LV_OK && txn.txn_id != 0u);
    if (err != LV_OK) { gate_down(&g); return; }
    {
        uint64_t tid = txn.txn_id;
        gate_step_classify(&g, tid, &s);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_classify(g.ctl, &s, &txn, &d);
        CHECK("BLOCKED/UNVERIFIABLE: classify counts UNVERIFIABLE=1 with no exclusive right",
              err == LV_OK && txn.unverifiable_instances == 1u && txn.alive_instances == 0u);
        gate_step_recover(&g, tid, &s);
        m6brec_request_init(&rq, &g.e, &anchor, g.sgen, g.shash,
                            (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                            (uint32_t)LV_AT1_ATOMIC_REPLACE);
        s.anchor = &anchor;
        s.recovery_instances = &g.rinst;
        s.recovery_instance_count = 1u;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_recover(g.ctl, &s, &txn, &rep, &d);
        CHECK("BLOCKED/UNVERIFIABLE: recovery reports BLOCKED with blocked_instances=1",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_blocked") &&
              rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
              rep.blocked_instances == 1u && rep.unverifiable_instances == 1u);
        if (err != LV_E_NOT_READY) {
            printf("  recover err=%u detail=%s state=%u blocked=%u\n", (unsigned)err,
                   d.detail != NULL ? d.detail : "(null)", rep.state, rep.blocked_instances);
        }
        gate_step_publish(&g, tid, &s);
        s.flags = 0u;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
        CHECK("BLOCKED/UNVERIFIABLE: publish without ALLOW_BLOCKED_AFFECTED refused (rebuild.recovery_blocked)",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_blocked"));
        gate_get_rec(&g, &rec);
        CHECK("BLOCKED/UNVERIFIABLE: refused publish does not publish or release",
              rec.control.generation == g.g1 && rec.old_released == 0u);
        s.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
        CHECK("BLOCKED/UNVERIFIABLE: allowed publish marks the affected instance blocked",
              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED &&
              txn.blocked_instances == 1u &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED) != 0u &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_KERNEL_BINDINGS_UNCHANGED) != 0u);
        if (err != LV_OK) {
            printf("  publish err=%u detail=%s\n", (unsigned)err,
                   d.detail != NULL ? d.detail : "(null)");
        }
        gate_get_rec(&g, &rec);
        CHECK("BLOCKED/UNVERIFIABLE: record keeps blocked count/flag, old unreleased, kernel bindings 0",
              rec.published == 1u && rec.control.generation == g.g2 &&
              rec.blocked_instances == 1u && rec.unverifiable_instances == 1u &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_BLOCKED_AFFECTED) != 0u &&
              rec.old_released == 0u && rec.kernel_bindings_changed == 0u);
        gate_step_finish(&g, tid, &s);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_finish(g.ctl, &s, &txn, &d);
        CHECK("BLOCKED/UNVERIFIABLE: finish releases old after evidence",
              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_RELEASED) != 0u);
        gate_get_rec(&g, &rec);
        CHECK("BLOCKED/UNVERIFIABLE: old_released recorded; blocked flag retained",
              rec.old_released == 1u &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED) != 0u &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_BLOCKED_AFFECTED) != 0u);
    }
    gate_down(&g);
}

/* ------------------------------- BLOCKED: missing / expired AUTH binding */
static void t_blocked_auth_binding(const char *tag, int with_auth,
                                   int auth_expired, int expect_missing)
{
    static gate_case g;
    lv_recovery_anchor anchor;
    lv_recovery_request rq;
    lv_recovery_report rep;
    lv_control_step s;
    lv_control_txn txn;
    lv_control_record rec;
    lv_diag d;
    lv_err err;
    memset(&anchor, 0, sizeof(anchor));
    memset(&rq, 0, sizeof(rq));
    memset(&rep, 0, sizeof(rep));
    if (!gate_setup(&g, tag, with_auth, auth_expired, 1, 0, NULL)) {
        printf("setup %s failed\n", tag);
        g_fail++;
        return;
    }
    if (auth_expired != 0) {
        struct timespec ts;
        ts.tv_sec = 0;
        ts.tv_nsec = 550000000L;
        (void)nanosleep(&ts, NULL);
    }
    err = gate_begin(&g, &g.base, &txn, &d);
    CHECK("BLOCKED/AUTH: begin fences old generation",
          err == LV_OK && txn.txn_id != 0u);
    if (err != LV_OK) { gate_down(&g); return; }
    {
        uint64_t tid = txn.txn_id;
        gate_step_classify(&g, tid, &s);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_classify(g.ctl, &s, &txn, &d);
        CHECK("BLOCKED/AUTH: classify ALIVE=1", err == LV_OK && txn.alive_instances == 1u);
        gate_step_recover(&g, tid, &s);
        m6brec_request_init(&rq, &g.e, &anchor, g.sgen, g.shash,
                            (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                            (uint32_t)LV_AT1_ATOMIC_REPLACE);
        s.anchor = &anchor;
        s.recovery_instances = &g.rinst;
        s.recovery_instance_count = 1u;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_recover(g.ctl, &s, &txn, &rep, &d);
        CHECK("BLOCKED/AUTH: recovery fails closed (BLOCKED, never default allow)",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_blocked") &&
              rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
              rep.binding_auth_state != (uint32_t)LV_BINDING_STATE_ACTIVE);
        if (err != LV_E_NOT_READY) {
            printf("  recover err=%u detail=%s state=%u auth_state=%u\n", (unsigned)err,
                   d.detail != NULL ? d.detail : "(null)", rep.state,
                   rep.binding_auth_state);
        }
        gate_step_publish(&g, tid, &s);
        s.flags = 0u;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
        CHECK("BLOCKED/AUTH: publish without ALLOW_BLOCKED_AFFECTED refused (rebuild.recovery_blocked)",
              err == LV_E_NOT_READY &&
              diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.recovery_blocked"));
        s.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
        CHECK("BLOCKED/AUTH: allowed publish records binding_missing>=1 and BLOCKED_AFFECTED",
              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED &&
              txn.binding_missing >= 1u &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED) != 0u);
        if (err != LV_OK) {
            printf("  publish err=%u detail=%s\n", (unsigned)err,
                   d.detail != NULL ? d.detail : "(null)");
        }
        gate_get_rec(&g, &rec);
        CHECK("BLOCKED/AUTH: record marks affected work blocked, old unreleased, kernel bindings 0",
              rec.published == 1u && rec.control.generation == g.g2 &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_BLOCKED_AFFECTED) != 0u &&
              rec.old_released == 0u && rec.kernel_bindings_changed == 0u);
        gate_step_finish(&g, tid, &s);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = g.ops->rebuild_finish(g.ctl, &s, &txn, &d);
        CHECK("BLOCKED/AUTH: finish releases old reference only after evidence",
              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED &&
              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_RELEASED) != 0u);
        (void)expect_missing;
    }
    gate_down(&g);
}

/* --------------------------------------- rejection / phase ordering test */
static void t_reject_paths(void)
{
    static gate_case g;
    lv_recovery_anchor anchor;
    lv_recovery_request rq;
    lv_recovery_report rep;
    lv_control_step s;
    lv_control_step bad;
    lv_control_instance insts[2];
    lv_control_instance inst_alt;
    lv_control_txn txn;
    lv_control_record rec;
    lv_control_command_result cr;
    lv_diag d;
    lv_err err;
    uint64_t tid;
    memset(&anchor, 0, sizeof(anchor));
    memset(&rq, 0, sizeof(rq));
    memset(&rep, 0, sizeof(rep));
    if (!gate_setup(&g, "reject", 1, 0, 1, 0, NULL)) {
        printf("setup reject failed\n");
        g_fail++;
        return;
    }
    /* begin: no isolation proof */
    bad = g.base;
    bad.isolation_ref = NULL;
    memset(&bad.isolation_evidence, 0, sizeof(bad.isolation_evidence));
    err = gate_begin(&g, &bad, &txn, &d);
    CHECK("REJECT: begin without isolation proof -> rebuild.old_not_isolated",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.old_not_isolated"));
    /* begin: missing takeover-list ref */
    bad = g.base;
    bad.takeover_list_ref = NULL;
    err = gate_begin(&g, &bad, &txn, &d);
    CHECK("REJECT: begin without takeover list ref -> rebuild.registration_list_missing",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                  "rebuild.registration_list_missing"));
    /* begin: altered takeover digest */
    bad = g.base;
    bad.takeover_list_digest ^= UINT64_C(0x55);
    err = gate_begin(&g, &bad, &txn, &d);
    CHECK("REJECT: begin with altered takeover digest -> rebuild.registration_list_missing",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                  "rebuild.registration_list_missing"));
    /* begin: duplicate task in takeover list */
    insts[0] = g.inst;
    insts[1] = g.inst;
    bad = g.base;
    bad.instances = insts;
    bad.instance_count = 2u;
    err = gate_begin(&g, &bad, &txn, &d);
    CHECK("REJECT: duplicate task in takeover list -> rebuild.duplicate_task",
          err == LV_E_OUT_OF_SCOPE &&
          diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                  "rebuild.duplicate_task"));
    /* begin: same old/new holder */
    bad = g.base;
    bad.new_holder = g.oldh;
    err = gate_begin(&g, &bad, &txn, &d);
    CHECK("REJECT: begin with same old/new holder -> rebuild.old_alive",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.old_alive"));
    gate_get_rec(&g, &rec);
    CHECK("REJECT: refused begins leave old record not isolated/no txn",
          rec.control.generation == g.g1 && rec.old_isolated == 0u &&
          rec.old_released == 0u);
    /* valid begin */
    err = gate_begin(&g, &g.base, &txn, &d);
    CHECK("REJECT: valid begin fences old generation",
          err == LV_OK && txn.txn_id != 0u);
    if (err != LV_OK) { gate_down(&g); return; }
    tid = txn.txn_id;
    gate_step_recover(&g, tid, &s);
    m6brec_request_init(&rq, &g.e, &anchor, g.sgen, g.shash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    s.anchor = &anchor;
    s.recovery_instances = &g.rinst;
    s.recovery_instance_count = 1u;
    /* recover before classify */
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_recover(g.ctl, &s, &txn, &rep, &d);
    CHECK("REJECT: recover before classify -> rebuild.phase",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.phase"));
    /* publish before recover */
    bad = g.base; bad.txn_id = tid; govset(&bad, g.g2, 4u);
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_publish(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: publish before recover -> rebuild.phase",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.phase"));
    /* finish before publish */
    bad = g.base; bad.txn_id = tid; govset(&bad, g.g2, 5u);
    bad.evidence.data = (const uint8_t *)"independent"; bad.evidence.len = 11u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_finish(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: finish before publish -> rebuild.phase",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.phase"));
    /* classify: wrong list size */
    bad = g.base; bad.txn_id = tid; govset(&bad, g.g2, 2u);
    bad.evidence.data = (const uint8_t *)"classified"; bad.evidence.len = 10u;
    bad.instances = NULL; bad.instance_count = 0u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_classify(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: classify with incomplete takeover list -> rebuild.instance_mismatch",
          err == LV_E_OUT_OF_SCOPE &&
          diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                  "rebuild.instance_mismatch"));
    /* classify: missing evidence */
    bad = g.base; bad.txn_id = tid; govset(&bad, g.g2, 2u);
    bad.evidence.data = NULL; bad.evidence.len = 0u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_classify(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: classify without evidence -> rebuild.evidence",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.evidence"));
    /* classify: image commit mismatch */
    inst_alt = g.inst;
    inst_alt.image_commit = "fedcba9876543210fedcba9876543210fedcba98";
    bad = g.base; bad.txn_id = tid; govset(&bad, g.g2, 2u);
    bad.evidence.data = (const uint8_t *)"classified"; bad.evidence.len = 10u;
    bad.instances = &inst_alt; bad.instance_count = 1u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_classify(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: classify with changed image commit -> rebuild.artifact_mismatch",
          err == LV_E_TYPE_MISMATCH &&
          diag_is(&d, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                  "rebuild.artifact_mismatch"));
    /* classify: ALIVE without process identity/endpoint */
    inst_alt = g.inst;
    memset(&inst_alt.process, 0, sizeof(inst_alt.process));
    inst_alt.endpoint_id = 0u;
    bad = g.base; bad.txn_id = tid; govset(&bad, g.g2, 2u);
    bad.evidence.data = (const uint8_t *)"classified"; bad.evidence.len = 10u;
    bad.instances = &inst_alt; bad.instance_count = 1u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_classify(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: classify ALIVE without process/endpoint -> rebuild.evidence",
          err == LV_E_TYPE_MISMATCH &&
          diag_is(&d, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                  "rebuild.evidence"));
    /* classify valid */
    gate_step_classify(&g, tid, &s);
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_classify(g.ctl, &s, &txn, &d);
    CHECK("REJECT: valid classify succeeds ALIVE=1",
          err == LV_OK && txn.alive_instances == 1u &&
          txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_CLASSIFIED);
    /* recover with flags != 0 */
    gate_step_recover(&g, tid, &s);
    s.anchor = &anchor;
    s.recovery_instances = &g.rinst;
    s.recovery_instance_count = 1u;
    s.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_recover(g.ctl, &s, &txn, &rep, &d);
    CHECK("REJECT: recover with ALLOW flag rejected as args",
          err == LV_E_INTERNAL &&
          diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL, "rebuild.args"));
    /* valid recover -> COMPLETE */
    gate_step_recover(&g, tid, &s);
    s.anchor = &anchor;
    s.recovery_instances = &g.rinst;
    s.recovery_instance_count = 1u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_recover(g.ctl, &s, &txn, &rep, &d);
    CHECK("REJECT: valid recover reaches COMPLETE",
          err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
          txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED);
    /* publish: invalid holder/endpoint args, missing evidence, old holder */
    gate_step_publish(&g, tid, &s);
    bad = s;
    memset(&bad.new_holder, 0, sizeof(bad.new_holder));
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_publish(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: publish with invalid new holder -> args",
          err == LV_E_INTERNAL &&
          diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL, "rebuild.args"));
    bad = s; bad.new_endpoint_id = 0u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_publish(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: publish with zero new endpoint -> args",
          err == LV_E_INTERNAL &&
          diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL, "rebuild.args"));
    bad = s; bad.evidence.len = 0u; bad.evidence.data = NULL;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_publish(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: publish without evidence -> rebuild.evidence",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.evidence"));
    bad = s; bad.new_holder = g.oldh;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_publish(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: publish with new holder == old holder -> rebuild.old_alive",
          err == LV_E_NOT_READY &&
          diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, "rebuild.old_alive"));
    bad = s; bad.new_endpoint_id = 99u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_publish(g.ctl, &bad, &txn, &d);
    CHECK("REJECT: publish with mismatched endpoint -> control.endpoint_mismatch",
          err == LV_E_OUT_OF_SCOPE &&
          diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                  "control.endpoint_mismatch"));
    /* publish on COMPLETE with ALLOW flag is still a clean publish (not blocked) */
    s.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_publish(g.ctl, &s, &txn, &d);
    CHECK("REJECT: COMPLETE publish succeeds and is not marked blocked even with ALLOW flag",
          err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED &&
          (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED) == 0u);
    gate_get_rec(&g, &rec);
    CHECK("REJECT: published record has no BLOCKED_AFFECTED flag and old not released",
          rec.control.generation == g.g2 && rec.old_released == 0u &&
          (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_BLOCKED_AFFECTED) == 0u &&
          rec.kernel_bindings_changed == 0u);
    memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr);
    err = gate_cmd(&g, g.g1, 11u, &g.oldh, 220u, &cr);
    CHECK("REJECT: old command rejected after complete publish",
          err == LV_OK && cr.accepted == 0u &&
          (cr.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u);
    memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr);
    err = gate_cmd(&g, g.g2, 22u, &g.newh, 221u, &cr);
    CHECK("REJECT: new command accepted after complete publish",
          err == LV_OK && cr.accepted == 1u);
    /* finish after publish */
    s.flags = 0u;
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = g.ops->rebuild_finish(g.ctl, &s, &txn, &d);
    CHECK("REJECT: finish releases old reference after complete publish",
          err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED &&
          (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_RELEASED) != 0u);
    gate_get_rec(&g, &rec);
    CHECK("REJECT: old_released=1 recorded after finish",
          rec.old_released == 1u &&
          (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED) != 0u);
    gate_down(&g);
}

int main(void)
{
    t_isolated_gate();
    t_incomplete_pending();
    t_blocked_unverifiable();
    t_blocked_auth_binding("noauth", 0, 0, 1);
    t_blocked_auth_binding("expiredauth", 1, 1, 1);
    t_reject_paths();
    printf("[m6c_rebuild_gate] passed=%d failed=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
