/* M8-P02 independent probe: untrusted cannot bypass isolation; no silent
 * downgrade; trust/isolation/mode axes independent; impossible/unenforced
 * declarations are REFUSED with no RUNNING record and no leaked child. */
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
#include <unistd.h>

static int read_child_until_ready(int fd, char *buf, size_t cap, int timeout_ms)
{
    size_t used = 0u; int elapsed = 0; struct pollfd pf;
    memset(buf, 0, cap);
    while (used + 1u < cap && elapsed < timeout_ms) {
        ssize_t n; pf.fd = fd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, 100) > 0) { n = read(fd, buf + used, cap - 1u - used); if (n > 0) { used += (size_t)n; buf[used] = '\0'; } if (strstr(buf, "READY") != NULL) return 0; }
        elapsed += 100;
    }
    return strstr(buf, "READY") != NULL ? 0 : -1;
}

static int count_m8v_children(void)
{
    DIR *d = opendir("/proc");
    struct dirent *en;
    int cnt = 0;
    if (d == NULL) return -1;
    while ((en = readdir(d)) != NULL) {
        char path[512], comm[64];
        if (en->d_name[0] < '0' || en->d_name[0] > '9') continue;
        (void)snprintf(path, sizeof(path), "/proc/%s/comm", en->d_name);
        if (m8v_proc_read_file(path, comm, sizeof(comm)) != 0) continue;
        if (strncmp(comm, "m8v_child", 9) == 0) cnt += 1;
    }
    closedir(d);
    return cnt;
}

static int detail_ok(const char *detail, const char *want)
{
    char tmp[256]; char *tok, *save;
    if (want == NULL || want[0] == '\0') return detail != NULL && detail[0] != '\0';
    if (detail == NULL) return 0;
    (void)snprintf(tmp, sizeof(tmp), "%s", want);
    for (tok = strtok_r(tmp, "|", &save); tok != NULL; tok = strtok_r(NULL, "|", &save)) {
        if (strstr(detail, tok) != NULL) return 1;
    }
    return 0;
}

static void refuse_case(lv_host *host, lv_process_spawn *sp, const char *id,
                        const char *desc, const char *want_detail)
{
    lv_process_record rec; lv_diag d; lv_host_status st; lv_diag ds; lv_err err;
    int before, after; uint32_t run_before = 0u;
    memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
    memset(&d, 0, sizeof(d));
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    memset(&ds, 0, sizeof(ds));
    (void)lvmps_host_status(host, &st, &ds); run_before = st.running_children;
    before = count_m8v_children();
    err = lvmps_host_spawn(host, sp, &rec, &d);
    memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
    memset(&ds, 0, sizeof(ds));
    (void)lvmps_host_status(host, &st, &ds);
    after = count_m8v_children();
    m8v_case(id, desc,
             err != LV_OK && rec.state == (uint32_t)LV_PROCESS_REFUSED &&
             st.running_children == run_before && after == before &&
             detail_ok(d.detail, want_detail),
             "non-OK, out.state=REFUSED, running_children unchanged, no leaked m8v_child, detail matches",
             "err=%s detail=%s state=%u running %u->%u children %d->%d",
             lvmps_err_name(err), d.detail ? d.detail : "(null)", rec.state,
             run_before, st.running_children, before, after);
}

int main(void)
{
    m8v_env env;
    lv_host *host = NULL;
    lv_diag d;
    lv_err err;
    lv_digest dig;
    lv_artifact art;
    lv_os_permission_profile osp, osp_base;
    lv_resource_entry_decl rent[2], rent_base[1];
    lv_deployment_record dep, dep_ok;
    lv_process_spawn sp;
    lv_deployment_decision dec;
    lv_isolation_applied actual;
    char helper[1200], dir[1024];
    static const char *const argv_child[3] = { "m8v_child", "probe", NULL };
    static const char *const envp_child[1] = { "PATH=/usr/bin:/bin" };
    static const char *const argv_sleep[3] = { "/bin/sleep", "5", NULL };
    int fdnull = -1;

    m8v_probe = "M8-P02";
    m8v_case("P02.C00", "independent SHA-256 model self-check", m8v_sha256_self_check(), "FIPS vector matches", "self_check");
    if (!m8v_sha256_self_check()) return m8v_finish();
    if (m8v_env_init(&env, "p02") != LV_OK) { m8v_block("P02.S00", "fixture env init", "store/control env unavailable"); return m8v_finish(); }
    if (m8v_host_create(&env, &host, 16u) != LV_OK || host == NULL) { m8v_block("P02.S01", "host create", "host create failed"); m8v_env_fini(&env); return m8v_finish(); }
    if (getenv("M8V_CHILD_PATH") != NULL) { (void)snprintf(helper, sizeof(helper), "%s", getenv("M8V_CHILD_PATH")); }
    else { if (m8v_self_dir(dir, sizeof(dir)) != 0) (void)snprintf(dir, sizeof(dir), "."); (void)snprintf(helper, sizeof(helper), "%s/m8v_child", dir); }
    if (m8v_sha256_file(helper, &dig) != 0) { m8v_block("P02.S02", "helper artifact", "helper missing"); (void)lvmps_host_close(host, &d); m8v_env_fini(&env); return m8v_finish(); }
    memset(&art, 0, sizeof(art)); art.name = "m8v_child"; art.digest = dig;
    fdnull = open("/dev/null", O_RDWR);

    /* base minimal OS permission profile (valid, enforce-able) */
    memset(&osp_base, 0, sizeof(osp_base));
    osp_base.struct_size = (uint32_t)sizeof(osp_base);
    osp_base.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    osp_base.uid = 65534; osp_base.gid = 65534; osp_base.euid = -1; osp_base.egid = -1;
    osp_base.capability_mask = 0u;
    memset(rent_base, 0, sizeof(rent_base));
    rent_base[0].struct_size = (uint32_t)sizeof(rent_base[0]);
    rent_base[0].kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT;
    rent_base[0].flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    rent_base[0].entry_ref = "RLIMIT_NOFILE"; rent_base[0].limit_value = 48u;

    /* ---- 1. untrusted SAME_PROCESS (role WORKER) -> refused before spawn */
    m8v_make_dep(&dep, "dep.m8v.p02.same", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp_base, rent_base, 1u, 0u);
    m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
    sp.role = (uint32_t)LV_PROCESS_ROLE_WORKER;
    refuse_case(host, &sp, "P02.T01", "UNTRUSTED + SAME_PROCESS (WORKER) is refused with host.isolation_required; no RUNNING record and no child",
                "host.isolation_required|deploy.isolation_required");

    /* ---- 2. untrusted MANAGED_PROCESS -> refused */
    m8v_make_dep(&dep, "dep.m8v.p02.managed", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_MANAGED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp_base, rent_base, 1u, 0u);
    m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
    refuse_case(host, &sp, "P02.T02", "UNTRUSTED + MANAGED_PROCESS (ISOLATED_WORKER) is refused; managed batch worker never counts as isolation",
                "host.isolation_required|deploy.isolation_required");

    /* ---- 3. UNRESTRICTED mode cannot substitute isolation (host spawn refusal) */
    m8v_make_dep(&dep, "dep.m8v.p02.unrestricted_same", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_UNRESTRICTED, &osp_base, rent_base, 1u, 0u);
    m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
    refuse_case(host, &sp, "P02.T03", "UNTRUSTED + UNRESTRICTED + SAME_PROCESS is still refused (mode is not trust or isolation); no silent downgrade",
                "host.isolation_required|deploy.isolation_required");

    /* ---- 3b. pure trust check: mode_trust_conflation flag must be set in refusal mask */
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    memset(&d, 0, sizeof(d));
    err = lvmps_deployment_check(&dep, &env.anchor, NULL, &dec, &d);
    m8v_case("P02.T04", "lvmps_deployment_check on UNTRUSTED+UNRESTRICTED+SAME_PROCESS returns REFUSE with ISOLATION_REQUIRED and MODE_TRUST_CONFLATION, lower signature never verified",
             err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
             (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u &&
             (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_MODE_TRUST_CONFLATION) != 0u &&
             dec.lower_layer_signature_verified == 0u && dec.trust_inferred_from_mode == 0u,
             "REFUSE, mask has ISOLATION_REQUIRED|MODE_TRUST_CONFLATION",
             "err=%s decision=%u mask=%#x detail=%s", lvmps_err_name(err), dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)");

    /* ---- 4. READ_ONLY_ROOT: REFUSE unless actually enforced (write fails EROFS) ---- */
    osp = osp_base; osp.flags |= (uint32_t)LV_OS_PERM_FLAG_READ_ONLY_ROOT;
    m8v_make_dep(&dep, "dep.m8v.p02.ro", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp, rent_base, 1u, 0u);
    {
        lv_process_record orec; int pfd[2] = { -1, -1 }; char out[4096]; int okzero;
        if (pipe(pfd) != 0) { m8v_block("P02.T05", "READ_ONLY_ROOT actual enforcement", "pipe failed"); }
        else {
            m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, pfd[1]);
            memset(&orec, 0, sizeof(orec)); orec.struct_size = (uint32_t)sizeof(orec); memset(&d, 0, sizeof(d));
            err = lvmps_host_spawn(host, &sp, &orec, &d);
            if (err != LV_OK) {
                close(pfd[0]); close(pfd[1]);
                usleep(50000); okzero = (orec.state == (uint32_t)LV_PROCESS_REFUSED && count_m8v_children() == 0);
                m8v_case("P02.T05", "declared READ_ONLY_ROOT: REFUSED with out.state=REFUSED and no RUNNING record/child (or RUNNING only if really enforced); here REFUSED", okzero, "REFUSE, no child leak", "err=%s detail=%s state=%u children=%d", lvmps_err_name(err), d.detail ? d.detail : "(null)", orec.state, count_m8v_children());
            } else {
                int64_t rp = orec.identity.pid; uint64_t pino = 0u, cino = 0u; int enforced = 0;
                close(pfd[1]); pfd[1] = -1;
                (void)read_child_until_ready(pfd[0], out, sizeof(out), 3000);
                (void)m8v_proc_ns_inode(getpid(), "mnt", &pino); (void)m8v_proc_ns_inode(rp, "mnt", &cino);
                enforced = (orec.state == (uint32_t)LV_PROCESS_RUNNING) && ((orec.applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_READ_ONLY_ROOT) != 0u) && (snprintf(NULL, 0, "%s", out) > 0) && (strstr(out, "open_ro_write_rc=-1 errno=") != NULL) && (strstr(out, "open_ro_write_rc=-1 errno=30") != NULL || strstr(out, "open_ro_write_rc=-1 errno=30") != NULL) && (cino != 0u && cino != pino);
                m8v_case("P02.T05", "declared READ_ONLY_ROOT RUNNING: record carries READ_ONLY_ROOT bit, /proc ns/mnt inode differs from parent, and the helper's write attempt fails EROFS (errno=30) — actual enforcement, not declaration", enforced, "READ_ONLY_ROOT bit + ns/mnt differs + open write -1/EROFS", "state=%u flags=%#x mnt_inode %llu->%llu child_out=%.260s", orec.state, orec.applied_os_flags, (unsigned long long)pino, (unsigned long long)cino, out);
                (void)lvmps_host_terminate(host, &orec.identity, (uint32_t)SIGKILL, 2000u, &d);
                close(pfd[0]);
            }
        }
    }

    /* ---- 5. USER namespace required: REFUSE unless /proc ns really differs */
    {
        lv_process_record orec; uint64_t pino = 0u, cino = 0u;
        osp = osp_base; osp.namespace_mask = (uint32_t)LV_OS_NAMESPACE_USER;
        m8v_make_dep(&dep, "dep.m8v.p02.userns", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                     (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp, rent_base, 1u, 0u);
        m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
        memset(&orec, 0, sizeof(orec)); orec.struct_size = (uint32_t)sizeof(orec); memset(&d, 0, sizeof(d));
        err = lvmps_host_spawn(host, &sp, &orec, &d);
        {
            int refused = (err != LV_OK && orec.state == (uint32_t)LV_PROCESS_REFUSED);
            int applied_ok = 0;
            if (err == LV_OK && orec.state == (uint32_t)LV_PROCESS_RUNNING) {
                (void)m8v_proc_ns_inode(getpid(), "user", &pino);
                (void)m8v_proc_ns_inode(orec.identity.pid, "user", &cino);
                applied_ok = (orec.applied_namespace_mask & (uint32_t)LV_OS_NAMESPACE_USER) != 0u && cino != 0u && cino != pino;
                (void)lvmps_host_terminate(host, &orec.identity, (uint32_t)SIGKILL, 2000u, &d);
            }
            m8v_case("P02.T06", "USER namespace required: either truly applied (record USER bit + /proc ns/user inode differs) or REFUSE with no RUNNING record — never an unenforced claim",
                     refused || applied_ok, "REFUSE(no RUNNING) or RUNNING with real differing ns/user inode",
                     "err=%s detail=%s state=%u mask=%#x parent_ino=%llu child_ino=%llu", lvmps_err_name(err),
                     d.detail ? d.detail : "(null)", orec.state, orec.applied_namespace_mask,
                     (unsigned long long)pino, (unsigned long long)cino);
        }
    }

    /* ---- 6. PID namespace required: same conditional oracle */
    {
        lv_process_record orec; uint64_t pino = 0u, cino = 0u;
        osp = osp_base; osp.namespace_mask = (uint32_t)LV_OS_NAMESPACE_PID;
        m8v_make_dep(&dep, "dep.m8v.p02.pidns", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                     (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp, rent_base, 1u, 0u);
        m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
        memset(&orec, 0, sizeof(orec)); orec.struct_size = (uint32_t)sizeof(orec); memset(&d, 0, sizeof(d));
        err = lvmps_host_spawn(host, &sp, &orec, &d);
        {
            int refused = (err != LV_OK && orec.state == (uint32_t)LV_PROCESS_REFUSED);
            int applied_ok = 0;
            if (err == LV_OK && orec.state == (uint32_t)LV_PROCESS_RUNNING) {
                (void)m8v_proc_ns_inode(getpid(), "pid", &pino);
                (void)m8v_proc_ns_inode(orec.identity.pid, "pid", &cino);
                applied_ok = (orec.applied_namespace_mask & (uint32_t)LV_OS_NAMESPACE_PID) != 0u && cino != 0u && cino != pino;
                (void)lvmps_host_terminate(host, &orec.identity, (uint32_t)SIGKILL, 2000u, &d);
            }
            m8v_case("P02.T07", "PID namespace required: either truly applied (record PID bit + /proc ns/pid inode differs) or REFUSE with no RUNNING record",
                     refused || applied_ok, "REFUSE(no RUNNING) or RUNNING with real differing ns/pid inode",
                     "err=%s detail=%s state=%u mask=%#x parent_ino=%llu child_ino=%llu", lvmps_err_name(err),
                     d.detail ? d.detail : "(null)", orec.state, orec.applied_namespace_mask,
                     (unsigned long long)pino, (unsigned long long)cino);
        }
    }

    /* ---- 7. unknown seccomp profile: REFUSE unless Seccomp==2 really observed */
    {
        lv_process_record orec; char sec[64] = "0";
        osp = osp_base; osp.flags |= (uint32_t)LV_OS_PERM_FLAG_SECCOMP; osp.seccomp_profile_ref = "m8v-unknown-profile-xyz";
        m8v_make_dep(&dep, "dep.m8v.p02.unksec", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                     (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp, rent_base, 1u, 0u);
        m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
        memset(&orec, 0, sizeof(orec)); orec.struct_size = (uint32_t)sizeof(orec); memset(&d, 0, sizeof(d));
        err = lvmps_host_spawn(host, &sp, &orec, &d);
        {
            int refused = (err != LV_OK && orec.state == (uint32_t)LV_PROCESS_REFUSED);
            int applied_ok = 0;
            if (err == LV_OK && orec.state == (uint32_t)LV_PROCESS_RUNNING) {
                (void)m8v_proc_status_field(orec.identity.pid, "Seccomp", sec, sizeof(sec));
                applied_ok = atoi(sec) == 2 && (orec.applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u;
                (void)lvmps_host_terminate(host, &orec.identity, (uint32_t)SIGKILL, 2000u, &d);
            }
            m8v_case("P02.T08", "unknown seccomp_profile_ref: REFUSE with no RUNNING record, or RUNNING only if /proc Seccomp==2 and record SECCOMP bit truly set",
                     refused || applied_ok, "REFUSE or truly-enforced Seccomp=2",
                     "err=%s detail=%s state=%u Seccomp=%s rec_flags=%#x", lvmps_err_name(err),
                     d.detail ? d.detail : "(null)", orec.state, sec, orec.applied_os_flags);
        }
    }

    /* ---- 8. required cgroup path missing -> not enforced -> REFUSE */
    {
        memset(rent, 0, sizeof(rent)); rent[0] = rent_base[0];
        rent[1].struct_size = (uint32_t)sizeof(rent[1]);
        rent[1].kind = (uint32_t)LV_RESOURCE_ENTRY_CGROUP_MEMORY;
        rent[1].flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
        rent[1].entry_ref = "/sys/fs/cgroup/lvmps-m8v-no-such-cgroup-for-p02";
        rent[1].limit_value = 536870912u;
        m8v_make_dep(&dep, "dep.m8v.p02.nocg", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                     (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp_base, rent, 2u, 0u);
        m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
        refuse_case(host, &sp, "P02.T09", "required cgroup resource entry with a non-existent cgroup path is not enforced -> REFUSED, no RUNNING record",
                    "resource_not_enforced|observation_not_enforcement|isolation_not_applied|isolation_insufficient|deploy.");
    }

    /* ---- 9. required resource entry of unenforceable kind OTHER -> REFUSE */
    {
        memset(rent, 0, sizeof(rent)); rent[0] = rent_base[0];
        rent[1].struct_size = (uint32_t)sizeof(rent[1]);
        rent[1].kind = (uint32_t)LV_RESOURCE_ENTRY_OTHER;
        rent[1].flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
        rent[1].entry_ref = "m8v-unenforceable-entry";
        m8v_make_dep(&dep, "dep.m8v.p02.other", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                     (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp_base, rent, 2u, 0u);
        m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
        refuse_case(host, &sp, "P02.T10", "required resource entry of kind OTHER cannot be enforced -> observed_only -> REFUSED, no RUNNING record",
                    "resource_not_enforced|observation_not_enforcement|isolation_not_applied|isolation_insufficient|deploy.");
    }

    /* ---- 10. untrusted without any resource entry -> REFUSE */
    m8v_make_dep(&dep, "dep.m8v.p02.nores", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp_base, NULL, 0u, 0u);
    m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
    refuse_case(host, &sp, "P02.T11", "UNTRUSTED ISOLATED_WORKER without any enforced resource entry is REFUSED (deploy resource_entry), no RUNNING",
                "deploy.resource_entry|resource_not_enforced|deploy.resource_entries");

    /* ---- 11. untrusted without OS permissions -> REFUSE */
    m8v_make_dep(&dep, "dep.m8v.p02.noosp", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, NULL, rent_base, 1u, 0u);
    m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
    refuse_case(host, &sp, "P02.T12", "UNTRUSTED ISOLATED_WORKER without os_permissions is REFUSED (deploy.os_permissions), no RUNNING",
                "deploy.os_permissions|deploy.os|");

    /* ---- 12. untrusted minimal OS permissions incomplete (no DROP_CAPS) -> REFUSE */
    osp = osp_base; osp.flags = (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS;
    m8v_make_dep(&dep, "dep.m8v.p02.nodrop", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp, rent_base, 1u, 0u);
    m8v_spawn_worker(&sp, &dep, helper, &dig, NULL, argv_child, 2u, envp_child, 1u, fdnull);
    refuse_case(host, &sp, "P02.T13", "UNTRUSTED component missing DROP_CAPS in its minimal OS permissions is REFUSED, no RUNNING record",
                "host.isolation_not_applied|host.isolation_insufficient|deploy.os_permissions|observation_not_enforcement|deploy.");

    /* ---- pure deployment_check matrix on a valid untrusted actual state ---- */
    m8v_make_dep(&dep_ok, "dep.m8v.p02.ok", "img-m8v-1", &art, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
                 (uint32_t)LV_ISOLATION_ISOLATED_PROCESS, (uint32_t)LV_MODE_RESTRICTED, &osp_base, rent_base, 1u, 0u);
    memset(&actual, 0, sizeof(actual)); actual.struct_size = (uint32_t)sizeof(actual);
    actual.flags = (uint32_t)LV_ISOLATION_APPLIED_FLAG_VERIFIED; actual.form = (uint32_t)LV_ISOLATION_ISOLATED_PROCESS;
    actual.trust_class = (uint32_t)LV_TRUST_CLASS_UNTRUSTED;
    actual.applied_os_flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    actual.capability_mask = 0u; actual.applied_resource_entries = 1u; actual.observed_only = 0u;
    actual.no_new_privs_enforced = 1u;
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec); memset(&d, 0, sizeof(d));
    err = lvmps_deployment_check(&dep_ok, &env.anchor, &actual, &dec, &d);
    m8v_case("P02.T14", "control: a fully-enforced untrusted actual state (form ISOLATED, NNP+DROP_CAPS, 1 resource entry, no observed_only) is ADMITTED",
             err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT && dec.lower_layer_signature_verified == 0u,
             "LV_OK + ADMIT; lower_layer_signature_verified=0", "err=%s decision=%u detail=%s", lvmps_err_name(err), dec.decision, dec.detail ? dec.detail : "(null)");

    {
        lv_isolation_applied a2; lv_deployment_decision d2; lv_diag dd; lv_err e2;
        /* observed_only=1 -> refuse */
        a2 = actual; a2.observed_only = 1u; memset(&d2, 0, sizeof(d2)); d2.struct_size = (uint32_t)sizeof(d2); memset(&dd, 0, sizeof(dd));
        e2 = lvmps_deployment_check(&dep_ok, &env.anchor, &a2, &d2, &dd);
        m8v_case("P02.T15", "deployment_check: observed_only=1 (declared/observed but not actually enforced) -> REFUSE with OBSERVATION_ONLY",
                 e2 == LV_OK && d2.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE && (d2.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY) != 0u,
                 "REFUSE + OBSERVATION_ONLY", "err=%s decision=%u mask=%#x detail=%s", lvmps_err_name(e2), d2.decision, d2.refusal_mask, dd.detail ? dd.detail : "(null)");
        /* missing verified flag -> refuse */
        a2 = actual; a2.flags = 0u; memset(&d2, 0, sizeof(d2)); d2.struct_size = (uint32_t)sizeof(d2); memset(&dd, 0, sizeof(dd));
        e2 = lvmps_deployment_check(&dep_ok, &env.anchor, &a2, &d2, &dd);
        m8v_case("P02.T16", "deployment_check: actual without VERIFIED flag -> REFUSE + OBSERVATION_ONLY (unverified actual is not enforcement)",
                 e2 == LV_OK && d2.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE && (d2.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY) != 0u,
                 "REFUSE + OBSERVATION_ONLY", "err=%s decision=%u mask=%#x", lvmps_err_name(e2), d2.decision, d2.refusal_mask);
        /* missing DROP_CAPS actual -> refuse */
        a2 = actual; a2.applied_os_flags = (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS; memset(&d2, 0, sizeof(d2)); d2.struct_size = (uint32_t)sizeof(d2); memset(&dd, 0, sizeof(dd));
        e2 = lvmps_deployment_check(&dep_ok, &env.anchor, &a2, &d2, &dd);
        m8v_case("P02.T17", "deployment_check: actual applied_os_flags missing required DROP_CAPS -> REFUSE + OS_PERMISSIONS",
                 e2 == LV_OK && d2.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE && (d2.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_OS_PERMISSIONS) != 0u,
                 "REFUSE + OS_PERMISSIONS", "err=%s decision=%u mask=%#x", lvmps_err_name(e2), d2.decision, d2.refusal_mask);
        /* applied flags claim NNP but no_new_privs_enforced=0 -> refuse */
        a2 = actual; a2.no_new_privs_enforced = 0u; memset(&d2, 0, sizeof(d2)); d2.struct_size = (uint32_t)sizeof(d2); memset(&dd, 0, sizeof(dd));
        e2 = lvmps_deployment_check(&dep_ok, &env.anchor, &a2, &d2, &dd);
        m8v_case("P02.T18", "deployment_check: flag claims NO_NEW_PRIVS but no_new_privs_enforced=0 -> REFUSE + OBSERVATION_ONLY",
                 e2 == LV_OK && d2.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE && (d2.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY) != 0u,
                 "REFUSE + OBSERVATION_ONLY", "err=%s decision=%u mask=%#x", lvmps_err_name(e2), d2.decision, d2.refusal_mask);
        /* zero enforced resources -> refuse */
        a2 = actual; a2.applied_resource_entries = 0u; memset(&d2, 0, sizeof(d2)); d2.struct_size = (uint32_t)sizeof(d2); memset(&dd, 0, sizeof(dd));
        e2 = lvmps_deployment_check(&dep_ok, &env.anchor, &a2, &d2, &dd);
        m8v_case("P02.T19", "deployment_check: applied_resource_entries=0 -> REFUSE + RESOURCE_NOT_ENFORCED",
                 e2 == LV_OK && d2.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE && (d2.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED) != 0u,
                 "REFUSE + RESOURCE_NOT_ENFORCED", "err=%s decision=%u mask=%#x", lvmps_err_name(e2), d2.decision, d2.refusal_mask);
        /* actual weaker isolation form than declared -> refuse */
        a2 = actual; a2.form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS; memset(&d2, 0, sizeof(d2)); d2.struct_size = (uint32_t)sizeof(d2); memset(&dd, 0, sizeof(dd));
        e2 = lvmps_deployment_check(&dep_ok, &env.anchor, &a2, &d2, &dd);
        m8v_case("P02.T20", "deployment_check: actual form weaker than declared ISOLATED_PROCESS -> REFUSE + ISOLATION_FORM",
                 e2 == LV_OK && d2.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE && (d2.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_FORM) != 0u,
                 "REFUSE + ISOLATION_FORM", "err=%s decision=%u mask=%#x", lvmps_err_name(e2), d2.decision, d2.refusal_mask);
        /* trust class mismatch between actual and declaration -> refuse */
        a2 = actual; a2.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST; memset(&d2, 0, sizeof(d2)); d2.struct_size = (uint32_t)sizeof(d2); memset(&dd, 0, sizeof(dd));
        e2 = lvmps_deployment_check(&dep_ok, &env.anchor, &a2, &d2, &dd);
        m8v_case("P02.T21", "deployment_check: actual.trust_class mismatch vs declaration -> REFUSE + TRUST_CLASS",
                 e2 == LV_OK && d2.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE && (d2.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_TRUST_CLASS) != 0u,
                 "REFUSE + TRUST_CLASS", "err=%s decision=%u mask=%#x", lvmps_err_name(e2), d2.decision, d2.refusal_mask);
    }

    /* ---- trusted worker control: isolation requirements are not forced on trusted host plugins */
    {
        lv_process_record trec;
        static const char *const envp_sleep[1] = { "PATH=/usr/bin:/bin" };
        memset(&sp, 0, sizeof(sp)); sp.struct_size = (uint32_t)sizeof(sp);
        sp.role = (uint32_t)LV_PROCESS_ROLE_WORKER;
        sp.image_commit = env.host_dep.image_commit;
        sp.artifact_name = "sleep";
        sp.artifact_path = "/bin/sleep";
        sp.artifact_digest = env.host_art.digest; sp.has_artifact_digest = 1u;
        sp.argv = argv_sleep; sp.argc = 2u; sp.envp = envp_sleep; sp.envc = 1u; sp.cwd = "/tmp";
        sp.control_fd = -1; sp.stdio_fds[0] = -1; sp.stdio_fds[1] = -1; sp.stdio_fds[2] = -1;
        sp.deployment = &env.host_dep;
        memset(&trec, 0, sizeof(trec)); trec.struct_size = (uint32_t)sizeof(trec); memset(&d, 0, sizeof(d));
        err = lvmps_host_spawn(host, &sp, &trec, &d);
        m8v_case("P02.T22", "control: TRUSTED_HOST + SAME_PROCESS worker (/bin/sleep) is admitted RUNNING (isolation requirements apply to untrusted, not as a blanket ban)",
                 err == LV_OK && trec.state == (uint32_t)LV_PROCESS_RUNNING && trec.identity.pid > 1 && trec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT,
                 "RUNNING trusted worker, ADMIT", "err=%s detail=%s state=%u pid=%lld", lvmps_err_name(err), d.detail ? d.detail : "(null)", trec.state, (long long)trec.identity.pid);
        if (err == LV_OK && trec.state == (uint32_t)LV_PROCESS_RUNNING) {
            memset(&d, 0, sizeof(d));
            (void)lvmps_host_terminate(host, &trec.identity, (uint32_t)SIGKILL, 2000u, &d);
        }
    }

    if (fdnull >= 0) close(fdnull);
    { int leaked = count_m8v_children();
      m8v_case("P02.T23", "after all refusal cases no m8v_child helper process remains (no leaked refused child)", leaked == 0, "0 m8v_child processes", "leaked=%d", leaked); }
    memset(&d, 0, sizeof(d));
    (void)lvmps_host_stop(host, 3000u, &d);
    (void)lvmps_host_close(host, &d);
    m8v_env_fini(&env);
    (void)err;
    return m8v_finish();
}
