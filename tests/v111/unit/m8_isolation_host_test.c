/* M8.A real OS isolation / trust deployment unit test (implementation-side).
 *
 * Real fork/clone/exec children and independent /proc/<pid> observation:
 *   - child blocks before exec until the parent has read /proc/<pid>/{status,
 *     namespace entries,limits,mountinfo,cgroup} and made the decision;
 *   - RUNNING records are only produced after the parent verified the actual
 *     OS state (uid/gid, no_new_privs, seccomp, capability sets, namespace
 *     inodes, NSpid, read-only root mount, rlimits, cgroup membership/limits);
 *   - READ_ONLY_ROOT is really enforced in a mount namespace; USER/PID
 *     namespaces are really created (clone CLONE_NEWUSER/CLONE_NEWPID);
 *   - unknown seccomp profiles, missing cgroups and mechanisms the caller is
 *     not permitted to apply are refused (REFUSED, never RUNNING);
 *   - declared-but-not-applied controls are refused (no silent downgrade).
 */
#include <lvmps/kernel/host.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/fixed_point.h>
#include "internal/store/store_hash.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const lv_store_ops *lvmps_store_ops_v1(void);

static int g_fail;

#define CHECK(name, cond) do { \
    if (cond) { printf("PASS %s\n", (name)); } \
    else { printf("FAIL %s\n", (name)); g_fail++; } \
} while (0)

/* Layout mirror of the host observation evidence written by host.c
 * (kind LV_EVIDENCE_VERDICT, version HOST_ISO_EVIDENCE_VERSION). */
typedef struct iso_evidence {
    uint32_t version;
    uint32_t consistent;
    uint32_t form;
    uint32_t trust_class;
    uint32_t applied_os_flags;
    uint32_t applied_namespace_mask;
    uint32_t applied_resource_entries;
    uint32_t observed_only;
    uint32_t no_new_privs;
    uint32_t seccomp;
    uint32_t root_ro;
    uint32_t ro_total;
    uint32_t ro_readonly;
    uint32_t nspid_count;
    uint32_t reserved0;
    uint32_t reserved1;
    int64_t pid;
    int64_t uid;
    int64_t euid;
    int64_t gid;
    int64_t egid;
    int64_t inner_pid;
    uint64_t cap_inh;
    uint64_t cap_prm;
    uint64_t cap_eff;
    uint64_t cap_bnd;
    uint64_t cap_amb;
    uint64_t ns_inode[6];
} iso_evidence;

#define ISO_EVIDENCE_VERSION 0x4d384131u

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

static int read_text(const char *path, char *buf, size_t cap)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    size_t n = 0u;
    if (fd < 0) { return -1; }
    while (n + 1u < cap) {
        ssize_t r = read(fd, buf + n, cap - 1u - n);
        if (r < 0 && errno == EINTR) { continue; }
        if (r <= 0) { break; }
        n += (size_t)r;
    }
    close(fd);
    buf[n] = '\0';
    return 0;
}

static int status_line(int64_t pid, const char *key, char *out, size_t cap)
{
    char path[64];
    char buf[8192];
    const char *p;
    size_t kl = strlen(key);
    (void)snprintf(path, sizeof(path), "/proc/%lld/status", (long long)pid);
    if (read_text(path, buf, sizeof(buf)) != 0) { return 0; }
    p = buf;
    while (*p != '\0') {
        if (strncmp(p, key, kl) == 0) {
            const char *nl = strchr(p, '\n');
            size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
            if (len >= cap) { len = cap - 1u; }
            memcpy(out, p, len);
            out[len] = '\0';
            return 1;
        }
        p = strchr(p, '\n');
        if (p == NULL) { break; }
        p++;
    }
    return 0;
}

static int status_u64(int64_t pid, const char *key, unsigned long long *out)
{
    char line[256];
    const char *q;
    if (!status_line(pid, key, line, sizeof(line))) { return 0; }
    q = line + strlen(key);
    while (*q == ' ' || *q == '\t') { q++; }
    *out = strtoull(q, NULL, 10);
    return 1;
}

static int status_hex(int64_t pid, const char *key, unsigned long long *out)
{
    char line[256];
    const char *q;
    if (!status_line(pid, key, line, sizeof(line))) { return 0; }
    q = line + strlen(key);
    while (*q == ' ' || *q == '\t') { q++; }
    *out = strtoull(q, NULL, 16);
    return 1;
}

static int ns_inode(const char *path, unsigned long long *out)
{
    char buf[128];
    ssize_t n = readlink(path, buf, sizeof(buf) - 1u);
    char *lb;
    char *rb;
    if (n <= 0) { return 0; }
    buf[n] = '\0';
    lb = strchr(buf, '[');
    rb = strchr(buf, ']');
    if (lb == NULL || rb == NULL || rb <= lb + 1) { return 0; }
    *rb = '\0';
    *out = strtoull(lb + 1, NULL, 10);
    return 1;
}

static const char *const g_ns_names[6] = {"user", "pid", "net", "mnt", "ipc", "uts"};

static int nspid_is_init(int64_t pid)
{
    char line[256];
    const char *q;
    int count = 0;
    long long last = 0;
    if (!status_line(pid, "NSpid:", line, sizeof(line))) { return 0; }
    q = line + 6;
    for (;;) {
        char *endp = NULL;
        while (*q == ' ' || *q == '\t') { q++; }
        if (*q < '0' || *q > '9') { break; }
        last = strtoll(q, &endp, 10);
        if (endp == q) { break; }
        q = endp;
        count += 1;
    }
    return count >= 2 && last == 1;
}

static int ns_differs(int64_t pid, int idx)
{
    char p[96];
    unsigned long long a = 0u, b = 0u;
    (void)snprintf(p, sizeof(p), "/proc/%lld/ns/%s", (long long)pid, g_ns_names[idx]);
    if (!ns_inode(p, &a)) { return 0; }
    (void)snprintf(p, sizeof(p), "/proc/self/ns/%s", g_ns_names[idx]);
    if (!ns_inode(p, &b)) { return 0; }
    return a != b;
}

static int limits_soft(int64_t pid, const char *label, unsigned long long *out)
{
    char path[64];
    char buf[16384];
    const char *p;
    size_t ll = strlen(label);
    (void)snprintf(path, sizeof(path), "/proc/%lld/limits", (long long)pid);
    if (read_text(path, buf, sizeof(buf)) != 0) { return 0; }
    p = buf;
    while (*p != '\0') {
        if (strncmp(p, label, ll) == 0 && (p[ll] == ' ' || p[ll] == '\t')) {
            const char *q = p + ll;
            char tok[64];
            size_t k = 0u;
            while (*q == ' ' || *q == '\t') { q++; }
            while (*q != '\0' && *q != ' ' && *q != '\t' && *q != '\n' && k + 1u < sizeof(tok)) {
                tok[k++] = *q++;
            }
            tok[k] = '\0';
            if (strcmp(tok, "unlimited") == 0) { *out = ~0ULL; }
            else { *out = strtoull(tok, NULL, 10); }
            return 1;
        }
        p = strchr(p, '\n');
        if (p == NULL) { break; }
        p++;
    }
    return 0;
}

static int mount_root_is_ro(int64_t pid)
{
    char path[64];
    char *buf = (char *)malloc(262144u);
    const char *p;
    int ro = 0;
    if (buf == NULL) { return 0; }
    (void)snprintf(path, sizeof(path), "/proc/%lld/mountinfo", (long long)pid);
    if (read_text(path, buf, 262144u) != 0) { free(buf); return 0; }
    p = buf;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        const char *q = p;
        int field;
        char mp[256];
        char opts[64];
        mp[0] = '\0';
        opts[0] = '\0';
        for (field = 1; field <= 6; ++field) {
            const char *s;
            size_t fl;
            while (q != NULL && *q == ' ') { q++; }
            if (q == NULL) { break; }
            s = q;
            while (*q != '\0' && *q != ' ' && *q != '\n') { q++; }
            fl = (size_t)(q - s);
            if (field == 5 && fl < sizeof(mp)) { memcpy(mp, s, fl); mp[fl] = '\0'; }
            if (field == 6 && fl < sizeof(opts)) { memcpy(opts, s, fl); opts[fl] = '\0'; }
            if (*q == '\0' || *q == '\n') { break; }
        }
        if (strcmp(mp, "/") == 0 && strncmp(opts, "ro", 2) == 0 &&
            (opts[2] == '\0' || opts[2] == ',')) {
            ro = 1;
        }
        if (nl == NULL) { break; }
        p = nl + 1;
    }
    free(buf);
    return ro;
}

static int cgroup_procs_has(const char *cgdir, int64_t pid)
{
    char path[600];
    char buf[65536];
    char want[32];
    const char *p;
    (void)snprintf(path, sizeof(path), "%s/cgroup.procs", cgdir);
    if (read_text(path, buf, sizeof(buf)) != 0) { return 0; }
    (void)snprintf(want, sizeof(want), "%lld", (long long)pid);
    p = buf;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
        if (len == strlen(want) && strncmp(p, want, len) == 0) { return 1; }
        if (nl == NULL) { break; }
        p = nl + 1;
    }
    return 0;
}

static int cgroup_text_is(const char *cgdir, const char *file, const char *want)
{
    char path[600];
    char buf[256];
    (void)snprintf(path, sizeof(path), "%s/%s", cgdir, file);
    if (read_text(path, buf, sizeof(buf)) != 0) { return 0; }
    while (*buf == ' ' || *buf == '\t') { memmove(buf, buf + 1, strlen(buf)); }
    return strncmp(buf, want, strlen(want)) == 0 &&
           (buf[strlen(want)] == '\0' || buf[strlen(want)] == '\n' ||
            buf[strlen(want)] == ' ');
}

typedef struct hfix {
    lv_trust_anchor anchor;
    lv_deployment_record hostdep;
    lv_deployment_record dep;
    lv_artifact harts[3];
    lv_artifact arts[3];
    lv_os_permission_profile os;
    lv_resource_entry_decl res[3];
    uint8_t aev[8];
    uint8_t hev[8];
} hfix;

static uint64_t g_boot;
static uint64_t g_realm = 0x88u;

static lv_err hclock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}

static void hfix_init(hfix *f)
{
    lv_digest ds, dt, dp;
    memset(f, 0, sizeof(*f));
    memset(f->aev, 0x61, sizeof(f->aev));
    memset(f->hev, 0x62, sizeof(f->hev));
    (void)sha_file("/bin/sleep", &ds);
    (void)sha_file("/bin/true", &dt);
    (void)sha_file("/usr/bin/python3", &dp);
    f->anchor.struct_size = (uint32_t)sizeof(f->anchor);
    f->anchor.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    f->anchor.anchor_id = "anchor.m8";
    f->anchor.operator_id = "operator.m8";
    f->anchor.evidence.data = f->aev;
    f->anchor.evidence.len = sizeof(f->aev);
    f->harts[0].name = "sleep";
    f->harts[0].digest = ds;
    f->harts[1].name = "true";
    f->harts[1].digest = dt;
    f->harts[2].name = "python3";
    f->harts[2].digest = dp;
    f->arts[0] = f->harts[0];
    f->arts[1] = f->harts[1];
    f->arts[2] = f->harts[2];
    f->hostdep.struct_size = (uint32_t)sizeof(f->hostdep);
    f->hostdep.flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    f->hostdep.deployment_id = "dep.m8.stage0";
    f->hostdep.operator_id = "operator.m8";
    f->hostdep.trust_anchor_ref = "anchor.m8";
    f->hostdep.mode_axis = (uint32_t)LV_MODE_RESTRICTED;
    f->hostdep.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    f->hostdep.isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    f->hostdep.language = (uint32_t)LV_COMPONENT_LANG_C;
    f->hostdep.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    f->hostdep.failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    f->hostdep.image_commit = "img-m8-1";
    f->hostdep.artifacts = f->harts;
    f->hostdep.artifact_count = 3u;
    f->hostdep.failure_conditions = "refuse on unmet isolation";
    f->hostdep.verification_responsibility = "operator policy owner";
    f->hostdep.evidence.data = f->hev;
    f->hostdep.evidence.len = sizeof(f->hev);
    /* default untrusted deployment declaration; individual tests adjust it */
    f->os.struct_size = (uint32_t)sizeof(f->os);
    f->os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    f->os.uid = 65534;
    f->os.gid = 65534;
    f->os.euid = -1;
    f->os.egid = -1;
    f->res[0].struct_size = (uint32_t)sizeof(f->res[0]);
    f->res[0].kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT;
    f->res[0].flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED |
                                 LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    f->res[0].entry_ref = "RLIMIT_NOFILE";
    f->res[0].limit_value = 256u;
    f->dep = f->hostdep;
    f->dep.deployment_id = "dep.m8.worker";
    f->dep.trust_class = (uint32_t)LV_TRUST_CLASS_UNTRUSTED;
    f->dep.isolation_form = (uint32_t)LV_ISOLATION_ISOLATED_PROCESS;
    f->dep.image_commit = "img-m8-1";
    f->dep.artifacts = f->arts;
    f->dep.artifact_count = 3u;
    f->dep.os_permissions = &f->os;
    f->dep.resource_entries = f->res;
    f->dep.resource_entry_count = 1u;
}

static lv_process_spawn mk_spawn(const lv_deployment_record *dep, const char *name,
                                 const char *path, int kind, int out_fd)
{
    /* kind 0: sleep 2 ; 1: true ; 2: python socket probe */
    static const char *argv_sleep[3];
    static const char *argv_true[2];
    static const char *argv_py[4];
    static const char *envp[4];
    static const char *py_code =
        "import sys,time\n"
        "time.sleep(0.4)\n"
        "import socket\n"
        "try:\n"
        "    s=socket.socket()\n"
        "    print('SOCKET_OK')\n"
        "except OSError as e:\n"
        "    print('SOCKET_ERR', e.errno)\n"
        "sys.stdout.flush()\n";
    static const char *argv_sleep_long[3];
    lv_process_spawn s;
    lv_digest dg;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.role = (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER;
    s.image_commit = "img-m8-1";
    s.artifact_name = name;
    s.artifact_path = path;
    if (sha_file(path, &dg)) { s.artifact_digest = dg; s.has_artifact_digest = 1u; }
    if (kind == 0) {
        argv_sleep[0] = path; argv_sleep[1] = "2"; argv_sleep[2] = NULL;
        s.argv = argv_sleep; s.argc = 2u;
    } else if (kind == 1) {
        argv_true[0] = path; argv_true[1] = NULL;
        s.argv = argv_true; s.argc = 1u;
    } else if (kind == 3) {
        argv_sleep_long[0] = path; argv_sleep_long[1] = "4"; argv_sleep_long[2] = NULL;
        s.argv = argv_sleep_long; s.argc = 2u;
    } else {
        argv_py[0] = path; argv_py[1] = "-c"; argv_py[2] = py_code; argv_py[3] = NULL;
        s.argv = argv_py; s.argc = 3u;
    }
    envp[0] = "PATH=/usr/bin:/bin";
    envp[1] = "HOME=/tmp";
    envp[2] = "PYTHONDONTWRITEBYTECODE=1";
    envp[3] = NULL;
    s.envp = envp;
    s.envc = 3u;
    s.cwd = "/tmp";
    s.control_fd = -1;
    s.stdio_fds[0] = -1;
    s.stdio_fds[1] = out_fd;
    s.stdio_fds[2] = -1;
    s.deployment = dep;
    s.max_restarts = 1u;
    return s;
}

static int evidence_matches(const lv_process_record *rec, int64_t pid,
                            uint32_t expect_flags, uint32_t expect_ns,
                            uint32_t expect_res)
{
    const iso_evidence *ev;
    uint64_t digest;
    if (rec->evidence.data == NULL || rec->evidence.len != sizeof(iso_evidence) ||
        rec->evidence.kind != (uint32_t)LV_EVIDENCE_VERDICT) {
        return 0;
    }
    ev = (const iso_evidence *)(const void *)rec->evidence.data;
    digest = lvmps_fnv1a64(rec->evidence.data, rec->evidence.len);
    if (rec->evidence.digest != digest) { return 0; }
    if (ev->version != ISO_EVIDENCE_VERSION || ev->consistent != 1u) { return 0; }
    if (ev->pid != pid) { return 0; }
    if (ev->applied_os_flags != expect_flags) { return 0; }
    if (ev->applied_namespace_mask != expect_ns) { return 0; }
    if (ev->applied_resource_entries != expect_res) { return 0; }
    return 1;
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
    lv_err err;
    lv_process_spawn sp;
    lv_process_record rec;
    lv_process_exit ex;
    uint32_t cnt = 0u;
    uint32_t base_running = 0u;
    lv_host_status st;
    int64_t pid;
    unsigned long long v = 0u;
    const uint32_t all_os = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                       LV_OS_PERM_FLAG_DROP_CAPS |
                                       LV_OS_PERM_FLAG_SECCOMP |
                                       LV_OS_PERM_FLAG_NO_NETWORK |
                                       LV_OS_PERM_FLAG_READ_ONLY_ROOT);
    const uint32_t all_ns = (uint32_t)(LV_OS_NAMESPACE_USER | LV_OS_NAMESPACE_PID |
                                       LV_OS_NAMESPACE_NET | LV_OS_NAMESPACE_IPC |
                                       LV_OS_NAMESPACE_UTS | LV_OS_NAMESPACE_MOUNT);

    g_boot = lvmps_boot_generation();
    memset(&d, 0, sizeof(d));
    hfix_init(&f);
    (void)snprintf(root, sizeof(root), "/var/tmp/lv-mps-m8-host-%ld", (long)getpid());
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
    hc.max_children = 16u;
    hc.max_restarts = 4u;
    hc.clock = hclock;
    hc.clock_ctx = NULL;
    err = lvmps_host_create(&hc, &host, &d);
    CHECK("host create validates anchor/deployment", err == LV_OK && host != NULL);
    if (host == NULL) { printf("[m8_isolation_host] failed=%d\n", g_fail); return 1; }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    CHECK("initial running children baseline is zero",
          lvmps_host_status(host, &st, &d) == LV_OK && st.running_children == 0u);
    base_running = 0u;

    /* ---- 1. unknown seccomp profile: honest REFUSE, no RUNNING ---------- */
    {
        hfix g;
        hfix_init(&g);
        g.os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                LV_OS_PERM_FLAG_DROP_CAPS |
                                LV_OS_PERM_FLAG_SECCOMP);
        g.os.uid = 0; g.os.gid = 0;
        g.os.seccomp_profile_ref = "profile-not-installed-here";
        sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", 0, -1);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        CHECK("unknown seccomp profile refused: no RUNNING, deploy.os_permissions",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
              strcmp(d.detail, "deploy.os_permissions") == 0 &&
              rec.state == (uint32_t)LV_PROCESS_REFUSED &&
              rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
              rec.admission.lower_layer_signature_verified == 0u);
        CHECK("refusal left no running child",
              lvmps_host_status(host, &st, &d) == LV_OK &&
              st.running_children == base_running);
    }

    /* ---- 2. declared seccomp not applied on INDEPENDENT = refused ------- */
    {
        hfix g;
        hfix_init(&g);
        g.dep.isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
        g.os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                LV_OS_PERM_FLAG_DROP_CAPS |
                                LV_OS_PERM_FLAG_SECCOMP);
        g.os.uid = 0; g.os.gid = 0;
        g.os.seccomp_profile_ref = "unknown-profile";
        sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", 0, -1);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        CHECK("independent untrusted: declared-but-not-applied seccomp is refused",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
              strcmp(d.detail, "deploy.os_permissions") == 0 &&
              rec.state == (uint32_t)LV_PROCESS_REFUSED);
    }

    /* ---- 3. missing cgroup path: honest REFUSE -------------------------- */
    {
        hfix g;
        char missing[160];
        hfix_init(&g);
        g.dep.isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
        (void)snprintf(missing, sizeof(missing), "/sys/fs/cgroup/lvmps-m8-missing-%ld",
                       (long)getpid());
        g.res[0].kind = (uint32_t)LV_RESOURCE_ENTRY_CGROUP_MEMORY;
        g.res[0].entry_ref = missing;
        g.res[0].limit_value = 67108864u;
        sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", 0, -1);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        CHECK("missing cgroup path refused (no RUNNING, observation_not_enforcement)",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
              strcmp(d.detail, "deploy.observation_not_enforcement") == 0 &&
              rec.state == (uint32_t)LV_PROCESS_REFUSED &&
              rec.applied_resource_entries == 0u);
    }

    /* ---- 4. unprivileged caller: PID ns / READ_ONLY_ROOT honest refusal - */
    {
        int pfd[2];
        pid_t helper;
        int status = 0;
        CHECK("pipe for unprivileged refusal helper", pipe(pfd) == 0);
        helper = fork();
        if (helper == 0) {
            int rc = 0;
            lv_err e1, e2;
            lv_process_record r1, r2;
            lv_diag dd;
            lv_process_spawn s1, s2;
            hfix g1, g2;
            char msg[160];
            close(pfd[0]);
            if (setgid(65534) != 0 || setuid(65534) != 0) {
                if (write(pfd[1], "setuid-failed", 13) < 0) { /* ignore */ }
                _exit(2);
            }
            /* setuid clears dumpable; re-enable so the same-uid supervisor can
             * read /proc/<child> facts for verification. */
            (void)prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
            memset(&dd, 0, sizeof(dd));
            hfix_init(&g1);
            g1.dep.isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
            g1.os.uid = 65534; g1.os.gid = 65534;
            g1.os.namespace_mask = (uint32_t)LV_OS_NAMESPACE_PID;
            s1 = mk_spawn(&g1.dep, "sleep", "/bin/sleep", 0, -1);
            memset(&r1, 0, sizeof(r1));
            r1.struct_size = (uint32_t)sizeof(r1);
            e1 = lvmps_host_spawn(host, &s1, &r1, &dd);
            if (e1 == LV_E_OUT_OF_SCOPE && dd.detail != NULL &&
                strcmp(dd.detail, "host.isolation_unavailable") == 0 &&
                r1.state == (uint32_t)LV_PROCESS_REFUSED) {
                rc |= 1;
            }
            hfix_init(&g2);
            g2.dep.isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
            g2.os.uid = 65534; g2.os.gid = 65534;
            g2.os.flags |= (uint32_t)LV_OS_PERM_FLAG_READ_ONLY_ROOT;
            s2 = mk_spawn(&g2.dep, "sleep", "/bin/sleep", 0, -1);
            memset(&r2, 0, sizeof(r2));
            r2.struct_size = (uint32_t)sizeof(r2);
            dd.detail = NULL;
            e2 = lvmps_host_spawn(host, &s2, &r2, &dd);
            if (e2 == LV_E_OUT_OF_SCOPE && dd.detail != NULL &&
                strcmp(dd.detail, "deploy.os_permissions") == 0 &&
                r2.state == (uint32_t)LV_PROCESS_REFUSED &&
                r2.admission.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE) {
                rc |= 2;
            }
            (void)snprintf(msg, sizeof(msg),
                           "rc=%d e1=%d d1=%s st1=%u r1=%u f1=%x n1=%x | e2=%d d2=%s st2=%u r2=%u f2=%x n2=%x",
                           rc, (int)e1, "", r1.state, r1.applied_resource_entries, r1.applied_os_flags, r1.applied_namespace_mask,
                           (int)e2, dd.detail != NULL ? dd.detail : "(null)", r2.state,
                           r2.applied_resource_entries, r2.applied_os_flags, r2.applied_namespace_mask);
            {
                ssize_t wn = write(pfd[1], msg, strlen(msg));
                (void)wn;
            }
            close(pfd[1]);
            _exit(rc == 3 ? 0 : 1);
        }
        close(pfd[1]);
        {
            char msg[200];
            ssize_t n;
            memset(msg, 0, sizeof(msg));
            n = read(pfd[0], msg, sizeof(msg) - 1u);
            close(pfd[0]);
            (void)waitpid(helper, &status, 0);
            if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
                printf("[helper detail] %s\n", n > 0 ? msg : "(none)");
            }
            CHECK("unprivileged caller: PID ns unavailable -> REFUSED, isolation_unavailable",
                  WIFEXITED(status) && WEXITSTATUS(status) == 0);
        }
        CHECK("refusals left the supervisor with no running children",
              lvmps_host_status(host, &st, &d) == LV_OK &&
              st.running_children == base_running);
    }

    /* ---- 5. real independent process: uid/gid, no_new_privs, rlimit ----- */
    {
        hfix g;
        unsigned long long cap = 0u;
        unsigned long long nnp = 0u, sec = 0u;
        unsigned long long sof = 0u;
        hfix_init(&g);
        g.dep.isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
        g.os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                LV_OS_PERM_FLAG_DROP_CAPS);
        g.os.uid = 65534; g.os.gid = 65534;
        sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", 0, -1);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        CHECK("real independent untrusted process admitted + RUNNING",
              err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING &&
              rec.role == (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER &&
              rec.isolation_form == (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS &&
              rec.applied_os_flags ==
                  (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS) &&
              rec.applied_namespace_mask == 0u &&
              rec.applied_resource_entries == 1u && rec.observed_only == 0u &&
              rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
              rec.admission.lower_layer_signature_verified == 0u &&
              rec.admission.trust_inferred_from_mode == 0u &&
              rec.admission.trust_inferred_from_signature == 0u &&
              rec.admission.trust_inferred_from_language == 0u &&
              rec.admission.trust_inferred_from_origin == 0u);
        pid = rec.identity.pid;
        CHECK("evidence carries consistent observed facts",
              err == LV_OK && evidence_matches(&rec, pid,
                  (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS),
                  0u, 1u));
        if (err == LV_OK) {
            {
                char line[128];
                int ok_uid = status_line(pid, "Uid:", line, sizeof(line)) &&
                             strstr(line, "65534\t65534\t65534\t65534") != NULL;
                int ok_gid = status_line(pid, "Gid:", line, sizeof(line)) &&
                             strstr(line, "65534\t65534\t65534\t65534") != NULL;
                CHECK("proc: Uid/Gid all 65534 (real, effective, saved, fs)", ok_uid && ok_gid);
            }
            CHECK("proc: NoNewPrivs=1, Seccomp=0",
                  status_u64(pid, "NoNewPrivs:", &nnp) && nnp == 1u &&
                  status_u64(pid, "Seccomp:", &sec) && sec == 0u);
            CHECK("proc: CapEff/CapPrm/CapBnd/CapAmb are all zero after DROP_CAPS",
                  status_hex(pid, "CapEff:", &cap) && cap == 0u &&
                  status_hex(pid, "CapPrm:", &cap) && cap == 0u &&
                  status_hex(pid, "CapBnd:", &cap) && cap == 0u &&
                  status_hex(pid, "CapAmb:", &cap) && cap == 0u);
            CHECK("proc: RLIMIT_NOFILE soft limit is the declared 256",
                  limits_soft(pid, "Max open files", &sof) && sof == 256u);
            CHECK("no namespace inode differs (no namespace was declared)",
                  !ns_differs(pid, 0) && !ns_differs(pid, 1) && !ns_differs(pid, 2) &&
                  !ns_differs(pid, 3) && !ns_differs(pid, 4) && !ns_differs(pid, 5));
            CHECK("terminate SIGTERM works without a PID namespace",
                  lvmps_host_terminate(host, &rec.identity, (uint32_t)SIGTERM, 3000u, &d) == LV_OK);
            memset(&ex, 0, sizeof(ex));
            ex.struct_size = (uint32_t)sizeof(ex);
            CHECK("wait records SIGTERM failure (never RUNNING)",
                  lvmps_host_wait(host, &rec.identity, 2000u, &ex, &d) == LV_OK &&
                  ex.state == (uint32_t)LV_PROCESS_FAILED &&
                  ex.exit_signal == (uint32_t)SIGTERM);
        }
    }

    /* ---- 6. USER+PID namespaces, observed via ns inodes and NSpid ------- */
    {
        hfix g;
        unsigned long long nnp = 0u, sec = 0u;
        hfix_init(&g);
        g.dep.isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
        g.os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                LV_OS_PERM_FLAG_DROP_CAPS);
        g.os.uid = 65534; g.os.gid = 65534;
        g.os.namespace_mask = (uint32_t)(LV_OS_NAMESPACE_USER | LV_OS_NAMESPACE_PID);
        sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", 0, -1);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        CHECK("real user+pid namespaces admitted + RUNNING",
              err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING &&
              rec.applied_namespace_mask ==
                  (uint32_t)(LV_OS_NAMESPACE_USER | LV_OS_NAMESPACE_PID) &&
              rec.applied_os_flags ==
                  (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS) &&
              rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT);
        pid = rec.identity.pid;
        if (err == LV_OK) {
            CHECK("proc: user ns inode differs, pid ns inode differs, net ns inode same",
                  ns_differs(pid, 0) && ns_differs(pid, 1) && !ns_differs(pid, 2) &&
                  !ns_differs(pid, 3) && !ns_differs(pid, 4) && !ns_differs(pid, 5));
            CHECK("proc: NSpid shows outer pid and inner pid 1", nspid_is_init(pid));
            {
                char ul[128];
                CHECK("proc: Uid/Gid 65534 inside the user namespace (same view from parent)",
                      status_line(pid, "Uid:", ul, sizeof(ul)) &&
                      strstr(ul, "65534\t65534") != NULL &&
                      status_line(pid, "Gid:", ul, sizeof(ul)) &&
                      strstr(ul, "65534\t65534") != NULL);
            }
            CHECK("proc: NoNewPrivs=1, Seccomp=0; evidence consistent",
                  status_u64(pid, "NoNewPrivs:", &nnp) && nnp == 1u &&
                  status_u64(pid, "Seccomp:", &sec) && sec == 0u &&
                  evidence_matches(&rec, pid,
                      (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS),
                      (uint32_t)(LV_OS_NAMESPACE_USER | LV_OS_NAMESPACE_PID), 1u));
            /* PID 1 in its namespace ignores unhandled SIGTERM: use SIGKILL. */
            CHECK("terminate SIGKILL reaches the pid-namespace init",
                  lvmps_host_terminate(host, &rec.identity, (uint32_t)SIGKILL, 3000u, &d) == LV_OK);
            memset(&ex, 0, sizeof(ex));
            ex.struct_size = (uint32_t)sizeof(ex);
            CHECK("wait records SIGKILL failure",
                  lvmps_host_wait(host, &rec.identity, 2000u, &ex, &d) == LV_OK &&
                  ex.state == (uint32_t)LV_PROCESS_FAILED &&
                  ex.exit_signal == (uint32_t)SIGKILL);
        }
    }

    /* ---- 7. seccomp no-network filter actually blocks socket() ---------- */
    {
        hfix g;
        int pfd[2];
        unsigned long long sec = 0u;
        char out[512];
        ssize_t n = 0;
        size_t off = 0u;
        hfix_init(&g);
        g.dep.isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
        g.os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                LV_OS_PERM_FLAG_DROP_CAPS |
                                LV_OS_PERM_FLAG_SECCOMP);
        g.os.uid = 65534; g.os.gid = 65534;
        g.os.seccomp_profile_ref = "no-network";
        CHECK("pipe for seccomp probe child", pipe(pfd) == 0);
        sp = mk_spawn(&g.dep, "python3", "/usr/bin/python3", 2, pfd[1]);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        close(pfd[1]);
        CHECK("seccomp no-network child admitted + RUNNING",
              err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING &&
              (rec.applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u &&
              rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT);
        pid = rec.identity.pid;
        if (err == LV_OK) {
            CHECK("proc: Seccomp=2 (filter mode) while child runs",
                  status_u64(pid, "Seccomp:", &sec) && sec == 2u);
            while (off + 1u < sizeof(out)) {
                n = read(pfd[0], out + off, sizeof(out) - 1u - off);
                if (n < 0 && errno == EINTR) { continue; }
                if (n <= 0) { break; }
                off += (size_t)n;
            }
            out[off] = '\0';
            close(pfd[0]);
            CHECK("seccomp child: socket() fails with EPERM (errno 1)",
                  strstr(out, "SOCKET_ERR 1") != NULL && strstr(out, "SOCKET_OK") == NULL);
            memset(&ex, 0, sizeof(ex));
            ex.struct_size = (uint32_t)sizeof(ex);
            CHECK("seccomp child exits normally with code 0",
                  lvmps_host_wait(host, &rec.identity, 10000u, &ex, &d) == LV_OK &&
                  ex.state == (uint32_t)LV_PROCESS_EXITED && ex.exit_code == 0u);
        } else {
            close(pfd[0]);
        }
    }

    /* ---- 8. full sandbox: RO root + USER/PID/NET/IPC/UTS/MOUNT + seccomp - */
    {
        hfix g;
        char line[256];
        unsigned long long nnp = 0u, sec = 0u;
        hfix_init(&g);
        g.dep.isolation_form = (uint32_t)LV_ISOLATION_ISOLATED_PROCESS;
        g.os.flags = all_os;
        g.os.uid = 65534; g.os.gid = 65534;
        g.os.namespace_mask = all_ns;
        g.os.seccomp_profile_ref = "no-network";
        sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", 3, -1);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = lvmps_host_spawn(host, &sp, &rec, &d);
        CHECK("full sandbox admitted + RUNNING with every declared control applied",
              err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING &&
              rec.applied_os_flags == all_os &&
              rec.applied_namespace_mask == all_ns &&
              rec.applied_resource_entries == 1u && rec.observed_only == 0u &&
              rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT);
        pid = rec.identity.pid;
        if (err == LV_OK) {
            CHECK("proc: Uid/Gid 65534, NoNewPrivs=1, Seccomp=2",
                  status_line(pid, "Uid:", line, sizeof(line)) &&
                  strstr(line, "65534\t65534\t65534\t65534") != NULL &&
                  status_line(pid, "Gid:", line, sizeof(line)) &&
                  strstr(line, "65534\t65534\t65534\t65534") != NULL &&
                  status_u64(pid, "NoNewPrivs:", &nnp) && nnp == 1u &&
                  status_u64(pid, "Seccomp:", &sec) && sec == 2u);
            {
                unsigned long long cap = ~0ULL;
                CHECK("proc: capability sets all zero",
                      status_hex(pid, "CapEff:", &cap) && cap == 0u &&
                      status_hex(pid, "CapPrm:", &cap) && cap == 0u &&
                      status_hex(pid, "CapBnd:", &cap) && cap == 0u &&
                      status_hex(pid, "CapAmb:", &cap) && cap == 0u);
            }
            CHECK("proc: all six namespace inodes differ from the host",
                  ns_differs(pid, 0) && ns_differs(pid, 1) && ns_differs(pid, 2) &&
                  ns_differs(pid, 3) && ns_differs(pid, 4) && ns_differs(pid, 5));
            CHECK("proc: NSpid shows inner pid 1 (PID namespace init)",
                  nspid_is_init(pid));
            CHECK("proc: root mount is read-only in the child mount namespace",
                  mount_root_is_ro(pid));
            CHECK("proc: RLIMIT_NOFILE soft limit is 256",
                  limits_soft(pid, "Max open files", &v) && v == 256u);
            CHECK("evidence records root ro mounts and consistent facts",
                  evidence_matches(&rec, pid, all_os, all_ns, 1u));
            {
                const iso_evidence *ev = (const iso_evidence *)(const void *)rec.evidence.data;
                CHECK("evidence: root ro observed, seccomp/no_new_privs observed",
                      ev != NULL && ev->root_ro == 1u && ev->ro_readonly >= 1u &&
                      ev->no_new_privs == 1u && ev->seccomp == 2u &&
                      ev->nspid_count >= 2u);
            }
            CHECK("full sandbox remains running (sleep 4) before terminate",
                  lvmps_host_status(host, &st, &d) == LV_OK && st.running_children == 1u);
            CHECK("terminate SIGKILL full sandbox init",
                  lvmps_host_terminate(host, &rec.identity, (uint32_t)SIGKILL, 3000u, &d) == LV_OK);
            memset(&ex, 0, sizeof(ex));
            ex.struct_size = (uint32_t)sizeof(ex);
            CHECK("full sandbox wait records SIGKILL",
                  lvmps_host_wait(host, &rec.identity, 2000u, &ex, &d) == LV_OK &&
                  ex.state == (uint32_t)LV_PROCESS_FAILED &&
                  ex.exit_signal == (uint32_t)SIGKILL);
        }
    }

    /* ---- 9. cgroup memory/pids limits + membership (real enforced) ------ */
    {
        hfix g;
        char base[160];
        char memdir[200];
        char pidsdir[200];
        char path[260];
        int mk_ok;
        hfix_init(&g);
        g.dep.isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
        g.os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                LV_OS_PERM_FLAG_DROP_CAPS);
        g.os.uid = 65534; g.os.gid = 65534;
        (void)snprintf(base, sizeof(base), "/sys/fs/cgroup/lvmps-m8-%ld", (long)getpid());
        (void)snprintf(memdir, sizeof(memdir), "%s-mem", base);
        (void)snprintf(pidsdir, sizeof(pidsdir), "%s", memdir);
        mk_ok = (mkdir(memdir, 0755) == 0);
        CHECK("test can create owner cgroup directories (v2)", mk_ok);
        if (mk_ok) {
            memcpy(&g.res[1], &g.res[0], sizeof(g.res[0]));
            g.res[0].kind = (uint32_t)LV_RESOURCE_ENTRY_CGROUP_MEMORY;
            g.res[0].entry_ref = memdir;
            g.res[0].limit_value = 67108864u;
            g.res[1].kind = (uint32_t)LV_RESOURCE_ENTRY_CGROUP_PIDS;
            g.res[1].entry_ref = pidsdir;
            g.res[1].limit_value = 16u;
            g.dep.resource_entries = g.res;
            g.dep.resource_entry_count = 2u;
            sp = mk_spawn(&g.dep, "sleep", "/bin/sleep", 0, -1);
            memset(&rec, 0, sizeof(rec));
            rec.struct_size = (uint32_t)sizeof(rec);
            err = lvmps_host_spawn(host, &sp, &rec, &d);
            CHECK("cgroup memory+pids limits enforced and parent-verified",
                  err == LV_OK && rec.state == (uint32_t)LV_PROCESS_RUNNING &&
                  rec.applied_resource_entries == 2u &&
                  rec.admission.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT);
            pid = rec.identity.pid;
            if (err == LV_OK) {
                CHECK("cgroup: memory.max and pids.max read back the declared limits",
                      cgroup_text_is(memdir, "memory.max", "67108864") &&
                      cgroup_text_is(pidsdir, "pids.max", "16"));
                CHECK("cgroup: the child pid is in both cgroup.procs",
                      cgroup_procs_has(memdir, pid) && cgroup_procs_has(pidsdir, pid));
                (void)snprintf(path, sizeof(path), "/proc/%lld/cgroup", (long long)pid);
                {
                    char cg[512];
                    CHECK("proc: child cgroup path is inside the declared cgroup",
                          read_text(path, cg, sizeof(cg)) == 0 &&
                          (strstr(cg, "/lvmps-m8-") != NULL));
                }
                CHECK("cgroup child terminate SIGTERM",
                      lvmps_host_terminate(host, &rec.identity, (uint32_t)SIGTERM, 3000u, &d) == LV_OK);
                memset(&ex, 0, sizeof(ex));
                ex.struct_size = (uint32_t)sizeof(ex);
                (void)lvmps_host_wait(host, &rec.identity, 2000u, &ex, &d);
            }
            (void)rmdir(memdir);
            (void)base;
        }
    }

    CHECK("host stop terminates any leftovers and reaches STOPPED",
          lvmps_host_stop(host, 3000u, &d) == LV_OK &&
          lvmps_host_status(host, &st, &d) == LV_OK &&
          st.state == (uint32_t)LV_HOST_STOPPED && st.running_children == 0u);
    CHECK("list_processes count > 0", lvmps_host_list_processes(host, NULL, 0u, &cnt, &d) == LV_E_ARENA_FULL && cnt > 0u);
    CHECK("host close after stop", lvmps_host_close(host, &d) == LV_OK);
    (void)sops->close(store, &d);
    printf("[m8_isolation_host] failed=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
