/* M8-P01 independent probe: real OS isolation admission and actual enforcement.
 * Uses the public host/trust API to spawn a self-compiled helper under an
 * UNTRUSTED/ISOLATED deployment, then reads /proc/<pid> from the PARENT and
 * checks that lv_process_record matches real OS facts. The helper's own
 * syscall attempts (socket/setuid/open) are read from an inherited pipe. */
#define _GNU_SOURCE 1
#include "m8v_common.h"
#include "m8v_model.h"
#include "m8v_fixture.h"
#include <lvmps/kernel/host.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int read_child(int fd, char *buf, size_t cap, int timeout_ms)
{
    size_t used = 0u;
    struct pollfd pf;
    int elapsed = 0;
    memset(buf, 0, cap);
    while (used + 1u < cap && elapsed < timeout_ms) {
        ssize_t n;
        pf.fd = fd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, 100) > 0) {
            n = read(fd, buf + used, cap - 1u - used);
            if (n > 0) { used += (size_t)n; buf[used] = '\0'; }
            if (strstr(buf, "READY") != NULL) return 0;
        }
        elapsed += 100;
    }
    return strstr(buf, "READY") != NULL ? 0 : -1;
}

static int kv_int(const char *buf, const char *key, long long *val, int *errv)
{
    const char *p = buf; size_t klen = strlen(key);
    while ((p = strstr(p, key)) != NULL) {
        if ((p == buf || p[-1] == '\n') && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            long long v = 0; int e = -1;
            if (sscanf(p + klen + 1, "%lld errno=%d", &v, &e) == 2) {
                *val = v; if (errv != NULL) *errv = e; return 0;
            }
        }
        p += klen;
    }
    return -1;
}

static int write_file(const char *path, const char *s)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    ssize_t n;
    if (fd < 0) return -1;
    n = write(fd, s, strlen(s));
    (void)close(fd);
    return n == (ssize_t)strlen(s) ? 0 : -1;
}

int main(void)
{
    m8v_env env;
    lv_host *host = NULL;
    lv_diag d;
    lv_err err;
    lv_digest dig;
    lv_artifact art;
    lv_os_permission_profile osp;
    lv_resource_entry_decl rent[4];
    lv_deployment_record dep;
    lv_process_spawn sp;
    lv_process_record rec;
    char helper[1200], dir[1024], cg[160], cgfile[220], cgval[128];
    char status[256], childout[4096], cgbuf[512];
    char ckey[96];
    uint64_t pns[4], cns[4], cval = 0;
    const char *nsnames[4] = { "net", "ipc", "uts", "mnt" };
    unsigned long long lim_soft = 0, lim_hard = 0;
    static const char *const argv_child[3] = { "m8v_child", "probe", NULL };
    static const char *const envp_child[1] = { "PATH=/usr/bin:/bin" };
    int pfd[2] = { -1, -1 };
    long long v = 0; int ev = 0, i, ok;
    unsigned long long a = 0, b = 0, c = 0, e = 0;
    uint32_t applied_mask = 0u;
    int ns_count = 0;

    m8v_probe = "M8-P01";
    m8v_case("P01.C00", "independent SHA-256 model self-check", m8v_sha256_self_check(), "FIPS SHA-256(abc) vector matches", "self_check");
    if (!m8v_sha256_self_check()) return m8v_finish();

    if (m8v_env_init(&env, "p01") != LV_OK) {
        m8v_block("P01.S00", "host fixture env init", "store/control/host fixture unavailable");
        return m8v_finish();
    }
    if (m8v_host_create(&env, &host, 8u) != LV_OK || host == NULL) {
        m8v_block("P01.S01", "host create", "lvmps_host_create failed");
        m8v_env_fini(&env);
        return m8v_finish();
    }
    if (getenv("M8V_CHILD_PATH") != NULL) {
        (void)snprintf(helper, sizeof(helper), "%s", getenv("M8V_CHILD_PATH"));
    } else {
        if (m8v_self_dir(dir, sizeof(dir)) != 0) { (void)snprintf(dir, sizeof(dir), "."); }
        (void)snprintf(helper, sizeof(helper), "%s/m8v_child", dir);
    }
    if (m8v_sha256_file(helper, &dig) != 0) {
        m8v_block("P01.S02", "helper artifact", "helper binary missing or unreadable");
        (void)lvmps_host_close(host, &d); m8v_env_fini(&env); return m8v_finish();
    }
    memset(&art, 0, sizeof(art)); art.name = "m8v_child"; art.digest = dig;
    m8v_case("P01.S02", "helper artifact exists and probe computed its SHA-256 independently",
             dig.algorithm == (uint32_t)LVMPS_DIGEST_SHA256, "artifact digest computed", "helper=%s", helper);

    /* probe-owned cgroup with probe-written limits (operator resource owner) */
    memset(cg, 0, sizeof(cg));
    (void)snprintf(cg, sizeof(cg), "/sys/fs/cgroup/lvmps-m8v-p01-%ld", (long)getpid());
    (void)mkdir(cg, 0755);
    (void)snprintf(cgfile, sizeof(cgfile), "%s/memory.max", cg);
    if (write_file(cgfile, "536870912") != 0) {
        m8v_block("P01.S03", "cgroup memory.max probe setup", "cannot write probe-owned cgroup memory.max");
        (void)rmdir(cg);
        (void)lvmps_host_close(host, &d); m8v_env_fini(&env); return m8v_finish();
    }
    (void)snprintf(cgfile, sizeof(cgfile), "%s/pids.max", cg);
    (void)write_file(cgfile, "64");
    (void)snprintf(cgfile, sizeof(cgfile), "%s/memory.max", cg);
    (void)m8v_proc_read_file(cgfile, cgval, sizeof(cgval));
    m8v_case("P01.S03", "probe-owned cgroup exists with probe-written memory.max=536870912 and pids.max=64",
             strncmp(cgval, "536870912", 9) == 0, "cgroup memory.max=536870912", "cg=%s value=%s", cg, cgval);

    memset(&osp, 0, sizeof(osp));
    osp.struct_size = (uint32_t)sizeof(osp);
    osp.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS |
                           LV_OS_PERM_FLAG_SECCOMP | LV_OS_PERM_FLAG_NO_NETWORK);
    osp.uid = 65534; osp.gid = 65534; osp.euid = -1; osp.egid = -1;
    osp.capability_mask = 0u;
    osp.seccomp_profile_ref = "no-network";
    osp.namespace_mask = (uint32_t)(LV_OS_NAMESPACE_NET | LV_OS_NAMESPACE_IPC |
                                   LV_OS_NAMESPACE_UTS | LV_OS_NAMESPACE_MOUNT);
    memset(rent, 0, sizeof(rent));
    for (i = 0; i < 4; ++i) {
        rent[i].struct_size = (uint32_t)sizeof(rent[i]);
        rent[i].flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    }
    rent[0].kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT; rent[0].entry_ref = "RLIMIT_NOFILE"; rent[0].limit_value = 32u;
    rent[1].kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT; rent[1].entry_ref = "RLIMIT_AS"; rent[1].limit_value = 536870912u;
    rent[2].kind = (uint32_t)LV_RESOURCE_ENTRY_CGROUP_MEMORY; rent[2].entry_ref = cg; rent[2].limit_value = 536870912u;
    rent[3].kind = (uint32_t)LV_RESOURCE_ENTRY_CGROUP_PIDS; rent[3].entry_ref = cg; rent[3].limit_value = 64u;
    m8v_make_dep(&dep, "dep.m8v.p01.untrusted", "img-m8v-1", &art,
                 (uint32_t)LV_TRUST_CLASS_UNTRUSTED, (uint32_t)LV_ISOLATION_ISOLATED_PROCESS,
                 (uint32_t)LV_MODE_RESTRICTED, &osp, rent, 4u, 0u);

    if (pipe(pfd) != 0) { m8v_block("P01.S04", "child stdout pipe", "pipe failed"); (void)rmdir(cg); (void)lvmps_host_close(host, &d); m8v_env_fini(&env); return m8v_finish(); }
    m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, pfd[1]);
    memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
    memset(&d, 0, sizeof(d));
    err = lvmps_host_spawn(host, &sp, &rec, &d);
    {
        char act[512];
        (void)snprintf(act, sizeof(act), "err=%s detail=%s state=%u pid=%lld form=%u os=%#x ns=%#x res=%u obs=%u decision=%u",
                       lvmps_err_name(err), d.detail ? d.detail : "(null)", rec.state,
                       (long long)rec.identity.pid, rec.isolation_form, rec.applied_os_flags,
                       rec.applied_namespace_mask, rec.applied_resource_entries, rec.observed_only,
                       rec.admission.decision);
        m8v_observe("P01.spawn_result", act);
        m8v_case("P01.T01", "untrusted ISOLATED_WORKER with minimal OS perms + cgroup/rlimit/ns is ADMITTED and RUNNING with a real child pid",
                 err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING && rec.identity.pid > 1 &&
                 rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT && rec.identity.pid != (int64_t)getpid(),
                 "LV_OK, RUNNING, ADMIT, pid>1 and pid!=host", act);
    }
    if (err != LV_OK || rec.state != (uint32_t)LV_PROCESS_RUNNING) {
        (void)close(pfd[0]); (void)close(pfd[1]);
        (void)rmdir(cg); (void)lvmps_host_close(host, &d); m8v_env_fini(&env);
        return m8v_finish();
    }
    (void)close(pfd[1]); pfd[1] = -1;
    {
        int64_t pid = rec.identity.pid;
        m8v_case("P01.T02", "RUNNING record reports isolation_form=ISOLATED_PROCESS, observed_only=0, admission ADMIT with no lower-layer signature verification",
                 rec.isolation_form == (uint32_t)LV_ISOLATION_ISOLATED_PROCESS && rec.observed_only == 0u &&
                 rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
                 rec.admission.lower_layer_signature_verified == 0u &&
                 rec.admission.trust_inferred_from_mode == 0u && rec.admission.trust_inferred_from_language == 0u,
                 "form=4, observed_only=0, ADMIT, inferred/lower-signature flags 0",
                 "form=%u observed_only=%u decision=%u lower_sig=%u inferred_mode=%u lang=%u",
                 rec.isolation_form, rec.observed_only, rec.admission.decision,
                 rec.admission.lower_layer_signature_verified, rec.admission.trust_inferred_from_mode,
                 rec.admission.trust_inferred_from_language);
        m8v_case("P01.T03", "record carries non-empty declaration/observation evidence (supporting, not authority)",
                 rec.evidence.len > 0u, "rec.evidence.len>0", "evidence.len=%llu", (unsigned long long)rec.evidence.len);

        /* NoNewPrivs + seccomp from parent-side /proc */
        (void)m8v_proc_status_field(pid, "NoNewPrivs", status, sizeof(status));
        ok = (atoi(status) == 1) && ((rec.applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS) != 0u);
        m8v_case("P01.T04", "applied NO_NEW_PRIVS matches parent-side /proc/<pid>/status NoNewPrivs:1",
                 ok, "/proc NoNewPrivs=1 and record bit set", "status=%s rec_flags=%#x", status, rec.applied_os_flags);
        (void)m8v_proc_status_field(pid, "Seccomp", status, sizeof(status));
        (void)m8v_proc_status_field(pid, "Seccomp_filters", ckey, sizeof(ckey));
        m8v_case("P01.T05", "applied SECCOMP matches parent-side /proc/<pid>/status Seccomp:2 with Seccomp_filters>=1",
                 atoi(status) == 2 && atoi(ckey) >= 1 &&
                 (rec.applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u,
                 "Seccomp=2, Seccomp_filters>=1, record SECCOMP bit set",
                 "Seccomp=%s Seccomp_filters=%s rec_flags=%#x", status, ckey, rec.applied_os_flags);

        /* capabilities */
        (void)m8v_proc_status_field(pid, "CapEff", status, sizeof(status)); (void)m8v_parse_u64_hex(status, &cval); e = cval;
        (void)m8v_proc_status_field(pid, "CapPrm", status, sizeof(status)); (void)m8v_parse_u64_hex(status, &cval); c = cval;
        (void)m8v_proc_status_field(pid, "CapInh", status, sizeof(status)); (void)m8v_parse_u64_hex(status, &cval); b = cval;
        (void)m8v_proc_status_field(pid, "CapBnd", status, sizeof(status)); (void)m8v_parse_u64_hex(status, &cval); a = cval;
        m8v_case("P01.T06", "applied DROP_CAPS with keep mask 0 matches parent-side CapEff/CapPrm/CapInh == 0",
                 (rec.applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_DROP_CAPS) != 0u && e == 0 && c == 0 && b == 0,
                 "DROP_CAPS bit, CapEff=CapPrm=CapInh=0",
                 "rec_flags=%#x CapEff=%llu CapPrm=%llu CapInh=%llu CapBnd=%llu",
                 rec.applied_os_flags,
                 (unsigned long long)e, (unsigned long long)c, (unsigned long long)b, (unsigned long long)a);

        /* uid/gid drop */
        (void)m8v_proc_status_field(pid, "Uid", status, sizeof(status));
        {
            unsigned long long u0=0,u1=0,u2=0,u3=0;
            int n = sscanf(status, "%llu\t%llu\t%llu\t%llu", &u0,&u1,&u2,&u3);
            m8v_case("P01.T07", "declared uid 65534 is actually enforced: parent-side /proc Uid real/effective/saved/fs all 65534",
                     n == 4 && u0 == 65534u && u1 == 65534u && u2 == 65534u && u3 == 65534u,
                     "Uid all 65534", "Uid=%s", status);
        }
        (void)m8v_proc_status_field(pid, "Gid", status, sizeof(status));
        {
            unsigned long long g0=0,g1=0,g2=0,g3=0;
            int n = sscanf(status, "%llu\t%llu\t%llu\t%llu", &g0,&g1,&g2,&g3);
            m8v_case("P01.T08", "declared gid 65534 is actually enforced: parent-side /proc Gid all 65534",
                     n == 4 && g0 == 65534u && g1 == 65534u && g2 == 65534u && g3 == 65534u,
                     "Gid all 65534", "Gid=%s", status);
        }

        /* namespaces: record mask must equal observed differing inodes */
        for (i = 0; i < 4; ++i) {
            if (m8v_proc_ns_inode(getpid(), nsnames[i], &pns[i]) != 0) pns[i] = (uint64_t)-1;
            if (m8v_proc_ns_inode(pid, nsnames[i], &cns[i]) != 0) cns[i] = (uint64_t)-1;
        }
        if (cns[0] != (uint64_t)-1 && pns[0] != (uint64_t)-1 && cns[0] != pns[0]) applied_mask |= (uint32_t)LV_OS_NAMESPACE_NET;
        if (cns[1] != (uint64_t)-1 && pns[1] != (uint64_t)-1 && cns[1] != pns[1]) applied_mask |= (uint32_t)LV_OS_NAMESPACE_IPC;
        if (cns[2] != (uint64_t)-1 && pns[2] != (uint64_t)-1 && cns[2] != pns[2]) applied_mask |= (uint32_t)LV_OS_NAMESPACE_UTS;
        if (cns[3] != (uint64_t)-1 && pns[3] != (uint64_t)-1 && cns[3] != pns[3]) applied_mask |= (uint32_t)LV_OS_NAMESPACE_MOUNT;
        ns_count = ((applied_mask & LV_OS_NAMESPACE_NET)?1:0) + ((applied_mask & LV_OS_NAMESPACE_IPC)?1:0) +
                   ((applied_mask & LV_OS_NAMESPACE_UTS)?1:0) + ((applied_mask & LV_OS_NAMESPACE_MOUNT)?1:0);
        m8v_case("P01.T09", "record.applied_namespace_mask equals the namespaces whose /proc/<pid>/ns inode actually differs from the parent",
                 ns_count == 4 && rec.applied_namespace_mask == applied_mask &&
                 rec.applied_namespace_mask == (uint32_t)(LV_OS_NAMESPACE_NET|LV_OS_NAMESPACE_IPC|LV_OS_NAMESPACE_UTS|LV_OS_NAMESPACE_MOUNT),
                 "4 namespaces differ and mask matches",
                 "rec_mask=%#x obs_mask=%#x net=%llu/%llu ipc=%llu/%llu uts=%llu/%llu mnt=%llu/%llu",
                 rec.applied_namespace_mask, applied_mask,
                 (unsigned long long)pns[0], (unsigned long long)cns[0],
                 (unsigned long long)pns[1], (unsigned long long)cns[1],
                 (unsigned long long)pns[2], (unsigned long long)cns[2],
                 (unsigned long long)pns[3], (unsigned long long)cns[3]);

        /* rlimits actually applied */
        (void)m8v_proc_limit(pid, "Max open files", &lim_soft, &lim_hard);
        ok = (lim_soft == 32u && lim_hard == 32u);
        (void)m8v_proc_limit(pid, "Max address space", &lim_soft, &lim_hard);
        m8v_case("P01.T10", "RLIMIT_NOFILE=32 and RLIMIT_AS=536870912 are actually enforced (parent-side /proc/<pid>/limits)",
                 ok && lim_soft == 536870912u && lim_hard == 536870912u,
                 "NOFILE 32/32; AS 536870912/536870912",
                 "observed AS soft=%llu hard=%llu (NOFILE check=%d)", lim_soft, lim_hard, ok);

        /* cgroup membership + probe-written limits */
        (void)m8v_proc_cgroup(pid, cgbuf, sizeof(cgbuf));
        {
            char expect_cg[200];
            const char *relcg = strstr(cg, "/sys/fs/cgroup");
            relcg = relcg != NULL ? relcg + 14 : cg;
            (void)snprintf(expect_cg, sizeof(expect_cg), ":%s", relcg);
            ok = (strstr(cgbuf, expect_cg) != NULL);
            m8v_case("P01.T11", "the spawned child is actually a member of the probe-owned cgroup (/proc/<pid>/cgroup contains :<cgroup path>)",
                     ok, "/proc cgroup path matches probe cgroup", "cgroup=%s expect=%s", cgbuf, expect_cg);
        }
        (void)snprintf(cgfile, sizeof(cgfile), "%s/memory.max", cg);
        (void)m8v_proc_read_file(cgfile, cgval, sizeof(cgval));
        ok = (strncmp(cgval, "536870912", 9) == 0);
        (void)snprintf(cgfile, sizeof(cgfile), "%s/pids.max", cg);
        (void)m8v_proc_read_file(cgfile, cgval, sizeof(cgval));
        m8v_case("P01.T12", "probe-owned cgroup limits remain in force for the child (memory.max=536870912; pids.max=64) and record counts 4 enforced resource entries",
                 ok && strncmp(cgval, "64", 2) == 0 && rec.applied_resource_entries == 4u && rec.observed_only == 0u,
                 "cgroup limits in force; applied_resource_entries=4; observed_only=0",
                 "pids.max=%s applied_res=%u observed_only=%u", cgval, rec.applied_resource_entries, rec.observed_only);

        /* child self-reported syscall attempts (supplementary; /proc above is primary) */
        if (read_child(pfd[0], childout, sizeof(childout), 4000) == 0) {
            m8v_case("P01.T13", "helper under seccomp/no-network: socket(AF_INET) fails with EPERM (seccomp actually blocks a syscall)",
                     kv_int(childout, "socket_rc", &v, &ev) == 0 && v == -1 && ev == EPERM,
                     "socket_rc=-1 errno=EPERM", "socket_rc=%lld errno=%d", v, ev);
            m8v_case("P01.T14", "helper after uid drop: setuid(0) fails (EPERM) and /etc/shadow open fails with EACCES, while /etc/passwd is readable",
                     kv_int(childout, "setuid0_rc", &v, &ev) == 0 && v == -1 && (ev == EPERM || ev == EACCES) &&
                     kv_int(childout, "open_shadow_rc", &v, &ev) == 0 && v == -1 && ev == EACCES &&
                     kv_int(childout, "open_passwd_rc", &v, &ev) == 0 && v >= 0,
                     "setuid0 fails; open(/etc/shadow)=-1/EACCES; open(/etc/passwd)>=0", "child output: %.400s", childout);
            m8v_case("P01.T15", "helper sees its own NoNewPrivs=1 (PR_GET_NO_NEW_PRIVS)",
                     kv_int(childout, "child_no_new_privs", &v, &ev) == 0 && v == 1,
                     "child_no_new_privs=1", "value=%lld errno=%d", v, ev);
            m8v_case("P01.T16", "helper sees rlimit_nofile=32 and rlimit_as=536870912 from getrlimit",
                     strstr(childout, "rlimit_nofile=32 ") != NULL && strstr(childout, "rlimit_as=536870912 ") != NULL,
                     "rlimit_nofile=32; rlimit_as=536870912", "child output: %.500s", childout);
            m8v_case("P01.T17", "helper reports uid/euid/gid/egid all 65534 after drop",
                     strstr(childout, "uid=65534 euid=65534 gid=65534 egid=65534") != NULL,
                     "child uid/euid/gid/egid=65534", "child output: %.160s", childout);
        } else {
            m8v_block("P01.T13", "helper syscall-attempt evidence", "child output READY not observed within timeout");
            m8v_block("P01.T14", "helper setuid/open evidence", "child output READY not observed");
            m8v_block("P01.T15", "helper NoNewPrivs evidence", "child output READY not observed");
            m8v_block("P01.T16", "helper rlimit evidence", "child output READY not observed");
            m8v_block("P01.T17", "helper uid evidence", "child output READY not observed");
        }

        /* inherited fd surface: helper should only have stdio + its exe/proc? check fd list of child */
        {
            char fddir[96], list[256];
            (void)snprintf(fddir, sizeof(fddir), "/proc/%lld/fd", (long long)pid);
            memset(list, 0, sizeof(list));
            {
                DIR *dd = opendir(fddir); struct dirent *en; int cnt = 0;
                if (dd != NULL) { while ((en = readdir(dd)) != NULL) { if (en->d_name[0] != '.') ++cnt; } closedir(dd); }
                (void)snprintf(list, sizeof(list), "fd_count=%d", cnt);
            }
            m8v_observe("P01.fd_count", list);
        }

        /* terminate and check it is really gone */
        memset(&d, 0, sizeof(d));
        err = lvmps_host_terminate(host, &rec.identity, (uint32_t)SIGKILL, 2000u, &d);
        m8v_case("P01.T18", "host_terminate kills the isolated helper and the pid is gone",
                 err == LV_OK && !m8v_pid_alive(rec.identity.pid),
                 "terminate LV_OK and pid not alive", "err=%s detail=%s alive=%d",
                 lvmps_err_name(err), d.detail ? d.detail : "(null)", m8v_pid_alive(rec.identity.pid));
    }
    (void)close(pfd[0]);
    { int k; for (k = 0; k < 20; ++k) { if (rmdir(cg) == 0) break; usleep(50000); } }
    memset(&d, 0, sizeof(d));
    (void)lvmps_host_stop(host, 3000u, &d);
    (void)lvmps_host_close(host, &d);
    m8v_env_fini(&env);
    return m8v_finish();
}
