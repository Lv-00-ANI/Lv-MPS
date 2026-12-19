#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
/* M6c-P04 independent probe: Stage-0 host supervision, unique control
 * generation, restart fences old control first, worker/isolated spawn
 * admission and refusal without RUNNING record (O6). Real /bin/sleep children. */
#include "m6cv_common.h"
#include "m6cv_model.h"
#include "m6cv_fixture.h"
#include <lvmps/kernel/host.h>

#include <signal.h>
#include <sys/types.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const lv_control_ops *lvmps_control_ops_v1(void);
static int g_cfd[2] = { -1, -1 };

static int pid_alive(int64_t pid)
{
    char path[64];
    struct stat st;
    if (pid <= 0) return 0;
    if (kill((pid_t)pid, 0) != 0) return 0;
    (void)snprintf(path, sizeof(path), "/proc/%lld", (long long)pid);
    return stat(path, &st) == 0;
}

static void mk_anchor(lv_trust_anchor *a)
{
    memset(a, 0, sizeof(*a));
    a->struct_size = (uint32_t)sizeof(*a);
    a->kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    a->flags = (uint32_t)LV_TRUST_ANCHOR_FLAG_DEV_LOCAL;
    a->anchor_id = "anchor.m6cv.host";
    a->operator_id = "operator.m6cv.host";
    a->policy_ref = "policy:dev-local";
    a->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    a->evidence.version = 1u;
    a->evidence.digest = UINT64_C(0x55);
}

static void mk_dep(lv_deployment_record *d, const lv_artifact *art, const char *id,
                   uint32_t trust_class, uint32_t iso, const lv_os_permission_profile *osp,
                   const lv_resource_entry_decl *rent, uint32_t rent_n, uint32_t lang,
                   const char *bridge)
{
    memset(d, 0, sizeof(*d));
    d->struct_size = (uint32_t)sizeof(*d);
    d->flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    d->deployment_id = id;
    d->operator_id = "operator.m6cv.host";
    d->trust_anchor_ref = "anchor.m6cv.host";
    d->mode_axis = (uint32_t)LV_MODE_RESTRICTED;
    d->trust_class = trust_class;
    d->isolation_form = iso;
    d->language = lang;
    d->signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    d->failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    d->image_commit = "img-m6cv-host-1";
    d->artifacts = art;
    d->artifact_count = 1u;
    d->bridge_ref = bridge;
    d->failure_conditions = "refuse on any unmet trust/isolation requirement";
    d->verification_responsibility = "operator/deployment policy owner";
    d->os_permissions = osp;
    d->resource_entries = rent;
    d->resource_entry_count = rent_n;
    d->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    d->evidence.version = 1u;
    d->evidence.digest = UINT64_C(0x66);
    d->evidence.data = (const uint8_t *)"m6cv host deployment evidence";
    d->evidence.len = 28u;
}

static void mk_spawn(lv_process_spawn *s, const lv_deployment_record *dep,
                     const lv_digest *dig, uint32_t role, uint32_t flags, uint64_t gen,
                     uint64_t endpoint)
{
    static const char *argv_sleep[3] = { "/bin/sleep", "5", NULL };
    static const char *envp[1] = { "PATH=/usr/bin:/bin" };
    memset(s, 0, sizeof(*s));
    s->struct_size = (uint32_t)sizeof(*s);
    s->flags = flags;
    s->role = role;
    s->image_commit = "img-m6cv-host-1";
    s->artifact_name = "sleep";
    s->artifact_path = "/bin/sleep";
    s->artifact_digest = *dig;
    s->has_artifact_digest = 1u;
    s->argv = argv_sleep;
    s->argc = 2u;
    s->envp = envp;
    s->envc = 1u;
    s->cwd = "/tmp";
    if (role == (uint32_t)LV_PROCESS_ROLE_CONTROL || gen != 0u || endpoint != 0u) {
        s->control.realm = 0x77u;
        s->control.boot_generation = lvmps_boot_generation();
        s->control.generation = gen;
        s->control_endpoint_id = endpoint;
        s->control_fd = g_cfd[0]; /* inherited control endpoint fd */
    } else {
        memset(&s->control, 0, sizeof(s->control));
        s->control_endpoint_id = 0u;
        s->control_fd = -1;
    }
    s->stdio_fds[0] = -1; s->stdio_fds[1] = -1; s->stdio_fds[2] = -1;
    s->deployment = dep;
    s->max_restarts = 0u;
}

int main(void)
{
    static m6cv_ctl c;
    lv_arena *arena = NULL;
    size_t arena_bytes = 512u * 1024u;
    void *arena_mem;
    lv_store_open_config sc;
    lv_store *store = NULL;
    const lv_store_ops *sops = lvmps_store_ops_v1();
    const lv_control_ops *cops = NULL;
    lv_control *ctl = NULL;
    lv_control_config ccfg;
    lv_host_config hc;
    lv_host *host = NULL;
    lv_diag d;
    lv_err err;
    lv_digest dig, baddig;
    lv_trust_anchor anchor;
    lv_artifact art;
    lv_deployment_record dep_host, dep_worker, dep_unt, dep_bad;
    lv_os_permission_profile osp;
    lv_resource_entry_decl rent[2];
    lv_process_spawn sp;
    lv_process_record rec, rec2, rec3, wrec, orec;
    lv_host_status st;
    uint64_t g1 = 0u, g2 = 0u;
    lv_control_record crec;
    uint32_t run_before = 0u;

    m6cv_probe = "M6c-P04";
    m6cv_case("P04.C00", "independent model self-check", m6cv_self_check(), "vectors match", "m6cv_self_check");
    if (!m6cv_self_check()) return m6cv_finish();

    if (pipe(g_cfd) != 0) { m6cv_block("P04.C00", "control endpoint pipe", "pipe failed"); return m6cv_finish(); }
    m6cv_sha256_file("/bin/sleep", &dig);
    baddig = dig;
    baddig.bytes[0] ^= 0x5Au;
    memset(&art, 0, sizeof(art));
    art.name = "sleep";
    art.digest = dig;
    mk_anchor(&anchor);

    if ((cops = lvmps_control_ops_v1()) == NULL) {
        m6cv_block("P04.T01", "host fixture", "lvmps_control_ops_v1 unavailable");
        return m6cv_finish();
    }
    memset(&d, 0, sizeof(d));
    arena_mem = aligned_alloc(64u, arena_bytes);
    if (arena_mem == NULL || lvmps_arena_create(arena_mem, arena_bytes, &arena) != LV_OK) {
        m6cv_block("P04.T01", "host fixture", "arena create failed");
        return m6cv_finish();
    }
    memset(&sc, 0, sizeof(sc));
    sc.struct_size = (uint32_t)sizeof(sc);
    {
        char tmpl[] = "/var/tmp/m6cv-host-XXXXXX";
        char *root = mkdtemp(tmpl);
        if (root == NULL) { m6cv_block("P04.T01", "host fixture", "mkdtemp failed"); return m6cv_finish(); }
        (void)snprintf(c.root, sizeof(c.root), "%s", root);
    }
    sc.root_path = c.root;
    sc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&d, 0, sizeof(d));
    err = sops->open(&sc, &store, &d);
    if (err != LV_OK) { m6cv_block("P04.T01", "host fixture", "store open failed"); return m6cv_finish(); }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.struct_size = (uint32_t)sizeof(ccfg);
    ccfg.arena = arena;
    ccfg.realm = 0x77u;
    ccfg.boot_generation = lvmps_boot_generation();
    ccfg.store = sops;
    ccfg.store_handle = store;
    ccfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ccfg.max_instances = 16u;
    ccfg.max_txns = 4u;
    ccfg.clock = m6cv_clock;
    ccfg.clock_ctx = NULL;
    memset(&d, 0, sizeof(d));
    err = cops->open(NULL, &ccfg, &ctl, &d);
    if (err != LV_OK || ctl == NULL) { m6cv_block("P04.T01", "host fixture", "control open failed"); return m6cv_finish(); }
    c.ops = cops; c.ctl = ctl; c.store = store; c.sops = sops; c.arena = arena; c.realm = 0x77u;

    mk_dep(&dep_host, &art, "dep.m6cv.host", LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
           NULL, NULL, 0u, LV_COMPONENT_LANG_C, NULL);
    memset(&hc, 0, sizeof(hc));
    hc.struct_size = (uint32_t)sizeof(hc);
    hc.arena = arena;
    hc.realm = 0x77u;
    hc.boot_generation = lvmps_boot_generation();
    hc.runtime_dir = "/var/tmp";
    hc.store = sops;
    hc.store_handle = store;
    hc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    hc.operator_anchor = &anchor;
    hc.deployment = &dep_host;
    hc.control = cops;
    hc.control_handle = ctl;
    hc.max_children = 8u;
    hc.max_restarts = 4u;
    hc.clock = m6cv_clock;
    hc.clock_ctx = NULL;
    memset(&d, 0, sizeof(d));
    err = lvmps_host_create(&hc, &host, &d);
    m6cv_case("P04.T01", "host_create accepts operator anchor + host deployment + control ops (no process spawned yet)",
              err == LV_OK && host != NULL, "LV_OK + non-NULL host",
              "err=%s detail=%s", lvmps_err_name(err), d.detail ? d.detail : "(null)");
    if (host == NULL) { m6cv_ctl_fini(&c); return m6cv_finish(); }

    /* unique monotonic control generations */
    err = lvmps_host_allocate_control_generation(host, &g1, &d);
    memset(&crec, 0, sizeof(crec)); crec.struct_size = (uint32_t)sizeof(crec);
    {
        lv_err e2 = cops->get_control(ctl, &crec, &d);
        m6cv_case("P04.T02", "allocate_control_generation allocates durably monotonic gen 1 and it becomes the unique initially published control generation",
                  err == LV_OK && g1 == 1u && e2 == LV_OK && crec.published == 1u &&
                  crec.control.generation == 1u && crec.kernel_bindings_changed == 0u,
                  "gen1 allocated; control record published gen=1; kernel_bindings_changed=0",
                  "err=%s gen=%llu ctl_err=%s published=%u gen=%llu kb_changed=%u",
                  lvmps_err_name(err), (unsigned long long)g1, lvmps_err_name(e2), crec.published,
                  (unsigned long long)crec.control.generation, crec.kernel_bindings_changed);
    }
    err = lvmps_host_allocate_control_generation(host, &g2, &d);
    memset(&crec, 0, sizeof(crec)); crec.struct_size = (uint32_t)sizeof(crec);
    (void)cops->get_control(ctl, &crec, &d);
    m6cv_case("P04.T03", "second allocation is strictly greater and is not published before a switch (still exactly one published generation)",
              err == LV_OK && g2 > g1 && crec.published == 1u && crec.control.generation == g1,
              "g2 > g1; published control generation remains g1",
              "err=%s g1=%llu g2=%llu published_gen=%llu", lvmps_err_name(err),
              (unsigned long long)g1, (unsigned long long)g2, (unsigned long long)crec.control.generation);

    /* start initial control process */
    mk_spawn(&sp, &dep_host, &dig, (uint32_t)LV_PROCESS_ROLE_CONTROL,
             (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL, g1, 600u);
    memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
    memset(&d, 0, sizeof(d));
    err = lvmps_host_start_control(host, &sp, &rec, &d);
    m6cv_case("P04.T04", "start_control spawns the real initial control process RUNNING with the allocated generation and verified artifact",
              err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING &&
              rec.role == (uint32_t)LV_PROCESS_ROLE_CONTROL && rec.control.generation == g1 &&
              rec.identity.control_generation == g1 && rec.identity.pid > 0 &&
              rec.artifact_verified == 1u && pid_alive(rec.identity.pid),
              "RUNNING, role CONTROL, generation=g1, identity.control_generation=g1, artifact_verified=1, pid alive",
              "err=%s state=%u role=%u gen=%llu pid=%lld verified=%u detail=%s",
              lvmps_err_name(err), rec.state, rec.role, (unsigned long long)rec.control.generation,
              (long long)rec.identity.pid, rec.artifact_verified, d.detail ? d.detail : "(null)");
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    {
        lv_err es = lvmps_host_status(host, &st, &d);
        m6cv_case("P04.T05", "host status reports the supervised control running with 0 restarts and matching control pid",
                  es == LV_OK && st.control_running == 1u && st.control_restarts == 0u &&
                  st.control_process.pid == rec.identity.pid && st.control_process.control_generation == g1,
                  "control_running=1, restarts=0, control_process pid/control_generation match",
                  "status=%s running=%u restarts=%u pid=%lld", lvmps_err_name(es), st.control_running,
                  st.control_restarts, (long long)st.control_process.pid);
    }
    memset(&rec2, 0, sizeof(rec2)); rec2.struct_size = (uint32_t)sizeof(rec2);
    memset(&d, 0, sizeof(d));
    err = lvmps_host_start_control(host, &sp, &rec2, &d);
    m6cv_case("P04.T06", "a second start_control while one control runs is refused with host.control_running",
              err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "host.control_running") == 0,
              "LV_E_NOT_READY / host.control_running", "err=%s detail=%s", lvmps_err_name(err),
              d.detail ? d.detail : "(null)");

    /* kill control; restart fences then allocates a fresh generation */
    {
        lv_process_identity oldpid = rec.identity;
        err = lvmps_host_terminate(host, &rec.identity, (uint32_t)SIGKILL, 2000u, &d);
        memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
        (void)lvmps_host_status(host, &st, &d);
        m6cv_case("P04.T07", "terminate(SIGKILL) stops the control process; status observes control_running=0 and old pid is gone",
                  err == LV_OK && st.control_running == 0u && !pid_alive(oldpid.pid),
                  "terminate OK; control_running=0; old pid no longer alive",
                  "err=%s running=%u old_pid=%lld alive=%d", lvmps_err_name(err), st.control_running,
                  (long long)oldpid.pid, pid_alive(oldpid.pid));
        mk_spawn(&sp, &dep_host, &dig, (uint32_t)LV_PROCESS_ROLE_CONTROL,
                 (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART, 0u, 599u);
        memset(&rec2, 0, sizeof(rec2)); rec2.struct_size = (uint32_t)sizeof(rec2);
        memset(&d, 0, sizeof(d));
        err = lvmps_host_restart_control(host, &sp, &rec2, &d);
        memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
        { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)lvmps_host_status(host, &st, &ds); }
        m6cv_case("P04.T08", "restart_control after failure allocates a fresh generation > old, spawns a new control with a different pid, old control isolated, restarts=1",
                  err == LV_OK && rec2.state == (uint32_t)LV_PROCESS_RUNNING &&
                  rec2.control.generation > g1 && rec2.control.generation != g1 &&
                  rec2.identity.pid != oldpid.pid && rec2.identity.control_generation == rec2.control.generation &&
                  st.control_running == 1u && st.control_restarts == 1u && st.old_control_isolated == 1u &&
                  pid_alive(rec2.identity.pid),
                  "RUNNING new pid, generation>g1, restarts=1, old_control_isolated=1, old pid gone",
                  "err=%s state=%u gen=%llu old_gen=%llu pid=%lld old_pid=%lld restarts=%u isolated=%u detail=%s",
                  lvmps_err_name(err), rec2.state, (unsigned long long)rec2.control.generation,
                  (unsigned long long)g1, (long long)rec2.identity.pid, (long long)oldpid.pid,
                  st.control_restarts, st.old_control_isolated, d.detail ? d.detail : "(null)");
    }

    /* restart while current control is alive: host fences the live old first */
    {
        lv_process_identity oldpid = rec2.identity;
        uint64_t g_old = rec2.control.generation;
        mk_spawn(&sp, &dep_host, &dig, (uint32_t)LV_PROCESS_ROLE_CONTROL,
                 (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART, 0u, 599u);
        memset(&rec3, 0, sizeof(rec3)); rec3.struct_size = (uint32_t)sizeof(rec3);
        memset(&d, 0, sizeof(d));
        err = lvmps_host_restart_control(host, &sp, &rec3, &d);
        memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
        { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)lvmps_host_status(host, &st, &ds); }
        m6cv_case("P04.T09", "restart_control with a live old control fences it first (old pid gone), then spawns a new control with generation > old; restarts=2",
                  err == LV_OK && rec3.state == (uint32_t)LV_PROCESS_RUNNING &&
                  rec3.control.generation > g_old && rec3.identity.pid != oldpid.pid &&
                  !pid_alive(oldpid.pid) && st.control_restarts == 2u && st.control_running == 1u &&
                  st.old_control_isolated == 1u && pid_alive(rec3.identity.pid),
                  "new RUNNING control with generation>old, old pid gone, restarts=2, only current control alive",
                  "err=%s gen=%llu old_gen=%llu newpid=%lld oldpid=%lld old_alive=%d restarts=%u detail=%s",
                  lvmps_err_name(err), (unsigned long long)rec3.control.generation,
                  (unsigned long long)g_old, (long long)rec3.identity.pid, (long long)oldpid.pid,
                  pid_alive(oldpid.pid), st.control_restarts, d.detail ? d.detail : "(null)");
    }

    /* stale explicit generation refused BEFORE any fence: current control untouched */
    {
        lv_process_identity live = rec3.identity;
        lv_process_record chk;
        mk_spawn(&sp, &dep_host, &dig, (uint32_t)LV_PROCESS_ROLE_CONTROL,
                 (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART, 2u, 0u);
        memset(&rec2, 0, sizeof(rec2)); rec2.struct_size = (uint32_t)sizeof(rec2);
        memset(&d, 0, sizeof(d));
        err = lvmps_host_restart_control(host, &sp, &rec2, &d);
        memset(&chk, 0, sizeof(chk)); chk.struct_size = (uint32_t)sizeof(chk);
        {
            lv_diag ds; memset(&ds, 0, sizeof(ds));
            lv_err eg = lvmps_host_get_process(host, &live, &chk, &ds);
            m6cv_case("P04.T10", "restart_control with a stale explicit generation is refused (host.control_gen) before any fence: current control stays RUNNING and alive",
                      err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "host.control_gen") == 0 &&
                      eg == LV_OK && chk.state == (uint32_t)LV_PROCESS_RUNNING && pid_alive(live.pid),
                      "LV_E_NOT_READY / host.control_gen; current control still RUNNING/alive",
                      "err=%s detail=%s get=%s state=%u alive=%d", lvmps_err_name(err),
                      d.detail ? d.detail : "(null)", lvmps_err_name(eg), chk.state, pid_alive(live.pid));
        }
    }

    /* count RUNNING control processes: at most one at any time */
    {
        lv_process_record list[16];
        uint32_t n = 0u, i, running_control = 0u;
        memset(list, 0, sizeof(list));
        memset(&d, 0, sizeof(d));
        err = lvmps_host_list_processes(host, list, 16u, &n, &d);
        for (i = 0; i < n && i < 16u; ++i) {
            if (list[i].role == (uint32_t)LV_PROCESS_ROLE_CONTROL &&
                list[i].state == (uint32_t)LV_PROCESS_RUNNING) running_control += 1u;
        }
        m6cv_case("P04.T11", "process table contains at most one RUNNING control process (no two valid control generations concurrently)",
                  err == LV_OK && running_control <= 1u, "running control count <= 1", "err=%s total=%u running_control=%u",
                  lvmps_err_name(err), n, running_control);
    }

    /* worker spawn: trusted WORKER with verified artifact */
    mk_dep(&dep_worker, &art, "dep.m6cv.worker", LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
           NULL, NULL, 0u, LV_COMPONENT_LANG_C, NULL);
    mk_spawn(&sp, &dep_worker, &dig, (uint32_t)LV_PROCESS_ROLE_WORKER, 0u, 0u, 0u);
    memset(&wrec, 0, sizeof(wrec)); wrec.struct_size = (uint32_t)sizeof(wrec);
    memset(&d, 0, sizeof(d));
    err = lvmps_host_spawn(host, &sp, &wrec, &d);
    m6cv_case("P04.T12", "worker spawn with verified artifact digest and admitted trusted deployment returns RUNNING with artifact_verified=1",
              err == LV_OK && wrec.state == (uint32_t)LV_PROCESS_RUNNING &&
              wrec.role == (uint32_t)LV_PROCESS_ROLE_WORKER && wrec.artifact_verified == 1u &&
              wrec.identity.pid > 0 && pid_alive(wrec.identity.pid),
              "RUNNING WORKER, artifact_verified=1, pid alive",
              "err=%s state=%u role=%u pid=%lld verified=%u detail=%s", lvmps_err_name(err), wrec.state,
              wrec.role, (long long)wrec.identity.pid, wrec.artifact_verified, d.detail ? d.detail : "(null)");
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    (void)lvmps_host_status(host, &st, &d);
    run_before = st.running_children;

    /* worker spawn with wrong digest -> refused, no RUNNING record */
    mk_spawn(&sp, &dep_worker, &baddig, (uint32_t)LV_PROCESS_ROLE_WORKER, 0u, 0u, 0u);
    memset(&orec, 0, sizeof(orec)); orec.struct_size = (uint32_t)sizeof(orec);
    memset(&d, 0, sizeof(d));
    err = lvmps_host_spawn(host, &sp, &orec, &d);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    {
        lv_diag ds; memset(&ds, 0, sizeof(ds));
        (void)lvmps_host_status(host, &st, &ds);
    }
    m6cv_case("P04.T13", "worker spawn with a mismatched artifact digest is refused and never reported RUNNING; running child count unchanged",
              err != LV_OK && orec.state != (uint32_t)LV_PROCESS_RUNNING && st.running_children == run_before,
              "non-OK; out.state != RUNNING; running_children unchanged",
              "err=%s detail=%s out_state=%u running_before=%u running_after=%u", lvmps_err_name(err),
              d.detail ? d.detail : "(null)", orec.state, run_before, st.running_children);

    /* untrusted + same-process declaration -> refused, no RUNNING record, no silent downgrade */
    mk_dep(&dep_bad, &art, "dep.m6cv.bad", LV_TRUST_CLASS_UNTRUSTED, LV_ISOLATION_SAME_PROCESS,
           NULL, NULL, 0u, LV_COMPONENT_LANG_C, NULL);
    mk_spawn(&sp, &dep_bad, &dig, (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 0u, 0u, 0u);
    memset(&orec, 0, sizeof(orec)); orec.struct_size = (uint32_t)sizeof(orec);
    memset(&d, 0, sizeof(d));
    err = lvmps_host_spawn(host, &sp, &orec, &d);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    {
        lv_diag ds; memset(&ds, 0, sizeof(ds));
        (void)lvmps_host_status(host, &st, &ds);
    }
    m6cv_case("P04.T14", "untrusted ISOLATED_WORKER declared same-process is refused by admission and no RUNNING record is returned",
              err != LV_OK && orec.state != (uint32_t)LV_PROCESS_RUNNING && st.running_children == run_before,
              "non-OK; out.state != RUNNING; running_children unchanged",
              "err=%s detail=%s out_state=%u running_after=%u", lvmps_err_name(err),
              d.detail ? d.detail : "(null)", orec.state, st.running_children);

    /* untrusted ISOLATED_WORKER with minimal OS permissions + enforced resource entry:
     * either ADMIT with actual isolation reported, or REFUSE without RUNNING; never
     * a RUNNING record that claims weaker/observed-only isolation. */
    memset(&osp, 0, sizeof(osp));
    osp.struct_size = (uint32_t)sizeof(osp);
    osp.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    osp.uid = 65534; osp.gid = 65534; osp.euid = -1; osp.egid = -1;
    osp.capability_mask = 0u;
    memset(rent, 0, sizeof(rent));
    rent[0].struct_size = (uint32_t)sizeof(rent[0]);
    rent[0].kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT;
    rent[0].flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    rent[0].entry_ref = "RLIMIT_NOFILE";
    rent[0].limit_value = 64u;
    mk_dep(&dep_unt, &art, "dep.m6cv.untrusted", LV_TRUST_CLASS_UNTRUSTED, LV_ISOLATION_INDEPENDENT_PROCESS,
           &osp, rent, 1u, LV_COMPONENT_LANG_C, NULL);
    mk_spawn(&sp, &dep_unt, &dig, (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 0u, 0u, 0u);
    memset(&orec, 0, sizeof(orec)); orec.struct_size = (uint32_t)sizeof(orec);
    memset(&d, 0, sizeof(d));
    err = lvmps_host_spawn(host, &sp, &orec, &d);
    {
        int refused_ok = (err != LV_OK) && orec.state != (uint32_t)LV_PROCESS_RUNNING;
        int admitted_ok = (err == LV_OK) && orec.state == (uint32_t)LV_PROCESS_RUNNING &&
                          orec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
                          orec.observed_only == 0u && orec.applied_resource_entries >= 1u &&
                          orec.isolation_form >= (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS &&
                          orec.admission.lower_layer_signature_verified == 0u;
        m6cv_case("P04.T15", "untrusted ISOLATED_WORKER with minimal OS perms + enforced resource entry: either ADMIT with actually-applied isolation reported, or REFUSE with no RUNNING record (never silent downgrade)",
                  refused_ok || admitted_ok,
                  "REFUSE(no RUNNING) or ADMIT with actual isolation/observed_only=0/resource entries>=1",
                  "err=%s detail=%s state=%u form=%u applied_res=%u observed_only=%u decision=%u",
                  lvmps_err_name(err), d.detail ? d.detail : "(null)", orec.state, orec.isolation_form,
                  orec.applied_resource_entries, orec.observed_only, orec.admission.decision);
        if (err == LV_OK && orec.state == (uint32_t)LV_PROCESS_RUNNING && pid_alive(orec.identity.pid)) {
            (void)lvmps_host_terminate(host, &orec.identity, (uint32_t)SIGKILL, 2000u, &d);
        }
    }

    /* wait timeout keeps process tracked; then terminate and wait */
    memset(&d, 0, sizeof(d));
    {
        lv_process_exit ex;
        memset(&ex, 0, sizeof(ex)); ex.struct_size = (uint32_t)sizeof(ex);
        err = lvmps_host_wait(host, &wrec.identity, 100u, &ex, &d);
        m6cv_case("P04.T16", "host_wait with a short timeout returns NOT_READY/host.wait_timeout and keeps the running worker tracked",
                  err == LV_E_NOT_READY && d.detail != NULL && strcmp(d.detail, "host.wait_timeout") == 0 &&
                  pid_alive(wrec.identity.pid),
                  "LV_E_NOT_READY / host.wait_timeout; worker still alive",
                  "err=%s detail=%s alive=%d", lvmps_err_name(err), d.detail ? d.detail : "(null)",
                  pid_alive(wrec.identity.pid));
    }
    memset(&d, 0, sizeof(d));
    err = lvmps_host_terminate(host, &wrec.identity, (uint32_t)SIGKILL, 2000u, &d);
    m6cv_case("P04.T17", "terminate(SIGKILL) on the worker stops it and its pid is no longer alive",
              err == LV_OK && !pid_alive(wrec.identity.pid), "terminate OK; pid not alive",
              "err=%s alive=%d", lvmps_err_name(err), pid_alive(wrec.identity.pid));
    memset(&d, 0, sizeof(d));
    {
        lv_process_exit ex;
        memset(&ex, 0, sizeof(ex)); ex.struct_size = (uint32_t)sizeof(ex);
        err = lvmps_host_wait(host, &wrec.identity, 3000u, &ex, &d);
        m6cv_case("P04.T18", "host_wait observes the killed worker exit (state EXITED or FAILED with signal 9), not RUNNING",
                  err == LV_OK && (ex.state == (uint32_t)LV_PROCESS_EXITED || ex.state == (uint32_t)LV_PROCESS_FAILED) &&
                  ex.exit_signal == (uint32_t)SIGKILL,
                  "LV_OK; EXITED/FAILED; exit_signal=SIGKILL",
                  "err=%s state=%u signal=%u", lvmps_err_name(err), ex.state, ex.exit_signal);
    }
    {
        lv_process_identity bogus = wrec.identity;
        lv_diag ds; lv_err eg;
        memset(&ds, 0, sizeof(ds));
        bogus.pid += 1;
        eg = lvmps_host_get_process(host, &bogus, &orec, &ds);
        m6cv_case("P04.T19", "get_process with a wrong pid identity is rejected (STALE_HANDLE; bare pid is not an identity)",
                  eg == LV_E_STALE_HANDLE, "LV_E_STALE_HANDLE", "err=%s detail=%s", lvmps_err_name(eg),
                  ds.detail ? ds.detail : "(null)");
    }

    memset(&d, 0, sizeof(d));
    err = lvmps_host_stop(host, 3000u, &d);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    {
        lv_diag ds; lv_err es;
        memset(&ds, 0, sizeof(ds));
        es = lvmps_host_status(host, &st, &ds);
        m6cv_case("P04.T20", "host_stop terminates remaining children and reports STOPPED with control_running=0 (no false completion of unresolved work)",
                  err == LV_OK && es == LV_OK && st.state == (uint32_t)LV_HOST_STOPPED && st.control_running == 0u,
                  "stop OK; state STOPPED; control_running=0", "stop=%s status=%s state=%u running=%u detail=%s",
                  lvmps_err_name(err), lvmps_err_name(es), st.state, st.control_running,
                  d.detail ? d.detail : "(null)");
    }
    m6cv_case("P04.T21", "host_close after stop succeeds", lvmps_host_close(host, &d) == LV_OK, "LV_OK", "close");
    if (cops->close(ctl, &d) == LV_OK) { c.ctl = NULL; }
    (void)sops->close(store, &d); c.store = NULL;
    if (c.root[0] != '\0') m6cv_rm_tree(c.root);
    free(arena_mem);
    return m6cv_finish();
}
