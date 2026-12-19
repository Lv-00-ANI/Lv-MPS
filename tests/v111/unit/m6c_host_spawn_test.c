/* M6c host spawn/supervision unit test (implementation-side): real fork/exec
 * via /bin/sleep and /bin/true, artifact SHA-256 verification, OS controls
 * actually applied and reported, admission against the operator anchor,
 * refusal never producing RUNNING, wait/terminate/stop lifecycle. */
#include <lvmps/kernel/host.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/fixed_point.h>
#include "internal/store/store_hash.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const lv_store_ops *lvmps_store_ops_v1(void);

static int g_fail;
#define CHECK(name, cond) do { if (cond) { printf("PASS %s\n", (name)); } else { printf("FAIL %s\n", (name)); g_fail++; } } while (0)

static int sha_file(const char *path, lv_digest *out)
{
    FILE *f = fopen(path, "rb");
    long sz;
    unsigned char *buf;
    size_t got;
    if (f == NULL) { return 0; }
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    sz = ftell(f);
    if (sz < 0) { fclose(f); return 0; }
    rewind(f);
    buf = (unsigned char *)malloc((size_t)sz + 1u);
    if (buf == NULL) { fclose(f); return 0; }
    got = fread(buf, 1u, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(buf); return 0; }
    memset(out, 0, sizeof(*out));
    out->algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    lvmps_sha256(buf, got, out->bytes);
    free(buf);
    return 1;
}

typedef struct hfix {
    lv_trust_anchor anchor;
    lv_deployment_record hostdep;
    lv_deployment_record dep;
    lv_artifact harts[2];
    lv_artifact arts[2];
    lv_os_permission_profile os;
    lv_resource_entry_decl res;
    uint8_t aev[8];
    uint8_t hev[8];
} hfix;

static uint64_t g_boot;
static uint64_t g_realm = 0x77u;

static lv_err hclock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}

static void hfix_init(hfix *f, int untrusted)
{
    lv_digest ds, dt;
    memset(f, 0, sizeof(*f));
    memset(f->aev, 0x51, sizeof(f->aev));
    memset(f->hev, 0x52, sizeof(f->hev));
    (void)sha_file("/bin/sleep", &ds);
    (void)sha_file("/bin/true", &dt);
    f->anchor.struct_size = (uint32_t)sizeof(f->anchor);
    f->anchor.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    f->anchor.anchor_id = "anchor.host";
    f->anchor.operator_id = "operator.host";
    f->anchor.evidence.data = f->aev;
    f->anchor.evidence.len = sizeof(f->aev);
    f->harts[0].name = "sleep";
    f->harts[0].digest = ds;
    f->harts[1].name = "true";
    f->harts[1].digest = dt;
    f->arts[0] = f->harts[0];
    f->arts[1] = f->harts[1];
    f->hostdep.struct_size = (uint32_t)sizeof(f->hostdep);
    f->hostdep.flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    f->hostdep.deployment_id = "dep.host.stage0";
    f->hostdep.operator_id = "operator.host";
    f->hostdep.trust_anchor_ref = "anchor.host";
    f->hostdep.mode_axis = (uint32_t)LV_MODE_RESTRICTED;
    f->hostdep.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    f->hostdep.isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    f->hostdep.language = (uint32_t)LV_COMPONENT_LANG_C;
    f->hostdep.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    f->hostdep.failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    f->hostdep.image_commit = "img-host-1";
    f->hostdep.artifacts = f->harts;
    f->hostdep.artifact_count = 2u;
    f->hostdep.failure_conditions = "refuse on unmet isolation";
    f->hostdep.verification_responsibility = "operator policy owner";
    f->hostdep.evidence.data = f->hev;
    f->hostdep.evidence.len = sizeof(f->hev);
    f->os.struct_size = (uint32_t)sizeof(f->os);
    f->os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    f->os.uid = 0;
    f->os.gid = 0;
    f->os.euid = -1;
    f->os.egid = -1;
    f->res.struct_size = (uint32_t)sizeof(f->res);
    f->res.kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT;
    f->res.flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED |
                              LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    f->res.entry_ref = "RLIMIT_NOFILE";
    f->res.limit_value = 256u;
    f->dep.struct_size = (uint32_t)sizeof(f->dep);
    f->dep.flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    f->dep.deployment_id = untrusted ? "dep.worker.untrusted" : "dep.host.stage0";
    f->dep.operator_id = "operator.host";
    f->dep.trust_anchor_ref = "anchor.host";
    f->dep.mode_axis = (uint32_t)LV_MODE_RESTRICTED;
    f->dep.trust_class = untrusted ? (uint32_t)LV_TRUST_CLASS_UNTRUSTED
                                   : (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    f->dep.isolation_form = untrusted ? (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS
                                      : (uint32_t)LV_ISOLATION_SAME_PROCESS;
    f->dep.language = (uint32_t)LV_COMPONENT_LANG_C;
    f->dep.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    f->dep.failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    f->dep.image_commit = "img-host-1";
    f->dep.artifacts = f->arts;
    f->dep.artifact_count = 2u;
    f->dep.failure_conditions = "refuse on unmet isolation";
    f->dep.verification_responsibility = "operator policy owner";
    f->dep.evidence.data = f->hev;
    f->dep.evidence.len = sizeof(f->hev);
    if (untrusted) {
        f->dep.os_permissions = &f->os;
        f->dep.resource_entries = &f->res;
        f->dep.resource_entry_count = 1u;
    }
}

static lv_process_spawn mk_spawn(const lv_deployment_record *dep, const char *name,
                                 const char *path, const lv_digest *dig, int has_dig,
                                 uint32_t role, int mode)
{
    lv_process_spawn s;
    static const char *argv_sleep[3];
    static const char *argv_true[2];
    static const char *envp[1];
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.role = role;
    s.image_commit = "img-host-1";
    s.artifact_name = name;
    s.artifact_path = path;
    if (dig != NULL) { s.artifact_digest = *dig; }
    s.has_artifact_digest = has_dig ? 1u : 0u;
    if (mode == 0) {
        argv_sleep[0] = path; argv_sleep[1] = "2"; argv_sleep[2] = NULL;
        s.argv = argv_sleep; s.argc = 2u;
    } else {
        argv_true[0] = path; argv_true[1] = NULL;
        s.argv = argv_true; s.argc = 1u;
    }
    envp[0] = "PATH=/usr/bin:/bin";
    s.envp = envp;
    s.envc = 1u;
    s.cwd = "/tmp";
    s.control_fd = -1;
    s.stdio_fds[0] = -1; s.stdio_fds[1] = -1; s.stdio_fds[2] = -1;
    s.deployment = dep;
    s.max_restarts = 1u;
    return s;
}

int main(void)
{
    static uint8_t arenamem[131072] __attribute__((aligned(64)));
    lv_arena *arena = NULL;
    lv_store_open_config soc;
    lv_store *store = NULL;
    const lv_store_ops *sops = lvmps_store_ops_v1();
    lv_host_config hc;
    lv_host *host = NULL;
    lv_diag d;
    hfix f;
    char root[128];
    lv_digest ds, dt, bad;
    lv_err err;
    lv_process_spawn sp;
    lv_process_record rec, rec2;
    lv_process_exit ex;
    lv_host_status st;
    lv_deployment_decision dec;
    lv_isolation_applied actual;
    uint32_t cnt = 0u;

    g_boot = lvmps_boot_generation();
    memset(&d, 0, sizeof(d));
    hfix_init(&f, 1);
    (void)sha_file("/bin/sleep", &ds);
    (void)sha_file("/bin/true", &dt);
    bad = ds;
    bad.bytes[0] ^= 0xffu;
    (void)snprintf(root, sizeof(root), "/var/tmp/lv-mps-m6c-host-%ld", (long)getpid());
    memset(&soc, 0, sizeof(soc));
    soc.struct_size = (uint32_t)sizeof(soc);
    soc.root_path = root;
    soc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    CHECK("store open", sops->open(&soc, &store, &d) == LV_OK);
    CHECK("arena", lvmps_arena_create(arenamem, sizeof(arenamem), &arena) == LV_OK);
    memset(&hc, 0, sizeof(hc));
    hc.struct_size = (uint32_t)sizeof(hc);
    hc.arena = arena;
    hc.realm = g_realm;
    hc.boot_generation = g_boot;
    hc.runtime_dir = "/var/tmp";
    hc.store = sops;
    hc.store_handle = store;
    hc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    hc.operator_anchor = &f.anchor;
    hc.deployment = &f.hostdep;
    hc.max_children = 8u;
    hc.max_restarts = 4u;
    hc.clock = hclock;
    hc.clock_ctx = NULL;
    err = lvmps_host_create(&hc, &host, &d);
    CHECK("host create validates anchor/deployment", err == LV_OK && host != NULL);
    if (host == NULL) { printf("[m6c_host_spawn] failed=%d\n", g_fail); return 1; }

    memset(&actual, 0, sizeof(actual));
    actual.struct_size = (uint32_t)sizeof(actual);
    actual.flags = (uint32_t)LV_ISOLATION_APPLIED_FLAG_VERIFIED;
    actual.form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
    actual.trust_class = (uint32_t)LV_TRUST_CLASS_UNTRUSTED;
    actual.applied_os_flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    actual.applied_resource_entries = 1u;
    actual.no_new_privs_enforced = 1u;
    memset(&dec, 0, sizeof(dec));
    dec.struct_size = (uint32_t)sizeof(dec);
    CHECK("host_admit returns ADMIT for enforced untrusted actual",
          lvmps_host_admit(host, &f.dep, &actual, &dec, &d) == LV_OK &&
          dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
          dec.lower_layer_signature_verified == 0u);
    actual.observed_only = 1u;
    memset(&dec, 0, sizeof(dec));
    dec.struct_size = (uint32_t)sizeof(dec);
    CHECK("host_admit returns REFUSE for observed-only actual",
          lvmps_host_admit(host, &f.dep, &actual, &dec, &d) == LV_OK &&
          dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          dec.detail != NULL &&
          strcmp(dec.detail, "deploy.observation_not_enforcement") == 0);
    actual.observed_only = 0u;

    /* real untrusted isolated worker: /bin/sleep 2 */
    sp = mk_spawn(&f.dep, "sleep", "/bin/sleep", &ds, 1,
                  (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 0);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = lvmps_host_spawn(host, &sp, &rec, &d);
    CHECK("spawn untrusted isolated worker admitted + RUNNING",
          err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING &&
          rec.identity.pid > 0 && rec.identity.start_time != 0u &&
          rec.role == (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER &&
          rec.artifact_verified == 1u &&
          rec.isolation_form == (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS &&
          (rec.applied_os_flags & (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                           LV_OS_PERM_FLAG_DROP_CAPS)) ==
              (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS) &&
          rec.applied_resource_entries >= 1u && rec.observed_only == 0u &&
          rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
          rec.admission.lower_layer_signature_verified == 0u);
    if (rec.state == (uint32_t)LV_PROCESS_RUNNING) {
        lv_process_record g;
        lv_host_status stl;
        memset(&g, 0, sizeof(g));
        CHECK("get_process by full identity",
              lvmps_host_get_process(host, &rec.identity, &g, &d) == LV_OK &&
              g.identity.pid == rec.identity.pid &&
              g.identity.start_time == rec.identity.start_time &&
              g.state == (uint32_t)LV_PROCESS_RUNNING);
        memset(&stl, 0, sizeof(stl));
        stl.struct_size = (uint32_t)sizeof(stl);
        CHECK("status shows one running child",
              lvmps_host_status(host, &stl, &d) == LV_OK &&
              stl.processes == 1u && stl.running_children == 1u &&
              stl.state == (uint32_t)LV_HOST_RUNNING);
        cnt = 0u;
        CHECK("list_processes capacity semantics",
              lvmps_host_list_processes(host, NULL, 0u, &cnt, &d) == LV_E_ARENA_FULL &&
              cnt == 1u &&
              lvmps_host_list_processes(host, &g, 1u, &cnt, &d) == LV_OK && cnt == 1u);
        memset(&ex, 0, sizeof(ex));
        ex.struct_size = (uint32_t)sizeof(ex);
        err = lvmps_host_terminate(host, &rec.identity, (uint32_t)SIGTERM, 3000u, &d);
        CHECK("terminate signals and reaps child", err == LV_OK);
        memset(&g, 0, sizeof(g));
        err = lvmps_host_get_process(host, &rec.identity, &g, &d);
        CHECK("terminated child is FAILED with signal recorded (never RUNNING)",
              err == LV_OK && g.state == (uint32_t)LV_PROCESS_FAILED &&
              g.exit_signal == (uint32_t)SIGTERM);
        err = lvmps_host_wait(host, &rec.identity, 1000u, &ex, &d);
        CHECK("wait after exit returns the recorded outcome",
              err == LV_OK && ex.state == (uint32_t)LV_PROCESS_FAILED &&
              ex.exit_signal == (uint32_t)SIGTERM);
        {
            lv_process_identity reused = rec.identity;
            reused.start_time += 1u;
            err = lvmps_host_terminate(host, &reused, 15u, 100u, &d);
            CHECK("identity with wrong start_time rejected (pid reuse)",
                  err == LV_E_STALE_HANDLE && d.detail != NULL &&
                  strcmp(d.detail, "host.pid_reuse") == 0);
        }
    }

    /* normal exit path via /bin/true */
    sp = mk_spawn(&f.dep, "true", "/bin/true", &dt, 1,
                  (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 1);
    memset(&rec2, 0, sizeof(rec2));
    rec2.struct_size = (uint32_t)sizeof(rec2);
    err = lvmps_host_spawn(host, &sp, &rec2, &d);
    CHECK("spawn /bin/true worker", err == LV_OK &&
          rec2.state == (uint32_t)LV_PROCESS_RUNNING);
    if (rec2.state == (uint32_t)LV_PROCESS_RUNNING) {
        memset(&ex, 0, sizeof(ex));
        ex.struct_size = (uint32_t)sizeof(ex);
        err = lvmps_host_wait(host, &rec2.identity, 5000u, &ex, &d);
        CHECK("wait observes normal exit code 0",
              err == LV_OK && ex.state == (uint32_t)LV_PROCESS_EXITED &&
              ex.exit_code == 0u && ex.exit_signal == 0u);
    }

    /* artifact digest mismatch -> refused, terminated, no RUNNING record */
    sp = mk_spawn(&f.dep, "sleep", "/bin/sleep", &bad, 1,
                  (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 0);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = lvmps_host_spawn(host, &sp, &rec, &d);
    CHECK("artifact digest mismatch refused with REFUSED record",
          err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, "host.artifact") == 0 &&
          rec.state == (uint32_t)LV_PROCESS_REFUSED);
    sp = mk_spawn(&f.dep, "sleep", "/bin/sleep", NULL, 0,
                  (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 0);
    err = lvmps_host_spawn(host, &sp, &rec, &d);
    CHECK("untrusted spawn without artifact digest refused",
          err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, "host.artifact") == 0);
    sp = mk_spawn(&f.dep, "sleep", "/bin/sleep", &ds, 1,
                  (uint32_t)LV_PROCESS_ROLE_WORKER, 0);
    err = lvmps_host_spawn(host, &sp, &rec, &d);
    CHECK("untrusted worker role (not isolated worker) refused",
          err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
          strcmp(d.detail, "host.isolation_required") == 0);

    /* declared ISOLATED with seccomp that the host cannot apply is refused */
    {
        hfix g;
        hfix_init(&g, 1);
        g.dep.deployment_id = "dep.worker.isolated-seccomp";
        g.dep.isolation_form = (uint32_t)LV_ISOLATION_ISOLATED_PROCESS;
        g.os.flags |= (uint32_t)LV_OS_PERM_FLAG_SECCOMP;
        g.os.seccomp_profile_ref = "profile-not-installed-here";
        sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", &ds, 1,
                      (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 0);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        CHECK("unachievable declared seccomp refused, no RUNNING record",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
              strcmp(d.detail, "deploy.os_permissions") == 0 &&
              rec.state == (uint32_t)LV_PROCESS_REFUSED);
    }

    /* required resource entry the host cannot enforce -> observed_only refuse */
    {
        hfix g;
        hfix_init(&g, 1);
        g.dep.deployment_id = "dep.worker.no-entry";
        g.res.kind = (uint32_t)LV_RESOURCE_ENTRY_OTHER;
        g.res.entry_ref = "opaque-owner-entry";
        sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", &ds, 1,
                      (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 0);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        CHECK("unenforceable required resource entry refused as observation-only",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
              strcmp(d.detail, "deploy.observation_not_enforcement") == 0 &&
              rec.state == (uint32_t)LV_PROCESS_REFUSED);
    }

    /* close with a live child must not silently kill it */
    {
        lv_process_record live;
        sp = mk_spawn(&f.dep, "sleep", "/bin/sleep", &ds, 1,
                      (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER, 0);
        memset(&live, 0, sizeof(live));
        live.struct_size = (uint32_t)sizeof(live);
        err = lvmps_host_spawn(host, &sp, &live, &d);
        CHECK("spawn live child for close/stop checks",
              err == LV_OK && live.state == (uint32_t)LV_PROCESS_RUNNING);
        if (err == LV_OK && live.state == (uint32_t)LV_PROCESS_RUNNING) {
            err = lvmps_host_close(host, &d);
            CHECK("close with running child refused (no silent kill)",
                  err == LV_E_NOT_READY);
            err = lvmps_host_stop(host, 3000u, &d);
            CHECK("stop terminates children and reaches STOPPED",
                  err == LV_OK &&
                  lvmps_host_status(host, &st, &d) == LV_OK &&
                  st.state == (uint32_t)LV_HOST_STOPPED &&
                  st.running_children == 0u);
            {
                lv_process_record g;
                memset(&g, 0, sizeof(g));
                CHECK("stopped child recorded FAILED (killed), not RUNNING",
                      lvmps_host_get_process(host, &live.identity, &g, &d) == LV_OK &&
                      g.state != (uint32_t)LV_PROCESS_RUNNING);
            }
        }
    }
    err = lvmps_host_close(host, &d);
    CHECK("host close after stop", err == LV_OK);
    {
        lv_host *h2 = NULL;
        err = lvmps_host_create(&hc, &h2, &d);
        CHECK("host create again", err == LV_OK && h2 != NULL);
        if (h2 != NULL) {
            uint64_t gen_out = 0u;
            CHECK("control ops unavailable reported",
                  lvmps_host_allocate_control_generation(h2, &gen_out, &d) ==
                      LV_E_NOT_READY && d.detail != NULL &&
                  strcmp(d.detail, "host.control_unavailable") == 0 &&
                  gen_out == 0u);
            CHECK("close idle host", lvmps_host_close(h2, &d) == LV_OK);
        }
    }
    (void)sops->close(store, &d);
    printf("[m6c_host_spawn] failed=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}