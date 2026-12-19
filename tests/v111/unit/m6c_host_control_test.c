/* M6c host control-supervision unit test (implementation-side): real
 * kplug.control generation allocation + real /bin/sleep control processes.
 * Covers allocate -> start_control (unique gen), duplicate start refused,
 * kill -> restart_control fences old and allocates a new generation, restart
 * while old alive fences the live old process first, stale explicit
 * generation refused before fencing. */
#include <lvmps/kernel/host.h>
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/fixed_point.h>
#include "internal/store/store_hash.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const lv_store_ops *lvmps_store_ops_v1(void);
const lv_control_ops *lvmps_control_ops_v1(void);

static int g_fail;
#define CHECK(name, cond) do { if (cond) { printf("PASS %s\n", (name)); } else { printf("FAIL %s\n", (name)); g_fail++; } } while (0)

static int sha_file(const char *path, lv_digest *out)
{
    FILE *f = fopen(path, "rb");
    long sz;
    unsigned char *buf;
    size_t got;
    if (f == NULL) { return 0; }
    (void)fseek(f, 0, SEEK_END);
    sz = ftell(f);
    rewind(f);
    buf = (unsigned char *)malloc((size_t)sz + 1u);
    if (buf == NULL) { fclose(f); return 0; }
    got = fread(buf, 1u, (size_t)sz, f);
    fclose(f);
    memset(out, 0, sizeof(*out));
    out->algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    lvmps_sha256(buf, got, out->bytes);
    free(buf);
    return 1;
}

static uint64_t g_boot;
static uint64_t g_realm = 0x77u;

static lv_err hclock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}

static lv_process_spawn mk_control_spawn(const lv_deployment_record *dep,
                                         const lv_digest *dig, uint32_t flags,
                                         uint64_t gen, int32_t control_fd)
{
    static const char *argv_sleep[3] = { "/bin/sleep", "5", NULL };
    static const char *envp[1] = { "PATH=/usr/bin:/bin" };
    lv_process_spawn s;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.flags = flags;
    s.role = (uint32_t)LV_PROCESS_ROLE_CONTROL;
    s.image_commit = "img-host-1";
    s.artifact_name = "sleep";
    s.artifact_path = "/bin/sleep";
    s.artifact_digest = *dig;
    s.has_artifact_digest = 1u;
    s.argv = argv_sleep;
    s.argc = 2u;
    s.envp = envp;
    s.envc = 1u;
    s.cwd = "/tmp";
    s.control.realm = g_realm;
    s.control.boot_generation = g_boot;
    s.control.generation = gen;
    s.control_endpoint_id = gen != 0u ? 500u + gen : 599u;
    s.control_fd = control_fd;
    s.stdio_fds[0] = -1; s.stdio_fds[1] = -1; s.stdio_fds[2] = -1;
    s.deployment = dep;
    s.max_restarts = 4u;
    return s;
}

int main(void)
{
    static uint8_t arenamem[131072] __attribute__((aligned(64)));
    lv_arena *arena = NULL;
    lv_store_open_config soc;
    lv_store *store = NULL;
    const lv_store_ops *sops = lvmps_store_ops_v1();
    const lv_control_ops *cops = lvmps_control_ops_v1();
    lv_control_config ccfg;
    lv_control *ctl = NULL;
    lv_host_config hc;
    lv_host *host = NULL;
    lv_diag d;
    char root[128];
    lv_digest ds;
    lv_trust_anchor anchor;
    lv_deployment_record dep;
    lv_artifact art;
    uint8_t aev[8], dev_ev[8];
    uint64_t gen1 = 0u, gen2 = 0u;
    lv_process_spawn sp;
    lv_process_record rec, rec2, rec3;
    lv_host_status st;
    lv_err err;
    int pfd[2];
    lv_control_record crec;

    g_boot = lvmps_boot_generation();
    memset(&d, 0, sizeof(d));
    (void)sha_file("/bin/sleep", &ds);
    memset(aev, 0x61, sizeof(aev));
    memset(dev_ev, 0x62, sizeof(dev_ev));
    memset(&anchor, 0, sizeof(anchor));
    anchor.struct_size = (uint32_t)sizeof(anchor);
    anchor.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    anchor.anchor_id = "anchor.host.ctl";
    anchor.operator_id = "operator.host.ctl";
    anchor.evidence.data = aev;
    anchor.evidence.len = sizeof(aev);
    memset(&art, 0, sizeof(art));
    art.name = "sleep";
    art.digest = ds;
    memset(&dep, 0, sizeof(dep));
    dep.struct_size = (uint32_t)sizeof(dep);
    dep.flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    dep.deployment_id = "dep.control.trusted";
    dep.operator_id = "operator.host.ctl";
    dep.trust_anchor_ref = "anchor.host.ctl";
    dep.mode_axis = (uint32_t)LV_MODE_RESTRICTED;
    dep.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    dep.isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    dep.language = (uint32_t)LV_COMPONENT_LANG_C;
    dep.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    dep.failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    dep.image_commit = "img-host-1";
    dep.artifacts = &art;
    dep.artifact_count = 1u;
    dep.failure_conditions = "refuse on unmet";
    dep.verification_responsibility = "operator policy owner";
    dep.evidence.data = dev_ev;
    dep.evidence.len = sizeof(dev_ev);

    (void)snprintf(root, sizeof(root), "/var/tmp/lv-mps-m6c-hctl-%ld", (long)getpid());
    memset(&soc, 0, sizeof(soc));
    soc.struct_size = (uint32_t)sizeof(soc);
    soc.root_path = root;
    soc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    CHECK("store open", sops->open(&soc, &store, &d) == LV_OK);
    CHECK("arena", lvmps_arena_create(arenamem, sizeof(arenamem), &arena) == LV_OK);
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.struct_size = (uint32_t)sizeof(ccfg);
    ccfg.arena = arena;
    ccfg.realm = g_realm;
    ccfg.boot_generation = g_boot;
    ccfg.store = sops;
    ccfg.store_handle = store;
    ccfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    ccfg.max_instances = 16u;
    ccfg.max_txns = 4u;
    ccfg.clock = hclock;
    ccfg.clock_ctx = NULL;
    err = cops->open(NULL, &ccfg, &ctl, &d);
    CHECK("control service open", err == LV_OK && ctl != NULL);
    if (ctl == NULL) { printf("[m6c_host_control] failed=%d\n", g_fail); return 1; }

    memset(&hc, 0, sizeof(hc));
    hc.struct_size = (uint32_t)sizeof(hc);
    hc.arena = arena;
    hc.realm = g_realm;
    hc.boot_generation = g_boot;
    hc.runtime_dir = "/var/tmp";
    hc.store = sops;
    hc.store_handle = store;
    hc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    hc.operator_anchor = &anchor;
    hc.deployment = &dep;
    hc.control = cops;
    hc.control_handle = ctl;
    hc.max_children = 8u;
    hc.max_restarts = 4u;
    hc.clock = hclock;
    hc.clock_ctx = NULL;
    err = lvmps_host_create(&hc, &host, &d);
    CHECK("host create with control ops", err == LV_OK && host != NULL);
    if (host == NULL) { printf("[m6c_host_control] failed=%d\n", g_fail); return 1; }

    CHECK("allocate unique control generation via kplug.control",
          lvmps_host_allocate_control_generation(host, &gen1, &d) == LV_OK && gen1 == 1u);
    {
        uint64_t gdup = 0u;
        CHECK("next allocation is monotonic",
              lvmps_host_allocate_control_generation(host, &gdup, &d) == LV_OK &&
              gdup == 2u);
    }
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    CHECK("control record sees published gen1",
          cops->get_control(ctl, &crec, &d) == LV_OK && crec.published == 1u &&
          crec.control.generation == 1u);
    if (pipe(pfd) != 0) { return 2; }
    sp = mk_control_spawn(&dep, &ds, (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL,
                          gen1, pfd[0]);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    err = lvmps_host_start_control(host, &sp, &rec, &d);
    CHECK("start_control spawns the initial control process",
          err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING &&
          rec.role == (uint32_t)LV_PROCESS_ROLE_CONTROL &&
          rec.control.generation == 1u && rec.identity.control_generation == 1u &&
          rec.identity.pid > 0 && rec.artifact_verified == 1u);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    CHECK("host status shows running control",
          lvmps_host_status(host, &st, &d) == LV_OK && st.control_running == 1u &&
          st.control_process.pid == rec.identity.pid &&
          st.control_process.control_generation == 1u && st.control_restarts == 0u);
    err = lvmps_host_start_control(host, &sp, &rec2, &d);
    CHECK("second initial control refused while one runs",
          err == LV_E_NOT_READY && d.detail != NULL &&
          strcmp(d.detail, "host.control_running") == 0);

    /* kill the control process; status observes it, restart allocates gen3 */
    err = lvmps_host_terminate(host, &rec.identity, (uint32_t)SIGKILL, 2000u, &d);
    CHECK("terminate control process", err == LV_OK);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    CHECK("status shows control not running after exit",
          lvmps_host_status(host, &st, &d) == LV_OK && st.control_running == 0u);
    sp = mk_control_spawn(&dep, &ds, (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART,
                          0u, pfd[0]);
    memset(&rec2, 0, sizeof(rec2));
    rec2.struct_size = (uint32_t)sizeof(rec2);
    err = lvmps_host_restart_control(host, &sp, &rec2, &d);
    CHECK("restart_control allocates a fresh generation and spawns",
          err == LV_OK && rec2.state == (uint32_t)LV_PROCESS_RUNNING &&
          rec2.control.generation == 3u && rec2.identity.control_generation == 3u &&
          rec2.identity.pid != rec.identity.pid);
    CHECK("new control generation is greater than old", gen2 == 0u &&
          rec2.control.generation > rec.control.generation);
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    CHECK("status: restart counted, old control isolated",
          lvmps_host_status(host, &st, &d) == LV_OK && st.control_running == 1u &&
          st.control_restarts == 1u && st.old_control_isolated == 1u &&
          st.control_process.control_generation == 3u);

    /* restart while old control is alive: the host fences the live old first */
    {
        lv_process_identity oldid = rec2.identity;
        sp = mk_control_spawn(&dep, &ds, (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART,
                              0u, pfd[0]);
        memset(&rec3, 0, sizeof(rec3));
        rec3.struct_size = (uint32_t)sizeof(rec3);
        err = lvmps_host_restart_control(host, &sp, &rec3, &d);
        CHECK("restart_control fences the live old control then spawns new",
              err == LV_OK && rec3.state == (uint32_t)LV_PROCESS_RUNNING &&
              rec3.control.generation == 4u && rec3.identity.pid != oldid.pid);
        CHECK("fenced old control process is gone", kill((pid_t)oldid.pid, 0) != 0);
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        CHECK("restart count is two",
              lvmps_host_status(host, &st, &d) == LV_OK && st.control_restarts == 2u &&
              st.control_running == 1u);
    }
    /* stale explicit generation is refused before any fence happens */
    {
        lv_process_identity live = rec3.identity;
        sp = mk_control_spawn(&dep, &ds, (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART,
                              2u, pfd[0]);
        err = lvmps_host_restart_control(host, &sp, &rec2, &d);
        CHECK("stale explicit generation refused",
              err == LV_E_NOT_READY && d.detail != NULL &&
              strcmp(d.detail, "host.control_gen") == 0);
        CHECK("current control was not fenced by the refused restart",
              lvmps_host_get_process(host, &live, &rec2, &d) == LV_OK &&
              rec2.state == (uint32_t)LV_PROCESS_RUNNING);
    }
    err = lvmps_host_stop(host, 3000u, &d);
    CHECK("stop host terminates remaining control", err == LV_OK &&
          lvmps_host_status(host, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_HOST_STOPPED && st.control_running == 0u);
    CHECK("host close", lvmps_host_close(host, &d) == LV_OK);
    CHECK("control close", cops->close(ctl, &d) == LV_OK);
    (void)sops->close(store, &d);
    close(pfd[0]);
    close(pfd[1]);
    printf("[m6c_host_control] failed=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}