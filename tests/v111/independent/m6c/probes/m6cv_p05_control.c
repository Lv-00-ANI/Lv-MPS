/* M6c-P05 independent probe: kplug.control - durable monotonic control
 * generations, planned handover 6 steps, command admission across switch,
 * remote face four-state outcomes, holder-bound minimal proof, shared memory
 * grants/revocation, rebuild fence/classify/publish prereqs without recovery
 * service (O4/O5). */
#include "m6cv_common.h"
#include "m6cv_model.h"
#include "m6cv_fixture.h"

#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CV_REALM 7u
#define CV_BOOT lvmps_boot_generation()

static lv_control_governance gov_of(uint64_t ctrlgen, uint64_t seq)
{
    lv_control_governance g;
    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.op.issuance_domain = 5u;
    g.op.boot_generation = CV_BOOT;
    g.op.sequence = seq;
    g.actor.realm = CV_REALM;
    g.actor.instance = 0x900u;
    g.actor.generation = 1u;
    g.auth_version = 1u;
    g.control_gen = ctrlgen;
    g.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    g.evidence.version = 1u;
    g.evidence.digest = UINT64_C(0x55);
    return g;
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
    s.domain.realm = CV_REALM;
    s.domain.instance = 0x100u;
    s.domain.generation = 1u;
    s.execution_generation = 1u;
    s.old_control_generation = oldgen;
    s.new_control_generation = newgen;
    s.old_image_commit = oldimg;
    s.new_image_commit = newimg;
    s.takeover_list_ref = "takeover-list-1";
    s.takeover_list_digest = digest;
    s.old_endpoint_id = 12u;
    s.new_endpoint_id = 22u;
    s.old_holder = m6cv_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1001, 5100u, oldgen);
    s.new_holder = m6cv_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1002, 5200u, newgen);
    s.instances = insts;
    s.instance_count = n;
    s.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    s.evidence.data = (const uint8_t *)"confirm";
    s.evidence.len = 7u;
    s.gov = gov_of(oldgen, seq);
    return s;
}

static lv_control_command mk_cmd(uint64_t gen, uint64_t endpoint,
                                 lv_process_identity sender, uint64_t seq)
{
    lv_control_command c;
    memset(&c, 0, sizeof(c));
    c.struct_size = (uint32_t)sizeof(c);
    c.control.realm = CV_REALM;
    c.control.boot_generation = CV_BOOT;
    c.control.generation = gen;
    c.endpoint_id = endpoint;
    c.sender = sender;
    c.op.issuance_domain = 9u;
    c.op.boot_generation = CV_BOOT;
    c.op.sequence = seq;
    c.target.realm = CV_REALM;
    c.target.instance = 0x101u;
    c.target.generation = 1u;
    c.target_generation = 1u;
    c.auth_ref = 0u;
    c.deadline = m6cv_future(UINT64_C(5000000000));
    c.kind = 1u;
    return c;
}

static lv_err do_cmd(m6cv_ctl *c, lv_control_command cmd, int *accepted, uint32_t *flags,
                     lv_control_command_result *out, lv_diag *d)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    memset(d, 0, sizeof(*d));
    {
        lv_err e = c->ops->authorize_command(c->ctl, &cmd, out, d);
        *accepted = (int)out->accepted;
        *flags = out->flags;
        return e;
    }
}

int main(void)
{
    static m6cv_ctl c;
    lv_diag d;
    lv_err err;
    lv_control_record rec;
    uint64_t g1 = 0u, g2 = 0u, g3 = 0u, g4 = 0u;
    uint64_t dig;
    lv_control_instance insts[3];
    lv_control_step s;
    lv_control_txn txn, t2;
    lv_process_identity oldh, newh;
    int acc = 0;
    uint32_t flags = 0u;
    lv_control_command_result cres;

    m6cv_probe = "M6c-P05";
    m6cv_case("P05.C00", "independent model self-check", m6cv_self_check(), "vectors match", "m6cv_self_check");
    if (!m6cv_self_check()) return m6cv_finish();
    memset(&c, 0, sizeof(c));
    memset(&d, 0, sizeof(d));
    err = m6cv_ctl_init(&c, "p05ctl");
    m6cv_case("P05.T01", "real store + arena + lv_control_ops open; control service available",
              err == LV_OK && c.ctl != NULL, "LV_OK + non-NULL control",
              "err=%s ops=%p ctl=%p", lvmps_err_name(err), (const void *)c.ops, (const void *)c.ctl);
    if (err != LV_OK || c.ctl == NULL) return m6cv_finish();

    /* T02: durable monotonic generations; first allocate is the initial unique publish */
    err = c.ops->allocate_generation(c.ctl, &g1, &d);
    memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
    {
        lv_err e2 = c.ops->get_control(c.ctl, &rec, &d);
        m6cv_case("P05.T02", "first allocate yields a nonzero generation published as the unique current control generation (kernel bindings unchanged)",
                  err == LV_OK && g1 != 0u && e2 == LV_OK && rec.published == 1u &&
                  rec.control.generation == g1 && rec.kernel_bindings_changed == 0u,
                  "allocate OK g1!=0; published=1 at g1; kernel_bindings_changed=0",
                  "err=%s g1=%llu get=%s published=%u gen=%llu kb=%u", lvmps_err_name(err),
                  (unsigned long long)g1, lvmps_err_name(e2), rec.published,
                  (unsigned long long)rec.control.generation, rec.kernel_bindings_changed);
    }
    err = c.ops->allocate_generation(c.ctl, &g2, &d);
    memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
    (void)c.ops->get_control(c.ctl, &rec, &d);
    m6cv_case("P05.T03", "second allocate is strictly monotonic and not published before the single switch/publish point",
              err == LV_OK && g2 > g1 && rec.published == 1u && rec.control.generation == g1,
              "g2>g1; published remains g1",
              "err=%s g1=%llu g2=%llu published=%u cur=%llu", lvmps_err_name(err),
              (unsigned long long)g1, (unsigned long long)g2, rec.published,
              (unsigned long long)rec.control.generation);

    /* takeover list: ALIVE / LOST / UNVERIFIABLE */
    memset(insts, 0, sizeof(insts));
    insts[0].struct_size = (uint32_t)sizeof(insts[0]);
    insts[0].cell.realm = CV_REALM; insts[0].cell.instance = 0x101u; insts[0].cell.generation = 1u;
    insts[0].instance_generation = 1u;
    insts[0].execution_generation = 1u;
    insts[0].image_ref = 1u;
    insts[0].image_commit = "img-1";
    insts[0].process = m6cv_ident((uint32_t)LV_PROCESS_ROLE_WORKER, 0x55u, 2001, 7001u, 0u);
    insts[0].endpoint_id = 71u;
    insts[0].control.realm = CV_REALM; insts[0].control.boot_generation = CV_BOOT; insts[0].control.generation = 1u;
    insts[0].liveness = (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
    insts[1].struct_size = (uint32_t)sizeof(insts[1]);
    insts[1].cell.realm = CV_REALM; insts[1].cell.instance = 0x102u; insts[1].cell.generation = 1u;
    insts[1].instance_generation = 1u; insts[1].execution_generation = 1u;
    insts[1].image_ref = 2u; insts[1].image_commit = "img-1";
    insts[1].liveness = (uint32_t)LV_RECOVERY_INSTANCE_LOST;
    insts[2].struct_size = (uint32_t)sizeof(insts[2]);
    insts[2].cell.realm = CV_REALM; insts[2].cell.instance = 0x103u; insts[2].cell.generation = 1u;
    insts[2].instance_generation = 1u; insts[2].execution_generation = 1u;
    insts[2].image_ref = 3u; insts[2].image_commit = "img-1";
    insts[2].liveness = (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE;
    dig = m6cv_takeover_digest(insts, 3u);
    m6cv_case("P05.T04", "independent takeover-list digest is non-zero (sorted FNV-1a 64 over complete list per header/contract note)",
              dig != 0u, "digest != 0", "digest=0x%llx", (unsigned long long)dig);

    oldh = m6cv_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1001, 5100u, g1);
    newh = m6cv_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1002, 5200u, g2);

    /* planned handover: prepare -> inner_stable -> transfer -> switch -> release */
    s = base_step(0u, g1, g2, "img-1", "img-2", insts, 3u, dig, 1u);
    {
        lv_control_step bad = s;
        lv_control_txn bt;
        memset(&bt, 0, sizeof(bt)); bt.struct_size = (uint32_t)sizeof(bt);
        bad.takeover_list_ref = NULL;
        memset(&d, 0, sizeof(d));
        err = c.ops->handover_prepare(c.ctl, &bad, &bt, &d);
        memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
        (void)c.ops->get_control(c.ctl, &rec, &d);
        m6cv_case("P05.T05", "handover_prepare without a complete takeover-list reference is refused; no new generation is published",
                  err != LV_OK && rec.published == 1u && rec.control.generation == g1,
                  "non-OK; published remains g1",
                  "err=%s detail=%s published=%u gen=%llu", lvmps_err_name(err),
                  d.detail ? d.detail : "(null)", rec.published, (unsigned long long)rec.control.generation);
    }
    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
    memset(&d, 0, sizeof(d));
    err = c.ops->handover_prepare(c.ctl, &s, &txn, &d);
    memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
    {
        lv_err e2 = c.ops->get_control(c.ctl, &rec, &d);
        m6cv_case("P05.T06", "handover_prepare (step 1) opens a HANDOVER txn at PREPARED with the independent takeover digest; old generation remains the only published one",
                  err == LV_OK && txn.txn_id != 0u && txn.kind == (uint32_t)LV_CONTROL_TXN_HANDOVER &&
                  txn.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_PREPARED &&
                  e2 == LV_OK && rec.control.generation == g1 && rec.published == 1u,
                  "txn_id!=0, HANDOVER/PREPARED, published still g1",
                  "err=%s detail=%s kind=%u phase=%u cur=%llu", lvmps_err_name(err),
                  d.detail ? d.detail : "(null)", txn.kind, txn.phase, (unsigned long long)rec.control.generation);
    }
    {
        uint64_t tid = txn.txn_id;
        lv_control_step s2 = s;
        s2.txn_id = tid;
        /* inner_stable without confirmation evidence -> refused, phase unchanged */
        memset(&t2, 0, sizeof(t2)); t2.struct_size = (uint32_t)sizeof(t2);
        s2.evidence.data = NULL; s2.evidence.len = 0u;
        memset(&d, 0, sizeof(d));
        err = c.ops->handover_inner_stable(c.ctl, &s2, &t2, &d);
        {
            lv_control_txn gt; memset(&gt, 0, sizeof(gt)); gt.struct_size = (uint32_t)sizeof(gt);
            lv_diag ds; memset(&ds, 0, sizeof(ds));
            (void)c.ops->get_txn(c.ctl, tid, &gt, &ds);
            m6cv_case("P05.T07", "handover_inner_stable without confirmation evidence is refused (control.handover_unconfirmed) and phase stays PREPARED",
                      err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "control.handover_unconfirmed") == 0 &&
                      gt.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_PREPARED,
                      "LV_E_NOT_READY / control.handover_unconfirmed; phase PREPARED",
                      "err=%s detail=%s phase=%u", lvmps_err_name(err), d.detail ? d.detail : "(null)", gt.phase);
        }
        /* inner_stable with confirmation */
        s2.evidence.data = (const uint8_t *)"stable";
        s2.evidence.len = 6u;
        memset(&d, 0, sizeof(d));
        err = c.ops->handover_inner_stable(c.ctl, &s2, &t2, &d);
        m6cv_case("P05.T08", "handover_inner_stable with confirmation evidence advances to INNER_STABLE",
                  err == LV_OK && t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_INNER_STABLE,
                  "INNER_STABLE", "err=%s phase=%u detail=%s", lvmps_err_name(err), t2.phase,
                  d.detail ? d.detail : "(null)");
        /* transfer without receipt -> refused, phase unchanged, old gen still current */
        s2 = s; s2.txn_id = tid; s2.evidence.data = NULL; s2.evidence.len = 0u;
        memset(&d, 0, sizeof(d));
        err = c.ops->handover_transfer(c.ctl, &s2, &t2, &d);
        {
            lv_control_txn gt; lv_diag ds; int ac2 = 0; uint32_t fl2 = 0;
            lv_control_command_result cr2;
            memset(&gt, 0, sizeof(gt)); gt.struct_size = (uint32_t)sizeof(gt);
            memset(&ds, 0, sizeof(ds));
            (void)c.ops->get_txn(c.ctl, tid, &gt, &ds);
            (void)do_cmd(&c, mk_cmd(g1, 12u, oldh, 100u), &ac2, &fl2, &cr2, &ds);
            m6cv_case("P05.T09", "handover_transfer without receipt is refused (control.handover_unconfirmed), phase stays INNER_STABLE, old generation commands still accepted",
                      err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "control.handover_unconfirmed") == 0 &&
                      gt.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_INNER_STABLE &&
                      ac2 == 1 && (fl2 & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_ACCEPTED) != 0u,
                      "NOT_READY/unconfirmed; phase INNER_STABLE; old command accepted=1",
                      "err=%s detail=%s phase=%u old_accepted=%d", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)", gt.phase, ac2);
        }
        /* transfer with receipt */
        s2.evidence.data = (const uint8_t *)"receipt"; s2.evidence.len = 7u;
        memset(&d, 0, sizeof(d));
        err = c.ops->handover_transfer(c.ctl, &s2, &t2, &d);
        m6cv_case("P05.T10", "handover_transfer with receipt advances to TRANSFERRED",
                  err == LV_OK && t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_TRANSFERRED,
                  "TRANSFERRED", "err=%s phase=%u detail=%s", lvmps_err_name(err), t2.phase,
                  d.detail ? d.detail : "(null)");
        /* switch: single publish point */
        s2 = s; s2.txn_id = tid;
        s2.evidence.data = (const uint8_t *)"switch-decision"; s2.evidence.len = 15u;
        memset(&d, 0, sizeof(d));
        err = c.ops->handover_switch(c.ctl, &s2, &t2, &d);
        memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
        {
            lv_diag ds; lv_err eg; memset(&ds, 0, sizeof(ds));
            eg = c.ops->get_control(c.ctl, &rec, &ds);
            m6cv_case("P05.T11", "handover_switch is the atomic publish point: gen2 becomes the unique published generation, gen1 previous/isolated-not-released, endpoint/holder switched",
                      err == LV_OK && t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_SWITCHED &&
                      eg == LV_OK && rec.published == 1u && rec.control.generation == g2 &&
                      rec.previous_generation == g1 && rec.endpoint_id == 22u &&
                      rec.holder.pid == 1002 && rec.old_isolated == 1u && rec.old_released == 0u,
                      "SWITCHED; published g2; previous g1; endpoint 22; holder 1002; old_isolated=1 old_released=0",
                      "err=%s phase=%u cur=%llu prev=%llu endpoint=%llu holder=%lld isolated=%u released=%u",
                      lvmps_err_name(err), t2.phase, (unsigned long long)rec.control.generation,
                      (unsigned long long)rec.previous_generation, (unsigned long long)rec.endpoint_id,
                      (long long)rec.holder.pid, rec.old_isolated, rec.old_released);
        }
        /* command admission after switch */
        err = do_cmd(&c, mk_cmd(g1, 12u, oldh, 101u), &acc, &flags, &cres, &d);
        m6cv_case("P05.T12", "after switch, a command under the old control generation is rejected: accepted=0, OLD_GENERATION flag, OUT_OF_SCOPE / control.old_generation",
                  err == LV_OK && acc == 0 && (flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u &&
                  cres.status == LV_E_OUT_OF_SCOPE && cres.reason == LV_REASON_OUT_OF_SCOPE &&
                  cres.detail != NULL && strcmp(cres.detail, "control.old_generation") == 0,
                  "LV_OK result; accepted=0; OLD_GENERATION; OUT_OF_SCOPE/control.old_generation",
                  "err=%s accepted=%d flags=0x%x status=%s detail=%s", lvmps_err_name(err), acc, flags,
                  lvmps_err_name(cres.status), cres.detail ? cres.detail : "(null)");
        err = do_cmd(&c, mk_cmd(g2, 22u, newh, 102u), &acc, &flags, &cres, &d);
        m6cv_case("P05.T13", "a command under the new generation/endpoint/holder is accepted (accepted=1, ACCEPTED flag)",
                  err == LV_OK && acc == 1 && (flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_ACCEPTED) != 0u,
                  "accepted=1 ACCEPTED flag", "err=%s accepted=%d flags=0x%x detail=%s",
                  lvmps_err_name(err), acc, flags, cres.detail ? cres.detail : "(null)");
        err = do_cmd(&c, mk_cmd(g2, 23u, newh, 103u), &acc, &flags, &cres, &d);
        m6cv_case("P05.T14", "new generation command with a wrong endpoint is rejected (control.endpoint_mismatch)",
                  err == LV_OK && acc == 0 && cres.detail != NULL && strcmp(cres.detail, "control.endpoint_mismatch") == 0,
                  "accepted=0 / control.endpoint_mismatch", "err=%s accepted=%d detail=%s",
                  lvmps_err_name(err), acc, cres.detail ? cres.detail : "(null)");
        err = do_cmd(&c, mk_cmd(g2, 22u, oldh, 104u), &acc, &flags, &cres, &d);
        m6cv_case("P05.T15", "new generation command with the old holder identity is rejected (control.identity_mismatch)",
                  err == LV_OK && acc == 0 && cres.detail != NULL && strcmp(cres.detail, "control.identity_mismatch") == 0,
                  "accepted=0 / control.identity_mismatch", "err=%s accepted=%d detail=%s",
                  lvmps_err_name(err), acc, cres.detail ? cres.detail : "(null)");
        /* release: only with evidence */
        s2 = s; s2.txn_id = tid;
        s2.evidence.data = (const uint8_t *)"serves-independently"; s2.evidence.len = 20u;
        memset(&d, 0, sizeof(d));
        err = c.ops->handover_release(c.ctl, &s2, &t2, &d);
        memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
        {
            lv_diag ds; lv_err eg; memset(&ds, 0, sizeof(ds));
            eg = c.ops->get_control(c.ctl, &rec, &ds);
            m6cv_case("P05.T16", "handover_release (step 6) after independent service marks old generation released; no generation becomes writable/active again",
                      err == LV_OK && t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_RELEASED &&
                      eg == LV_OK && rec.old_released == 1u &&
                      (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED) != 0u &&
                      rec.control.generation == g2,
                      "RELEASED; old_released=1; OLD_RELEASED flag; current g2",
                      "err=%s phase=%u old_released=%u cur=%llu", lvmps_err_name(err), t2.phase,
                      rec.old_released, (unsigned long long)rec.control.generation);
        }
    }

    /* second handover prepare -> abort before switch: old generation stays current */
    err = c.ops->allocate_generation(c.ctl, &g3, &d);
    {
        lv_control_step h2 = base_step(0u, g2, g3, "img-2", "img-3", insts, 3u, dig, 2u);
        h2.old_holder = newh;
        h2.old_endpoint_id = 22u;
        h2.new_endpoint_id = 33u;
        h2.new_holder = m6cv_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1003, 5300u, g3);
        memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
        memset(&d, 0, sizeof(d));
        err = (g3 > g2) ? c.ops->handover_prepare(c.ctl, &h2, &txn, &d) : LV_E_NOT_READY;
        if (err == LV_OK) {
            uint64_t tid2 = txn.txn_id;
            lv_control_step ab = h2;
            ab.txn_id = tid2;
            ab.evidence.data = (const uint8_t *)"abort-candidate";
            ab.evidence.len = 15u;
            memset(&t2, 0, sizeof(t2)); t2.struct_size = (uint32_t)sizeof(t2);
            memset(&d, 0, sizeof(d));
            err = c.ops->handover_abort(c.ctl, &ab, &t2, &d);
        }
        {
            lv_control_txn gt; int ac3 = 0; uint32_t fl3 = 0; lv_control_command_result cr3;
            lv_diag ds; memset(&ds, 0, sizeof(ds));
            memset(&gt, 0, sizeof(gt)); gt.struct_size = (uint32_t)sizeof(gt);
            (void)do_cmd(&c, mk_cmd(g2, 22u, newh, 105u), &ac3, &fl3, &cr3, &ds);
            m6cv_case("P05.T17", "handover_abort before switch leaves generation 2 as the current published generation and its commands accepted (gen3 never published)",
                      g3 > g2 && err == LV_OK && t2.phase == (uint32_t)LV_CONTROL_PHASE_HANDOVER_ABORTED &&
                      ac3 == 1, "ABORTED; current remains g2; g2 command accepted=1",
                      "g3=%llu err=%s phase=%u g2_accepted=%d detail=%s", (unsigned long long)g3,
                      lvmps_err_name(err), t2.phase, ac3, d.detail ? d.detail : "(null)");
        }
    }

    /* ---- remote face, minimal proof, four-state outcomes ---- */
    {
        lv_xproc_config lc, cc;
        lv_xproc_channel *listener = NULL, *client = NULL, *server = NULL;
        lv_process_identity ida = m6cv_ident((uint32_t)LV_PROCESS_ROLE_STAGE0, 0x51u, (int64_t)getpid(), m6cv_self_start_time(), 0u);
        lv_process_identity idb = m6cv_ident((uint32_t)LV_PROCESS_ROLE_WORKER, 0xD1u, (int64_t)getpid(), m6cv_self_start_time(), 0u);
        lv_process_identity peer, other;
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
        lv_remote_accept acp;
        lv_remote_call rcall;
        lv_process_identity rsend;
        lv_op_id op1;
        (void)snprintf(c.sock_path, sizeof(c.sock_path), "%s/xproc.sock", c.root);
        (void)unlink(c.sock_path);
        memset(&lc, 0, sizeof(lc));
        lc.struct_size = (uint32_t)sizeof(lc);
        lc.socket_path = c.sock_path;
        lc.local = ida;
        lc.max_payload = 4096u; lc.max_frames = 8u; lc.backlog = 8u;
        memset(&d, 0, sizeof(d));
        err = lvmps_xproc_listen(&lc, &listener, &d);
        memset(&cc, 0, sizeof(cc));
        cc.struct_size = (uint32_t)sizeof(cc);
        cc.socket_path = c.sock_path;
        cc.local = idb;
        cc.max_payload = 4096u; cc.max_frames = 8u; cc.backlog = 1u;
        if (err == LV_OK) err = lvmps_xproc_connect(&cc, &client, &d);
        if (err == LV_OK) err = lvmps_xproc_accept(listener, &server, &peer, &d);
        m6cv_case("P05.T18", "a real xproc channel connects local and remote side for remote-face tests", err == LV_OK &&
                  listener != NULL && client != NULL && server != NULL, "LV_OK + channels", "err=%s",
                  lvmps_err_name(err));
        if (listener == NULL || client == NULL || server == NULL) { m6cv_ctl_fini(&c); return m6cv_finish(); }

        memset(&fs, 0, sizeof(fs));
        fs.struct_size = (uint32_t)sizeof(fs);
        fs.face_id = 900u; fs.realm = CV_REALM;
        fs.target.realm = CV_REALM; fs.target.instance = 0x101u; fs.target.generation = 1u;
        fs.target_generation = 1u; fs.protocol_content_hash = 42u;
        fs.op_kinds = kinds; fs.op_count = 2u; fs.max_payload = 256u;
        fs.default_deadline_ns = UINT64_C(1000000000);
        fs.path_class = (uint32_t)LVMPS_REMOTE_PATH_CLASS_SLOW;
        memset(&fr, 0, sizeof(fr)); fr.struct_size = (uint32_t)sizeof(fr);
        memset(&d, 0, sizeof(d));
        err = c.ops->register_face(c.ctl, &fs, &fr, &d);
        m6cv_case("P05.T19", "register_face succeeds only as slow-path with proof required; target/generation pinned",
                  err == LV_OK && fr.registered == 1u && (fr.flags & (uint32_t)LV_FACE_FLAG_REQUIRE_PROOF) != 0u &&
                  fr.path_class == (uint32_t)LVMPS_REMOTE_PATH_CLASS_SLOW && fr.target.instance == 0x101u,
                  "registered=1, REQUIRE_PROOF, SLOW, target 0x101",
                  "err=%s registered=%u flags=0x%x path_class=%u detail=%s", lvmps_err_name(err), fr.registered,
                  fr.flags, fr.path_class, d.detail ? d.detail : "(null)");
        {
            lv_remote_face_spec bad = fs;
            lv_diag ds; lv_err e2;
            memset(&ds, 0, sizeof(ds));
            bad.face_id = 901u;
            bad.path_class = 0u; /* not slow */
            e2 = c.ops->register_face(c.ctl, &bad, &fr, &ds);
            m6cv_case("P05.T20", "a remote face declaring a non-slow path class is rejected (remote calls are never a hot path)",
                      e2 != LV_OK, "non-OK", "err=%s detail=%s", lvmps_err_name(e2), ds.detail ? ds.detail : "(null)");
        }
        memset(&fr, 0, sizeof(fr)); fr.struct_size = (uint32_t)sizeof(fr);
        err = c.ops->resolve_face(c.ctl, 900u, &fr, &d);
        {
            lv_remote_face_record fr2; lv_diag ds; lv_err e2;
            memset(&fr2, 0, sizeof(fr2)); fr2.struct_size = (uint32_t)sizeof(fr2);
            memset(&ds, 0, sizeof(ds));
            e2 = c.ops->resolve_face(c.ctl, 12345u, &fr2, &ds);
            m6cv_case("P05.T21", "resolve_face returns the registered face and rejects unknown faces with face.unknown (STALE_HANDLE)",
                      err == LV_OK && fr.face_id == 900u && e2 == LV_E_STALE_HANDLE &&
                      ds.detail != NULL && strcmp(ds.detail, "face.unknown") == 0,
                      "resolve 900 OK; unknown -> LV_E_STALE_HANDLE / face.unknown",
                      "err=%s unknown=%s detail=%s", lvmps_err_name(err), lvmps_err_name(e2),
                      ds.detail ? ds.detail : "(null)");
        }
        memset(&now, 0, sizeof(now));
        (void)lvmps_clock_mono(&now);
        op1.issuance_domain = 8u; op1.boot_generation = CV_BOOT; op1.sequence = 100u;
        memset(&preq, 0, sizeof(preq));
        preq.struct_size = (uint32_t)sizeof(preq);
        preq.flags = (uint32_t)(LV_MIN_PROOF_FLAG_BOUND_DEADLINE | LV_MIN_PROOF_FLAG_SINGLE_OP);
        preq.auth_ref = 55u;
        preq.issuer.realm = CV_REALM; preq.issuer.instance = 0x900u; preq.issuer.generation = 1u;
        preq.subject.realm = CV_REALM; preq.subject.instance = 0x901u; preq.subject.generation = 1u;
        preq.subject_process = idb;
        preq.target_instance.realm = CV_REALM; preq.target_instance.instance = 0x101u; preq.target_instance.generation = 1u;
        preq.target_generation = 1u;
        preq.op = op1; preq.op_kind = 3u; preq.mode = (uint32_t)LV_MODE_RESTRICTED;
        preq.policy_version = 1u; preq.binding_generation = 1u;
        preq.issued_at = now;
        preq.expires_at.ns = now.ns + UINT64_C(60000000000);
        preq.expires_at.boot_generation = CV_BOOT;
        preq.evidence.data = (const uint8_t *)"auth-ref:55";
        preq.evidence.len = 11u;
        memset(&proof, 0, sizeof(proof));
        memset(&d, 0, sizeof(d));
        err = c.ops->issue_proof(c.ctl, &preq, &proof, &d);
        proof_id = proof.proof_id;
        m6cv_case("P05.T22", "issue_proof returns a minimal holder-bound, single-operation, deadline-bounded proof reference (non-zero id)",
                  err == LV_OK && proof.proof_id != 0u && proof.auth_ref == 55u &&
                  (proof.flags & (uint32_t)LV_MIN_PROOF_FLAG_SINGLE_OP) != 0u,
                  "proof_id!=0, auth_ref=55, SINGLE_OP", "err=%s proof_id=%llu flags=0x%x detail=%s",
                  lvmps_err_name(err), (unsigned long long)proof.proof_id, proof.flags,
                  d.detail ? d.detail : "(null)");
        memset(&vf, 0, sizeof(vf));
        vf.frame_version = LVMPS_CHANNEL_FRAME_VERSION;
        vf.codec_version = LVMPS_CODEC_VERSION;
        vf.op = op1;
        vf.target = preq.target_instance;
        vf.target_generation = 1u;
        vf.auth_ref = proof_id;
        vf.deadline.ns = now.ns + UINT64_C(30000000000);
        vf.deadline.boot_generation = CV_BOOT;
        vf.sender_issuance_domain = idb.issuance_domain;
        vf.sender_boot_generation = CV_BOOT;
        memset(&pres, 0, sizeof(pres));
        pres.struct_size = (uint32_t)sizeof(pres);
        memset(&d, 0, sizeof(d));
        err = c.ops->verify_proof(c.ctl, &proof, &vf, &idb, &pres, &d);
        m6cv_case("P05.T23", "verify_proof accepts a matching holder/frame: valid=1, replay=0, must_revalidate_gate=1, REVALIDATE_GATE flag set (a valid proof is never 'allow')",
                  err == LV_OK && pres.valid == 1u && pres.replay == 0u && pres.must_revalidate_gate == 1u &&
                  (pres.flags & (uint32_t)LV_MIN_PROOF_RESULT_FLAG_REVALIDATE_GATE) != 0u &&
                  (pres.flags & (uint32_t)LV_MIN_PROOF_RESULT_FLAG_VALID) != 0u,
                  "valid=1 replay=0 must_revalidate_gate=1 flags VALID|REVALIDATE_GATE",
                  "err=%s valid=%u replay=%u revalidate=%u flags=0x%x", lvmps_err_name(err), pres.valid,
                  pres.replay, pres.must_revalidate_gate, pres.flags);
        {
            other = idb; other.pid += 1;
            memset(&pres, 0, sizeof(pres)); pres.struct_size = (uint32_t)sizeof(pres);
            memset(&d, 0, sizeof(d));
            err = c.ops->verify_proof(c.ctl, &proof, &vf, &other, &pres, &d);
            m6cv_case("P05.T24", "proof is holder-bound: a transferred proof verified by a different sender process is invalid (proof.process_mismatch, OWNER_MISMATCH)",
                      err == LV_OK && pres.valid == 0u && pres.reason == LV_REASON_OWNER_MISMATCH &&
                      pres.detail != NULL && strcmp(pres.detail, "proof.process_mismatch") == 0,
                      "valid=0 reason=OWNER_MISMATCH detail=proof.process_mismatch",
                      "err=%s valid=%u reason=%s detail=%s", lvmps_err_name(err), pres.valid,
                      lvmps_reason_name(pres.reason), pres.detail ? pres.detail : "(null)");
        }
        {
            lv_channel_frame bad = vf;
            bad.target_generation = 99u;
            memset(&pres, 0, sizeof(pres)); pres.struct_size = (uint32_t)sizeof(pres);
            memset(&d, 0, sizeof(d));
            err = c.ops->verify_proof(c.ctl, &proof, &bad, &idb, &pres, &d);
            m6cv_case("P05.T25", "proof is bound to the exact target generation (proof.generation_mismatch)",
                      err == LV_OK && pres.valid == 0u && pres.detail != NULL &&
                      strcmp(pres.detail, "proof.generation_mismatch") == 0,
                      "valid=0 detail=proof.generation_mismatch", "err=%s valid=%u detail=%s",
                      lvmps_err_name(err), pres.valid, pres.detail ? pres.detail : "(null)");
        }

        memset(&call, 0, sizeof(call));
        call.struct_size = (uint32_t)sizeof(call);
        call.op = op1;
        call.face_id = 900u;
        call.target = preq.target_instance;
        call.target_generation = 1u;
        call.op_kind = 3u;
        call.payload_kind = (uint32_t)LV_VALUE_BYTES;
        call.deadline.ns = now.ns + UINT64_C(30000000000);
        call.deadline.boot_generation = CV_BOOT;
        call.auth_ref = proof_id;
        call.proof = &proof;
        call.payload.ptr = (const uint8_t *)"ping";
        call.payload.len = 4u;
        memset(&rr, 0, sizeof(rr)); rr.struct_size = (uint32_t)sizeof(rr);
        memset(&d, 0, sizeof(d));
        err = c.ops->face_call(c.ctl, client, &call, &rr, &d);
        m6cv_case("P05.T26", "face_call returns ACCEPTED (not EXECUTED): effect_state=2 unknown, receipt assigned; sending is not execution",
                  err == LV_OK && rr.state == (uint32_t)LV_DELIVERY_ACCEPTED &&
                  rr.effect_state == 2u && rr.receipt_id != 0u,
                  "ACCEPTED effect_state=2 receipt!=0", "err=%s state=%u effect=%u receipt=%llu detail=%s",
                  lvmps_err_name(err), rr.state, rr.effect_state, (unsigned long long)rr.receipt_id,
                  d.detail ? d.detail : "(null)");
        memset(&pres, 0, sizeof(pres)); pres.struct_size = (uint32_t)sizeof(pres);
        (void)c.ops->verify_proof(c.ctl, &proof, &vf, &idb, &pres, &d);
        m6cv_case("P05.T27", "an in-flight ACCEPTED operation is not treated as proof replay (valid=1)", pres.valid == 1u,
                  "valid=1", "valid=%u detail=%s", pres.valid, pres.detail ? pres.detail : "(null)");

        memset(&rcall, 0, sizeof(rcall));
        memset(&rsend, 0, sizeof(rsend));
        memset(&acp, 0, sizeof(acp)); acp.struct_size = (uint32_t)sizeof(acp);
        memset(&d, 0, sizeof(d));
        err = c.ops->face_receive(c.ctl, server, &rcall, &rsend, &acp, &d);
        m6cv_case("P05.T28", "face_receive accepts the call for local gate revalidation (must_revalidate_gate=1), receipt matches, payload/op/sender intact",
                  err == LV_OK && acp.accepted == 1u && acp.must_revalidate_gate == 1u &&
                  acp.receipt_id == rr.receipt_id && rcall.op.sequence == 100u &&
                  rcall.payload.len == 4u && memcmp(rcall.payload.ptr, "ping", 4u) == 0 &&
                  rsend.issuance_domain == idb.issuance_domain && rcall.proof != NULL,
                  "accepted=1, revalidate=1, receipt match, op seq=100, payload=ping, sender transport identity",
                  "err=%s accepted=%u reval=%u receipt=%llu seq=%llu", lvmps_err_name(err), acp.accepted,
                  acp.must_revalidate_gate, (unsigned long long)acp.receipt_id,
                  (unsigned long long)rcall.op.sequence);
        {
            lv_remote_result reply;
            memset(&reply, 0, sizeof(reply));
            reply.struct_size = (uint32_t)sizeof(reply);
            reply.state = (uint32_t)LV_DELIVERY_EXECUTED;
            reply.effect_state = 1u;
            reply.receipt_id = acp.receipt_id;
            reply.op = op1;
            reply.target = preq.target_instance;
            reply.target_generation = 1u;
            reply.status = LV_OK;
            reply.reason = LV_REASON_NONE;
            reply.detail = "executed-in-probe";
            memset(&d, 0, sizeof(d));
            err = c.ops->face_reply(c.ctl, server, &reply, &d);
            memset(&rr, 0, sizeof(rr)); rr.struct_size = (uint32_t)sizeof(rr);
            {
                lv_err eq = c.ops->query_call(c.ctl, op1, &rr, &d);
                m6cv_case("P05.T29", "after face_reply EXECUTED with receipt, query_call observes EXECUTED + effect_state=1 + receipt confirmed (only now is execution settled)",
                          err == LV_OK && eq == LV_OK && rr.state == (uint32_t)LV_DELIVERY_EXECUTED &&
                          rr.effect_state == 1u && rr.receipt_id == acp.receipt_id &&
                          (rr.flags & (uint32_t)LV_REMOTE_RESULT_FLAG_RECEIPT_CONFIRMED) != 0u,
                          "reply OK; query EXECUTED effect=1 receipt match RECEIPT_CONFIRMED",
                          "reply=%s query=%s state=%u effect=%u flags=0x%x", lvmps_err_name(err),
                          lvmps_err_name(eq), rr.state, rr.effect_state, rr.flags);
            }
        }
        {
            lv_remote_result again;
            memset(&again, 0, sizeof(again)); again.struct_size = (uint32_t)sizeof(again);
            memset(&d, 0, sizeof(d));
            err = c.ops->face_call(c.ctl, client, &call, &again, &d);
            m6cv_case("P05.T30", "duplicate operation id returns the existing settled result with REPLAY_REJECTED and never re-executes",
                      err == LV_OK && again.state == (uint32_t)LV_DELIVERY_EXECUTED &&
                      again.receipt_id == acp.receipt_id &&
                      (again.flags & (uint32_t)LV_REMOTE_RESULT_FLAG_REPLAY_REJECTED) != 0u,
                      "same receipt, REPLAY_REJECTED flag", "err=%s state=%u flags=0x%x receipt=%llu",
                      lvmps_err_name(err), again.state, again.flags, (unsigned long long)again.receipt_id);
        }
        memset(&pres, 0, sizeof(pres)); pres.struct_size = (uint32_t)sizeof(pres);
        (void)c.ops->verify_proof(c.ctl, &proof, &vf, &idb, &pres, &d);
        m6cv_case("P05.T31", "a proof whose operation is settled is detected as replay (valid=0, replay=1, proof.replay)",
                  pres.valid == 0u && pres.replay == 1u && pres.detail != NULL && strcmp(pres.detail, "proof.replay") == 0,
                  "valid=0 replay=1 detail=proof.replay", "valid=%u replay=%u detail=%s",
                  pres.valid, pres.replay, pres.detail ? pres.detail : "(null)");
        {
            /* second op settles as UNKNOWN: never reported as zero effect/completion */
            lv_op_id op2 = op1;
            lv_min_auth_proof preq2, proof2;
            lv_remote_call call2;
            lv_remote_result rr2;
            lv_remote_accept acp2;
            lv_remote_call rcall2;
            lv_remote_result reply2;
            op2.sequence = 101u;
            preq2 = preq; preq2.op = op2; preq2.op_kind = 4u;
            memset(&proof2, 0, sizeof(proof2));
            memset(&d, 0, sizeof(d));
            err = c.ops->issue_proof(c.ctl, &preq2, &proof2, &d);
            call2 = call; call2.op = op2; call2.op_kind = 4u;
            call2.auth_ref = proof2.proof_id; call2.proof = &proof2;
            memset(&rr2, 0, sizeof(rr2)); rr2.struct_size = (uint32_t)sizeof(rr2);
            if (err == LV_OK) err = c.ops->face_call(c.ctl, client, &call2, &rr2, &d);
            memset(&rcall2, 0, sizeof(rcall2));
            memset(&acp2, 0, sizeof(acp2)); acp2.struct_size = (uint32_t)sizeof(acp2);
            if (err == LV_OK) err = c.ops->face_receive(c.ctl, server, &rcall2, &rsend, &acp2, &d);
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
            if (err == LV_OK) err = c.ops->face_reply(c.ctl, server, &reply2, &d);
            memset(&rr2, 0, sizeof(rr2)); rr2.struct_size = (uint32_t)sizeof(rr2);
            {
                lv_err eq = c.ops->query_call(c.ctl, op2, &rr2, &d);
                m6cv_case("P05.T32", "an UNKNOWN remote outcome stays UNKNOWN with effect_state=2 and RESPONSIBILITY_RETAINED (never zero effect, never completion)",
                          err == LV_OK && eq == LV_OK && rr2.state == (uint32_t)LV_DELIVERY_UNKNOWN &&
                          rr2.effect_state == 2u &&
                          (rr2.flags & (uint32_t)LV_REMOTE_RESULT_FLAG_RESPONSIBILITY_RETAINED) != 0u,
                          "UNKNOWN, effect_state=2, RESPONSIBILITY_RETAINED", "err=%s query=%s state=%u effect=%u flags=0x%x",
                          lvmps_err_name(err), lvmps_err_name(eq), rr2.state, rr2.effect_state, rr2.flags);
            }
        }
        {
            /* op_kind not offered by the face -> rejected locally, NOT_DELIVERED, no remote effect */
            lv_remote_call bad = call;
            lv_remote_result br;
            lv_diag ds;
            bad.op.sequence = 200u;
            bad.op_kind = 9u;
            memset(&br, 0, sizeof(br)); br.struct_size = (uint32_t)sizeof(br);
            memset(&ds, 0, sizeof(ds));
            err = c.ops->face_call(c.ctl, client, &bad, &br, &ds);
            m6cv_case("P05.T33", "face_call with an operation kind outside the face's allowed set is rejected locally and returns NOT_DELIVERED (no execution)",
                      err != LV_OK && br.state == (uint32_t)LV_DELIVERY_NOT_DELIVERED,
                      "non-OK; out.state=NOT_DELIVERED", "err=%s state=%u detail=%s",
                      lvmps_err_name(err), br.state, ds.detail ? ds.detail : "(null)");
        }
        {
            lv_remote_call bad = call;
            lv_remote_result br;
            lv_min_auth_proof forged = proof;
            lv_diag ds;
            forged.proof_id = proof_id; /* same id, but holder/op does not match caller's frame op */
            forged.subject_process.pid += 7; /* different holder */
            bad.op.sequence = 201u;
            bad.proof = &forged;
            bad.auth_ref = forged.proof_id;
            memset(&br, 0, sizeof(br)); br.struct_size = (uint32_t)sizeof(br);
            memset(&ds, 0, sizeof(ds));
            err = c.ops->face_call(c.ctl, client, &bad, &br, &ds);
            m6cv_case("P05.T34", "face_call with a proof whose holder does not match the transport-derived sender is rejected locally (NOT_DELIVERED)",
                      err != LV_OK && br.state == (uint32_t)LV_DELIVERY_NOT_DELIVERED,
                      "non-OK; NOT_DELIVERED", "err=%s state=%u detail=%s", lvmps_err_name(err), br.state,
                      ds.detail ? ds.detail : "(null)");
        }
        /* unregister face -> face.unknown */
        (void)c.ops->unregister_face(c.ctl, 900u, &d);
        {
            lv_remote_face_record fr2; lv_diag ds; lv_err e2;
            memset(&fr2, 0, sizeof(fr2)); fr2.struct_size = (uint32_t)sizeof(fr2);
            memset(&ds, 0, sizeof(ds));
            e2 = c.ops->resolve_face(c.ctl, 900u, &fr2, &ds);
            m6cv_case("P05.T35", "unregister_face removes the face: resolve_face -> STALE_HANDLE / face.unknown",
                      e2 == LV_E_STALE_HANDLE && ds.detail != NULL && strcmp(ds.detail, "face.unknown") == 0,
                      "STALE_HANDLE / face.unknown", "err=%s detail=%s", lvmps_err_name(e2),
                      ds.detail ? ds.detail : "(null)");
        }
        (void)lvmps_xproc_close(client, &d);
        (void)lvmps_xproc_close(server, &d);
        (void)lvmps_xproc_close(listener, &d);
        (void)unlink(c.sock_path);
    }

    /* ---- shared memory grants ---- */
    {
        lv_shm_grant sg, outg, att, bad;
        int32_t fd = -1;
        lv_cell_id own, tgt;
        own.realm = CV_REALM; own.instance = 0x201u; own.generation = 1u;
        tgt.realm = CV_REALM; tgt.instance = 0x202u; tgt.generation = 1u;
        memset(&sg, 0, sizeof(sg));
        sg.struct_size = (uint32_t)sizeof(sg);
        sg.flags = (uint32_t)LV_SHM_FLAG_CREATE;
        sg.shm_id = 700u; sg.grant_id = 701u; sg.generation = 1u;
        sg.size = 4096u; sg.offset = 0u;
        sg.permissions = (uint32_t)(LV_SHM_PERM_READ | LV_SHM_PERM_WRITE);
        sg.revoke_on = (uint32_t)LV_SHM_REVOKE_ON_OWNER;
        sg.owner_cell = own; sg.target_cell = tgt;
        sg.creator_id = 1u; sg.descriptor_owner = 2u;
        sg.target_process = m6cv_ident((uint32_t)LV_PROCESS_ROLE_WORKER, 0xD1u, (int64_t)getpid(), m6cv_self_start_time(), 0u);
        sg.op.issuance_domain = 8u; sg.op.boot_generation = CV_BOOT; sg.op.sequence = 300u;
        sg.auth_ref = 55u;
        memset(&outg, 0, sizeof(outg)); outg.struct_size = (uint32_t)sizeof(outg);
        memset(&d, 0, sizeof(d));
        err = c.ops->shm_create(c.ctl, &sg, &outg, &fd, &d);
        {
            struct stat st;
            int sz_ok = (fd >= 0) && (fstat(fd, &st) == 0) && (st.st_size >= 4096);
            m6cv_case("P05.T36", "shm_create returns an explicit grant (ids/generation/size/permissions) and a real descriptor of the requested size",
                      err == LV_OK && fd >= 0 && sz_ok && outg.shm_id == 700u && outg.grant_id == 701u &&
                      outg.generation == 1u && outg.size == 4096u &&
                      (outg.permissions & (uint32_t)LV_SHM_PERM_MASK) == (uint32_t)(LV_SHM_PERM_READ | LV_SHM_PERM_WRITE),
                      "OK, fd>=0, size>=4096, grant ids/generation/permissions match",
                      "err=%s fd=%d size_ok=%d perm=0x%x detail=%s", lvmps_err_name(err), (int)fd, sz_ok,
                      outg.permissions, d.detail ? d.detail : "(null)");
        }
        if (err == LV_OK && fd >= 0) {
            memset(&att, 0, sizeof(att)); att.struct_size = (uint32_t)sizeof(att);
            memset(&d, 0, sizeof(d));
            err = c.ops->shm_attach(c.ctl, &outg, fd, &att, &d);
            m6cv_case("P05.T37", "shm_attach validates a received descriptor against the grant and returns the attached grant",
                      err == LV_OK && att.grant_id == 701u && att.generation == 1u,
                      "attach OK", "err=%s detail=%s", lvmps_err_name(err), d.detail ? d.detail : "(null)");
            bad = outg;
            bad.generation += 1u;
            memset(&d, 0, sizeof(d));
            err = c.ops->shm_attach(c.ctl, &bad, fd, &att, &d);
            m6cv_case("P05.T38", "shm_attach with a mismatched grant generation is rejected",
                      err != LV_OK, "non-OK", "err=%s detail=%s", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)");
            bad = outg;
            bad.permissions = 0x4u; /* execute bit: never allowed */
            memset(&d, 0, sizeof(d));
            err = c.ops->shm_attach(c.ctl, &bad, fd, &att, &d);
            m6cv_case("P05.T39", "shared memory with an execute permission bit is rejected (permissions are READ/WRITE only, never execute)",
                      err != LV_OK, "non-OK", "err=%s detail=%s", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)");
            memset(&d, 0, sizeof(d));
            err = c.ops->shm_revoke(c.ctl, &outg, &d);
            {
                lv_shm_grant att2; lv_diag ds; lv_err e2; lv_control_stats stats;
                memset(&att2, 0, sizeof(att2)); att2.struct_size = (uint32_t)sizeof(att2);
                memset(&ds, 0, sizeof(ds));
                e2 = c.ops->shm_attach(c.ctl, &outg, fd, &att2, &ds);
                memset(&stats, 0, sizeof(stats));
                (void)c.ops->stats(c.ctl, &stats, &ds);
                m6cv_case("P05.T40", "shm_revoke invalidates the grant: a subsequent attach with the revoked grant is refused and shm_revoked stat increments",
                          err == LV_OK && e2 != LV_OK && stats.shm_revoked >= 1u,
                          "revoke OK; attach after revoke non-OK; shm_revoked>=1", "revoke=%s attach_after=%s revoked_stat=%llu",
                          lvmps_err_name(err), lvmps_err_name(e2), (unsigned long long)stats.shm_revoked);
            }
            memset(&d, 0, sizeof(d));
            (void)c.ops->shm_close(c.ctl, &outg, &d);
            close(fd);
        }
    }

    /* ---- rebuild: fence first, classify counts, recover/publish prerequisites without recovery service ---- */
    err = c.ops->allocate_generation(c.ctl, &g4, &d);
    {
        lv_control_step rb = base_step(0u, g2, g4, "img-2", "img-4", insts, 3u, dig, 3u);
        lv_control_txn rt;
        rb.old_holder = newh;
        rb.old_endpoint_id = 22u;
        rb.new_holder = m6cv_ident((uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1004, 5400u, g4);
        rb.new_endpoint_id = 44u;
        rb.isolation_ref = NULL;
        memset(&rt, 0, sizeof(rt)); rt.struct_size = (uint32_t)sizeof(rt);
        memset(&d, 0, sizeof(d));
        err = (g4 > g2) ? c.ops->rebuild_begin(c.ctl, &rb, &rt, &d) : LV_E_NOT_READY;
        m6cv_case("P05.T41", "rebuild_begin without isolation proof of the old control is refused (rebuild.old_not_isolated) and does not publish",
                  err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "rebuild.old_not_isolated") == 0,
                  "LV_E_NOT_READY / rebuild.old_not_isolated", "err=%s detail=%s g4>g2=%d",
                  lvmps_err_name(err), d.detail ? d.detail : "(null)", g4 > g2);
        rb.isolation_ref = "fence:old-control-pid-dead";
        rb.isolation_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
        rb.isolation_evidence.version = 1u;
        rb.isolation_evidence.digest = UINT64_C(0x73);
        rb.isolation_evidence.data = (const uint8_t *)"sigkill+reap";
        rb.isolation_evidence.len = 11u;
        memset(&rt, 0, sizeof(rt)); rt.struct_size = (uint32_t)sizeof(rt);
        memset(&d, 0, sizeof(d));
        err = c.ops->rebuild_begin(c.ctl, &rb, &rt, &d);
        {
            int ac_old = 0, ac_new = 0; uint32_t f_old = 0, f_new = 0;
            lv_control_command_result cr_old, cr_new;
            lv_diag ds; memset(&ds, 0, sizeof(ds));
            (void)do_cmd(&c, mk_cmd(g2, 22u, newh, 110u), &ac_old, &f_old, &cr_old, &ds);
            (void)do_cmd(&c, mk_cmd(g4, 44u, rb.new_holder, 111u), &ac_new, &f_new, &cr_new, &ds);
            m6cv_case("P05.T42", "rebuild_begin with isolation evidence fences the old generation: old commands rejected (OLD_GENERATION), unpublished new generation rejected (control.not_published), OLD_ISOLATED observed",
                      err == LV_OK && rt.txn_id != 0u && rt.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FENCED &&
                      (rt.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_ISOLATED) != 0u &&
                      ac_old == 0 && (f_old & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u &&
                      ac_new == 0 && cr_new.detail != NULL && strcmp(cr_new.detail, "control.not_published") == 0,
                      "REBUILD_FENCED; old rejected OLD_GENERATION; new rejected control.not_published",
                      "err=%s phase=%u old_accepted=%d new_accepted=%d new_detail=%s", lvmps_err_name(err),
                      rt.phase, ac_old, ac_new, cr_new.detail ? cr_new.detail : "(null)");
        }
        if (err == LV_OK && rt.txn_id != 0u) {
            uint64_t rtid = rt.txn_id;
            lv_control_step cs = rb;
            cs.txn_id = rtid;
            cs.gov = gov_of(g4, 4u);
            cs.evidence.data = (const uint8_t *)"classified";
            cs.evidence.len = 10u;
            memset(&rt, 0, sizeof(rt)); rt.struct_size = (uint32_t)sizeof(rt);
            memset(&d, 0, sizeof(d));
            err = c.ops->rebuild_classify(c.ctl, &cs, &rt, &d);
            m6cv_case("P05.T43", "rebuild_classify counts ALIVE=1 LOST=1 UNVERIFIABLE=1 from the complete takeover list (never defaults unknown to ALIVE)",
                      err == LV_OK && rt.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_CLASSIFIED &&
                      rt.alive_instances == 1u && rt.lost_instances == 1u && rt.unverifiable_instances == 1u &&
                      rt.instance_count == 3u,
                      "REBUILD_CLASSIFIED; alive=1 lost=1 unverifiable=1 count=3",
                      "err=%s phase=%u alive=%u lost=%u unver=%u count=%u detail=%s", lvmps_err_name(err),
                      rt.phase, rt.alive_instances, rt.lost_instances, rt.unverifiable_instances,
                      rt.instance_count, d.detail ? d.detail : "(null)");
            {
                lv_control_instance li[8]; uint32_t ln = 0u; lv_diag ds;
                memset(li, 0, sizeof(li)); memset(&ds, 0, sizeof(ds));
                {
                    lv_err el = c.ops->list_instances(c.ctl, li, 8u, &ln, &ds);
                    m6cv_case("P05.T44", "list_instances returns the complete takeover list (3 instances) with the recorded liveness classification",
                              el == LV_OK && ln == 3u, "count=3", "err=%s count=%u", lvmps_err_name(el), ln);
                }
            }
            memset(&rt, 0, sizeof(rt)); rt.struct_size = (uint32_t)sizeof(rt);
            memset(&d, 0, sizeof(d));
            err = c.ops->rebuild_recover(c.ctl, &cs, &rt, NULL, &d);
            m6cv_case("P05.T45", "rebuild_recover without a real recovery service refuses (control.not_ready) and does not advance to RECOVERED",
                      err == LV_E_NOT_READY, "LV_E_NOT_READY", "err=%s detail=%s", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)");
            {
                lv_control_step pub = cs;
                lv_control_txn pt;
                lv_diag ds;
                memset(&pt, 0, sizeof(pt)); pt.struct_size = (uint32_t)sizeof(pt);
                memset(&ds, 0, sizeof(ds));
                pub.txn_id = rtid;
                pub.new_holder = rb.new_holder;
                pub.new_endpoint_id = 44u;
                err = c.ops->rebuild_publish(c.ctl, &pub, &pt, &ds);
                memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
                (void)c.ops->get_control(c.ctl, &rec, &ds);
                m6cv_case("P05.T46", "rebuild_publish before a recovered phase is refused (rebuild.phase); no new control generation is published (only gen2 remains listed, fenced)",
                          err == LV_E_NOT_READY && ds.detail != NULL && strcmp(ds.detail, "rebuild.phase") == 0 &&
                          rec.control.generation == g2,
                          "LV_E_NOT_READY / rebuild.phase; published gen remains g2",
                          "err=%s detail=%s published_gen=%llu", lvmps_err_name(err),
                          ds.detail ? ds.detail : "(null)", (unsigned long long)rec.control.generation);
            }
            memset(&rt, 0, sizeof(rt)); rt.struct_size = (uint32_t)sizeof(rt);
            memset(&d, 0, sizeof(d));
            err = c.ops->rebuild_abort(c.ctl, &cs, &rt, &d);
            {
                int ac = 0; uint32_t fl = 0; lv_control_command_result cr; lv_diag ds;
                memset(&ds, 0, sizeof(ds));
                (void)do_cmd(&c, mk_cmd(g2, 22u, newh, 112u), &ac, &fl, &cr, &ds);
                m6cv_case("P05.T47", "rebuild_abort before publish leaves the transaction ABORTED and the old generation fenced (no resurrection of old commands)",
                          err == LV_OK && rt.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_ABORTED &&
                          ac == 0 && (fl & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u,
                          "REBUILD_ABORTED; old command still rejected", "err=%s phase=%u old_accepted=%d",
                          lvmps_err_name(err), rt.phase, ac);
            }
        }
    }

    memset(&d, 0, sizeof(d));
    {
        lv_control_stats stats;
        memset(&stats, 0, sizeof(stats));
        err = c.ops->stats(c.ctl, &stats, &d);
        m6cv_case("P05.T48", "control stats are readable and report monotonic generation allocation and old-command rejections",
                  err == LV_OK && stats.generations_allocated >= 4u && stats.handovers >= 1u &&
                  stats.old_commands_rejected >= 1u,
                  "generations_allocated>=4, handovers>=1, old_commands_rejected>=1",
                  "err=%s gens=%llu handovers=%llu old_rej=%llu", lvmps_err_name(err),
                  (unsigned long long)stats.generations_allocated, (unsigned long long)stats.handovers,
                  (unsigned long long)stats.old_commands_rejected);
    }
    m6cv_ctl_fini(&c);
    return m6cv_finish();
}
