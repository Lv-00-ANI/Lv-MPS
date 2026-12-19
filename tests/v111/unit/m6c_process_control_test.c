/* M6c control service unit test (implementation-side): real store + real
 * kplug.control ops. Covers durable monotonic generation allocation, control
 * handover 6 steps and abort, rebuild fence/classify/abort fail-closed,
 * command admission old/new generation, remote faces, holder-bound proofs,
 * four-state outcomes (ACCEPTED -> EXECUTED / UNKNOWN), duplicate op
 * rejection, shared-memory grants/revocation and stats. */
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/fixed_point.h>
#include "internal/process/process_internal.h"
#include "internal/process/control_internal.h"

const lv_store_ops *lvmps_store_ops_v1(void);

static lv_err test_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail;
#define CHECK(name, cond) do { if (cond) { printf("PASS %s\n", (name)); } else { printf("FAIL %s\n", (name)); g_fail++; } } while (0)

#define C_REALM 7u
#define C_BOOT lvmps_boot_generation()

static uint64_t self_start_time(void)
{
    FILE *f = fopen("/proc/self/stat", "r");
    char buf[2048];
    size_t n;
    char *rp;
    char *p;
    int field;
    if (f == NULL) { return 0u; }
    n = fread(buf, 1u, sizeof(buf) - 1u, f);
    fclose(f);
    buf[n] = '\0';
    rp = strrchr(buf, ')');
    if (rp == NULL) { return 0u; }
    p = rp + 2;
    for (field = 3; field < 22; ++field) {
        p = strchr(p, ' ');
        if (p == NULL) { return 0u; }
        ++p;
    }
    return strtoull(p, NULL, 10);
}

static lv_process_identity mk_ident(uint32_t role, uint64_t dom, int64_t pid,
                                     uint64_t start, uint64_t ctrlgen)
{
    lv_process_identity id;
    memset(&id, 0, sizeof(id));
    id.struct_size = (uint32_t)sizeof(id);
    id.role = role;
    id.issuance_domain = dom;
    id.boot_generation = C_BOOT;
    id.pid = pid;
    id.start_time = start;
    id.control_generation = ctrlgen;
    return id;
}

static lv_mono_time future(uint64_t add_ns)
{
    lv_mono_time now;
    memset(&now, 0, sizeof(now));
    (void)lvmps_clock_mono(&now);
    now.ns += add_ns;
    return now;
}

static void set_gov(lv_control_step *s, uint64_t ctrlgen, uint64_t seq)
{
    memset(&s->gov, 0, sizeof(s->gov));
    s->gov.struct_size = (uint32_t)sizeof(s->gov);
    s->gov.op.issuance_domain = 5u;
    s->gov.op.boot_generation = C_BOOT;
    s->gov.op.sequence = seq;
    s->gov.actor.realm = C_REALM;
    s->gov.actor.instance = 0x900u;
    s->gov.actor.generation = 1u;
    s->gov.auth_version = 1u;
    s->gov.control_gen = ctrlgen;
}

static lv_control_step base_step(uint64_t txn_id, uint64_t oldgen, uint64_t newgen,
                                 const char *oldimg, const char *newimg,
                                 lv_control_instance *insts, uint32_t n,
                                 uint64_t digest, uint64_t seq)
{
    lv_control_step s;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.txn_id = txn_id;
    s.domain.realm = C_REALM;
    s.domain.instance = 0x100u;
    s.domain.generation = 1u;
    s.execution_generation = 1u;
    s.old_control_generation = oldgen;
    s.new_control_generation = newgen;
    s.old_image_commit = oldimg;
    s.new_image_commit = newimg;
    s.takeover_list_ref = "takeover-list-1";
    s.takeover_list_digest = digest;
    s.old_endpoint_id = 11u + oldgen;
    s.new_endpoint_id = 11u + newgen + 10u;
    s.old_holder = mk_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u,
                            (int64_t)(1000u + oldgen), 5000u + oldgen * 100u, oldgen);
    s.new_holder = mk_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u,
                            (int64_t)(1000u + newgen), 5000u + newgen * 100u, newgen);
    s.instances = insts;
    s.instance_count = n;
    s.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    s.evidence.data = (const uint8_t *)"confirm";
    s.evidence.len = 7u;
    set_gov(&s, oldgen, seq);
    return s;
}

static lv_control_command mk_cmd(uint64_t gen, uint64_t endpoint,
                                 lv_process_identity sender, uint64_t seq)
{
    lv_control_command c;
    memset(&c, 0, sizeof(c));
    c.struct_size = (uint32_t)sizeof(c);
    c.control.realm = C_REALM;
    c.control.boot_generation = C_BOOT;
    c.control.generation = gen;
    c.endpoint_id = endpoint;
    c.sender = sender;
    c.op.issuance_domain = 9u;
    c.op.boot_generation = C_BOOT;
    c.op.sequence = seq;
    c.target.realm = C_REALM;
    c.target.instance = 0x101u;
    c.target.generation = 1u;
    c.target_generation = 1u;
    c.auth_ref = 0u;
    c.deadline = future(5000000000ull);
    c.kind = 1u;
    return c;
}

int main(void)
{
    static uint8_t arenamem[262144] __attribute__((aligned(64)));
    lv_arena *arena = NULL;
    lv_store_open_config soc;
    lv_store *store = NULL;
    const lv_store_ops *sops = lvmps_store_ops_v1();
    const lv_control_ops *ops = lvmps_control_ops_v1();
    lv_control_config ccfg;
    lv_control *ctl = NULL;
    lv_diag d;
    lv_err err;
    char root[128];
    uint64_t g1 = 0u, g2 = 0u, g3 = 0u, g4 = 0u;
    lv_control_record rec;
    lv_control_instance insts[3];
    uint64_t dig = 0u;
    lv_control_step s;
    lv_control_txn txn;
    lv_control_command cmd;
    lv_control_command_result cres;
    lv_process_identity oldh, newh;

    CHECK("store ops available", sops != NULL && ops != NULL && ops->open != NULL);
    (void)snprintf(root, sizeof(root), "/var/tmp/lv-mps-m6c-ctl-%ld", (long)getpid());
    memset(&soc, 0, sizeof(soc));
    soc.struct_size = (uint32_t)sizeof(soc);
    soc.root_path = root;
    soc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&d, 0, sizeof(d));
    err = sops->open(&soc, &store, &d);
    CHECK("store open", err == LV_OK && store != NULL);
    CHECK("arena create", lvmps_arena_create(arenamem, sizeof(arenamem), &arena) == LV_OK);
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.struct_size = (uint32_t)sizeof(ccfg);
    ccfg.arena = arena;
    ccfg.realm = C_REALM;
    ccfg.boot_generation = C_BOOT;
    ccfg.store = sops;
    ccfg.store_handle = store;
    ccfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ccfg.max_instances = 64u;
    ccfg.max_txns = 8u;
    ccfg.clock = test_clock;
    ccfg.clock_ctx = NULL;
    err = ops->open(NULL, &ccfg, &ctl, &d);
    CHECK("control open", err == LV_OK && ctl != NULL);
    if (ctl == NULL) { printf("[m6c_control] failed=%d (open)\n", g_fail); return 1; }

    /* durable monotonic generation allocation + bootstrap publish */
    err = ops->allocate_generation(ctl, &g1, &d);
    CHECK("allocate gen1", err == LV_OK && g1 == 1u);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = ops->get_control(ctl, &rec, &d);
    CHECK("gen1 is the unique published generation",
          err == LV_OK && rec.published == 1u && rec.control.generation == 1u &&
          rec.kernel_bindings_changed == 0u);
    err = ops->allocate_generation(ctl, &g2, &d);
    CHECK("allocate gen2", err == LV_OK && g2 == 2u);
    (void)ops->get_control(ctl, &rec, &d);
    CHECK("gen2 not published before switch", rec.control.generation == 1u);

    /* takeover list: one ALIVE instance and one LOST instance */
    memset(insts, 0, sizeof(insts));
    insts[0].struct_size = (uint32_t)sizeof(insts[0]);
    insts[0].cell.realm = C_REALM;
    insts[0].cell.instance = 0x101u;
    insts[0].cell.generation = 1u;
    insts[0].instance_generation = 1u;
    insts[0].execution_generation = 1u;
    insts[0].image_ref = 1u;
    insts[0].image_commit = "img-1";
    insts[0].process = mk_ident((uint32_t)LV_PROCESS_ROLE_WORKER, 0x55u, 2001, 7001u, 0u);
    insts[0].endpoint_id = 71u;
    insts[0].control.realm = C_REALM;
    insts[0].control.boot_generation = C_BOOT;
    insts[0].control.generation = 1u;
    insts[0].liveness = (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
    insts[1].struct_size = (uint32_t)sizeof(insts[1]);
    insts[1].cell.realm = C_REALM;
    insts[1].cell.instance = 0x102u;
    insts[1].cell.generation = 1u;
    insts[1].instance_generation = 1u;
    insts[1].execution_generation = 1u;
    insts[1].image_ref = 2u;
    insts[1].image_commit = "img-1";
    insts[1].liveness = (uint32_t)LV_RECOVERY_INSTANCE_LOST;
    insts[2].struct_size = (uint32_t)sizeof(insts[2]);
    insts[2].cell.realm = C_REALM;
    insts[2].cell.instance = 0x103u;
    insts[2].cell.generation = 1u;
    insts[2].instance_generation = 1u;
    insts[2].execution_generation = 1u;
    insts[2].image_ref = 3u;
    insts[2].image_commit = "img-1";
    insts[2].liveness = (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE;
    CHECK("takeover digest computed",
          lvmps_control_takeover_digest(insts, 3u, &dig) == LV_OK && dig != 0u);

    /* ---- planned handover: prepare -> inner_stable -> transfer -> switch -> release */
    oldh = mk_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1001, 5100u, 1u);
    newh = mk_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1002, 5200u, 2u);
    s = base_step(0u, 1u, 2u, "img-1", "img-2", insts, 3u, dig, 1u);
    s.isolation_ref = NULL;
    memset(&txn, 0, sizeof(txn));
    txn.struct_size = (uint32_t)sizeof(txn);
    err = ops->handover_prepare(ctl, &s, &txn, &d);
    CHECK("handover prepare", err == LV_OK && txn.txn_id != 0u &&
          txn.kind == (uint32_t)LV_CONTROL_TXN_HANDOVER &&
          txn.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_PREPARED);
    {
        uint64_t tid = txn.txn_id;
        lv_control_txn t2;
        lv_control_step s2 = s;
        memset(&t2, 0, sizeof(t2));
        t2.struct_size = (uint32_t)sizeof(t2);
        s2.txn_id = tid;
        s2.evidence.data = NULL;
        s2.evidence.len = 0u;
        err = ops->handover_inner_stable(ctl, &s2, &t2, &d);
        CHECK("inner_stable requires confirmation evidence",
              err == LV_E_NOT_READY && d.detail != NULL &&
              strcmp(d.detail, "control.handover_unconfirmed") == 0);
        s2.evidence.data = (const uint8_t *)"stable";
        s2.evidence.len = 6u;
        err = ops->handover_inner_stable(ctl, &s2, &t2, &d);
        CHECK("inner_stable", err == LV_OK &&
              t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_INNER_STABLE);
        s2 = s;
        s2.txn_id = tid;
        s2.evidence.data = NULL;
        s2.evidence.len = 0u;
        err = ops->handover_transfer(ctl, &s2, &t2, &d);
        CHECK("transfer unconfirmed keeps old state",
              err == LV_E_NOT_READY && d.detail != NULL &&
              strcmp(d.detail, "control.handover_unconfirmed") == 0);
        (void)ops->get_txn(ctl, tid, &t2, &d);
        CHECK("phase unchanged after unconfirmed transfer",
              t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_INNER_STABLE);
        s2.evidence.data = (const uint8_t *)"receipt";
        s2.evidence.len = 7u;
        err = ops->handover_transfer(ctl, &s2, &t2, &d);
        CHECK("transfer", err == LV_OK &&
              t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_TRANSFERRED);
        s2 = s;
        s2.txn_id = tid;
        err = ops->handover_switch(ctl, &s2, &t2, &d);
        CHECK("switch publishes gen2", err == LV_OK &&
              t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_SWITCHED);
        (void)ops->get_control(ctl, &rec, &d);
        CHECK("record after switch",
              rec.published == 1u && rec.control.generation == 2u &&
              rec.previous_generation == 1u && rec.endpoint_id == s2.new_endpoint_id &&
              rec.holder.pid == 1002 && rec.old_isolated == 1u && rec.old_released == 0u);
        /* old generation commands are rejected, new generation accepted */
        cmd = mk_cmd(1u, s.old_endpoint_id, oldh, 100u);
        cres.struct_size = (uint32_t)sizeof(cres);
        err = ops->authorize_command(ctl, &cmd, &cres, &d);
        CHECK("old generation command rejected after switch",
              err == LV_OK && cres.accepted == 0u &&
              (cres.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u &&
              cres.status == LV_E_OUT_OF_SCOPE && cres.reason == LV_REASON_OUT_OF_SCOPE &&
              cres.detail != NULL && strcmp(cres.detail, "control.old_generation") == 0);
        cmd = mk_cmd(2u, s.new_endpoint_id, newh, 101u);
        err = ops->authorize_command(ctl, &cmd, &cres, &d);
        CHECK("new generation command accepted",
              err == LV_OK && cres.accepted == 1u &&
              (cres.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_ACCEPTED) != 0u);
        cmd = mk_cmd(2u, s.new_endpoint_id + 1u, newh, 102u);
        err = ops->authorize_command(ctl, &cmd, &cres, &d);
        CHECK("endpoint mismatch rejected",
              err == LV_OK && cres.accepted == 0u && cres.detail != NULL &&
              strcmp(cres.detail, "control.endpoint_mismatch") == 0);
        cmd = mk_cmd(2u, s.new_endpoint_id, oldh, 103u);
        err = ops->authorize_command(ctl, &cmd, &cres, &d);
        CHECK("wrong holder identity rejected",
              err == LV_OK && cres.accepted == 0u && cres.detail != NULL &&
              strcmp(cres.detail, "control.identity_mismatch") == 0);
        s2 = s;
        s2.txn_id = tid;
        s2.evidence.data = (const uint8_t *)"serves-independently";
        s2.evidence.len = 21u;
        err = ops->handover_release(ctl, &s2, &t2, &d);
        CHECK("release", err == LV_OK &&
              t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_RELEASED);
        (void)ops->get_control(ctl, &rec, &d);
        CHECK("old released recorded", rec.old_released == 1u &&
              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED) != 0u);
    }

    /* ---- second handover: old is gen2; abort before switch keeps gen2 current */
    err = ops->allocate_generation(ctl, &g3, &d);
    CHECK("allocate gen3", err == LV_OK && g3 == 3u);
    {
        lv_control_step h2 = base_step(0u, 2u, 3u, "img-2", "img-3", insts, 3u, dig, 2u);
        h2.old_holder = newh;
        h2.old_endpoint_id = 11u + 2u + 10u;
        err = ops->handover_prepare(ctl, &h2, &txn, &d);
        CHECK("handover prepare gen2->gen3", err == LV_OK && txn.txn_id != 0u);
        {
            uint64_t tid2 = txn.txn_id;
            lv_control_txn t3;
            memset(&t3, 0, sizeof(t3));
            t3.struct_size = (uint32_t)sizeof(t3);
            h2.txn_id = tid2;
            h2.evidence.data = (const uint8_t *)"abort-candidate";
            h2.evidence.len = 15u;
            err = ops->handover_abort(ctl, &h2, &t3, &d);
            CHECK("handover abort before switch", err == LV_OK &&
                  t3.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_ABORTED);
            (void)ops->get_control(ctl, &rec, &d);
            cmd = mk_cmd(2u, 23u, newh, 104u);
            err = ops->authorize_command(ctl, &cmd, &cres, &d);
            CHECK("abort keeps old generation current",
                  rec.control.generation == 2u && err == LV_OK && cres.accepted == 1u);
        }
    }

    /* ---- rebuild: fence old generation, classify, abort is fail-closed */
    err = ops->allocate_generation(ctl, &g4, &d);
    CHECK("allocate gen4", err == LV_OK && g4 == 4u);
    {
        lv_control_step rb = base_step(0u, 2u, 4u, "img-2", "img-4", insts, 3u, dig, 3u);
        lv_control_txn rt;
        rb.old_holder = newh;
        rb.old_endpoint_id = 23u;
        rb.new_holder = mk_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1004, 5400u, 4u);
        rb.isolation_ref = NULL;
        memset(&rt, 0, sizeof(rt));
        rt.struct_size = (uint32_t)sizeof(rt);
        err = ops->rebuild_begin(ctl, &rb, &rt, &d);
        CHECK("rebuild_begin without isolation proof refused",
              err == LV_E_NOT_READY && d.detail != NULL &&
              strcmp(d.detail, "rebuild.old_not_isolated") == 0);
        rb.isolation_ref = "fence:old-control-pid-dead";
        rb.isolation_evidence.data = (const uint8_t *)"sigkill+reap";
        rb.isolation_evidence.len = 11u;
        err = ops->rebuild_begin(ctl, &rb, &rt, &d);
        CHECK("rebuild_begin fences old generation",
              err == LV_OK && rt.txn_id != 0u &&
              rt.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FENCED &&
              (rt.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_ISOLATED) != 0u);
        {
            uint64_t rtid = rt.txn_id;
            lv_control_step cs = rb;
            cmd = mk_cmd(2u, 23u, newh, 105u);
            err = ops->authorize_command(ctl, &cmd, &cres, &d);
            CHECK("fenced old generation command rejected",
                  err == LV_OK && cres.accepted == 0u &&
                  (cres.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u);
            cmd = mk_cmd(4u, 25u, rt.new_holder, 106u);
            err = ops->authorize_command(ctl, &cmd, &cres, &d);
            CHECK("unpublished new generation rejected",
                  err == LV_OK && cres.accepted == 0u && cres.detail != NULL &&
                  strcmp(cres.detail, "control.not_published") == 0);
            cs.txn_id = rtid;
            cs.instances = insts;
            cs.instance_count = 3u;
            cs.evidence.data = (const uint8_t *)"classified";
            cs.evidence.len = 10u;
            set_gov(&cs, 4u, 4u);
            err = ops->rebuild_classify(ctl, &cs, &rt, &d);
            CHECK("rebuild_classify counts ALIVE/LOST/UNVERIFIABLE",
                  err == LV_OK &&
                  rt.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_CLASSIFIED &&
                  rt.alive_instances == 1u && rt.lost_instances == 1u &&
                  rt.unverifiable_instances == 1u);
            memset(&rt, 0, sizeof(rt));
            rt.struct_size = (uint32_t)sizeof(rt);
            err = ops->rebuild_recover(ctl, &cs, &rt, NULL, &d);
            CHECK("rebuild_recover without recovery service refuses",
                  err == LV_E_NOT_READY && d.detail != NULL &&
                  strcmp(d.detail, "control.not_ready") == 0);
            {
                lv_control_step pub = cs;
                pub.txn_id = rtid;
                pub.new_holder = rb.new_holder;
                pub.new_endpoint_id = 25u;
                err = ops->rebuild_publish(ctl, &pub, &rt, &d);
                CHECK("rebuild_publish requires recovery phase",
                      err == LV_E_NOT_READY && d.detail != NULL &&
                      strcmp(d.detail, "rebuild.phase") == 0);
                {
                    lv_control_step ab = cs;
                    ab.txn_id = rtid;
                    err = ops->rebuild_abort(ctl, &ab, &rt, &d);
                    CHECK("rebuild_abort pre-publish", err == LV_OK &&
                          rt.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_ABORTED);
                    cmd = mk_cmd(2u, 23u, newh, 107u);
                    err = ops->authorize_command(ctl, &cmd, &cres, &d);
                    CHECK("aborted rebuild leaves old fenced (no resurrection)",
                          err == LV_OK && cres.accepted == 0u &&
                          (cres.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u);
                }
            }
        }
    }

    /* ---- remote face, holder-bound proof, four-state outcomes, shared memory */
    {
        lv_xproc_config lc, cc;
        lv_xproc_channel *listener = NULL, *client = NULL, *server = NULL;
        lv_process_identity ida = mk_ident((uint32_t)LV_PROCESS_ROLE_STAGE0, 0x51u, (int64_t)getpid(), self_start_time(), 0u);
        lv_process_identity idb = mk_ident((uint32_t)LV_PROCESS_ROLE_WORKER, 0xD1u, (int64_t)getpid(), self_start_time(), 0u);
        lv_process_identity peer;
        char path[128];
        lv_remote_face_spec fs;
        lv_remote_face_record fr;
        uint32_t kinds[2] = { 3u, 4u };
        lv_min_auth_proof preq, proof;
        lv_min_auth_proof_result pres;
        lv_channel_frame vf;
        lv_mono_time now;
        uint64_t proof_id;
        lv_remote_call call;
        lv_remote_result rr;
        lv_remote_accept acc;
        lv_remote_call rcall;
        lv_process_identity rsend;
        lv_op_id op1;

        (void)snprintf(path, sizeof(path), "/var/tmp/lv-mps-m6c-ctl-%ld.sock", (long)getpid());
        (void)unlink(path);
        memset(&lc, 0, sizeof(lc));
        lc.struct_size = (uint32_t)sizeof(lc);
        lc.socket_path = path;
        lc.local = ida;
        lc.max_payload = 4096u;
        lc.max_frames = 8u;
        lc.backlog = 8u;
        CHECK("xproc listen", lvmps_xproc_listen(&lc, &listener, &d) == LV_OK);
        memset(&cc, 0, sizeof(cc));
        cc.struct_size = (uint32_t)sizeof(cc);
        cc.socket_path = path;
        cc.local = idb;
        cc.max_payload = 4096u;
        cc.max_frames = 8u;
        cc.backlog = 1u;
        CHECK("xproc connect", lvmps_xproc_connect(&cc, &client, &d) == LV_OK);
        CHECK("xproc accept", lvmps_xproc_accept(listener, &server, &peer, &d) == LV_OK);

        memset(&fs, 0, sizeof(fs));
        fs.struct_size = (uint32_t)sizeof(fs);
        fs.face_id = 900u;
        fs.realm = C_REALM;
        fs.target.realm = C_REALM;
        fs.target.instance = 0x101u;
        fs.target.generation = 1u;
        fs.target_generation = 1u;
        fs.protocol_content_hash = 42u;
        fs.op_kinds = kinds;
        fs.op_count = 2u;
        fs.max_payload = 256u;
        fs.default_deadline_ns = 1000000000ull;
        fs.path_class = LVMPS_REMOTE_PATH_CLASS_SLOW;
        memset(&fr, 0, sizeof(fr));
        fr.struct_size = (uint32_t)sizeof(fr);
        err = ops->register_face(ctl, &fs, &fr, &d);
        CHECK("register remote face (slow, proof required)",
              err == LV_OK && fr.registered == 1u &&
              (fr.flags & (uint32_t)LV_FACE_FLAG_REQUIRE_PROOF) != 0u &&
              fr.path_class == (uint32_t)LVMPS_REMOTE_PATH_CLASS_SLOW);
        CHECK("resolve face", ops->resolve_face(ctl, 900u, &fr, &d) == LV_OK &&
              fr.target.instance == 0x101u);
        err = ops->resolve_face(ctl, 901u, &fr, &d);
        CHECK("unknown face rejected", err == LV_E_STALE_HANDLE && d.detail != NULL &&
              strcmp(d.detail, "face.unknown") == 0);

        memset(&now, 0, sizeof(now));
        (void)lvmps_clock_mono(&now);
        op1.issuance_domain = 8u;
        op1.boot_generation = C_BOOT;
        op1.sequence = 100u;
        memset(&preq, 0, sizeof(preq));
        preq.struct_size = (uint32_t)sizeof(preq);
        preq.flags = (uint32_t)(LV_MIN_PROOF_FLAG_BOUND_DEADLINE | LV_MIN_PROOF_FLAG_SINGLE_OP);
        preq.auth_ref = 55u;
        preq.issuer.realm = C_REALM; preq.issuer.instance = 0x900u; preq.issuer.generation = 1u;
        preq.subject.realm = C_REALM; preq.subject.instance = 0x901u; preq.subject.generation = 1u;
        preq.subject_process = idb;
        preq.target_instance.realm = C_REALM;
        preq.target_instance.instance = 0x101u;
        preq.target_instance.generation = 1u;
        preq.target_generation = 1u;
        preq.op = op1;
        preq.op_kind = 3u;
        preq.mode = (uint32_t)LV_MODE_RESTRICTED;
        preq.control_generation = 0u;
        preq.policy_version = 1u;
        preq.binding_generation = 1u;
        preq.issued_at = now;
        preq.expires_at.ns = now.ns + 60000000000ull;
        preq.expires_at.boot_generation = C_BOOT;
        preq.evidence.data = (const uint8_t *)"auth-ref:55";
        preq.evidence.len = 11u;
        memset(&proof, 0, sizeof(proof));
        err = ops->issue_proof(ctl, &preq, &proof, &d);
        CHECK("issue minimal proof", err == LV_OK && proof.proof_id != 0u && proof.auth_ref == 55u);
        proof_id = proof.proof_id;

        memset(&vf, 0, sizeof(vf));
        vf.frame_version = LVMPS_CHANNEL_FRAME_VERSION;
        vf.codec_version = LVMPS_CODEC_VERSION;
        vf.op = op1;
        vf.target = preq.target_instance;
        vf.target_generation = 1u;
        vf.auth_ref = proof_id;
        vf.deadline.ns = now.ns + 30000000000ull;
        vf.deadline.boot_generation = C_BOOT;
        vf.sender_issuance_domain = idb.issuance_domain;
        vf.sender_boot_generation = C_BOOT;
        memset(&pres, 0, sizeof(pres));
        pres.struct_size = (uint32_t)sizeof(pres);
        err = ops->verify_proof(ctl, &proof, &vf, &idb, &pres, &d);
        CHECK("verify_proof valid, must revalidate gate",
              err == LV_OK && pres.valid == 1u && pres.replay == 0u &&
              pres.must_revalidate_gate == 1u &&
              (pres.flags & (uint32_t)LV_MIN_PROOF_RESULT_FLAG_REVALIDATE_GATE) != 0u &&
              (pres.flags & (uint32_t)LV_MIN_PROOF_RESULT_FLAG_VALID) != 0u);
        {
            lv_process_identity other = idb;
            other.pid += 1;
            err = ops->verify_proof(ctl, &proof, &vf, &other, &pres, &d);
            CHECK("proof is holder-bound (transferred proof rejected)",
                  err == LV_OK && pres.valid == 0u && pres.reason == LV_REASON_OWNER_MISMATCH &&
                  pres.detail != NULL && strcmp(pres.detail, "proof.process_mismatch") == 0);
        }
        {
            lv_channel_frame bad = vf;
            bad.target_generation = 99u;
            err = ops->verify_proof(ctl, &proof, &bad, &idb, &pres, &d);
            CHECK("proof target generation bound",
                  err == LV_OK && pres.valid == 0u && pres.detail != NULL &&
                  strcmp(pres.detail, "proof.generation_mismatch") == 0);
        }

        memset(&call, 0, sizeof(call));
        call.struct_size = (uint32_t)sizeof(call);
        call.op = op1;
        call.face_id = 900u;
        call.target = preq.target_instance;
        call.target_generation = 1u;
        call.op_kind = 3u;
        call.payload_kind = (uint32_t)LV_VALUE_BYTES;
        call.deadline.ns = now.ns + 30000000000ull;
        call.deadline.boot_generation = C_BOOT;
        call.auth_ref = proof_id;
        call.proof = &proof;
        call.payload.ptr = (const uint8_t *)"ping";
        call.payload.len = 4u;
        memset(&rr, 0, sizeof(rr));
        rr.struct_size = (uint32_t)sizeof(rr);
        err = ops->face_call(ctl, client, &call, &rr, &d);
        CHECK("face_call accepted by transport (not executed)",
              err == LV_OK && rr.state == (uint32_t)LV_DELIVERY_ACCEPTED &&
              rr.effect_state == 2u && rr.receipt_id != 0u && rr.message_id != 0u);
        memset(&pres, 0, sizeof(pres));
        err = ops->verify_proof(ctl, &proof, &vf, &idb, &pres, &d);
        CHECK("in-flight ACCEPTED is not treated as replay", err == LV_OK && pres.valid == 1u);

        memset(&rcall, 0, sizeof(rcall));
        rcall.struct_size = (uint32_t)sizeof(rcall);
        memset(&rsend, 0, sizeof(rsend));
        memset(&acc, 0, sizeof(acc));
        acc.struct_size = (uint32_t)sizeof(acc);
        err = ops->face_receive(ctl, server, &rcall, &rsend, &acc, &d);
        CHECK("face_receive accepts after local revalidation requirement",
              err == LV_OK && acc.accepted == 1u && acc.must_revalidate_gate == 1u &&
              acc.receipt_id == rr.receipt_id && rcall.op.sequence == 100u &&
              rcall.payload.len == 4u && memcmp(rcall.payload.ptr, "ping", 4u) == 0 &&
              rsend.issuance_domain == idb.issuance_domain && rcall.proof != NULL);
        {
            lv_remote_result reply;
            memset(&reply, 0, sizeof(reply));
            reply.struct_size = (uint32_t)sizeof(reply);
            reply.state = (uint32_t)LV_DELIVERY_EXECUTED;
            reply.effect_state = 1u;
            reply.receipt_id = acc.receipt_id;
            reply.op = op1;
            reply.target = preq.target_instance;
            reply.target_generation = 1u;
            reply.status = LV_OK;
            reply.reason = LV_REASON_NONE;
            reply.detail = "executed-in-test";
            err = ops->face_reply(ctl, server, &reply, &d);
            CHECK("face_reply EXECUTED with receipt", err == LV_OK);
            memset(&rr, 0, sizeof(rr));
            err = ops->query_call(ctl, op1, &rr, &d);
            CHECK("query_call observes EXECUTED only after settlement",
                  err == LV_OK && rr.state == (uint32_t)LV_DELIVERY_EXECUTED &&
                  rr.effect_state == 1u && rr.receipt_id == acc.receipt_id &&
                  (rr.flags & (uint32_t)LV_REMOTE_RESULT_FLAG_RECEIPT_CONFIRMED) != 0u);
        }
        {
            lv_remote_result again;
            memset(&again, 0, sizeof(again));
            err = ops->face_call(ctl, client, &call, &again, &d);
            CHECK("duplicate op returns existing result, never re-executes",
                  err == LV_OK && again.state == (uint32_t)LV_DELIVERY_EXECUTED &&
                  (again.flags & (uint32_t)LV_REMOTE_RESULT_FLAG_REPLAY_REJECTED) != 0u);
        }
        memset(&pres, 0, sizeof(pres));
        err = ops->verify_proof(ctl, &proof, &vf, &idb, &pres, &d);
        CHECK("settled operation makes proof replay-detected",
              err == LV_OK && pres.valid == 0u && pres.replay == 1u &&
              pres.detail != NULL && strcmp(pres.detail, "proof.replay") == 0);

        /* second op settles as UNKNOWN: never reported as zero effect */
        {
            lv_op_id op2 = op1;
            lv_min_auth_proof preq2, proof2;
            lv_remote_call call2;
            lv_remote_result rr2;
            lv_remote_accept acc2;
            lv_remote_call rcall2;
            lv_remote_result reply2;
            op2.sequence = 101u;
            preq2 = preq;
            preq2.op = op2;
            preq2.op_kind = 4u;
            memset(&proof2, 0, sizeof(proof2));
            err = ops->issue_proof(ctl, &preq2, &proof2, &d);
            CHECK("issue second proof", err == LV_OK && proof2.proof_id != 0u);
            call2 = call;
            call2.op = op2;
            call2.op_kind = 4u;
            call2.auth_ref = proof2.proof_id;
            call2.proof = &proof2;
            memset(&rr2, 0, sizeof(rr2));
            err = ops->face_call(ctl, client, &call2, &rr2, &d);
            CHECK("second call accepted", err == LV_OK &&
                  rr2.state == (uint32_t)LV_DELIVERY_ACCEPTED);
            memset(&rcall2, 0, sizeof(rcall2));
            memset(&acc2, 0, sizeof(acc2));
            acc2.struct_size = (uint32_t)sizeof(acc2);
            err = ops->face_receive(ctl, server, &rcall2, &rsend, &acc2, &d);
            CHECK("second call received", err == LV_OK && acc2.accepted == 1u);
            memset(&reply2, 0, sizeof(reply2));
            reply2.struct_size = (uint32_t)sizeof(reply2);
            reply2.state = (uint32_t)LV_DELIVERY_UNKNOWN;
            reply2.effect_state = 2u;
            reply2.flags = (uint32_t)LV_REMOTE_RESULT_FLAG_RESPONSIBILITY_RETAINED;
            reply2.op = op2;
            reply2.target = preq.target_instance;
            reply2.target_generation = 1u;
            reply2.status = LV_E_NOT_READY;
            reply2.reason = LV_REASON_UNKNOWN_OUTCOME;
            err = ops->face_reply(ctl, server, &reply2, &d);
            CHECK("face_reply UNKNOWN", err == LV_OK);
            memset(&rr2, 0, sizeof(rr2));
            err = ops->query_call(ctl, op2, &rr2, &d);
            CHECK("UNKNOWN stays unknown effect + responsibility retained",
                  err == LV_OK && rr2.state == (uint32_t)LV_DELIVERY_UNKNOWN &&
                  rr2.effect_state == 2u &&
                  (rr2.flags & (uint32_t)LV_REMOTE_RESULT_FLAG_RESPONSIBILITY_RETAINED) != 0u);
        }

        /* shared memory grant, attach, revoke, generation/perm/owner checks */
        {
            lv_shm_grant sg, outg, attached, g2req;
            int32_t fd = -1;
            memset(&sg, 0, sizeof(sg));
            sg.struct_size = (uint32_t)sizeof(sg);
            sg.flags = (uint32_t)LV_SHM_FLAG_CREATE;
            sg.shm_id = 700u;
            sg.grant_id = 701u;
            sg.generation = 1u;
            sg.size = 4096u;
            sg.offset = 0u;
            sg.permissions = (uint32_t)(LV_SHM_PERM_READ | LV_SHM_PERM_WRITE);
            sg.revoke_on = (uint32_t)(LV_SHM_REVOKE_ON_EXPIRY | LV_SHM_REVOKE_ON_OWNER | LV_SHM_REVOKE_ON_CONTROL_CHANGE);
            sg.owner_cell.realm = C_REALM; sg.owner_cell.instance = 0x101u; sg.owner_cell.generation = 1u;
            sg.target_cell.realm = C_REALM; sg.target_cell.instance = 0x901u; sg.target_cell.generation = 1u;
            sg.creator_id = 1u;
            sg.descriptor_owner = 2u;
            sg.target_process = idb;
            sg.op = op1;
            sg.op.sequence = 200u;
            sg.auth_ref = 55u;
            sg.expires_at.ns = now.ns + 60000000000ull;
            sg.expires_at.boot_generation = C_BOOT;
            memset(&outg, 0, sizeof(outg));
            err = ops->shm_create(ctl, &sg, &outg, &fd, &d);
            CHECK("shm_create returns explicit grant + descriptor",
                  err == LV_OK && fd >= 0 && outg.shm_id == 700u && outg.grant_id == 701u &&
                  outg.generation == 1u && outg.permissions == sg.permissions);
            memset(&attached, 0, sizeof(attached));
            err = ops->shm_attach(ctl, &outg, fd, &attached, &d);
            CHECK("shm_attach validates received descriptor against grant",
                  err == LV_OK && attached.shm_id == 700u);
            {
                lv_shm_grant bad = outg;
                bad.permissions = (uint32_t)LV_SHM_PERM_READ;
                bad.grant_id = 702u;
                bad.shm_id = 701u;
                bad.generation = 1u;
                memset(&g2req, 0, sizeof(g2req));
                g2req = sg;
                g2req.shm_id = 701u;
                g2req.grant_id = 702u;
                g2req.permissions = (uint32_t)LV_SHM_PERM_READ;
                {
                    int32_t fd2 = -1;
                    lv_shm_grant out2;
                    memset(&out2, 0, sizeof(out2));
                    err = ops->shm_create(ctl, &g2req, &out2, &fd2, &d);
                    CHECK("read-only shm grant created", err == LV_OK && fd2 >= 0);
                    bad = out2;
                    bad.permissions = (uint32_t)(LV_SHM_PERM_READ | LV_SHM_PERM_WRITE);
                    err = ops->shm_attach(ctl, &bad, fd2, &attached, &d);
                    CHECK("write on read-only grant refused",
                          err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                          strcmp(d.detail, "shm.permission") == 0);
                    bad = out2;
                    bad.target_cell.instance = 0x902u;
                    err = ops->shm_attach(ctl, &bad, fd2, &attached, &d);
                    CHECK("owner/target mismatch refused",
                          err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                          strcmp(d.detail, "shm.target_mismatch") == 0);
                    err = ops->shm_attach(ctl, &out2, fd, &attached, &d);
                    CHECK("descriptor not matching grant region refused",
                          err == LV_E_STALE_HANDLE && d.detail != NULL &&
                          strcmp(d.detail, "shm.missing") == 0);
                    err = ops->shm_close(ctl, &out2, &d);
                    CHECK("shm_close second grant", err == LV_OK);
                    close(fd2);
                }
            }
            err = ops->shm_revoke(ctl, &outg, &d);
            CHECK("shm_revoke", err == LV_OK);
            err = ops->shm_attach(ctl, &outg, fd, &attached, &d);
            CHECK("attach after revoke refused",
                  err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                  strcmp(d.detail, "shm.revoked") == 0);
            err = ops->shm_revoke(ctl, &outg, &d);
            CHECK("revocation bumps generation (stale revoke refused)",
                  err == LV_E_CONSTRAINT_CHANGED && d.detail != NULL &&
                  strcmp(d.detail, "shm.generation") == 0);
            err = ops->shm_close(ctl, &outg, &d);
            CHECK("shm_close", err == LV_OK);
            close(fd);
        }

        (void)lvmps_xproc_close(client, &d);
        (void)lvmps_xproc_close(server, &d);
        (void)lvmps_xproc_close(listener, &d);
        (void)unlink(path);
    }

    {
        lv_control_stats st;
        memset(&st, 0, sizeof(st));
        err = ops->stats(ctl, &st, &d);
        CHECK("stats count generations/handovers/rebuilds/proofs/calls",
              err == LV_OK && st.generations_allocated == 4u && st.handovers == 2u &&
              st.rebuilds == 1u && st.old_commands_rejected >= 3u &&
              st.proofs_issued >= 2u && st.proofs_verified >= 1u &&
              st.proof_rejections >= 2u && st.remote_calls >= 2u &&
              st.remote_unknown == 1u && st.shm_grants == 2u && st.shm_revoked == 1u &&
              st.faces == 1u);
    }

    CHECK("control close", ops->close(ctl, &d) == LV_OK);
    (void)sops->close(store, &d);
    printf("[m6c_control] failed=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}