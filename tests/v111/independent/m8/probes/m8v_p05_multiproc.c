/* M8-P05 independent probe: real multiprocess slice (MPS-12/51). A trusted
 * control process and an OS-isolated untrusted worker have distinct pids and
 * OS principals; killing the control process does not kill/restart the
 * surviving isolated worker; restarting control yields a new generation/pid
 * while the worker pid is unchanged. Does NOT verify recovery-integrated
 * rebuild (M6c P06/U-REBUILD-FULL remains blocked). */
#define _GNU_SOURCE 1
#include "m8v_common.h"
#include "m8v_model.h"
#include "m8v_fixture.h"
#include <lvmps/kernel/host.h>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int count_m8v_children(void)
{
    DIR *dd = opendir("/proc");
    struct dirent *en; int n = 0;
    if (dd == NULL) return -1;
    while ((en = readdir(dd)) != NULL) {
        char path[512], comm[64];
        if (en->d_name[0] < '0' || en->d_name[0] > '9') continue;
        (void)snprintf(path, sizeof(path), "/proc/%s/comm", en->d_name);
        if (m8v_proc_read_file(path, comm, sizeof(comm)) == 0 && strncmp(comm, "m8v_child", 9) == 0) n++;
    }
    closedir(dd);
    return n;
}

int main(void)
{
    m8v_env env; lv_host *host = NULL; lv_diag d; lv_err err;
    lv_digest dig, bdig; lv_artifact art;
    lv_os_permission_profile osp; lv_resource_entry_decl rent;
    lv_deployment_record dep; lv_process_spawn sp; lv_process_record wrec, crec, crec2;
    lv_host_status st; lv_control_record ctlrec;
    char helper[1200], dir[1024], stbuf[128];
    static const char *const argv_child[3] = { "m8v_child", "probe", NULL };
    static const char *const envp_child[1] = { "PATH=/usr/bin:/bin" };
    static const char *const argv_sleep[3] = { "/bin/sleep", "30", NULL };
    static const char *const envp_sleep[1] = { "PATH=/usr/bin:/bin" };
    int cfd[2] = { -1, -1 }, wfd[2] = { -1, -1 };
    uint64_t gen = 0u;
    int64_t cpid, wpid;

    m8v_probe = "M8-P05";
    m8v_case("P05.C00", "independent SHA-256 model self-check", m8v_sha256_self_check(), "FIPS vector matches", "self_check");
    if (!m8v_sha256_self_check()) return m8v_finish();
    if (pipe(cfd) != 0 || pipe(wfd) != 0) { m8v_block("P05.S00", "pipes", "pipe failed"); return m8v_finish(); }
    if (m8v_env_init(&env, "p05") != LV_OK) { m8v_block("P05.S01", "fixture env", "env init failed"); return m8v_finish(); }
    if (m8v_host_create(&env, &host, 8u) != LV_OK || host == NULL) { m8v_block("P05.S02", "host create", "host create failed"); m8v_env_fini(&env); return m8v_finish(); }
    if (getenv("M8V_CHILD_PATH") != NULL) { (void)snprintf(helper, sizeof(helper), "%s", getenv("M8V_CHILD_PATH")); }
    else { if (m8v_self_dir(dir, sizeof(dir)) != 0) (void)snprintf(dir, sizeof(dir), "."); (void)snprintf(helper, sizeof(helper), "%s/m8v_child", dir); }
    if (m8v_sha256_file(helper, &dig) != 0) { m8v_block("P05.S03", "helper artifact", "helper missing"); return m8v_finish(); }
    memset(&art, 0, sizeof(art)); art.name = "m8v_child"; art.digest = dig; bdig = dig; bdig.bytes[0] ^= 0x7Fu;

    /* control process: trusted /bin/sleep, allocated unique generation */
    memset(&crec, 0, sizeof(crec)); crec.struct_size = (uint32_t)sizeof(crec); memset(&d, 0, sizeof(d));
    err = lvmps_host_allocate_control_generation(host, &gen, &d);
    m8v_case("P05.T01", "host allocates a unique non-zero control generation for the initial control process",
             err == LV_OK && gen != 0u, "LV_OK + gen>0", "err=%s gen=%llu detail=%s", lvmps_err_name(err), (unsigned long long)gen, d.detail ? d.detail : "(null)");
    memset(&sp, 0, sizeof(sp)); sp.struct_size = (uint32_t)sizeof(sp);
    sp.flags = (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL;
    sp.role = (uint32_t)LV_PROCESS_ROLE_CONTROL;
    sp.image_commit = env.host_dep.image_commit; sp.artifact_name = "sleep"; sp.artifact_path = "/bin/sleep";
    sp.artifact_digest = env.host_art.digest; sp.has_artifact_digest = 1u;
    sp.argv = argv_sleep; sp.argc = 2u; sp.envp = envp_sleep; sp.envc = 1u; sp.cwd = "/tmp";
    sp.control.realm = env.realm; sp.control.boot_generation = env.boot; sp.control.generation = gen;
    sp.control_endpoint_id = 700u; sp.control_fd = cfd[0];
    sp.stdio_fds[0] = -1; sp.stdio_fds[1] = -1; sp.stdio_fds[2] = -1;
    sp.deployment = &env.host_dep;
    memset(&d, 0, sizeof(d));
    err = lvmps_host_start_control(host, &sp, &crec, &d);
    cpid = crec.identity.pid;
    m8v_case("P05.T02", "real control process RUNNING as trusted /bin/sleep with allocated control generation",
             err == LV_OK && crec.state == (uint32_t)LV_PROCESS_RUNNING && cpid > 1 && crec.control.generation == gen && m8v_pid_alive(cpid),
             "RUNNING control pid>1, generation==allocated", "err=%s detail=%s state=%u pid=%lld gen=%llu", lvmps_err_name(err), d.detail ? d.detail : "(null)", crec.state, (long long)cpid, (unsigned long long)crec.control.generation);
    if (err != LV_OK || crec.state != (uint32_t)LV_PROCESS_RUNNING) { (void)lvmps_host_close(host, &d); m8v_env_fini(&env); return m8v_finish(); }

    /* isolated untrusted worker */
    memset(&osp, 0, sizeof(osp)); osp.struct_size = (uint32_t)sizeof(osp);
    osp.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    osp.uid = 65534; osp.gid = 65534; osp.euid = -1; osp.egid = -1; osp.capability_mask = 0u;
    memset(&rent, 0, sizeof(rent)); rent.struct_size = (uint32_t)sizeof(rent);
    rent.kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT; rent.entry_ref = "RLIMIT_NOFILE"; rent.limit_value = 48u;
    rent.flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    m8v_make_dep(&dep, "dep.m8v.p05.worker", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp, &rent, 1u, 0u);
    m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, wfd[1]);
    memset(&wrec, 0, sizeof(wrec)); wrec.struct_size = (uint32_t)sizeof(wrec); memset(&d, 0, sizeof(d));
    err = lvmps_host_spawn(host, &sp, &wrec, &d);
    wpid = wrec.identity.pid;
    m8v_case("P05.T03", "real untrusted isolated worker RUNNING with ADMIT, real isolation, and a pid distinct from control and host",
             err == LV_OK && wrec.state == (uint32_t)LV_PROCESS_RUNNING && wrec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
             wrec.isolation_form == (uint32_t)LV_ISOLATION_ISOLATED_PROCESS && wpid > 1 && wpid != cpid && wpid != (int64_t)getpid() && m8v_pid_alive(wpid),
             "RUNNING worker; ADMIT; ISOLATED; pid != control pid != host pid", "err=%s detail=%s state=%u wpid=%lld cpid=%lld hostpid=%lld form=%u",
             lvmps_err_name(err), d.detail ? d.detail : "(null)", wrec.state, (long long)wpid, (long long)cpid, (long long)getpid(), wrec.isolation_form);
    if (err != LV_OK || wrec.state != (uint32_t)LV_PROCESS_RUNNING) { (void)lvmps_host_stop(host, 3000u, &d); (void)lvmps_host_close(host, &d); m8v_env_fini(&env); return m8v_finish(); }
    (void)close(wfd[1]); wfd[1] = -1;

    m8v_case("P05.T04", "control and worker run as distinct OS principals: /proc/<cpid> Uid real=0 while /proc/<wpid> Uid all=65534 and NoNewPrivs=1",
             ({ char b[128]; int okc = 0, okw = 0; (void)m8v_proc_status_field(cpid, "Uid", b, sizeof(b)); okc = (b[0] == '0');
                (void)m8v_proc_status_field(wpid, "Uid", b, sizeof(b)); okw = (strncmp(b, "65534", 5) == 0);
                (void)m8v_proc_status_field(wpid, "NoNewPrivs", stbuf, sizeof(stbuf)); okc && okw && atoi(stbuf) == 1; }),
             "control Uid real=0; worker Uid=65534; worker NoNewPrivs=1", "control/worker principal separation");
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st); (void)lvmps_host_status(host, &st, &d);
    m8v_case("P05.T05", "host status reports control_running=1, control_process.pid==control pid, running_children>=2 (control + worker)",
             st.control_running == 1u && st.control_process.pid == cpid && st.running_children >= 2u,
             "control_running=1, control pid match, running_children>=2", "running=%u cpid=%lld ctrl_pid=%lld children=%u", st.control_running, (long long)cpid, (long long)st.control_process.pid, st.running_children);

    /* kill control: worker must survive */
    memset(&d, 0, sizeof(d));
    err = lvmps_host_terminate(host, &crec.identity, (uint32_t)SIGKILL, 2000u, &d);
    usleep(150000);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st); { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)lvmps_host_status(host, &st, &ds); }
    { lv_process_record wchk; lv_diag ds; memset(&wchk, 0, sizeof(wchk)); wchk.struct_size = (uint32_t)sizeof(wchk); memset(&ds, 0, sizeof(ds));
      lv_err eg = lvmps_host_get_process(host, &wrec.identity, &wchk, &ds);
      m8v_case("P05.T06", "killing the control process (SIGKILL) leaves the isolated worker alive and RUNNING with the same pid; status control_running=0; the worker's identity is unchanged",
               err == LV_OK && !m8v_pid_alive(cpid) && m8v_pid_alive(wpid) && st.control_running == 0u &&
               eg == LV_OK && wchk.state == (uint32_t)LV_PROCESS_RUNNING && wchk.identity.pid == wpid, "control dead, worker alive RUNNING, control_running=0",
               "term=%s cpid_alive=%d wpid_alive=%d control_running=%u get=%s worker_state=%u", lvmps_err_name(err), m8v_pid_alive(cpid), m8v_pid_alive(wpid), st.control_running, lvmps_err_name(eg), wchk.state);
    }
    m8v_case("P05.T07", "exactly one m8v_child worker process exists after control death (no duplicate/restarted worker)",
             count_m8v_children() == 1, "1 m8v_child", "count=%d", count_m8v_children());

    /* restart control: new generation/pid, worker unchanged */
    memset(&sp, 0, sizeof(sp)); sp.struct_size = (uint32_t)sizeof(sp);
    sp.flags = (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART;
    sp.role = (uint32_t)LV_PROCESS_ROLE_CONTROL;
    sp.image_commit = env.host_dep.image_commit; sp.artifact_name = "sleep"; sp.artifact_path = "/bin/sleep";
    sp.artifact_digest = env.host_art.digest; sp.has_artifact_digest = 1u;
    sp.argv = argv_sleep; sp.argc = 2u; sp.envp = envp_sleep; sp.envc = 1u; sp.cwd = "/tmp";
    sp.control.realm = env.realm; sp.control.boot_generation = env.boot; sp.control.generation = 0u; sp.control_endpoint_id = 701u; sp.control_fd = cfd[0];
    sp.stdio_fds[0] = -1; sp.stdio_fds[1] = -1; sp.stdio_fds[2] = -1;
    sp.deployment = &env.host_dep;
    memset(&crec2, 0, sizeof(crec2)); crec2.struct_size = (uint32_t)sizeof(crec2); memset(&d, 0, sizeof(d));
    err = lvmps_host_restart_control(host, &sp, &crec2, &d);
    usleep(100000);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st); { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)lvmps_host_status(host, &st, &ds); }
    memset(&ctlrec, 0, sizeof(ctlrec)); ctlrec.struct_size = (uint32_t)sizeof(ctlrec); { lv_diag ds; memset(&ds, 0, sizeof(ds)); (void)env.cops->get_control(env.ctl, &ctlrec, &ds); }
    m8v_case("P05.T08", "restart_control after the kill spawns a new control pid with a strictly greater generation; worker pid is unchanged and still alive/RUNNING; control_restarts>=1; old_control_isolated=1",
             err == LV_OK && crec2.state == (uint32_t)LV_PROCESS_RUNNING && crec2.identity.pid > 1 && crec2.identity.pid != cpid &&
             crec2.control.generation > gen && m8v_pid_alive(crec2.identity.pid) && m8v_pid_alive(wpid) &&
             ({ lv_process_record wchk; lv_diag ds; memset(&wchk, 0, sizeof(wchk)); wchk.struct_size = (uint32_t)sizeof(wchk); memset(&ds, 0, sizeof(ds));
                lvmps_host_get_process(host, &wrec.identity, &wchk, &ds) == LV_OK && wchk.state == (uint32_t)LV_PROCESS_RUNNING && wchk.identity.pid == wpid; }) &&
             st.control_running == 1u && st.control_restarts >= 1u && st.old_control_isolated == 1u,
             "new control pid != old; generation > old; worker alive/RUNNING unchanged; restarts>=1; old_control_isolated=1",
             "err=%s detail=%s cpid2=%lld gen2=%llu oldgen=%llu wpid_alive=%d restarts=%u isolated=%u", lvmps_err_name(err), d.detail ? d.detail : "(null)",
             (long long)crec2.identity.pid, (unsigned long long)crec2.control.generation, (unsigned long long)gen, m8v_pid_alive(wpid), st.control_restarts, st.old_control_isolated);
    m8v_case("P05.T09", "restarting control does not change kernel bindings (control record kernel_bindings_changed=0)",
             ctlrec.kernel_bindings_changed == 0u, "kernel_bindings_changed=0", "kernel_bindings_changed=%u", ctlrec.kernel_bindings_changed);
    m8v_case("P05.T10", "still exactly one m8v_child worker after control restart (no worker duplicate/restart)",
             count_m8v_children() == 1 && m8v_pid_alive(wpid), "1 worker, same pid alive", "count=%d wpid_alive=%d", count_m8v_children(), m8v_pid_alive(wpid));

    (void)lvmps_host_terminate(host, &wrec.identity, (uint32_t)SIGKILL, 2000u, &d);
    memset(&d, 0, sizeof(d)); (void)lvmps_host_stop(host, 3000u, &d); (void)lvmps_host_close(host, &d);
    (void)close(cfd[0]); (void)close(cfd[1]); (void)close(wfd[0]);
    m8v_env_fini(&env);
    return m8v_finish();
}
