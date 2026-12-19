/* M6c meta-process rebuild end-to-end test (implementation-side): real
 * kplug.control + real recovery.h service + real store/git. A new control
 * generation fences the old one, classifies the takeover list, runs recovery
 * with the pinned anchor (COMPLETE), publishes the unique new generation and
 * releases the old only after the new one serves. Old-generation commands
 * are rejected; surviving instances are not restarted or re-granted. */
#include "unit/m6b_recovery_test_util.h"
#include "internal/process/control_internal.h"
#include "internal/process/process_internal.h"

#include <lvmps/kernel/host.h>
#include <stdio.h>
#include <string.h>

const lv_recovery_ops *lvmps_recovery_ops_v1(void);
const lv_store_ops *lvmps_store_ops_v1(void);

static int g_fail;
#define CHECK(name, cond) do { if (cond) { printf("PASS %s\n", (name)); } else { printf("FAIL %s\n", (name)); g_fail++; } } while (0)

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
    s->gov.op.boot_generation = s->execution_generation != 0u ? lvmps_boot_generation() : lvmps_boot_generation();
    s->gov.op.sequence = seq;
    s->gov.actor.realm = M6BREC_REALM;
    s->gov.actor.instance = 0x900u;
    s->gov.actor.generation = 1u;
    s->gov.auth_version = 1u;
    s->gov.control_gen = cg;
}

int main(void)
{
    m6brec_env e;
    static uint8_t arenamem[131072] __attribute__((aligned(64)));
    lv_arena *arena = NULL;
    lv_control_config ccfg;
    lv_control *ctl = NULL;
    const lv_control_ops *ops = lvmps_control_ops_v1();
    lv_diag d;
    lv_err err;
    lv_recovery_instance rinst;
    lv_recovery_anchor anchor;
    lv_recovery_request rq;
    lv_recovery_report report;
    lv_control_instance inst;
    lv_control_step s;
    lv_control_txn txn;
    lv_control_record rec;
    lv_control_command cmd;
    lv_control_command_result cres;
    lv_control_stats stats;
    lv_process_identity oldh, newh;
    uint64_t sgen = 0u, shash = 0u, dig = 0u, g1 = 0u, g2 = 0u;
    uint64_t boot = lvmps_boot_generation();
    uint64_t tid;

    memset(&e, 0, sizeof(e));
    memset(&d, 0, sizeof(d));
    if (!m6brec_start(&e, "m6c-rb", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) ||
        !m6brec_publish_snapshot(&e, &sgen, &shash) ||
        !m6brec_put_default_bindings(&e)) {
        printf("setup failed\n");
        m6brec_stop(&e);
        return 1;
    }
    memset(&rinst, 0, sizeof(rinst));
    rinst.struct_size = (uint32_t)sizeof(rinst);
    rinst.cell = (lv_cell_id){M6BREC_REALM, 0x201u, 1u};
    rinst.instance_generation = 1u;
    rinst.state = (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
    rinst.image_commit = "0123456789abcdef0123456789abcdef01234567";
    rinst.image_ref = 1u;
    rinst.registration_name = "inst.alive";
    if (!m6brec_publish_registration(&e, &rinst, rinst.image_commit, NULL, 0u) ||
        m6brec_open_rec(&e) != LV_OK) {
        printf("registration/recovery open failed\n");
        m6brec_stop(&e);
        return 1;
    }
    CHECK("arena", lvmps_arena_create(arenamem, sizeof(arenamem), &arena) == LV_OK);
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.struct_size = (uint32_t)sizeof(ccfg);
    ccfg.arena = arena;
    ccfg.realm = M6BREC_REALM;
    ccfg.boot_generation = boot;
    ccfg.store = e.sops;
    ccfg.store_handle = e.store;
    ccfg.recovery = lvmps_recovery_ops_v1();
    ccfg.recovery_handle = e.rec;
    ccfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ccfg.max_instances = 16u;
    ccfg.max_txns = 4u;
    ccfg.clock = tclock;
    ccfg.clock_ctx = NULL;
    err = ops->open(NULL, &ccfg, &ctl, &d);
    CHECK("control open with real recovery handle", err == LV_OK && ctl != NULL);
    if (ctl == NULL) { printf("[m6c_rebuild] failed=%d\n", g_fail); m6brec_stop(&e); return 1; }
    CHECK("allocate gen1 (bootstrap published)",
          ops->allocate_generation(ctl, &g1, &d) == LV_OK && g1 == 1u);
    CHECK("allocate gen2", ops->allocate_generation(ctl, &g2, &d) == LV_OK && g2 == 2u);

    memset(&inst, 0, sizeof(inst));
    inst.struct_size = (uint32_t)sizeof(inst);
    inst.cell = rinst.cell;
    inst.instance_generation = 1u;
    inst.execution_generation = 1u;
    inst.image_ref = 1u;
    inst.image_commit = rinst.image_commit;
    inst.process = mkid((uint32_t)LV_PROCESS_ROLE_WORKER, 0x55u, 2001, 7001u, 0u, boot);
    inst.endpoint_id = 71u;
    inst.control.realm = M6BREC_REALM;
    inst.control.boot_generation = boot;
    inst.control.generation = 1u;
    inst.liveness = (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
    CHECK("takeover digest",
          lvmps_control_takeover_digest(&inst, 1u, &dig) == LV_OK && dig != 0u);

    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.domain = e.domain;
    s.execution_generation = 1u;
    s.old_control_generation = 1u;
    s.new_control_generation = 2u;
    s.old_image_commit = rinst.image_commit;
    s.new_image_commit = rinst.image_commit;
    s.takeover_list_ref = "persistent-registration-list";
    s.takeover_list_digest = dig;
    s.old_endpoint_id = 11u;
    s.new_endpoint_id = 22u;
    s.old_holder = mkid((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1001, 5100u, 1u, boot);
    s.new_holder = mkid((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1002, 5200u, 2u, boot);
    s.instances = &inst;
    s.instance_count = 1u;
    s.isolation_ref = "fence:old-control-pid-killed-and-reaped";
    s.isolation_evidence.data = (const uint8_t *)"sigkill+waitpid";
    s.isolation_evidence.len = 16u;
    s.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    s.evidence.data = (const uint8_t *)"confirm";
    s.evidence.len = 7u;
    govset(&s, 1u, 1u);
    memset(&txn, 0, sizeof(txn));
    txn.struct_size = (uint32_t)sizeof(txn);
    err = ops->rebuild_begin(ctl, &s, &txn, &d);
    CHECK("rebuild_begin fences old generation", err == LV_OK && txn.txn_id != 0u &&
          txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FENCED);
    if (err != LV_OK) { printf("begin detail=%s\n", d.detail != NULL ? d.detail : ""); }
    tid = txn.txn_id;

    s.txn_id = tid;
    govset(&s, 2u, 2u);
    s.evidence.data = (const uint8_t *)"classified-from-registration+live-facts";
    s.evidence.len = 44u;
    memset(&txn, 0, sizeof(txn));
    txn.struct_size = (uint32_t)sizeof(txn);
    err = ops->rebuild_classify(ctl, &s, &txn, &d);
    CHECK("rebuild_classify: ALIVE instance kept (no restart/regrant)",
          err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_CLASSIFIED &&
          txn.alive_instances == 1u && txn.lost_instances == 0u &&
          txn.unverifiable_instances == 0u);
    if (err != LV_OK) { printf("classify detail=%s\n", d.detail != NULL ? d.detail : ""); }

    memset(&rq, 0, sizeof(rq));
    memset(&anchor, 0, sizeof(anchor));
    m6brec_request_init(&rq, &e, &anchor, sgen, shash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    memset(&report, 0, sizeof(report));
    report.struct_size = (uint32_t)sizeof(report);
    memset(&txn, 0, sizeof(txn));
    txn.struct_size = (uint32_t)sizeof(txn);
    s.anchor = &anchor;
    s.recovery_instances = &rinst;
    s.recovery_instance_count = 1u;
    s.pending = NULL;
    s.pending_count = 0u;
    s.probes = NULL;
    s.probe_count = 0u;
    s.evidence.data = (const uint8_t *)"recovery:anchor+bindings+registration";
    s.evidence.len = 40u;
    err = ops->rebuild_recover(ctl, &s, &txn, &report, &d);
    CHECK("rebuild_recover runs real recovery to COMPLETE",
          err == LV_OK && report.state == (uint32_t)LV_RECOVERY_COMPLETE &&
          txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED &&
          report.alive_instances == 1u && report.blocked_instances == 0u);
    if (err != LV_OK) { printf("recover err=%u detail=%s state=%u\n", err, d.detail != NULL ? d.detail : "", report.state); }
    CHECK("recovery report: no task authorization resurrected / granted",
          (report.flags & (uint32_t)LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0u);

    s.flags = 0u;
    s.evidence.data = (const uint8_t *)"publish:recovery-complete";
    s.evidence.len = 26u;
    memset(&txn, 0, sizeof(txn));
    txn.struct_size = (uint32_t)sizeof(txn);
    err = ops->rebuild_publish(ctl, &s, &txn, &d);
    CHECK("rebuild_publish publishes unique new generation",
          err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED &&
          txn.pending_items == 0u);
    if (err != LV_OK) { printf("publish err=%u detail=%s\n", err, d.detail != NULL ? d.detail : ""); }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    (void)ops->get_control(ctl, &rec, &d);
    CHECK("control record: gen2 published, gen1 fenced, survival counted",
          rec.published == 1u && rec.control.generation == 2u &&
          rec.previous_generation == 1u && rec.old_isolated == 1u &&
          rec.old_released == 0u && rec.alive_instances == 1u &&
          rec.kernel_bindings_changed == 0u && rec.holder.pid == 1002 &&
          rec.endpoint_id == 22u);
    oldh = mkid((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1001, 5100u, 1u, boot);
    newh = mkid((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1002, 5200u, 2u, boot);
    memset(&cmd, 0, sizeof(cmd));
    cmd.struct_size = (uint32_t)sizeof(cmd);
    cmd.control.realm = M6BREC_REALM;
    cmd.control.boot_generation = boot;
    cmd.control.generation = 1u;
    cmd.endpoint_id = 11u;
    cmd.sender = oldh;
    cmd.op.issuance_domain = 9u;
    cmd.op.boot_generation = boot;
    cmd.op.sequence = 1u;
    cmd.target = rinst.cell;
    cmd.target_generation = 1u;
    cmd.deadline.ns = ~0ull;
    cmd.deadline.boot_generation = boot;
    memset(&cres, 0, sizeof(cres));
    cres.struct_size = (uint32_t)sizeof(cres);
    err = ops->authorize_command(ctl, &cmd, &cres, &d);
    CHECK("old generation control command rejected after rebuild publish",
          err == LV_OK && cres.accepted == 0u &&
          (cres.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u &&
          cres.detail != NULL && strcmp(cres.detail, "control.old_generation") == 0);
    cmd.control.generation = 2u;
    cmd.endpoint_id = 22u;
    cmd.sender = newh;
    cmd.op.sequence = 2u;
    err = ops->authorize_command(ctl, &cmd, &cres, &d);
    CHECK("new generation control command accepted",
          err == LV_OK && cres.accepted == 1u);

    s.evidence.data = (const uint8_t *)"new-control-serves-independently";
    s.evidence.len = 32u;
    memset(&txn, 0, sizeof(txn));
    txn.struct_size = (uint32_t)sizeof(txn);
    err = ops->rebuild_finish(ctl, &s, &txn, &d);
    CHECK("rebuild_finish releases old only after new serves independently",
          err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED &&
          (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_RELEASED) != 0u &&
          (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_SURVIVORS_KEPT) != 0u &&
          (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_KERNEL_BINDINGS_UNCHANGED) != 0u);
    if (err != LV_OK) { printf("finish err=%u detail=%s\n", err, d.detail != NULL ? d.detail : ""); }
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    (void)ops->get_control(ctl, &rec, &d);
    CHECK("old_released recorded after finish",
          rec.old_released == 1u &&
          (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED) != 0u);
    memset(&stats, 0, sizeof(stats));
    (void)ops->stats(ctl, &stats, &d);
    CHECK("stats: one rebuild, survivor not regranted",
          stats.rebuilds == 1u && stats.regrant_survivors_rejected == 0u &&
          stats.published == 2u);

    CHECK("control close", ops->close(ctl, &d) == LV_OK);
    m6brec_stop(&e);
    printf("[m6c_rebuild] failed=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
