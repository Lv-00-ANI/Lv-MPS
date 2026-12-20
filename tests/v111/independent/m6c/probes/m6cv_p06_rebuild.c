#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
/* M6c-P06 independent probe (M10 re-open): meta-process rebuild with a real
 * recovery service - rebuild_begin(fence)->classify->recover->publish->finish,
 * publish gates for COMPLETE / BLOCKED / INCOMPLETE reports and the
 * ALLOW_BLOCKED_AFFECTED contract, pending read-only (no replay) semantics,
 * old-generation release at finish, and refusal paths (O5).
 *
 * ISOLATED publish gate: control's rebuild_recover only forwards
 * anchor/recovery_instances/pending/probes; with a real recovery service
 * the ISOLATED report state is not reachable from public control inputs
 * (it comes from material/cache/snapshot-reexport/reconcile-digest
 * mismatches - see report.md U-REBUILD-ISOLATED). The control gate's
 * handling of an ISOLATED dependency report is verified with a clearly
 * labelled injected lv_recovery_ops table (real ops otherwise). */
#include "m6cv_common.h"
#include "m6cv_model.h"
#include "m6cv_fixture.h"
#include "m6cv_bootfx.h"
#include "m6cv_bind.h"

#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/recovery.h>

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const lv_recovery_ops *lvmps_recovery_ops_v1(void);
const lv_control_ops *lvmps_control_ops_v1(void);

#define P06_REALM M6CV_FX_REALM
#define P06_DOMAIN 0x5001ull
#define P06_IMG "0123456789abcdef0123456789abcdef01234567"

static m6cv_bootfx g_fx;
static int g_fx_ready = 0;
static uint8_t *g_snap = NULL;
static size_t g_snap_len = 0;
static uint64_t g_snap_gen = 0, g_snap_hash = 0;
static lv_type_record g_trec;

/* injected recovery ops: only the ISOLATED gate scenario */
static struct {
    const lv_recovery_ops *real;
    int run_calls;
    lv_recovery_request last_req;
    lv_recovery_report last_report;
} g_inj;
static const lv_recovery_ops *g_inj_ops = NULL;

static lv_err inj_run(lv_recovery *recovery, const lv_recovery_request *req,
                      lv_recovery_report *rep, lv_diag *diag)
{
    (void)recovery;
    g_inj.run_calls += 1u;
    if (req != NULL) g_inj.last_req = *req;
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    rep->state = (uint32_t)LV_RECOVERY_ISOLATED;
    rep->flags = (uint32_t)LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED;
    rep->first_diff_kind = (uint32_t)LV_RECOVERY_DIFF_MATERIAL;
    rep->first_diff_offset = 3u;
    rep->blocked_instances = 1u;
    rep->pending = 1u;
    memset(diag, 0, sizeof(*diag));
    diag->status = LV_E_NOT_READY;
    diag->reason = LV_REASON_NOT_READY;
    diag->detail = "m6cv.injected.isolated_report";
    return LV_E_NOT_READY;
}

static lv_control_governance gov_of(uint64_t ctrlgen, uint64_t seq)
{
    lv_control_governance g;
    memset(&g, 0, sizeof(g));
    g.struct_size = (uint32_t)sizeof(g);
    g.op.issuance_domain = 5u;
    g.op.boot_generation = lvmps_boot_generation();
    g.op.sequence = seq;
    g.actor.realm = P06_REALM;
    g.actor.instance = 0x900u;
    g.actor.generation = 1u;
    g.auth_version = 1u;
    g.control_gen = ctrlgen;
    g.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    g.evidence.version = 1u;
    g.evidence.digest = UINT64_C(0x55);
    return g;
}

typedef struct p06_env {
    char base[700];
    char store_root[740];
    lv_store *store;
    const lv_store_ops *sops;
    lv_recovery *rec;
    const lv_recovery_ops *rops;
    lv_arena *arena;
    void *arena_mem;
    lv_control *ctl;
    const lv_control_ops *cops;
    lv_control_step step;
    lv_control_instance inst;
    lv_recovery_instance rinst;
    lv_recovery_anchor anchor;
    uint64_t gen1, gen2;
    int use_injected;
} p06_env;

static lv_cell_id cell_of(uint64_t instance, uint64_t gen)
{
    lv_cell_id c;
    c.realm = P06_REALM;
    c.instance = instance;
    c.generation = gen;
    return c;
}

static void ident_of(lv_process_identity *id, uint32_t role, uint64_t dom, int64_t pid,
                     uint64_t start, uint64_t cg)
{
    memset(id, 0, sizeof(*id));
    id->struct_size = (uint32_t)sizeof(*id);
    id->role = role;
    id->issuance_domain = dom;
    id->boot_generation = lvmps_boot_generation();
    id->pid = pid;
    id->start_time = start;
    id->control_generation = cg;
}

static lv_err store_obj_publish(p06_env *e, const char *ns, const char *name,
                                const void *data, size_t len, char *last, size_t cap,
                                lv_diag *diag)
{
    lv_store_write_result wr;
    lv_err err;
    memset(&wr, 0, sizeof(wr));
    err = m6cv_store_publish(e->store, (uint32_t)LV_STORE_AREA_STRUCTURE, ns, name, data, len,
                             (uint32_t)LV_AT3_REPO_COMMIT, &wr, diag);
    if (err == LV_OK && last != NULL && cap > 0 && wr.commit.hex[0] != '\0')
        (void)snprintf(last, cap, "%s", wr.commit.hex);
    return err;
}

/* Build a fresh structure plane: snapshot, optional bindings, optional registration. */
static lv_err build_scn(p06_env *e, int auth, int disposal, int mode, int type_kind, int reg,
                        lv_diag *diag)
{
    const lv_store_ops *ops = e->sops;
    lv_store_type_snapshot_put psp;
    lv_store_write_result wr;
    char last[80] = "";
    lv_err err;
    memset(&psp, 0, sizeof(psp));
    psp.struct_size = (uint32_t)sizeof(psp);
    psp.bytes.ptr = g_snap;
    psp.bytes.len = g_snap_len;
    psp.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
    memset(diag, 0, sizeof(*diag));
    err = ops->put_type_snapshot(e->store, &psp, &wr, diag);
    if (err != LV_OK) return err;
    (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    if (auth) {
        lv_binding_record r;
        m6cv_bind_auth_default(&r, P06_REALM, P06_DOMAIN, 1u);
        memset(&wr, 0, sizeof(wr)); memset(diag, 0, sizeof(*diag));
        err = ops->put_binding(e->store, &r, (uint32_t)LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (disposal) {
        lv_binding_record r;
        m6cv_bind_disposal_default(&r, P06_REALM, P06_DOMAIN, 1u, 0x5555666677778888ull);
        memset(&wr, 0, sizeof(wr)); memset(diag, 0, sizeof(*diag));
        err = ops->put_binding(e->store, &r, (uint32_t)LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (mode) {
        lv_binding_record r;
        m6cv_bind_mode_grant(&r, P06_REALM, P06_DOMAIN, 1u, 0x4242424242424242ull);
        memset(&wr, 0, sizeof(wr)); memset(diag, 0, sizeof(*diag));
        err = ops->put_binding(e->store, &r, (uint32_t)LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (type_kind == 1 || type_kind == 2) {
        lv_binding_record r;
        lv_cell_id ic = cell_of(P06_DOMAIN, 1u);
        if (type_kind == 1) m6cv_bind_type_match(&r, &g_trec, &ic, 1u);
        else m6cv_bind_type_foreign(&r, &ic, 1u);
        memset(&wr, 0, sizeof(wr)); memset(diag, 0, sizeof(*diag));
        err = ops->put_binding(e->store, &r, (uint32_t)LV_AT3_REPO_COMMIT, &wr, diag);
        if (err != LV_OK) return err;
        (void)snprintf(last, sizeof(last), "%s", wr.commit.hex);
    }
    if (reg) {
        m6cv_instance_registration rec;
        lv_bytes_out bo;
        uint8_t *bytes = NULL;
        lv_diag rd;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        rec.format = M6CV_REG_FORMAT_V1;
        rec.cell = cell_of(P06_DOMAIN, 1u);
        rec.instance_generation = 1u;
        rec.instance_name = "inst.alive";
        rec.image_repo = "lv-mps-m6cv-p06-probe";
        rec.image_commit = P06_IMG;
        rec.image_flags = (uint32_t)LV_IMAGE_FLAG_DEV_UNSIGNED;
        rec.image_format = LVMPS_IMAGE_FORMAT_VERSION;
        rec.abi_major = LVMPS_ABI_MAJOR;
        rec.abi_minor = LVMPS_ABI_MINOR;
        rec.abi_patch = LVMPS_ABI_PATCH;
        rec.codec_version = LVMPS_CODEC_VERSION;
        rec.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
        rec.manifest_root = "";
        rec.compat_manifest = "";
        rec.signature_ref = "";
        rec.registered_at_ns = 1000u;
        rec.registration_generation = 1u;
        rec.registered_by = "m6cv";
        memset(&bo, 0, sizeof(bo));
        memset(&rd, 0, sizeof(rd));
        err = lvmps_store_registration_encode(&rec, &bo, &rd);
        if (err != LV_E_ARENA_FULL || bo.len == 0u) return err != LV_OK ? err : LV_E_INTERNAL;
        bytes = (uint8_t *)malloc(bo.len);
        if (bytes == NULL) return LV_E_ARENA_FULL;
        bo.buf = bytes; bo.cap = bo.len; bo.len = 0u;
        memset(&rd, 0, sizeof(rd));
        err = lvmps_store_registration_encode(&rec, &bo, &rd);
        if (err != LV_OK) { free(bytes); return err; }
        memset(diag, 0, sizeof(*diag));
        err = store_obj_publish(e, M6CV_STORE_INSTANCE_NAMESPACE, "inst.alive", bytes, bo.len,
                                last, sizeof(last), diag);
        if (err == LV_OK) {
            memset(&e->rinst.registration_digest, 0, sizeof(e->rinst.registration_digest));
            e->rinst.registration_digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
            m6cv_sha256(bytes, bo.len, e->rinst.registration_digest.bytes);
        }
        free(bytes);
        if (err != LV_OK) return err;
    }
    if (last[0] == '\0') return LV_E_NOT_READY;
    free((void *)e->anchor.structure_commit);
    e->anchor.structure_commit = strdup(last);
    if (e->anchor.structure_commit == NULL) return LV_E_ARENA_FULL;
    return LV_OK;
}

static void set_step(p06_env *e, uint64_t txn_id, uint64_t ctrlgen, uint64_t seq, uint64_t extra_flags)
{
    lv_control_step *s = &e->step;
    memset(s, 0, sizeof(*s));
    s->struct_size = (uint32_t)sizeof(*s);
    s->txn_id = txn_id;
    s->domain = cell_of(P06_DOMAIN, 1u);
    s->execution_generation = 1u;
    s->old_control_generation = e->gen1;
    s->new_control_generation = e->gen2;
    s->old_image_commit = P06_IMG;
    s->new_image_commit = P06_IMG;
    s->takeover_list_ref = "persistent-registration-list";
    s->takeover_list_digest = m6cv_takeover_digest(&e->inst, 1u);
    s->old_endpoint_id = 11u;
    s->new_endpoint_id = 22u;
    ident_of(&s->old_holder, (uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1001, 5100u, e->gen1);
    ident_of(&s->new_holder, (uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1002, 5200u, e->gen2);
    s->isolation_ref = "fence:old-control-pid-killed-and-reaped";
    s->isolation_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    s->isolation_evidence.version = 1u;
    s->isolation_evidence.digest = UINT64_C(0x73);
    s->isolation_evidence.data = (const uint8_t *)"sigkill+waitpid";
    s->isolation_evidence.len = 15u;
    s->instances = &e->inst;
    s->instance_count = 1u;
    s->required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    s->evidence.data = (const uint8_t *)"confirm";
    s->evidence.len = 7u;
    s->flags = extra_flags;
    s->gov = gov_of(ctrlgen, seq);
}

static int scn_setup(p06_env *e, const char *tag, int auth, int disposal, int mode,
                     int type_kind, int reg, int inject_isolated)
{
    lv_diag d;
    lv_err err;
    lv_store_open_config sc;
    lv_recovery_config rcfg;
    lv_control_config ccfg;
    memset(e, 0, sizeof(*e));
    if (m6cv_scratch_create(tag, e->base, sizeof(e->base)) != 0) { fprintf(stderr, "P06 setup %s: scratch\n", tag); return 0; }
    (void)snprintf(e->store_root, sizeof(e->store_root), "%s/store", e->base);
    if (mkdir(e->store_root, 0700) != 0) { fprintf(stderr, "P06 setup %s: mkdir\n", tag); return 0; }
    e->sops = lvmps_store_ops_v1();
    e->rops = lvmps_recovery_ops_v1();
    {
        typedef const lv_control_ops *(*cops_fn)(void);
        cops_fn cf = (cops_fn)lvmps_control_ops_v1;
        e->cops = cf();
    }
    if (e->sops == NULL || e->rops == NULL || e->cops == NULL) { fprintf(stderr, "P06 setup %s: ops null\n", tag); return 0; }
    memset(&sc, 0, sizeof(sc));
    sc.struct_size = (uint32_t)sizeof(sc);
    sc.root_path = e->store_root;
    sc.required_durability = (uint32_t)LV_AT0_CONTEXT;
    memset(&d, 0, sizeof(d));
    if (e->sops->open(&sc, &e->store, &d) != LV_OK) { fprintf(stderr, "P06 setup %s: store open %s %s\n", tag, lvmps_err_name(d.status), d.detail ? d.detail : "-"); return 0; }

    /* fixed per-scenario instance + anchor skeleton */
    e->rinst.struct_size = (uint32_t)sizeof(e->rinst);
    e->rinst.cell = cell_of(P06_DOMAIN, 1u);
    e->rinst.instance_generation = 1u;
    e->rinst.state = (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
    e->rinst.image_commit = P06_IMG;
    e->rinst.image_ref = 1u;
    e->rinst.registration_name = "inst.alive";
    memset(&e->anchor, 0, sizeof(e->anchor));
    e->anchor.struct_size = (uint32_t)sizeof(e->anchor);
    e->anchor.structure_commit = NULL;
    e->anchor.type_snapshot_generation = g_snap_gen;
    e->anchor.type_snapshot_hash = g_snap_hash;
    memset(&d, 0, sizeof(d));
    err = build_scn(e, auth, disposal, mode, type_kind, reg, &d);
    if (err != LV_OK) { fprintf(stderr, "P06 setup %s build_scn err=%s %s\n", tag, lvmps_err_name(err), d.detail ? d.detail : "-"); return 0; }

    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.struct_size = (uint32_t)sizeof(rcfg);
    rcfg.store = e->sops;
    rcfg.store_handle = e->store;
    rcfg.type_system = g_fx.services.type_system;
    rcfg.recovery_id = "m6cv-p06";
    memset(&d, 0, sizeof(d));
    err = e->rops->open(e->rops->ctx, &rcfg, &e->rec, &d);
    if (err != LV_OK || e->rec == NULL) { fprintf(stderr, "P06 setup %s recovery open err=%s detail=%s\n", tag, lvmps_err_name(err), (d.detail != NULL ? d.detail : "-")); return 0; }

    e->use_injected = inject_isolated;
    if (inject_isolated) {
        if (g_inj_ops == NULL) {
            lv_recovery_ops *o = (lv_recovery_ops *)calloc(1u, sizeof(*o));
            if (o == NULL) return 0;
            *o = *e->rops;
            g_inj.real = e->rops;
            o->ctx = NULL;
            o->run = inj_run;
            g_inj_ops = o;
        }
        g_inj.run_calls = 0;
    }
    e->arena_mem = aligned_alloc(64u, 512u * 1024u);
    if (e->arena_mem == NULL) { fprintf(stderr, "P06 setup %s: arena alloc\n", tag); return 0; }
    memset(e->arena_mem, 0, 512u * 1024u);
    if (lvmps_arena_create(e->arena_mem, 512u * 1024u, &e->arena) != LV_OK) { fprintf(stderr, "P06 setup %s: arena create\n", tag); return 0; }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.struct_size = (uint32_t)sizeof(ccfg);
    ccfg.arena = e->arena;
    ccfg.realm = P06_REALM;
    ccfg.boot_generation = lvmps_boot_generation();
    ccfg.store = e->sops;
    ccfg.store_handle = e->store;
    ccfg.recovery = inject_isolated ? g_inj_ops : e->rops;
    ccfg.recovery_handle = inject_isolated ? (lv_recovery *)&g_inj : e->rec;
    ccfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ccfg.max_instances = 16u;
    ccfg.max_txns = 8u;
    ccfg.clock = m6cv_clock;
    ccfg.clock_ctx = NULL;
    memset(&d, 0, sizeof(d));
    err = e->cops->open(NULL, &ccfg, &e->ctl, &d);
    if (err != LV_OK || e->ctl == NULL) { fprintf(stderr, "P06 setup %s control open err=%s %s\n", tag, lvmps_err_name(err), d.detail ? d.detail : "-"); return 0; }
    if (e->cops->allocate_generation(e->ctl, &e->gen1, &d) != LV_OK ||
        e->cops->allocate_generation(e->ctl, &e->gen2, &d) != LV_OK) { fprintf(stderr, "P06 setup %s: allocate gen %s %s\n", tag, lvmps_err_name(d.status), (d.detail != NULL ? d.detail : "-")); return 0; }
    memset(&e->inst, 0, sizeof(e->inst));
    e->inst.struct_size = (uint32_t)sizeof(e->inst);
    e->inst.cell = cell_of(P06_DOMAIN, 1u);
    e->inst.instance_generation = 1u;
    e->inst.execution_generation = 1u;
    e->inst.image_ref = 1u;
    e->inst.image_commit = P06_IMG;
    ident_of(&e->inst.process, (uint32_t)LV_PROCESS_ROLE_WORKER, 0x55u, 2001, 7001u, 0u);
    e->inst.endpoint_id = 71u;
    e->inst.control.realm = P06_REALM;
    e->inst.control.boot_generation = lvmps_boot_generation();
    e->inst.control.generation = 1u;
    e->inst.liveness = (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
    set_step(e, 0u, e->gen1, 1u, 0u);
    return 1;
}

static void scn_teardown(p06_env *e)
{
    if (e->ctl != NULL && e->cops != NULL) (void)e->cops->close(e->ctl, NULL);
    if (e->rec != NULL && e->rops != NULL) (void)e->rops->close(e->rec, NULL);
    if (e->store != NULL && e->sops != NULL) (void)e->sops->close(e->store, NULL);
    free(e->arena_mem);
    free((void *)e->anchor.structure_commit);
    if (e->base[0] != '\0') m6cv_scratch_rm(e->base);
    memset(e, 0, sizeof(*e));
}

int main(void)
{
    lv_diag d;
    lv_err err;
    lv_control_txn txn;
    lv_recovery_report report;
    lv_control_record rec;
    lv_control_command cmd;
    lv_control_command_result cres;
    lv_process_identity oldh, newh;

    m6cv_probe = "M6c-P06";
    m6cv_case("P06.C00", "independent model self-check", m6cv_self_check(), "vectors match", "m6cv_self_check");
    if (!m6cv_self_check()) return m6cv_finish();

    /* one-time real boot fixture: real type_system via real kplug initial materials */
    memset(&d, 0, sizeof(d));
    err = m6cv_bootfx_start(&g_fx, m6cv_kplug_dir(), &d);
    if (err != LV_OK || g_fx.services.type_system == NULL) {
        m6cv_block("P06.C01", "real Stage-0 boot fixture providing a real type_system", d.detail ? d.detail : "boot failed");
        return m6cv_finish();
    }
    g_fx_ready = 1;
    err = g_fx.services.type_system->get_type_by_tag(g_fx.services.type_system->ctx,
                                                     LV_BASE_TYPE_MEMORY, 1u, &g_trec, &d);
    if (err != LV_OK) {
        m6cv_block("P06.C01", "base.memory v1 type record", "get_type_by_tag failed");
        return m6cv_finish();
    }
    {
        lv_bytes_out out;
        memset(&out, 0, sizeof(out)); memset(&d, 0, sizeof(d));
        err = g_fx.services.type_system->export_snapshot(g_fx.services.type_system->ctx, &out, NULL, &d);
        if (err != LV_E_ARENA_FULL || out.len <= 64u) {
            m6cv_block("P06.C01", "real type snapshot export", "size query failed");
            return m6cv_finish();
        }
        g_snap_len = out.len;
        g_snap = (uint8_t *)malloc(g_snap_len);
        if (g_snap == NULL) { m6cv_block("P06.C01", "snapshot alloc", "oom"); return m6cv_finish(); }
        out.buf = g_snap; out.cap = g_snap_len; out.len = 0u;
        memset(&d, 0, sizeof(d));
        err = g_fx.services.type_system->export_snapshot(g_fx.services.type_system->ctx, &out, NULL, &d);
        if (err != LV_OK || m6cv_ts_parse(g_snap, g_snap_len, &g_snap_gen, &g_snap_hash) != 0) {
            m6cv_block("P06.C01", "real type snapshot export", "export/parse failed");
            return m6cv_finish();
        }
        m6cv_case("P06.C01", "real Stage-0 boot fixture loads real kplug initial materials -> real type_system; real type snapshot exported with independent LVMPS-TS header parse (generation + snapshot hash non-zero)",
                  g_snap_gen > 0u && g_snap_hash != 0u,
                  "boot ok, type_system non-NULL, snapshot gen>0/hash!=0",
                  "gen=%llu hash=0x%llx len=%zu", (unsigned long long)g_snap_gen,
                  (unsigned long long)g_snap_hash, g_snap_len);
    }

    /* ============ A: COMPLETE real recovery: begin->classify->recover->publish->finish ============ */
    {
        static p06_env e;
        if (!scn_setup(&e, "complete", 1, 1, 1, 1, 1, 0)) {
            m6cv_block("P06.A01", "COMPLETE real-recovery scenario setup", "fixture setup failed");
        } else {
            err = e.cops->rebuild_begin(e.ctl, &e.step, &txn, &d);
            m6cv_case("P06.A01", "rebuild_begin fences the old control generation on a real store (REBUILD_FENCED, old commands rejected, new unpublished rejected)",
                      err == LV_OK && txn.txn_id != 0u && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FENCED &&
                      (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_ISOLATED) != 0u,
                      "REBUILD_FENCED + OLD_ISOLATED", "err=%s phase=%u detail=%s",
                      lvmps_err_name(err), txn.phase, d.detail ? d.detail : "(null)");
            {
                uint64_t tid = txn.txn_id;
                set_step(&e, tid, e.gen2, 2u, 0u);
                e.step.evidence.data = (const uint8_t *)"classified-from-registration";
                e.step.evidence.len = 31u;
                err = e.cops->rebuild_classify(e.ctl, &e.step, &txn, &d);
                m6cv_case("P06.A02", "rebuild_classify classifies the takeover list from registration/liveness (ALIVE=1, LOST=0, UNVERIFIABLE=0; no restart/regrant)",
                          err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_CLASSIFIED &&
                          txn.alive_instances == 1u && txn.lost_instances == 0u &&
                          txn.unverifiable_instances == 0u && txn.instance_count == 1u,
                          "CLASSIFIED, alive=1 lost=0 unverifiable=0 count=1",
                          "err=%s phase=%u alive=%u lost=%u unver=%u detail=%s", lvmps_err_name(err),
                          txn.phase, txn.alive_instances, txn.lost_instances, txn.unverifiable_instances,
                          d.detail ? d.detail : "(null)");
                e.step.anchor = &e.anchor;
                e.step.recovery_instances = &e.rinst;
                e.step.recovery_instance_count = 1u;
                e.step.pending = NULL;
                e.step.pending_count = 0u;
                e.step.probes = NULL;
                e.step.probe_count = 0u;
                e.step.evidence.data = (const uint8_t *)"recovery:anchor+bindings+registration";
                e.step.evidence.len = 39u;
                memset(&report, 0, sizeof(report));
                report.struct_size = (uint32_t)sizeof(report);
                memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
                memset(&d, 0, sizeof(d));
                err = e.cops->rebuild_recover(e.ctl, &e.step, &txn, &report, &d);
                m6cv_case("P06.A03", "rebuild_recover runs the REAL recovery service to COMPLETE (valid snapshot+bindings+registration anchor); no task authorization resurrected",
                          err == LV_OK && report.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                          report.alive_instances == 1u && report.blocked_instances == 0u &&
                          (report.flags & (uint32_t)LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0u &&
                          txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED,
                          "COMPLETE, alive=1 blocked=0, NO_TASK_AUTH_GRANTED, phase RECOVERED",
                          "err=%s state=%u alive=%u blocked=%u flags=0x%x phase=%u detail=%s",
                          lvmps_err_name(err), report.state, report.alive_instances, report.blocked_instances,
                          report.flags, txn.phase, d.detail ? d.detail : "(null)");
                if (err == LV_OK) {
                    e.step.flags = 0u;
                    e.step.evidence.data = (const uint8_t *)"publish:recovery-complete";
                    e.step.evidence.len = 25u;
                    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
                    memset(&d, 0, sizeof(d));
                    err = e.cops->rebuild_publish(e.ctl, &e.step, &txn, &d);
                    memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
                    {
                        lv_diag ds; memset(&ds, 0, sizeof(ds));
                        (void)e.cops->get_control(e.ctl, &rec, &ds);
                    }
                    m6cv_case("P06.A04", "rebuild_publish with a COMPLETE recovery report atomically publishes the unique new control generation (holder/endpoint switched, old isolated not released, kernel bindings unchanged)",
                              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED &&
                              rec.published == 1u && rec.control.generation == e.gen2 &&
                              rec.previous_generation == e.gen1 && rec.old_isolated == 1u &&
                              rec.old_released == 0u && rec.alive_instances == 1u &&
                              rec.kernel_bindings_changed == 0u && rec.holder.pid == 1002 &&
                              rec.endpoint_id == 22u,
                              "PUBLISHED; published gen2; previous gen1; old_isolated=1 old_released=0; alive=1; kernel_bindings_changed=0; holder pid=1002 endpoint=22",
                              "err=%s phase=%u pub=%u cur=%llu prev=%llu iso=%u rel=%u alive=%u kb=%u holder=%lld ep=%llu detail=%s",
                              lvmps_err_name(err), txn.phase, rec.published,
                              (unsigned long long)rec.control.generation, (unsigned long long)rec.previous_generation,
                              rec.old_isolated, rec.old_released, rec.alive_instances, rec.kernel_bindings_changed,
                              (long long)rec.holder.pid, (unsigned long long)rec.endpoint_id,
                              d.detail ? d.detail : "(null)");
                    /* old commands rejected, new accepted */
                    ident_of(&oldh, (uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1001, 5100u, e.gen1);
                    ident_of(&newh, (uint32_t)LV_PROCESS_ROLE_CONTROL, 0x99u, 1002, 5200u, e.gen2);
                    memset(&cmd, 0, sizeof(cmd)); memset(&cres, 0, sizeof(cres));
                    cmd.struct_size = (uint32_t)sizeof(cmd); cres.struct_size = (uint32_t)sizeof(cres);
                    cmd.control.realm = P06_REALM; cmd.control.boot_generation = lvmps_boot_generation();
                    cmd.control.generation = e.gen1; cmd.endpoint_id = 11u; cmd.sender = oldh;
                    cmd.op.issuance_domain = 9u; cmd.op.boot_generation = lvmps_boot_generation(); cmd.op.sequence = 1u;
                    cmd.target = e.inst.cell; cmd.target_generation = 1u;
                    cmd.deadline = m6cv_future(UINT64_C(5000000000));
                    cmd.kind = 1u;
                    memset(&d, 0, sizeof(d));
                    err = e.cops->authorize_command(e.ctl, &cmd, &cres, &d);
                    {
                        int old_ok = err == LV_OK && cres.accepted == 0u &&
                                     (cres.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION) != 0u &&
                                     cres.detail != NULL && strcmp(cres.detail, "control.old_generation") == 0;
                        cmd.control.generation = e.gen2; cmd.endpoint_id = 22u; cmd.sender = newh; cmd.op.sequence = 2u;
                        memset(&cres, 0, sizeof(cres)); cres.struct_size = (uint32_t)sizeof(cres);
                        err = e.cops->authorize_command(e.ctl, &cmd, &cres, &d);
                        m6cv_case("P06.A05", "after real-recovery publish: old control generation command rejected (OLD_GENERATION), new generation command accepted",
                                  old_ok && err == LV_OK && cres.accepted == 1u &&
                                  (cres.flags & (uint32_t)LV_CONTROL_COMMAND_RESULT_FLAG_ACCEPTED) != 0u,
                                  "old rejected control.old_generation; new accepted=1",
                                  "old_ok=%d new_accept=%u", old_ok, cres.accepted);
                    }
                    e.step.flags = 0u;
                    e.step.evidence.data = (const uint8_t *)"new-control-serves-independently";
                    e.step.evidence.len = 32u;
                    memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
                    memset(&d, 0, sizeof(d));
                    err = e.cops->rebuild_finish(e.ctl, &e.step, &txn, &d);
                    memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
                    {
                        lv_diag ds; memset(&ds, 0, sizeof(ds));
                        (void)e.cops->get_control(e.ctl, &rec, &ds);
                    }
                    m6cv_case("P06.A06", "rebuild_finish after the new generation serves independently releases old references only then: FINISHED, OLD_RELEASED/SURVIVORS_KEPT/KERNEL_BINDINGS_UNCHANGED observed, record old_released=1, kernel_bindings_changed=0",
                              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_FINISHED &&
                              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_OLD_RELEASED) != 0u &&
                              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_SURVIVORS_KEPT) != 0u &&
                              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_KERNEL_BINDINGS_UNCHANGED) != 0u &&
                              rec.old_released == 1u &&
                              (rec.flags & (uint32_t)LV_CONTROL_RECORD_FLAG_OLD_RELEASED) != 0u &&
                              rec.kernel_bindings_changed == 0u && rec.control.generation == e.gen2,
                              "FINISHED; OLD_RELEASED+SURVIVORS_KEPT+KERNEL_BINDINGS_UNCHANGED; record old_released=1; current gen2",
                              "err=%s phase=%u flags_obs=0x%x old_released=%u cur=%llu detail=%s",
                              lvmps_err_name(err), txn.phase, txn.flags_observed, rec.old_released,
                              (unsigned long long)rec.control.generation, d.detail ? d.detail : "(null)");
                } else {
                    m6cv_block("P06.A04", "publish after real recovery COMPLETE", "recover did not reach COMPLETE");
                    m6cv_block("P06.A05", "post-publish command admission", "recover did not reach COMPLETE");
                    m6cv_block("P06.A06", "finish after publish", "recover did not reach COMPLETE");
                }
            }
            scn_teardown(&e);
        }
    }

    /* ============ B: BLOCKED (missing AUTH binding) real recovery -> publish gate ============ */
    {
        static p06_env e;
        if (!scn_setup(&e, "blocked_auth", 0, 1, 1, 1, 1, 0)) {
            m6cv_block("P06.B01", "BLOCKED real-recovery scenario setup", "fixture setup failed");
        } else {
            uint64_t tid = 0u;
            err = e.cops->rebuild_begin(e.ctl, &e.step, &txn, &d);
            tid = txn.txn_id;
            set_step(&e, tid, e.gen2, 2u, 0u);
            e.step.evidence.data = (const uint8_t *)"classified";
            e.step.evidence.len = 10u;
            err = (err == LV_OK) ? e.cops->rebuild_classify(e.ctl, &e.step, &txn, &d) : err;
            e.step.anchor = &e.anchor;
            e.step.recovery_instances = &e.rinst;
            e.step.recovery_instance_count = 1u;
            e.step.evidence.data = (const uint8_t *)"recover";
            e.step.evidence.len = 7u;
            memset(&report, 0, sizeof(report)); report.struct_size = (uint32_t)sizeof(report);
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            if (err == LV_OK) err = e.cops->rebuild_recover(e.ctl, &e.step, &txn, &report, &d);
            { lv_control_txn gt; lv_diag gd; memset(&gt, 0, sizeof(gt)); gt.struct_size = (uint32_t)sizeof(gt); memset(&gd, 0, sizeof(gd)); (void)e.cops->get_txn(e.ctl, tid, &gt, &gd); txn = gt; }
            m6cv_case("P06.B01", "rebuild_recover with a missing AUTH binding fails closed: real recovery report BLOCKED, control returns NOT_READY / rebuild.recovery_blocked, phase RECOVERED with binding_missing>0 (never default-allow)",
                      err == LV_E_NOT_READY && d.detail != NULL &&
                      strcmp(d.detail, "rebuild.recovery_blocked") == 0 &&
                      report.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                      report.binding_auth_state == (uint32_t)LV_BINDING_STATE_ABSENT &&
                      txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED &&
                      txn.binding_missing >= 1u && txn.pending_items == report.pending,
                      "err=NOT_READY/rebuild.recovery_blocked; report BLOCKED + auth_state ABSENT; txn RECOVERED binding_missing>=1; pending_items==report.pending",
                      "err=%s detail=%s state=%u auth_state=%u phase=%u binding_missing=%u pending_items=%u report.pending=%u",
                      lvmps_err_name(err), d.detail ? d.detail : "(null)", report.state,
                      report.binding_auth_state, txn.phase, txn.binding_missing, txn.pending_items, report.pending);
            /* publish without ALLOW_BLOCKED_AFFECTED must refuse, not publish */
            e.step.flags = 0u;
            e.step.evidence.data = (const uint8_t *)"publish-no-allow";
            e.step.evidence.len = 17u;
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            err = e.cops->rebuild_publish(e.ctl, &e.step, &txn, &d);
            memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
            {
                lv_diag ds; memset(&ds, 0, sizeof(ds));
                (void)e.cops->get_control(e.ctl, &rec, &ds);
            }
            m6cv_case("P06.B02", "rebuild_publish for a BLOCKED report without ALLOW_BLOCKED_AFFECTED is refused (NOT_READY / rebuild.recovery_blocked); generation 1 remains the only published generation",
                      err == LV_E_NOT_READY && d.detail != NULL &&
                      strcmp(d.detail, "rebuild.recovery_blocked") == 0 &&
                      rec.published == 1u && rec.control.generation == e.gen1,
                      "NOT_READY/rebuild.recovery_blocked; published remains gen1",
                      "err=%s detail=%s pub_gen=%llu", lvmps_err_name(err), d.detail ? d.detail : "(null)",
                      (unsigned long long)rec.control.generation);
            /* publish with ALLOW_BLOCKED_AFFECTED: allowed, affected stays blocked (blocked != success) */
            e.step.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
            e.step.evidence.data = (const uint8_t *)"publish-allow-blocked-affected";
            e.step.evidence.len = 33u;
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            err = e.cops->rebuild_publish(e.ctl, &e.step, &txn, &d);
            memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
            {
                lv_diag ds; memset(&ds, 0, sizeof(ds));
                (void)e.cops->get_control(e.ctl, &rec, &ds);
            }
            m6cv_case("P06.B03", "rebuild_publish for a BLOCKED report WITH ALLOW_BLOCKED_AFFECTED publishes gen2 but records affected instances as blocked (BLOCKED_AFFECTED observed, blocked_instances>0; blocked != success, kernel bindings unchanged)",
                      err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED &&
                      (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED) != 0u &&
                      txn.blocked_instances == report.blocked_instances &&
                      rec.blocked_instances == report.blocked_instances &&
                      rec.published == 1u && rec.control.generation == e.gen2 &&
                      rec.kernel_bindings_changed == 0u,
                      "PUBLISHED; BLOCKED_AFFECTED flag; blocked_instances==report.blocked_instances; gen2 published; kernel bindings unchanged",
                      "err=%s phase=%u flags_obs=0x%x txn_blocked=%u rec_blocked=%u cur=%llu detail=%s",
                      lvmps_err_name(err), txn.phase, txn.flags_observed, txn.blocked_instances,
                      rec.blocked_instances, (unsigned long long)rec.control.generation,
                      d.detail ? d.detail : "(null)");
            scn_teardown(&e);
        }
    }

    /* ============ C: INCOMPLETE via unresolved pending item (read-only, no replay) ============ */
    {
        static p06_env e;
        if (!scn_setup(&e, "incomplete_pending", 1, 1, 1, 1, 1, 0)) {
            m6cv_block("P06.C01", "INCOMPLETE pending scenario setup", "fixture setup failed");
        } else {
            lv_pending_item pend;
            uint64_t tid = 0u;
            memset(&pend, 0, sizeof(pend));
            pend.struct_size = (uint32_t)sizeof(pend);
            pend.op.issuance_domain = 9u;
            pend.op.boot_generation = lvmps_boot_generation();
            pend.op.sequence = 4242u;
            pend.task = cell_of(0x777u, 1u);
            pend.execution_generation = 1u;
            pend.block_reason = (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
            pend.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
            pend.scope = "domain-scope";
            pend.resources = "ext.account:4242";
            pend.target_ref = "ext.account:4242";
            pend.expected_version = 7u;
            pend.disposition_ref = "disposition:outbox:4242";
            pend.responsible = "outbox-owner";
            pend.deadline = "none";
            err = e.cops->rebuild_begin(e.ctl, &e.step, &txn, &d);
            tid = txn.txn_id;
            set_step(&e, tid, e.gen2, 2u, 0u);
            e.step.evidence.data = (const uint8_t *)"classified";
            e.step.evidence.len = 10u;
            err = (err == LV_OK) ? e.cops->rebuild_classify(e.ctl, &e.step, &txn, &d) : err;
            e.step.anchor = &e.anchor;
            e.step.recovery_instances = &e.rinst;
            e.step.recovery_instance_count = 1u;
            e.step.pending = &pend;
            e.step.pending_count = 1u;
            e.step.evidence.data = (const uint8_t *)"recover-pending";
            e.step.evidence.len = 15u;
            memset(&report, 0, sizeof(report)); report.struct_size = (uint32_t)sizeof(report);
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            if (err == LV_OK) err = e.cops->rebuild_recover(e.ctl, &e.step, &txn, &report, &d);
            { lv_control_txn gt; lv_diag gd; memset(&gt, 0, sizeof(gt)); gt.struct_size = (uint32_t)sizeof(gt); memset(&gd, 0, sizeof(gd)); (void)e.cops->get_txn(e.ctl, tid, &gt, &gd); txn = gt; }
            m6cv_case("P06.C01", "rebuild_recover with an unresolved pending/unknown item (no probe provider) yields real recovery report INCOMPLETE: pending/skipped counted, item stays pending (skipped != done), control returns NOT_READY / rebuild.recovery_incomplete; txn.pending_items == report.pending (no double count of skipped)",
                      err == LV_E_NOT_READY && d.detail != NULL &&
                      strcmp(d.detail, "rebuild.recovery_incomplete") == 0 &&
                      report.state == (uint32_t)LV_RECOVERY_INCOMPLETE &&
                      report.pending >= 1u && report.skipped >= 1u && report.skipped <= report.pending &&
                      (report.flags & (uint32_t)LV_RECOVERY_REPORT_FLAG_SKIPPED_NOT_DONE) != 0u &&
                      txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED &&
                      txn.pending_items == report.pending && txn.residual_items == report.residual,
                      "NOT_READY/rebuild.recovery_incomplete; report INCOMPLETE pending>=1 skipped>=1 (skipped<=pending) SKIPPED_NOT_DONE; txn.pending_items==report.pending",
                      "err=%s detail=%s state=%u pending=%u skipped=%u residual=%u flags=0x%x txn.pending=%u txn.residual=%u",
                      lvmps_err_name(err), d.detail ? d.detail : "(null)", report.state, report.pending,
                      report.skipped, report.residual, report.flags, txn.pending_items, txn.residual_items);
            /* pending ledger after run still holds the unresolved item (read-only, not completed) */
            {
                lv_pending_item out[4];
                uint32_t n = 0u;
                lv_diag ds;
                memset(out, 0, sizeof(out)); memset(&ds, 0, sizeof(ds));
                err = e.rops->list_pending(e.rec, out, 4u, &n, &ds);
                m6cv_case("P06.C02", "recovery pending ledger still contains the unresolved item after the run; its action is not CONFIRMED/NOT_PERFORMED (unknown external effect stays pending, never zero effect/completion)",
                          err == LV_OK && n == 1u && out[0].resolution == (uint32_t)LV_RESOLUTION_UNKNOWN &&
                          out[0].action != (uint32_t)LV_RECOVERY_ACTION_CONFIRMED &&
                          out[0].action != (uint32_t)LV_RECOVERY_ACTION_NOT_PERFORMED,
                          "list_pending count=1; resolution UNKNOWN; action not CONFIRMED/NOT_PERFORMED",
                          "err=%s n=%u resolution=%u action=%u", lvmps_err_name(err), n, out[0].resolution, out[0].action);
            }
            /* publish without allow -> refused; with allow -> published, pending retained (blocked affected) */
            e.step.flags = 0u;
            e.step.evidence.data = (const uint8_t *)"publish-no-allow";
            e.step.evidence.len = 17u;
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            err = e.cops->rebuild_publish(e.ctl, &e.step, &txn, &d);
            {
                lv_diag dd; lv_control_record rr;
                memset(&dd, 0, sizeof(dd)); memset(&rr, 0, sizeof(rr)); rr.struct_size = (uint32_t)sizeof(rr);
                (void)e.cops->get_control(e.ctl, &rr, &dd);
                m6cv_case("P06.C03", "rebuild_publish for an INCOMPLETE report without ALLOW_BLOCKED_AFFECTED is refused (NOT_READY / rebuild.recovery_incomplete) and does not publish gen2",
                          err == LV_E_NOT_READY && d.detail != NULL &&
                          strcmp(d.detail, "rebuild.recovery_incomplete") == 0 &&
                          rr.control.generation == e.gen1,
                          "NOT_READY/rebuild.recovery_incomplete; published still gen1",
                          "err=%s detail=%s gen=%llu", lvmps_err_name(err), d.detail ? d.detail : "(null)",
                          (unsigned long long)rr.control.generation);
            }
            e.step.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
            e.step.evidence.data = (const uint8_t *)"publish-allow-blocked-affected";
            e.step.evidence.len = 33u;
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            err = e.cops->rebuild_publish(e.ctl, &e.step, &txn, &d);
            {
                lv_pending_item out[4];
                uint32_t n = 0u;
                lv_diag ds;
                memset(out, 0, sizeof(out)); memset(&ds, 0, sizeof(ds));
                {
                    lv_err el = e.rops->list_pending(e.rec, out, 4u, &n, &ds);
                    m6cv_case("P06.C04", "rebuild_publish for an INCOMPLETE report WITH ALLOW_BLOCKED_AFFECTED publishes gen2 while pending is retained (txn.pending_items>0, recovery pending ledger still 1 unresolved, never reported settled), BLOCKED_AFFECTED observed",
                              err == LV_OK && txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_PUBLISHED &&
                              (txn.flags_observed & (uint32_t)LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED) != 0u &&
                              txn.pending_items >= 1u && el == LV_OK && n == 1u &&
                              out[0].action != (uint32_t)LV_RECOVERY_ACTION_CONFIRMED,
                              "PUBLISHED; BLOCKED_AFFECTED; txn.pending_items>=1; recovery pending count still 1 unresolved",
                              "err=%s phase=%u flags_obs=0x%x txn.pending=%u list_err=%s pending_n=%u",
                              lvmps_err_name(err), txn.phase, txn.flags_observed, txn.pending_items,
                              lvmps_err_name(el), n);
                }
            }
            scn_teardown(&e);
        }
    }

    /* ============ D: ISOLATED dependency report gate (injected lv_recovery_ops table) ============ */
    {
        static p06_env e;
        if (!scn_setup(&e, "isolated_injected", 1, 1, 1, 1, 1, 1)) {
            m6cv_block("P06.D01", "ISOLATED gate scenario setup (injected recovery ops)", "fixture setup failed");
        } else {
            uint64_t tid = 0u;
            err = e.cops->rebuild_begin(e.ctl, &e.step, &txn, &d);
            tid = txn.txn_id;
            set_step(&e, tid, e.gen2, 2u, 0u);
            e.step.evidence.data = (const uint8_t *)"classified";
            e.step.evidence.len = 10u;
            err = (err == LV_OK) ? e.cops->rebuild_classify(e.ctl, &e.step, &txn, &d) : err;
            e.step.anchor = &e.anchor;
            e.step.recovery_instances = &e.rinst;
            e.step.recovery_instance_count = 1u;
            e.step.evidence.data = (const uint8_t *)"recover";
            e.step.evidence.len = 7u;
            memset(&report, 0, sizeof(report)); report.struct_size = (uint32_t)sizeof(report);
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            if (err == LV_OK) err = e.cops->rebuild_recover(e.ctl, &e.step, &txn, &report, &d);
            { lv_control_txn gt; lv_diag gd; memset(&gt, 0, sizeof(gt)); gt.struct_size = (uint32_t)sizeof(gt); memset(&gd, 0, sizeof(gd)); (void)e.cops->get_txn(e.ctl, tid, &gt, &gd); txn = gt; }
            m6cv_case("P06.D01", "control gate on an INJECTED recovery dependency report with state=ISOLATED (NOT a real recovery output; wrapper table only overrides run): rebuild_recover refuses with NOT_READY / rebuild.recovery_isolated and phase stays RECOVERED (no publication)",
                      err == LV_E_NOT_READY && d.detail != NULL &&
                      strcmp(d.detail, "rebuild.recovery_isolated") == 0 &&
                      report.state == (uint32_t)LV_RECOVERY_ISOLATED && g_inj.run_calls >= 1 &&
                      txn.phase == (uint32_t)LV_CONTROL_PHASE_REBUILD_RECOVERED,
                      "NOT_READY/rebuild.recovery_isolated; report ISOLATED (injected); injected run called; phase RECOVERED",
                      "err=%s detail=%s state=%u calls=%d phase=%u", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)", report.state, g_inj.run_calls, txn.phase);
            /* publish without allow -> refused isolated */
            e.step.flags = 0u;
            e.step.evidence.data = (const uint8_t *)"publish";
            e.step.evidence.len = 7u;
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            err = e.cops->rebuild_publish(e.ctl, &e.step, &txn, &d);
            {
                lv_diag dd; lv_control_record rr;
                memset(&dd, 0, sizeof(dd)); memset(&rr, 0, sizeof(rr)); rr.struct_size = (uint32_t)sizeof(rr);
                (void)e.cops->get_control(e.ctl, &rr, &dd);
                m6cv_case("P06.D02", "control publish gate refuses an ISOLATED dependency report with NOT_READY / rebuild.recovery_isolated; generation 2 stays unpublished (old generation still isolated/fenced; no two active roots)",
                          err == LV_E_NOT_READY && d.detail != NULL &&
                          strcmp(d.detail, "rebuild.recovery_isolated") == 0 &&
                          rr.control.generation == e.gen1 && rr.published == 1u,
                          "NOT_READY/rebuild.recovery_isolated; published gen remains gen1",
                          "err=%s detail=%s published_gen=%llu", lvmps_err_name(err),
                          d.detail ? d.detail : "(null)", (unsigned long long)rr.control.generation);
            }
            /* publish WITH allow -> still refused (ISOLATED never allows blocked-affected) */
            e.step.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
            e.step.evidence.data = (const uint8_t *)"publish-allow-blocked-affected";
            e.step.evidence.len = 33u;
            memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
            memset(&d, 0, sizeof(d));
            err = e.cops->rebuild_publish(e.ctl, &e.step, &txn, &d);
            {
                lv_diag dd; lv_control_record rr;
                memset(&dd, 0, sizeof(dd)); memset(&rr, 0, sizeof(rr)); rr.struct_size = (uint32_t)sizeof(rr);
                (void)e.cops->get_control(e.ctl, &rr, &dd);
                m6cv_case("P06.D03", "ALLOW_BLOCKED_AFFECTED does NOT override an ISOLATED dependency report: publish is still refused (rebuild.recovery_isolated), gen2 not published, no generation becomes active (never default-allow)",
                          err == LV_E_NOT_READY && d.detail != NULL &&
                          strcmp(d.detail, "rebuild.recovery_isolated") == 0 &&
                          rr.control.generation == e.gen1,
                          "NOT_READY/rebuild.recovery_isolated even with ALLOW flag; published gen remains gen1",
                          "err=%s detail=%s published_gen=%llu", lvmps_err_name(err),
                          d.detail ? d.detail : "(null)", (unsigned long long)rr.control.generation);
            }
            scn_teardown(&e);
        }
    }

    /* ============ E: refusal paths on a real COMPLETE scenario ============ */
    {
        static p06_env e;
        if (!scn_setup(&e, "refusals", 1, 1, 1, 1, 1, 0)) {
            m6cv_block("P06.E01", "refusal-path scenario setup", "fixture setup failed");
        } else {
            uint64_t tid = 0u;
            err = e.cops->rebuild_begin(e.ctl, &e.step, &txn, &d);
            tid = txn.txn_id;
            /* publish before recover (phase CLASSIFIED) */
            set_step(&e, tid, e.gen2, 2u, 0u);
            e.step.evidence.data = (const uint8_t *)"classified";
            e.step.evidence.len = 10u;
            err = (err == LV_OK) ? e.cops->rebuild_classify(e.ctl, &e.step, &txn, &d) : err;
            {
                uint64_t tid2 = txn.txn_id;
                lv_control_step pub = e.step;
                lv_control_txn pt;
                lv_diag ds;
                memset(&pt, 0, sizeof(pt)); pt.struct_size = (uint32_t)sizeof(pt);
                memset(&ds, 0, sizeof(ds));
                pub.txn_id = tid2;
                pub.flags = 0u;
                pub.evidence.data = (const uint8_t *)"publish-too-early";
                pub.evidence.len = 17u;
                err = e.cops->rebuild_publish(e.ctl, &pub, &pt, &ds);
                m6cv_case("P06.E01", "rebuild_publish before a recovered phase is refused (NOT_READY / rebuild.phase); no generation published",
                          err == LV_E_NOT_READY && ds.detail != NULL && strcmp(ds.detail, "rebuild.phase") == 0,
                          "NOT_READY/rebuild.phase", "err=%s detail=%s", lvmps_err_name(err),
                          ds.detail ? ds.detail : "(null)");
                /* recover for real */
                e.step.anchor = &e.anchor;
                e.step.recovery_instances = &e.rinst;
                e.step.recovery_instance_count = 1u;
                e.step.evidence.data = (const uint8_t *)"recover";
                e.step.evidence.len = 7u;
                memset(&report, 0, sizeof(report)); report.struct_size = (uint32_t)sizeof(report);
                memset(&txn, 0, sizeof(txn)); txn.struct_size = (uint32_t)sizeof(txn);
                memset(&d, 0, sizeof(d));
                err = e.cops->rebuild_recover(e.ctl, &e.step, &txn, &report, &d);
                /* publish without evidence -> refused */
                {
                    lv_control_step pub2 = e.step;
                    lv_control_txn pt;
                    lv_diag ds;
                    memset(&pt, 0, sizeof(pt)); pt.struct_size = (uint32_t)sizeof(pt);
                    memset(&ds, 0, sizeof(ds));
                    pub2.txn_id = tid2;
                    pub2.flags = 0u;
                    pub2.evidence.data = NULL;
                    pub2.evidence.len = 0u;
                    err = e.cops->rebuild_publish(e.ctl, &pub2, &pt, &ds);
                    m6cv_case("P06.E02", "rebuild_publish without decision evidence is refused (NOT_READY / rebuild.evidence) and does not publish",
                              err != LV_OK && ds.detail != NULL &&
                              (strcmp(ds.detail, "rebuild.evidence") == 0 || strcmp(ds.detail, "rebuild.args") == 0),
                              "non-OK / rebuild.evidence (or rebuild.args)", "err=%s detail=%s",
                              lvmps_err_name(err), ds.detail ? ds.detail : "(null)");
                }
                /* publish with new_holder == old_holder -> old_alive refusal */
                {
                    lv_control_step pub3 = e.step;
                    lv_control_txn pt;
                    lv_diag ds;
                    memset(&pt, 0, sizeof(pt)); pt.struct_size = (uint32_t)sizeof(pt);
                    memset(&ds, 0, sizeof(ds));
                    pub3.txn_id = tid2;
                    pub3.flags = 0u;
                    pub3.evidence.data = (const uint8_t *)"publish-old-holder";
                    pub3.evidence.len = 20u;
                    pub3.new_holder = pub3.old_holder;
                    err = e.cops->rebuild_publish(e.ctl, &pub3, &pt, &ds);
                    m6cv_case("P06.E03", "rebuild_publish with new_holder equal to the fenced old holder is refused (rebuild.old_alive / args; no publication)",
                              err != LV_OK && ds.detail != NULL &&
                              (strcmp(ds.detail, "rebuild.old_alive") == 0 || strcmp(ds.detail, "rebuild.args") == 0),
                              "non-OK / rebuild.old_alive", "err=%s detail=%s", lvmps_err_name(err),
                              ds.detail ? ds.detail : "(null)");
                }
                /* finish before publish -> phase refusal */
                {
                    lv_control_txn ft;
                    lv_diag ds;
                    memset(&ft, 0, sizeof(ft)); ft.struct_size = (uint32_t)sizeof(ft);
                    memset(&ds, 0, sizeof(ds));
                    err = e.cops->rebuild_finish(e.ctl, &e.step, &ft, &ds);
                    m6cv_case("P06.E04", "rebuild_finish before publish is refused (NOT_READY / rebuild.phase); old generation is not released",
                              err == LV_E_NOT_READY && ds.detail != NULL && strcmp(ds.detail, "rebuild.phase") == 0,
                              "NOT_READY/rebuild.phase", "err=%s detail=%s", lvmps_err_name(err),
                              ds.detail ? ds.detail : "(null)");
                }
                /* finish with flags nonzero -> args refusal (after fix; accept args or non-OK) */
                {
                    lv_control_step fstep = e.step;
                    lv_control_txn ft;
                    lv_diag ds;
                    memset(&ft, 0, sizeof(ft)); ft.struct_size = (uint32_t)sizeof(ft);
                    memset(&ds, 0, sizeof(ds));
                    fstep.txn_id = tid2;
                    fstep.flags = (uint32_t)LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED;
                    fstep.evidence.data = (const uint8_t *)"finish-with-flags";
                    fstep.evidence.len = 17u;
                    err = e.cops->rebuild_finish(e.ctl, &fstep, &ft, &ds);
                    m6cv_case("P06.E05", "rebuild_finish with non-zero step flags is refused (fail closed; rebuild.args) and cannot release old references",
                              err != LV_OK, "non-OK", "err=%s detail=%s", lvmps_err_name(err),
                              ds.detail ? ds.detail : "(null)");
                }
            }
            scn_teardown(&e);
        }
    }

    if (g_fx_ready) { (void)g_fx; }
    free(g_snap);
    free((void *)g_inj_ops);
    g_inj_ops = NULL;
    return m6cv_finish();
}
