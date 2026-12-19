/* lv-MPS v1.11 implementation: Stage-0 host, process supervision and
 * process/worker/isolation spawning (M6c, include/lvmps/kernel/host.h).
 *
 * Real fork/exec supervision: no shell; explicit argv/envp/cwd; the
 * executable is the pinned artifact path whose SHA-256 must equal the
 * deployment artifact digest and the request digest. The child applies the
 * declared OS controls before exec and reports what it actually enforced;
 * the parent reconstructs lv_isolation_applied from that report, calls
 * lvmps_deployment_check against the operator anchor, and kills the child if
 * admission is REFUSED (never a RUNNING record, no silent downgrade).
 *
 * ASCII-only. C17 / Linux.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <lvmps/kernel/host.h>

#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/trust.h>

#include "internal/store/store_hash.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/seccomp.h>

#define HOST_COMPONENT "lvmps.kernel.host"
#define HOST_COMPONENT_VERSION 1u
#define HOST_STR_COMMIT 160u
#define HOST_STR_NAME 256u
#define HOST_EVIDENCE_BYTES 256u
#define HOST_CHILD_REPORT_MAGIC UINT32_C(0x48524550)

typedef struct host_proc {
    int used;
    int reaped;
    lv_process_record rec;
    char image_commit[HOST_STR_COMMIT];
    char artifact_name[HOST_STR_NAME];
    uint8_t evidence_buf[HOST_EVIDENCE_BYTES];
    size_t evidence_len;
    uint8_t *clone_stack; /* stack for clone(CLONE_NEW*) child, freed on reap */
} host_proc;

struct lv_host {
    lv_host_config cfg;
    uint64_t realm;
    uint64_t boot_generation;
    uint32_t state;
    pthread_mutex_t lock;
    host_proc procs[LVMPS_HOST_MAX_CHILDREN];
    uint32_t proc_count;
    uint32_t max_children;
    uint32_t max_restarts;
    int have_control;
    int control_running;
    uint64_t control_generation;
    uint32_t control_restarts;
    int started_any_control;
    uint64_t last_started_control_gen;
    uint64_t last_allocated_gen;
    uint64_t max_seen_gen;
    int old_control_isolated;
    lv_err last_error;
    lv_reason last_reason;
    const char *last_detail;
    lv_mono_time started_at;
    lv_mono_time updated_at;
};

typedef struct host_child_report {
    uint32_t magic;
    uint32_t stage;
    int32_t err_no;
    uint32_t form;
    uint32_t trust_class;
    uint32_t applied_os_flags;
    uint32_t applied_namespace_mask;
    uint64_t capability_mask;
    uint32_t applied_resource_entries;
    uint32_t observed_only;
    uint32_t seccomp_enforced;
    uint32_t no_new_privs_enforced;
    uint32_t has_seccomp_digest;
    uint32_t reserved;
    uint8_t seccomp_digest[32];
    char seccomp_ref[128];
    int64_t uid;
    int64_t euid;
    int64_t gid;
    int64_t egid;
    int64_t inner_pid;
    uint32_t ro_total;
    uint32_t ro_readonly;
} host_child_report;

static lv_err host_fail_at(lv_host *host, lv_diag *diag, lv_err status,
                           lv_reason reason, const char *detail)
{
    if (diag != NULL) {
        diag->status = status;
        diag->reason = reason;
        diag->budget_kind = 0u;
        diag->flags = 0u;
        diag->component_version = HOST_COMPONENT_VERSION;
        diag->line = 0u;
        diag->component = HOST_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    if (host != NULL) {
        host->last_error = status;
        host->last_reason = reason;
        host->last_detail = detail;
        if (host->cfg.clock != NULL) {
            lv_mono_time now;
            if (host->cfg.clock(host->cfg.clock_ctx, &now) == LV_OK) {
                host->updated_at = now;
            }
        }
    }
    return status;
}

static lv_err host_args(lv_host *host, lv_diag *diag)
{
    return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                        LVMPS_HOST_DETAIL_ARGS);
}

static lv_err host_now(lv_host *host, lv_mono_time *out)
{
    lv_err err = host->cfg.clock(host->cfg.clock_ctx, out);
    if (err != LV_OK) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static bool host_proc_start_time(int64_t pid, uint64_t *out)
{
    char path[64];
    char buf[2048];
    FILE *f;
    size_t n;
    char *rp;
    char *p;
    int field;
    unsigned long long v;
    if (pid <= 0 || out == NULL) {
        return false;
    }
    (void)snprintf(path, sizeof(path), "/proc/%lld/stat", (long long)pid);
    f = fopen(path, "r");
    if (f == NULL) {
        return false;
    }
    n = fread(buf, 1u, sizeof(buf) - 1u, f);
    (void)fclose(f);
    if (n == 0u) {
        return false;
    }
    buf[n] = '\0';
    rp = strrchr(buf, ')');
    if (rp == NULL || rp[1] != ' ') {
        return false;
    }
    p = rp + 2;
    for (field = 3; field < 22; ++field) {
        p = strchr(p, ' ');
        if (p == NULL) {
            return false;
        }
        ++p;
    }
    v = strtoull(p, NULL, 10);
    if (v == 0u) {
        return false;
    }
    *out = (uint64_t)v;
    return true;
}

static bool host_sleep_ms(uint32_t ms)
{
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
    return true;
}

/* ---------------------------------------------------------- child side */

#define HOST_CHILD_FAIL 3u
#define HOST_CHILD_EXEC_FAIL 2u
#define HOST_CHILD_CLONE_STACK (256u * 1024u)
#define HOST_ISO_EVIDENCE_VERSION UINT32_C(0x4d384131)
#define HOST_MOUNT_MAX 256u
#define HOST_NS_COUNT 6u

typedef struct host_mount_ent {
    char mp[256];
    int ro;
} host_mount_ent;

typedef struct host_child_ctx {
    host_proc *slot;
    const lv_process_spawn *spec;
    int wfd; /* report + go */
} host_child_ctx;

static const char *const host_ns_names[HOST_NS_COUNT] = {
    "user", "pid", "net", "mnt", "ipc", "uts"
};
static const uint32_t host_ns_bits[HOST_NS_COUNT] = {
    (uint32_t)LV_OS_NAMESPACE_USER, (uint32_t)LV_OS_NAMESPACE_PID,
    (uint32_t)LV_OS_NAMESPACE_NET, (uint32_t)LV_OS_NAMESPACE_MOUNT,
    (uint32_t)LV_OS_NAMESPACE_IPC, (uint32_t)LV_OS_NAMESPACE_UTS
};

static int host_read_all(const char *path, char *buf, size_t cap, size_t *out_len)
{
    int fd;
    size_t n = 0u;
    if (cap == 0u) {
        return -1;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    for (;;) {
        ssize_t r;
        if (n + 1u >= cap) {
            break;
        }
        r = read(fd, buf + n, cap - 1u - n);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            (void)close(fd);
            return -1;
        }
        if (r == 0) {
            break;
        }
        n += (size_t)r;
    }
    (void)close(fd);
    buf[n] = '\0';
    if (out_len != NULL) {
        *out_len = n;
    }
    return 0;
}

static int host_write_path(const char *path, const char *data, size_t len)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    ssize_t w;
    if (fd < 0) {
        return -1;
    }
    do {
        w = write(fd, data, len);
    } while (w < 0 && errno == EINTR);
    (void)close(fd);
    return w == (ssize_t)len ? 0 : -1;
}

static int host_write_proc_map(int64_t pid, const char *file, const char *data)
{
    char path[96];
    (void)snprintf(path, sizeof(path), "/proc/%lld/%s", (long long)pid, file);
    return host_write_path(path, data, strlen(data));
}

static int host_child_install_deny_net(void)
{
    struct sock_filter filter[4];
    struct sock_fprog prog;
    filter[0].code = (unsigned short)(BPF_LD | BPF_W | BPF_ABS);
    filter[0].jt = 0;
    filter[0].jf = 0;
    filter[0].k = (uint32_t)offsetof(struct seccomp_data, nr);
    filter[1].code = (unsigned short)(BPF_JMP | BPF_JEQ | BPF_K);
    filter[1].jt = 0;
    filter[1].jf = 1;
    filter[1].k = (uint32_t)SYS_socket;
    filter[2].code = (unsigned short)(BPF_RET | BPF_K);
    filter[2].jt = 0;
    filter[2].jf = 0;
    filter[2].k = (uint32_t)(SECCOMP_RET_ERRNO | (uint32_t)(EPERM & SECCOMP_RET_DATA));
    filter[3].code = (unsigned short)(BPF_RET | BPF_K);
    filter[3].jt = 0;
    filter[3].jf = 0;
    filter[3].k = (uint32_t)SECCOMP_RET_ALLOW;
    memset(&prog, 0, sizeof(prog));
    prog.len = 4u;
    prog.filter = filter;
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        return -1;
    }
    if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) != 0) {
        return -1;
    }
    return prctl(PR_GET_SECCOMP, 0, 0, 0, 0) > 0 ? 0 : -1;
}

static int host_child_drop_bounding(uint64_t keep)
{
    int cap;
    for (cap = 0; cap < 64; ++cap) {
        int r = prctl(PR_CAPBSET_READ, cap, 0, 0, 0);
        if (r < 0) {
            break;
        }
        if (r == 1 && ((keep >> (uint32_t)cap) & 1u) == 0u) {
            if (prctl(PR_CAPBSET_DROP, cap, 0, 0, 0) != 0) {
                return -1;
            }
            if (prctl(PR_CAPBSET_READ, cap, 0, 0, 0) != 0) {
                return -1;
            }
        }
    }
    return 0;
}

static int host_child_caps_set(uint64_t keep)
{
    struct __user_cap_header_struct hdr;
    struct __user_cap_data_struct data[2];
    struct __user_cap_data_struct post[2];
    uint32_t lo = (uint32_t)(keep & 0xffffffffu);
    uint32_t hi = (uint32_t)(keep >> 32);
    memset(&hdr, 0, sizeof(hdr));
    memset(data, 0, sizeof(data));
    memset(post, 0, sizeof(post));
    hdr.version = _LINUX_CAPABILITY_VERSION_3;
    hdr.pid = 0;
    if (syscall(SYS_capget, &hdr, data) != 0) {
        return -1;
    }
    data[0].effective &= lo;
    data[0].permitted &= lo;
    data[0].inheritable = 0u;
    data[1].effective &= hi;
    data[1].permitted &= hi;
    data[1].inheritable = 0u;
    if (syscall(SYS_capset, &hdr, data) != 0) {
        return -1;
    }
    if (syscall(SYS_capget, &hdr, post) != 0) {
        return -1;
    }
    if ((post[0].effective & ~lo) != 0u || (post[0].permitted & ~lo) != 0u ||
        (post[1].effective & ~hi) != 0u || (post[1].permitted & ~hi) != 0u ||
        post[0].inheritable != 0u || post[1].inheritable != 0u) {
        return -1;
    }
    return 0;
}

static int host_child_rlimit(const lv_resource_entry_decl *e)
{
    int res = -1;
    struct rlimit rl;
    if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_FD_TABLE) {
        res = RLIMIT_NOFILE;
    } else if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_RLIMIT) {
        if (strcmp(e->entry_ref, "RLIMIT_AS") == 0) {
            res = RLIMIT_AS;
        } else if (strcmp(e->entry_ref, "RLIMIT_CPU") == 0) {
            res = RLIMIT_CPU;
        } else if (strcmp(e->entry_ref, "RLIMIT_NOFILE") == 0) {
            res = RLIMIT_NOFILE;
        } else if (strcmp(e->entry_ref, "RLIMIT_NPROC") == 0) {
            res = RLIMIT_NPROC;
        } else if (strcmp(e->entry_ref, "RLIMIT_FSIZE") == 0) {
            res = RLIMIT_FSIZE;
        } else if (strcmp(e->entry_ref, "RLIMIT_DATA") == 0) {
            res = RLIMIT_DATA;
        } else if (strcmp(e->entry_ref, "RLIMIT_STACK") == 0) {
            res = RLIMIT_STACK;
        } else if (strcmp(e->entry_ref, "RLIMIT_CORE") == 0) {
            res = RLIMIT_CORE;
        }
    }
    if (res < 0) {
        return -1;
    }
    rl.rlim_cur = (rlim_t)e->limit_value;
    rl.rlim_max = (rlim_t)e->limit_value;
    return setrlimit(res, &rl) == 0 ? 0 : -1;
}

/* Enforce one cgroup resource entry: write the declared limit into the
 * owner-provided cgroup and join the child. IO limits need a device
 * identifier that the declaration cannot express; that kind is reported as
 * not applied (fail closed if required). */
static int host_child_cgroup_enforce(const lv_resource_entry_decl *e)
{
    char path[640];
    char val[64];
    char pidbuf[32];
    int n;
    if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_CPU) {
        n = snprintf(path, sizeof(path), "%s/cpu.max", e->entry_ref);
        if (n <= 0 || (size_t)n >= sizeof(path)) {
            return -1;
        }
        n = snprintf(val, sizeof(val), "%llu 100000\n",
                     (unsigned long long)e->limit_value);
    } else if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_MEMORY) {
        n = snprintf(path, sizeof(path), "%s/memory.max", e->entry_ref);
        if (n <= 0 || (size_t)n >= sizeof(path)) {
            return -1;
        }
        n = snprintf(val, sizeof(val), "%llu\n", (unsigned long long)e->limit_value);
    } else if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_PIDS) {
        n = snprintf(path, sizeof(path), "%s/pids.max", e->entry_ref);
        if (n <= 0 || (size_t)n >= sizeof(path)) {
            return -1;
        }
        n = snprintf(val, sizeof(val), "%llu\n", (unsigned long long)e->limit_value);
    } else {
        return -1;
    }
    if (n <= 0 || (size_t)n >= sizeof(val)) {
        return -1;
    }
    if (host_write_path(path, val, (size_t)n) != 0) {
        return -1;
    }
    n = snprintf(path, sizeof(path), "%s/cgroup.procs", e->entry_ref);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return -1;
    }
    n = snprintf(pidbuf, sizeof(pidbuf), "%lld", (long long)getpid());
    return host_write_path(path, pidbuf, (size_t)n);
}

static int host_opts_is_ro(const char *opts, size_t len)
{
    if (len >= 2u && opts[0] == 'r' && opts[1] == 'o' &&
        (len == 2u || opts[2] == ',')) {
        return 1;
    }
    return 0;
}

static void host_unescape_mp(char *s)
{
    char *r = s;
    char *w = s;
    while (*r != '\0') {
        if (r[0] == '\\' && r[1] >= '0' && r[1] <= '7' &&
            r[2] >= '0' && r[2] <= '7' && r[3] >= '0' && r[3] <= '7') {
            *w++ = (char)(((r[1] - '0') << 6) | ((r[2] - '0') << 3) | (r[3] - '0'));
            r += 4;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

/* Parse /proc/<pid>/mountinfo text. Optional ents[] receives unique
 * mountpoints (deduplicated by first occurrence) for remounting. */
static int host_parse_mountinfo(const char *buf, size_t len,
                                host_mount_ent *ents, uint32_t ent_cap,
                                uint32_t *out_ent_n, uint32_t *out_total,
                                uint32_t *out_ro, int *out_root_ro)
{
    const char *p = buf;
    const char *end = buf + len;
    uint32_t total = 0u;
    uint32_t ro = 0u;
    uint32_t ent_n = 0u;
    int root_ro = 0;
    while (p < end) {
        const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
        const char *q = p;
        char mp[256];
        int have_mp = 0;
        int ropt = 0;
        int field;
        if (nl == NULL) {
            nl = end;
        }
        mp[0] = '\0';
        for (field = 1; field <= 6; ++field) {
            const char *s;
            size_t fl;
            while (q < nl && *q == ' ') {
                q++;
            }
            s = q;
            while (q < nl && *q != ' ') {
                q++;
            }
            fl = (size_t)(q - s);
            if (field == 5 && fl > 0u && fl < sizeof(mp)) {
                memcpy(mp, s, fl);
                mp[fl] = '\0';
                host_unescape_mp(mp);
                have_mp = 1;
            }
            if (field == 6) {
                ropt = host_opts_is_ro(s, fl);
            }
            if (q >= nl) {
                break;
            }
        }
        if (have_mp) {
            total += 1u;
            if (ropt) {
                ro += 1u;
            }
            if (strcmp(mp, "/") == 0 && ropt) {
                root_ro = 1;
            }
            if (ents != NULL && ent_n < ent_cap) {
                uint32_t k;
                int dup = 0;
                for (k = 0u; k < ent_n; ++k) {
                    if (strcmp(ents[k].mp, mp) == 0) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) {
                    (void)snprintf(ents[ent_n].mp, sizeof(ents[ent_n].mp), "%s", mp);
                    ents[ent_n].ro = ropt;
                    ent_n += 1u;
                }
            }
        }
        p = (nl < end) ? nl + 1 : end;
    }
    if (out_ent_n != NULL) {
        *out_ent_n = ent_n;
    }
    *out_total = total;
    *out_ro = ro;
    *out_root_ro = root_ro;
    return 0;
}

/* Remount every mount in this (new) mount namespace read-only and count the
 * mounts that actually became read-only. Returns 0 iff "/" is observed ro. */
static int host_child_remount_root_ro(uint32_t *out_total, uint32_t *out_ro)
{
    static char buf[262144];
    static host_mount_ent ents[HOST_MOUNT_MAX];
    size_t n = 0u;
    uint32_t ent_n = 0u;
    uint32_t total = 0u;
    uint32_t ro = 0u;
    uint32_t i;
    int root_ro = 0;
    if (host_read_all("/proc/self/mountinfo", buf, sizeof(buf), &n) != 0) {
        return -1;
    }
    (void)host_parse_mountinfo(buf, n, ents, HOST_MOUNT_MAX, &ent_n, &total, &ro,
                               &root_ro);
    for (i = 0u; i < ent_n; ++i) {
        (void)mount(ents[i].mp, ents[i].mp, NULL, MS_BIND | MS_REC, NULL);
        (void)mount(ents[i].mp, ents[i].mp, NULL,
                    MS_REMOUNT | MS_BIND | MS_RDONLY, NULL);
    }
    if (host_read_all("/proc/self/mountinfo", buf, sizeof(buf), &n) != 0) {
        return -1;
    }
    (void)host_parse_mountinfo(buf, n, ents, HOST_MOUNT_MAX, &ent_n, &total, &ro,
                               &root_ro);
    *out_total = total;
    *out_ro = ro;
    return root_ro == 1 ? 0 : -1;
}

/* A process created with clone(CLONE_NEWPID) is PID 1 in the new namespace;
 * /proc/self/status then lists more than one NSpid entry. */
static int host_child_in_pidns(void)
{
    char buf[8192];
    size_t n = 0u;
    const char *p;
    int count = 0;
    if (host_read_all("/proc/self/status", buf, sizeof(buf), &n) != 0) {
        return 0;
    }
    p = strstr(buf, "NSpid:");
    if (p == NULL) {
        return 0;
    }
    p += 6;
    for (;;) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p < '0' || *p > '9') {
            break;
        }
        count += 1;
        while (*p >= '0' && *p <= '9') {
            p++;
        }
    }
    return count >= 2 ? 1 : 0;
}

static void host_child_exec(host_proc *slot, const lv_process_spawn *spec,
                            int wfd)
{
    host_child_report rep;
    const lv_deployment_record *dep = spec->deployment;
    const lv_os_permission_profile *p = dep->os_permissions;
    uint32_t want_flags = p != NULL ? p->flags : 0u;
    uint32_t want_ns = p != NULL ? p->namespace_mask : 0u;
    uint32_t applied_ns = 0u;
    uint32_t applied_res = 0u;
    uint32_t ro_total = 0u;
    uint32_t ro_ro = 0u;
    int have_mntns = 0;
    int bounding_ok = 1;
    int caps_ok = 1;
    int known_profile = 0;
    char *argv2[LVMPS_HOST_MAX_ARGS + 1u];
    char *envp2[LVMPS_HOST_MAX_ENV + 1u];
    char ch;
    ssize_t rr;
    uid_t want_uid = p != NULL ? (uid_t)p->uid : (uid_t)getuid();
    uid_t want_euid = (p != NULL && p->euid >= 0) ? (uid_t)p->euid : want_uid;
    gid_t want_gid = p != NULL ? (gid_t)p->gid : (gid_t)getgid();
    gid_t want_egid = (p != NULL && p->egid >= 0) ? (gid_t)p->egid : want_gid;
    uint32_t i;
    int fd;
    memset(&rep, 0, sizeof(rep));
    rep.magic = HOST_CHILD_REPORT_MAGIC;
    rep.stage = HOST_CHILD_FAIL;
    rep.err_no = 0;
    (void)slot;
    if ((want_ns & (uint32_t)LV_OS_NAMESPACE_USER) != 0u) {
        /* The parent creates the user namespace and writes the id maps; the
         * child waits for the explicit map-ready byte. */
        do {
            rr = read(wfd, &ch, 1u);
        } while (rr < 0 && errno == EINTR);
        if (rr != 1 || ch != 'M') {
            rep.err_no = EPERM;
            goto report_fail;
        }
        applied_ns |= (uint32_t)LV_OS_NAMESPACE_USER;
    }
    if (chdir(spec->cwd) != 0) {
        rep.err_no = errno;
        goto report_fail;
    }
    for (i = 0u; i < 3u; ++i) {
        if (spec->stdio_fds[i] >= 0) {
            if (spec->stdio_fds[i] != (int32_t)i &&
                dup2(spec->stdio_fds[i], (int)i) < 0) {
                rep.err_no = errno;
                goto report_fail;
            }
        } else {
            fd = open("/dev/null", O_RDWR);
            if (fd < 0 || (fd != (int)i && dup2(fd, (int)i) < 0)) {
                rep.err_no = errno;
                goto report_fail;
            }
            if (fd > 2) {
                (void)close(fd);
            }
        }
    }
    /* Resource entries (rlimits, cgroup limits + membership). */
    for (i = 0u; i < dep->resource_entry_count; ++i) {
        const lv_resource_entry_decl *e = &dep->resource_entries[i];
        int ok = 0;
        if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_RLIMIT ||
            e->kind == (uint32_t)LV_RESOURCE_ENTRY_FD_TABLE) {
            ok = host_child_rlimit(e) == 0;
        } else if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_CPU ||
                   e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_MEMORY ||
                   e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_PIDS ||
                   e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_IO) {
            ok = host_child_cgroup_enforce(e) == 0;
        }
        if (ok) {
            applied_res += 1u;
        }
    }
    /* NET/IPC/UTS/mount namespaces (user namespace was created by clone). */
    {
        int flags = 0;
        uint32_t bits = 0u;
        if ((want_ns & (uint32_t)LV_OS_NAMESPACE_NET) != 0u) {
            flags |= CLONE_NEWNET;
            bits |= (uint32_t)LV_OS_NAMESPACE_NET;
        }
        if ((want_ns & (uint32_t)LV_OS_NAMESPACE_IPC) != 0u) {
            flags |= CLONE_NEWIPC;
            bits |= (uint32_t)LV_OS_NAMESPACE_IPC;
        }
        if ((want_ns & (uint32_t)LV_OS_NAMESPACE_UTS) != 0u) {
            flags |= CLONE_NEWUTS;
            bits |= (uint32_t)LV_OS_NAMESPACE_UTS;
        }
        if ((want_ns & (uint32_t)LV_OS_NAMESPACE_MOUNT) != 0u) {
            flags |= CLONE_NEWNS;
            bits |= (uint32_t)LV_OS_NAMESPACE_MOUNT;
        }
        if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_READ_ONLY_ROOT) != 0u &&
            (flags & CLONE_NEWNS) == 0) {
            flags |= CLONE_NEWNS;
        }
        if (flags != 0 && unshare(flags) == 0) {
            applied_ns |= (bits & want_ns);
            if ((flags & CLONE_NEWNS) != 0) {
                have_mntns = 1;
                (void)mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);
            }
        }
    }
    if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_READ_ONLY_ROOT) != 0u) {
        if (!have_mntns && unshare(CLONE_NEWNS) == 0) {
            have_mntns = 1;
            (void)mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);
        }
        if (have_mntns &&
            host_child_remount_root_ro(&ro_total, &ro_ro) == 0) {
            rep.applied_os_flags |= (uint32_t)LV_OS_PERM_FLAG_READ_ONLY_ROOT;
        }
    }
    /* Credentials: drop bounding set before changing uid (CAP_SETPCAP). */
    if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_DROP_CAPS) != 0u) {
        (void)prctl(PR_SET_KEEPCAPS, 0, 0, 0, 0);
        bounding_ok = host_child_drop_bounding(p->capability_mask) == 0 ? 1 : 0;
    }
    if (geteuid() == 0 && (applied_ns & (uint32_t)LV_OS_NAMESPACE_USER) == 0u) {
        (void)setgroups(0u, NULL);
    }
    if (getgid() != want_gid || getegid() != want_egid) {
        if (setresgid(want_gid, want_egid, want_gid) != 0) {
            rep.err_no = errno;
            goto report_fail;
        }
    }
    if (getuid() != want_uid || geteuid() != want_euid) {
        if (setresuid(want_uid, want_euid, want_uid) != 0) {
            rep.err_no = errno;
            goto report_fail;
        }
    }
    if (getuid() != want_uid || geteuid() != want_euid ||
        getgid() != want_gid || getegid() != want_egid) {
        rep.err_no = EACCES;
        goto report_fail;
    }
    if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_DROP_CAPS) != 0u) {
        caps_ok = host_child_caps_set(p->capability_mask) == 0 ? 1 : 0;
        if (bounding_ok != 0 && caps_ok != 0) {
            rep.applied_os_flags |= (uint32_t)LV_OS_PERM_FLAG_DROP_CAPS;
            rep.capability_mask = p->capability_mask;
        }
    }
    if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS) != 0u) {
        if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
            prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 1) {
            rep.applied_os_flags |= (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS;
            rep.no_new_privs_enforced = 1u;
        }
    }
    if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u &&
        p->seccomp_profile_ref != NULL &&
        (strcmp(p->seccomp_profile_ref, "no-network") == 0 ||
         strcmp(p->seccomp_profile_ref, "deny-net") == 0 ||
         strcmp(p->seccomp_profile_ref, "net-deny") == 0)) {
        known_profile = 1;
    }
    if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_NO_NETWORK) != 0u ||
        known_profile != 0) {
        if (host_child_install_deny_net() == 0) {
            if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_NO_NETWORK) != 0u) {
                rep.applied_os_flags |= (uint32_t)LV_OS_PERM_FLAG_NO_NETWORK;
            }
            if ((want_flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u &&
                known_profile != 0) {
                rep.applied_os_flags |= (uint32_t)LV_OS_PERM_FLAG_SECCOMP;
                rep.seccomp_enforced = 1u;
                (void)snprintf(rep.seccomp_ref, sizeof(rep.seccomp_ref), "%s",
                               p->seccomp_profile_ref);
                if (p->has_seccomp_digest != 0u) {
                    rep.has_seccomp_digest = 1u;
                    memcpy(rep.seccomp_digest, p->seccomp_profile_digest.bytes,
                           LVMPS_DIGEST_BYTES);
                }
            }
            /* A seccomp filter requires no_new_privs; report the actual. */
            if ((rep.applied_os_flags &
                 (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS) == 0u) {
                rep.applied_os_flags |= (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS;
                rep.no_new_privs_enforced = 1u;
            }
        }
    }
    if ((want_ns & (uint32_t)LV_OS_NAMESPACE_PID) != 0u &&
        host_child_in_pidns() != 0) {
        applied_ns |= (uint32_t)LV_OS_NAMESPACE_PID;
    }
    rep.form = dep->isolation_form;
    if (rep.form == (uint32_t)LV_ISOLATION_SAME_PROCESS) {
        rep.form = (uint32_t)LV_ISOLATION_MANAGED_PROCESS;
    }
    rep.trust_class = dep->trust_class;
    rep.applied_namespace_mask = applied_ns;
    rep.applied_resource_entries = applied_res;
    rep.observed_only = 0u;
    rep.uid = (int64_t)getuid();
    rep.euid = (int64_t)geteuid();
    rep.gid = (int64_t)getgid();
    rep.egid = (int64_t)getegid();
    rep.inner_pid = (int64_t)getpid();
    rep.ro_total = ro_total;
    rep.ro_readonly = ro_ro;
    for (i = 0u; i < spec->argc; ++i) {
        argv2[i] = (char *)(uintptr_t)spec->argv[i];
    }
    argv2[spec->argc] = NULL;
    for (i = 0u; i < spec->envc; ++i) {
        envp2[i] = (char *)(uintptr_t)spec->envp[i];
    }
    envp2[spec->envc] = NULL;
    rep.stage = 0u;
    if (write(wfd, &rep, sizeof(rep)) != (ssize_t)sizeof(rep)) {
        _exit(126);
    }
    /* Block until the parent has independently verified the actual isolation
     * from /proc and made the admission decision. Only 'G' permits exec. */
    do {
        rr = read(wfd, &ch, 1u);
    } while (rr < 0 && errno == EINTR);
    if (rr != 1 || ch != 'G') {
        _exit(126);
    }
    (void)execve(spec->artifact_path, argv2, envp2);
    _exit(127);
report_fail:
    (void)!write(wfd, &rep, sizeof(rep));
    _exit(126);
}

static int host_child_entry(void *arg)
{
    host_child_ctx *c = (host_child_ctx *)arg;
    host_child_exec(c->slot, c->spec, c->wfd);
    return 0;
}

/* ----------------------------------------------- parent-side observation */

typedef struct host_proc_obs {
    int ok;
    int have_uid;
    int have_gid;
    int have_caps;
    int have_nnp;
    int have_seccomp;
    int64_t uid[4];
    int64_t gid[4];
    uint32_t no_new_privs;
    uint32_t seccomp;
    uint64_t cap_inh;
    uint64_t cap_prm;
    uint64_t cap_eff;
    uint64_t cap_bnd;
    uint64_t cap_amb;
    int64_t nspid[8];
    int nspid_count;
    uint64_t ns_ino[HOST_NS_COUNT];
    int ns_have[HOST_NS_COUNT];
    int have_mountinfo;
    int root_ro;
    uint32_t ro_total;
    uint32_t ro_ro;
} host_proc_obs;

typedef struct host_iso_evidence {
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
    uint64_t ns_inode[HOST_NS_COUNT];
} host_iso_evidence;

static uint64_t host_hex_u64(const char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    return (uint64_t)strtoull(s, NULL, 16);
}

static int host_ns_inode_of(const char *path, uint64_t *out)
{
    char buf[128];
    ssize_t n = readlink(path, buf, sizeof(buf) - 1u);
    char *lb;
    char *rb;
    if (n <= 0 || (size_t)n >= sizeof(buf)) {
        return -1;
    }
    buf[n] = '\0';
    lb = strchr(buf, '[');
    rb = strchr(buf, ']');
    if (lb == NULL || rb == NULL || rb <= lb + 1) {
        return -1;
    }
    *rb = '\0';
    *out = (uint64_t)strtoull(lb + 1, NULL, 10);
    return 0;
}

static int host_self_ns_inode(int idx, uint64_t *out)
{
    char path[64];
    (void)snprintf(path, sizeof(path), "/proc/self/ns/%s", host_ns_names[idx]);
    return host_ns_inode_of(path, out);
}

static void host_observe_status(const char *buf, host_proc_obs *o)
{
    const char *p = buf;
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
        char line[512];
        if (len < sizeof(line)) {
            memcpy(line, p, len);
            line[len] = '\0';
            if (strncmp(line, "Uid:", 4) == 0) {
                (void)sscanf(line + 4, "%lld %lld %lld %lld",
                             (long long *)&o->uid[0], (long long *)&o->uid[1],
                             (long long *)&o->uid[2], (long long *)&o->uid[3]);
                o->have_uid = 1;
            } else if (strncmp(line, "Gid:", 4) == 0) {
                (void)sscanf(line + 4, "%lld %lld %lld %lld",
                             (long long *)&o->gid[0], (long long *)&o->gid[1],
                             (long long *)&o->gid[2], (long long *)&o->gid[3]);
                o->have_gid = 1;
            } else if (strncmp(line, "NoNewPrivs:", 11) == 0) {
                o->no_new_privs = (uint32_t)strtoul(line + 11, NULL, 10);
                o->have_nnp = 1;
            } else if (strncmp(line, "Seccomp:", 8) == 0) {
                o->seccomp = (uint32_t)strtoul(line + 8, NULL, 10);
                o->have_seccomp = 1;
            } else if (strncmp(line, "CapInh:", 7) == 0) {
                o->cap_inh = host_hex_u64(line + 7);
            } else if (strncmp(line, "CapPrm:", 7) == 0) {
                o->cap_prm = host_hex_u64(line + 7);
            } else if (strncmp(line, "CapEff:", 7) == 0) {
                o->cap_eff = host_hex_u64(line + 7);
            } else if (strncmp(line, "CapBnd:", 7) == 0) {
                o->cap_bnd = host_hex_u64(line + 7);
                o->have_caps = 1;
            } else if (strncmp(line, "CapAmb:", 7) == 0) {
                o->cap_amb = host_hex_u64(line + 7);
            } else if (strncmp(line, "NSpid:", 6) == 0) {
                const char *q = line + 6;
                o->nspid_count = 0;
                while (*q != '\0' && o->nspid_count < 8) {
                    char *endp = NULL;
                    long long v;
                    while (*q == ' ' || *q == '\t') {
                        q++;
                    }
                    if (*q < '0' || *q > '9') {
                        break;
                    }
                    v = strtoll(q, &endp, 10);
                    if (endp == q) {
                        break;
                    }
                    o->nspid[o->nspid_count++] = (int64_t)v;
                    q = endp;
                }
            }
        }
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
}

static void host_observe_proc(int64_t pid, host_proc_obs *o)
{
    char path[64];
    char buf[8192];
    size_t n = 0u;
    int i;
    memset(o, 0, sizeof(*o));
    (void)snprintf(path, sizeof(path), "/proc/%lld/status", (long long)pid);
    if (host_read_all(path, buf, sizeof(buf), &n) != 0) {
        return;
    }
    host_observe_status(buf, o);
    for (i = 0; i < (int)HOST_NS_COUNT; ++i) {
        (void)snprintf(path, sizeof(path), "/proc/%lld/ns/%s",
                       (long long)pid, host_ns_names[i]);
        if (host_ns_inode_of(path, &o->ns_ino[i]) == 0) {
            o->ns_have[i] = 1;
        }
    }
    (void)snprintf(path, sizeof(path), "/proc/%lld/mountinfo", (long long)pid);
    {
        char *mi = (char *)malloc(262144u);
        if (mi != NULL) {
            size_t mn = 0u;
            if (host_read_all(path, mi, 262144u, &mn) == 0) {
                uint32_t total = 0u;
                uint32_t ro = 0u;
                int root_ro = 0;
                (void)host_parse_mountinfo(mi, mn, NULL, 0u, NULL, &total, &ro,
                                           &root_ro);
                o->have_mountinfo = 1;
                o->ro_total = total;
                o->ro_ro = ro;
                o->root_ro = root_ro;
            }
            free(mi);
        }
    }
    o->ok = (o->have_uid && o->have_gid && o->have_caps && o->have_nnp &&
             o->have_seccomp && o->have_mountinfo);
    for (i = 0; i < (int)HOST_NS_COUNT; ++i) {
        if (o->ns_have[i] == 0) {
            o->ok = 0;
        }
    }
}

static int host_limits_soft(const char *limits, const char *label,
                            uint64_t *out_soft)
{
    const char *p = limits;
    size_t ll = strlen(label);
    while (*p != '\0') {
        const char *nl = strchr(p, '\n');
        size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
        if (len > ll && strncmp(p, label, ll) == 0 &&
            (p[ll] == ' ' || p[ll] == '\t')) {
            const char *q = p + ll;
            char tok[64];
            size_t k = 0u;
            while (*q == ' ' || *q == '\t') {
                q++;
            }
            while (*q != '\0' && *q != ' ' && *q != '\t' && *q != '\n' &&
                   k + 1u < sizeof(tok)) {
                tok[k++] = *q++;
            }
            tok[k] = '\0';
            if (k == 0u) {
                return -1;
            }
            if (strcmp(tok, "unlimited") == 0) {
                *out_soft = UINT64_MAX;
            } else {
                *out_soft = (uint64_t)strtoull(tok, NULL, 10);
            }
            return 0;
        }
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
    return -1;
}

static const char *host_rlimit_label(const lv_resource_entry_decl *e)
{
    if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_FD_TABLE) {
        return "Max open files";
    }
    if (e->kind != (uint32_t)LV_RESOURCE_ENTRY_RLIMIT) {
        return NULL;
    }
    if (strcmp(e->entry_ref, "RLIMIT_AS") == 0) {
        return "Max address space";
    }
    if (strcmp(e->entry_ref, "RLIMIT_CPU") == 0) {
        return "Max cpu time";
    }
    if (strcmp(e->entry_ref, "RLIMIT_NOFILE") == 0) {
        return "Max open files";
    }
    if (strcmp(e->entry_ref, "RLIMIT_NPROC") == 0) {
        return "Max processes";
    }
    if (strcmp(e->entry_ref, "RLIMIT_FSIZE") == 0) {
        return "Max file size";
    }
    if (strcmp(e->entry_ref, "RLIMIT_DATA") == 0) {
        return "Max data size";
    }
    if (strcmp(e->entry_ref, "RLIMIT_STACK") == 0) {
        return "Max stack size";
    }
    if (strcmp(e->entry_ref, "RLIMIT_CORE") == 0) {
        return "Max core file size";
    }
    return NULL;
}

static int host_cgroup_verified(int64_t pid, const lv_resource_entry_decl *e)
{
    char path[640];
    char buf[65536];
    size_t n = 0u;
    int k;
    if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_CPU) {
        unsigned long long quota = 0u;
        unsigned long long period = 0u;
        k = snprintf(path, sizeof(path), "%s/cpu.max", e->entry_ref);
        if (k <= 0 || (size_t)k >= sizeof(path) ||
            host_read_all(path, buf, sizeof(buf), &n) != 0) {
            return 0;
        }
        if (sscanf(buf, "%llu %llu", &quota, &period) != 2 ||
            quota != (unsigned long long)e->limit_value || period == 0u) {
            return 0;
        }
    } else if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_MEMORY) {
        unsigned long long v = 0u;
        k = snprintf(path, sizeof(path), "%s/memory.max", e->entry_ref);
        if (k <= 0 || (size_t)k >= sizeof(path) ||
            host_read_all(path, buf, sizeof(buf), &n) != 0) {
            return 0;
        }
        if (sscanf(buf, "%llu", &v) != 1 ||
            v != (unsigned long long)e->limit_value) {
            return 0;
        }
    } else if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_PIDS) {
        unsigned long long v = 0u;
        k = snprintf(path, sizeof(path), "%s/pids.max", e->entry_ref);
        if (k <= 0 || (size_t)k >= sizeof(path) ||
            host_read_all(path, buf, sizeof(buf), &n) != 0) {
            return 0;
        }
        if (sscanf(buf, "%llu", &v) != 1 ||
            v != (unsigned long long)e->limit_value) {
            return 0;
        }
    } else {
        /* CGROUP_IO needs a device identifier the declaration cannot express;
         * OTHER has no host-side enforcement/observation here. */
        return 0;
    }
    k = snprintf(path, sizeof(path), "%s/cgroup.procs", e->entry_ref);
    if (k <= 0 || (size_t)k >= sizeof(path) ||
        host_read_all(path, buf, sizeof(buf), &n) != 0) {
        return 0;
    }
    {
        char want[32];
        const char *p = buf;
        (void)snprintf(want, sizeof(want), "%lld", (long long)pid);
        while (*p != '\0') {
            const char *nl = strchr(p, '\n');
            size_t len = nl != NULL ? (size_t)(nl - p) : strlen(p);
            if (len == strlen(want) && strncmp(p, want, len) == 0) {
                return 1;
            }
            if (nl == NULL) {
                break;
            }
            p = nl + 1;
        }
    }
    return 0;
}

typedef struct host_res_check {
    uint32_t applied;
    int required_failed;
    int untrusted_failed;
} host_res_check;

static void host_verify_resources(int64_t pid, const lv_deployment_record *dep,
                                  host_res_check *rc)
{
    char limits[16384];
    size_t ln = 0u;
    int have_limits = 0;
    int limits_ok = 0;
    uint32_t i;
    memset(rc, 0, sizeof(*rc));
    for (i = 0u; i < dep->resource_entry_count; ++i) {
        const lv_resource_entry_decl *e = &dep->resource_entries[i];
        int ok = 0;
        if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_RLIMIT ||
            e->kind == (uint32_t)LV_RESOURCE_ENTRY_FD_TABLE) {
            const char *label = host_rlimit_label(e);
            if (!have_limits) {
                char path[64];
                have_limits = 1;
                (void)snprintf(path, sizeof(path), "/proc/%lld/limits",
                               (long long)pid);
                limits_ok = host_read_all(path, limits, sizeof(limits), &ln) == 0;
            }
            if (limits_ok && label != NULL) {
                uint64_t soft = 0u;
                if (host_limits_soft(limits, label, &soft) == 0 &&
                    soft == e->limit_value) {
                    ok = 1;
                }
            }
        } else if (e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_CPU ||
                   e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_MEMORY ||
                   e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_PIDS ||
                   e->kind == (uint32_t)LV_RESOURCE_ENTRY_CGROUP_IO) {
            ok = host_cgroup_verified(pid, e);
        }
        if (ok) {
            rc->applied += 1u;
        } else {
            if ((e->flags & (uint32_t)LV_RESOURCE_ENTRY_FLAG_REQUIRED) != 0u) {
                rc->required_failed = 1;
            }
            if (dep->trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED) {
                rc->untrusted_failed = 1;
            }
        }
    }
}

/* Build lv_isolation_applied ONLY from facts verified against /proc/<pid>
 * and the declared resource entries; the child's raw claims are never
 * copied through. Returns 1 if every claimed control was verified. */
static int host_verify_observed(const lv_process_spawn *spec,
                                const host_child_report *rep,
                                const host_proc_obs *obs,
                                lv_isolation_applied *actual,
                                host_res_check *rc_out, int64_t pid)
{
    const lv_deployment_record *dep = spec->deployment;
    const lv_os_permission_profile *p = dep->os_permissions;
    uint64_t keep = rep->capability_mask;
    uint32_t vflags = 0u;
    uint32_t vns = 0u;
    int consistent = 1;
    int have_obs = obs->ok;
    uint64_t self_ino[HOST_NS_COUNT];
    uint32_t i;
    host_res_check rc;
    memset(actual, 0, sizeof(*actual));
    actual->struct_size = (uint32_t)sizeof(*actual);
    actual->form = rep->form;
    actual->trust_class = rep->trust_class;
    for (i = 0u; i < HOST_NS_COUNT; ++i) {
        self_ino[i] = 0u;
        if (host_self_ns_inode((int)i, &self_ino[i]) != 0) {
            self_ino[i] = 0u;
        }
    }
    if (have_obs) {
        if (rep->applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS) {
            if (obs->no_new_privs == 1u && rep->no_new_privs_enforced != 0u) {
                vflags |= (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS;
            } else {
                consistent = 0;
            }
        }
        if (rep->applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_DROP_CAPS) {
            uint64_t eff = obs->cap_eff | obs->cap_prm | obs->cap_amb | obs->cap_bnd;
            if ((eff & ~keep) == 0u) {
                vflags |= (uint32_t)LV_OS_PERM_FLAG_DROP_CAPS;
            } else {
                consistent = 0;
            }
        }
        if (rep->applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) {
            if (obs->seccomp == 2u && rep->seccomp_enforced != 0u) {
                vflags |= (uint32_t)LV_OS_PERM_FLAG_SECCOMP;
            } else {
                consistent = 0;
            }
        }
        if (rep->applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_NO_NETWORK) {
            if (obs->seccomp == 2u) {
                vflags |= (uint32_t)LV_OS_PERM_FLAG_NO_NETWORK;
            } else {
                consistent = 0;
            }
        }
        if (rep->applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_READ_ONLY_ROOT) {
            if (obs->root_ro == 1 && rep->ro_readonly >= 1u) {
                vflags |= (uint32_t)LV_OS_PERM_FLAG_READ_ONLY_ROOT;
            } else {
                consistent = 0;
            }
        }
        for (i = 0u; i < HOST_NS_COUNT; ++i) {
            uint32_t bit = host_ns_bits[i];
            if ((rep->applied_namespace_mask & bit) == 0u) {
                continue;
            }
            if (obs->ns_have[i] != 0 && self_ino[i] != 0u &&
                obs->ns_ino[i] != self_ino[i] &&
                (bit != (uint32_t)LV_OS_NAMESPACE_PID || obs->nspid_count >= 2)) {
                vns |= bit;
            } else {
                consistent = 0;
            }
        }
        /* Self-reported credentials must match the OS-observed values. */
        if (obs->uid[0] != rep->uid || obs->uid[1] != rep->euid ||
            obs->gid[0] != rep->gid || obs->gid[1] != rep->egid) {
            consistent = 0;
        }
        /* Declared credentials must be the observed credentials. */
        if (p != NULL) {
            int64_t wu = p->uid;
            int64_t we = p->euid >= 0 ? p->euid : p->uid;
            int64_t wg = p->gid;
            int64_t wge = p->egid >= 0 ? p->egid : p->gid;
            if (obs->uid[0] != wu || obs->uid[1] != we ||
                obs->gid[0] != wg || obs->gid[1] != wge) {
                consistent = 0;
            }
        }
    } else {
        consistent = 0;
    }
    host_verify_resources(pid, dep, &rc);
    if (rc_out != NULL) {
        *rc_out = rc;
    }
    actual->applied_os_flags = vflags;
    actual->applied_namespace_mask = vns;
    actual->capability_mask = have_obs ? obs->cap_eff : 0u;
    actual->applied_resource_entries = rc.applied;
    actual->observed_only = (rep->observed_only != 0u || rc.required_failed != 0 ||
                             rc.untrusted_failed != 0) ? 1u : 0u;
    actual->seccomp_enforced = ((vflags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u) ? 1u : 0u;
    actual->no_new_privs_enforced = ((vflags & (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS) != 0u) ? 1u : 0u;
    if (have_obs && consistent != 0) {
        actual->flags = (uint32_t)(LV_ISOLATION_APPLIED_FLAG_VERIFIED |
                                   LV_ISOLATION_APPLIED_FLAG_OS_ATTESTED);
    } else if (have_obs) {
        actual->flags = (uint32_t)LV_ISOLATION_APPLIED_FLAG_OS_ATTESTED;
    }
    if ((vflags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u) {
        if (rep->seccomp_ref[0] != '\0') {
            actual->seccomp_profile_ref = rep->seccomp_ref;
        }
        if (rep->has_seccomp_digest != 0u) {
            actual->has_seccomp_digest = 1u;
            actual->seccomp_profile_digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
            memcpy(actual->seccomp_profile_digest.bytes, rep->seccomp_digest,
                   LVMPS_DIGEST_BYTES);
        }
    }
    return consistent;
}

/* Every declared control is part of what the deployment asked for. For
 * untrusted code (and independent/isolated forms) an explicitly requested
 * control that was not actually enforced is an unsatisfied requirement, never
 * a silent downgrade. Returns a stable detail token or NULL. */
static const char *host_postcheck_declared(const lv_deployment_record *dep,
                                           const lv_isolation_applied *actual)
{
    uint32_t required_entries = 0u;
    uint32_t i;
    if (dep->trust_class != (uint32_t)LV_TRUST_CLASS_UNTRUSTED &&
        dep->isolation_form < (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS) {
        return NULL;
    }
    if ((actual->flags & (uint32_t)LV_ISOLATION_APPLIED_FLAG_VERIFIED) == 0u) {
        return LVMPS_DEPLOY_DETAIL_OBSERVATION_NOT_ENFORCEMENT;
    }
    if (dep->os_permissions != NULL) {
        const lv_os_permission_profile *p = dep->os_permissions;
        if ((actual->applied_os_flags & p->flags) != p->flags) {
            return LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS;
        }
        if ((actual->applied_namespace_mask & p->namespace_mask) != p->namespace_mask) {
            return LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS;
        }
    }
    for (i = 0u; i < dep->resource_entry_count; ++i) {
        if ((dep->resource_entries[i].flags &
             (uint32_t)LV_RESOURCE_ENTRY_FLAG_REQUIRED) != 0u) {
            required_entries += 1u;
        }
    }
    if (dep->trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED) {
        if (actual->applied_resource_entries < dep->resource_entry_count) {
            return LVMPS_DEPLOY_DETAIL_RESOURCE_NOT_ENFORCED;
        }
    } else if (actual->applied_resource_entries < required_entries) {
        return LVMPS_DEPLOY_DETAIL_RESOURCE_NOT_ENFORCED;
    }
    return NULL;
}

static lv_evidence host_make_evidence(host_proc *slot,
                                      const host_child_report *rep,
                                      const host_proc_obs *obs,
                                      const lv_isolation_applied *actual,
                                      int consistent, int64_t pid)
{
    host_iso_evidence *ev = (host_iso_evidence *)(void *)slot->evidence_buf;
    lv_evidence out;
    memset(ev, 0, sizeof(*ev));
    ev->version = HOST_ISO_EVIDENCE_VERSION;
    ev->consistent = consistent != 0 ? 1u : 0u;
    ev->form = actual->form;
    ev->trust_class = actual->trust_class;
    ev->applied_os_flags = actual->applied_os_flags;
    ev->applied_namespace_mask = actual->applied_namespace_mask;
    ev->applied_resource_entries = actual->applied_resource_entries;
    ev->observed_only = actual->observed_only;
    ev->no_new_privs = obs->no_new_privs;
    ev->seccomp = obs->seccomp;
    ev->root_ro = (uint32_t)obs->root_ro;
    ev->ro_total = obs->ro_total;
    ev->ro_readonly = obs->ro_ro;
    ev->nspid_count = (uint32_t)obs->nspid_count;
    ev->pid = pid;
    ev->uid = obs->uid[0];
    ev->euid = obs->uid[1];
    ev->gid = obs->gid[0];
    ev->egid = obs->gid[1];
    ev->inner_pid = rep->inner_pid;
    ev->cap_inh = obs->cap_inh;
    ev->cap_prm = obs->cap_prm;
    ev->cap_eff = obs->cap_eff;
    ev->cap_bnd = obs->cap_bnd;
    ev->cap_amb = obs->cap_amb;
    {
        uint32_t i;
        for (i = 0u; i < HOST_NS_COUNT; ++i) {
            ev->ns_inode[i] = obs->ns_ino[i];
        }
    }
    slot->evidence_len = sizeof(*ev);
    memset(&out, 0, sizeof(out));
    out.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    out.version = HOST_ISO_EVIDENCE_VERSION;
    out.data = slot->evidence_buf;
    out.len = sizeof(*ev);
    out.digest = lvmps_fnv1a64(slot->evidence_buf, sizeof(*ev));
    out.flags = 0u;
    return out;
}

static void host_set_refusal(lv_deployment_decision *d, const char *detail)
{
    memset(d, 0, sizeof(*d));
    d->struct_size = (uint32_t)sizeof(*d);
    d->decision = (uint32_t)LV_DEPLOY_DECISION_REFUSE;
    d->flags = (uint32_t)(LV_DEPLOY_DECISION_FLAG_REFUSED |
                          LV_DEPLOY_DECISION_FLAG_SIGNATURE_UNVERIFIED_BY_LOWER |
                          LV_DEPLOY_DECISION_FLAG_ISOLATION_UNAVAILABLE);
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS) == 0 ||
        strcmp(detail, LVMPS_DEPLOY_DETAIL_ISOLATION_REQUIRED) == 0) {
        d->refusal_mask = (uint32_t)LV_DEPLOY_REFUSE_OS_PERMISSIONS;
    } else if (strcmp(detail, LVMPS_DEPLOY_DETAIL_RESOURCE_NOT_ENFORCED) == 0 ||
               strcmp(detail, LVMPS_DEPLOY_DETAIL_RESOURCE_ENTRY) == 0) {
        d->refusal_mask = (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED;
    } else {
        d->refusal_mask = (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY;
    }
    d->status = LV_E_OUT_OF_SCOPE;
    d->reason = LV_REASON_MODE_VIOLATION;
    d->detail = detail;
}

/* --------------------------------------------------------- host helpers */

static host_proc *host_find_by_identity(lv_host *host,
                                        const lv_process_identity *id,
                                        int *out_pid_reuse)
{
    uint32_t i;
    int reuse = 0;
    for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
        host_proc *p = &host->procs[i];
        if (!p->used) {
            continue;
        }
        if (p->rec.identity.role == id->role &&
            p->rec.identity.issuance_domain == id->issuance_domain &&
            p->rec.identity.boot_generation == id->boot_generation &&
            p->rec.identity.pid == id->pid) {
            if (p->rec.identity.start_time == id->start_time &&
                p->rec.identity.control_generation == id->control_generation &&
                p->rec.identity.instance_generation == id->instance_generation) {
                return p;
            }
            reuse = 1;
        }
    }
    if (out_pid_reuse != NULL) {
        *out_pid_reuse = reuse;
    }
    return NULL;
}

static void host_free_clone_stack(host_proc *p)
{
    if (p->clone_stack != NULL) {
        free(p->clone_stack);
        p->clone_stack = NULL;
    }
}

static void host_finalize_exit(lv_host *host, host_proc *p, int status)
{
    lv_mono_time now;
    host_free_clone_stack(p);
    memset(&now, 0, sizeof(now));
    p->reaped = 1;
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        p->rec.state = (uint32_t)LV_PROCESS_EXITED;
        p->rec.exit_code = (uint32_t)WEXITSTATUS(status);
        p->rec.exit_signal = 0u;
        p->rec.last_error = LV_OK;
        p->rec.reason = LV_REASON_NONE;
        p->rec.detail = NULL;
    } else {
        p->rec.state = (uint32_t)LV_PROCESS_FAILED;
        if (WIFEXITED(status)) {
            p->rec.exit_code = (uint32_t)WEXITSTATUS(status);
            p->rec.exit_signal = 0u;
        } else if (WIFSIGNALED(status)) {
            p->rec.exit_code = 0u;
            p->rec.exit_signal = (uint32_t)WTERMSIG(status);
        }
        p->rec.last_error = LV_E_NOT_READY;
        p->rec.reason = LV_REASON_NOT_READY;
        p->rec.detail = LVMPS_HOST_DETAIL_PROCESS_UNKNOWN;
    }
    p->rec.exited_at = now;
    if (p->rec.role == (uint32_t)LV_PROCESS_ROLE_CONTROL && host->have_control &&
        host->control_generation == p->rec.identity.control_generation) {
        host->control_running = 0;
    }
    if (host->cfg.clock != NULL) {
        lv_mono_time t;
        if (host->cfg.clock(host->cfg.clock_ctx, &t) == LV_OK) {
            p->rec.exited_at = t;
            host->updated_at = t;
        }
    }
}

static int host_try_reap(lv_host *host, host_proc *p)
{
    int status = 0;
    pid_t r;
    if (p->reaped) {
        return 1;
    }
    do {
        r = waitpid((pid_t)p->rec.identity.pid, &status, WNOHANG);
    } while (r < 0 && errno == EINTR);
    if (r == (pid_t)p->rec.identity.pid) {
        host_finalize_exit(host, p, status);
        return 1;
    }
    if (r < 0 && errno == ECHILD) {
        /* Not our child (e.g. after a supervisor re-exec): probe liveness. */
        if (kill((pid_t)p->rec.identity.pid, 0) != 0 && errno == ESRCH) {
            host_free_clone_stack(p);
            p->reaped = 1;
            p->rec.state = (uint32_t)LV_PROCESS_FAILED;
            p->rec.last_error = LV_E_NOT_READY;
            p->rec.reason = LV_REASON_NOT_READY;
            p->rec.detail = LVMPS_HOST_DETAIL_PROCESS_UNKNOWN;
            if (p->rec.role == (uint32_t)LV_PROCESS_ROLE_CONTROL &&
                host->have_control &&
                host->control_generation == p->rec.identity.control_generation) {
                host->control_running = 0;
            }
            return 1;
        }
    }
    return 0;
}

static void host_refresh_control(lv_host *host)
{
    uint32_t i;
    for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
        host_proc *p = &host->procs[i];
        if (p->used && p->rec.role == (uint32_t)LV_PROCESS_ROLE_CONTROL &&
            !p->reaped && host->have_control &&
            p->rec.identity.control_generation == host->control_generation) {
            (void)host_try_reap(host, p);
        }
    }
}

static int host_get_control_record(lv_host *host, lv_control_record *out)
{
    lv_diag d;
    if (host->cfg.control == NULL || host->cfg.control_handle == NULL ||
        host->cfg.control->get_control == NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    memset(&d, 0, sizeof(d));
    if (host->cfg.control->get_control(host->cfg.control_handle, out, &d) != LV_OK) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        return 0;
    }
    return 1;
}

static lv_err host_verify_artifact(lv_host *host, const lv_process_spawn *spec,
                                   lv_digest *out_digest, lv_diag *diag)
{
    struct stat st;
    int fd;
    uint8_t *buf;
    size_t got = 0u;
    uint8_t sha[32];
    lv_digest computed;
    uint32_t i;
    int found = 0;
    memset(&computed, 0, sizeof(computed));
    if (stat(spec->artifact_path, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size < 0) {
        return host_fail_at(host, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            LVMPS_HOST_DETAIL_ARTIFACT);
    }
    if ((unsigned long long)st.st_size > (unsigned long long)(256u * 1024u * 1024u)) {
        return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_HOST_DETAIL_ARTIFACT);
    }
    fd = open(spec->artifact_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return host_fail_at(host, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            LVMPS_HOST_DETAIL_ARTIFACT);
    }
    buf = (uint8_t *)malloc(st.st_size > 0 ? (size_t)st.st_size : 1u);
    if (buf == NULL) {
        (void)close(fd);
        return host_fail_at(host, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                            LVMPS_HOST_DETAIL_CAPACITY);
    }
    while (got < (size_t)st.st_size) {
        ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            break;
        }
        got += (size_t)n;
    }
    (void)close(fd);
    if (got != (size_t)st.st_size) {
        free(buf);
        return host_fail_at(host, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            LVMPS_HOST_DETAIL_ARTIFACT);
    }
    lvmps_sha256(buf, got, sha);
    free(buf);
    computed.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    computed.reserved = 0u;
    memcpy(computed.bytes, sha, sizeof(sha));
    if (strcmp(spec->image_commit, spec->deployment->image_commit) != 0) {
        return host_fail_at(host, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_HOST_DETAIL_ARTIFACT);
    }
    for (i = 0u; i < spec->deployment->artifact_count; ++i) {
        const lv_artifact *a = &spec->deployment->artifacts[i];
        if (strcmp(a->name, spec->artifact_name) == 0) {
            found = 1;
            if (memcmp(a->digest.bytes, sha, sizeof(sha)) != 0 ||
                a->digest.algorithm != (uint32_t)LVMPS_DIGEST_SHA256) {
                return host_fail_at(host, diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH,
                                    LVMPS_HOST_DETAIL_ARTIFACT);
            }
        }
    }
    if (!found) {
        return host_fail_at(host, diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_HOST_DETAIL_ARTIFACT);
    }
    if (spec->deployment->trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED ||
        spec->deployment->isolation_form >= (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS) {
        if (spec->has_artifact_digest == 0u) {
            return host_fail_at(host, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_HOST_DETAIL_ARTIFACT);
        }
    }
    if (spec->has_artifact_digest != 0u) {
        if (spec->has_artifact_digest != 1u ||
            spec->artifact_digest.algorithm != (uint32_t)LVMPS_DIGEST_SHA256 ||
            memcmp(spec->artifact_digest.bytes, sha, sizeof(sha)) != 0) {
            return host_fail_at(host, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_HOST_DETAIL_ARTIFACT);
        }
    }
    *out_digest = computed;
    return LV_OK;
}

static lv_err host_spawn_common(lv_host *host, const lv_process_spawn *spec,
                                int is_control, lv_process_record *out,
                                lv_diag *diag)
{
    host_proc *slot = NULL;
    lv_process_record rec;
    lv_digest computed;
    lv_isolation_applied actual;
    lv_deployment_decision decision;
    lv_err err;
    lv_diag vd;
    lv_mono_time now;
    uint32_t i;
    pid_t pid;
    uint64_t start_time = 0u;
    host_child_report rep;
    int got = 0;
    int child_status = 0;
    uint32_t idx;
    host_proc_obs obs;
    host_res_check rc;
    int consistent = 0;
    lv_evidence evidence;

    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_PROCESS_REFUSED;
    out->role = spec->role;
    if (host->state == (uint32_t)LV_HOST_STOPPING ||
        host->state == (uint32_t)LV_HOST_STOPPED) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_STOPPING);
    }
    if (host->state != (uint32_t)LV_HOST_RUNNING) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_NOT_READY);
    }
    if (spec->role == (uint32_t)LV_PROCESS_ROLE_STAGE0 ||
        spec->role < (uint32_t)LV_PROCESS_ROLE_CONTROL ||
        spec->role > (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER) {
        return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_HOST_DETAIL_PROCESS_ROLE);
    }
    if (spec->role == (uint32_t)LV_PROCESS_ROLE_CONTROL) {
        uint32_t ctrl_flags = spec->flags & (uint32_t)(LV_PROCESS_SPAWN_FLAG_CONTROL_CANDIDATE |
                                                       LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL |
                                                       LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART);
        if ((ctrl_flags != (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_CANDIDATE &&
             ctrl_flags != (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL &&
             ctrl_flags != (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART) ||
            (spec->flags & ~7u) != 0u) {
            return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_HOST_DETAIL_PROCESS_ROLE);
        }
        if (spec->control.realm != host->realm ||
            spec->control.boot_generation != host->boot_generation ||
            spec->control.generation == 0u || spec->control_endpoint_id == 0u ||
            spec->control_fd < 0) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_CONTROL_GEN);
        }
        if (fcntl(spec->control_fd, F_GETFD) < 0) {
            return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_HOST_DETAIL_ARGS);
        }
    } else {
        if ((spec->flags & (uint32_t)(LV_PROCESS_SPAWN_FLAG_CONTROL_CANDIDATE |
                                      LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL |
                                      LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART)) != 0u ||
            (spec->flags & ~7u) != 0u) {
            return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_HOST_DETAIL_PROCESS_ROLE);
        }
        if (spec->control.realm != 0u || spec->control.boot_generation != 0u ||
            spec->control.generation != 0u || spec->control_endpoint_id != 0u ||
            spec->control_fd != -1) {
            return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_HOST_DETAIL_PROCESS_ROLE);
        }
        if (spec->role == (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER &&
            spec->deployment->isolation_form <
                (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS) {
            return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_MODE_VIOLATION,
                                LVMPS_HOST_DETAIL_ISOLATION_REQUIRED);
        }
    }
    if (spec->role != (uint32_t)LV_PROCESS_ROLE_CONTROL &&
        (spec->deployment->trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED &&
         spec->role != (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER)) {
        return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                            LVMPS_HOST_DETAIL_ISOLATION_REQUIRED);
    }
    if (spec->argc == 0u || spec->argc > LVMPS_HOST_MAX_ARGS ||
        spec->argv == NULL || spec->envc > LVMPS_HOST_MAX_ENV ||
        (spec->envc > 0u && spec->envp == NULL) ||
        spec->cwd == NULL || spec->cwd[0] == '\0' ||
        spec->max_restarts > host->max_restarts) {
        return host_args(host, diag);
    }
    for (i = 0u; i < spec->argc; ++i) {
        if (spec->argv[i] == NULL) {
            return host_args(host, diag);
        }
    }
    for (i = 0u; i < spec->envc; ++i) {
        if (spec->envp[i] == NULL) {
            return host_args(host, diag);
        }
    }
    for (i = 0u; i < 3u; ++i) {
        if (spec->stdio_fds[i] < -1) {
            return host_args(host, diag);
        }
        if (spec->stdio_fds[i] >= 0 && fcntl(spec->stdio_fds[i], F_GETFD) < 0) {
            return host_args(host, diag);
        }
    }
    memset(&vd, 0, sizeof(vd));
    err = lvmps_deployment_validate(spec->deployment, &vd);
    if (err != LV_OK) {
        if (err == LV_E_INTERNAL) {
            return host_args(host, diag);
        }
        return host_fail_at(host, diag, err, LV_REASON_MISSING_COVERAGE,
                            vd.detail != NULL ? vd.detail : LVMPS_HOST_DETAIL_DEPLOYMENT_REFUSED);
    }
    err = host_verify_artifact(host, spec, &computed, diag);
    if (err != LV_OK) {
        return err;
    }
    for (idx = 0u; idx < LVMPS_HOST_MAX_CHILDREN; ++idx) {
        if (!host->procs[idx].used) {
            slot = &host->procs[idx];
            break;
        }
    }
    if (slot == NULL) {
        return host_fail_at(host, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                            LVMPS_HOST_DETAIL_CAPACITY);
    }
    memset(slot, 0, sizeof(*slot));
    {
        int sv[2];
        int use_userns = 0;
        int use_pidns = 0;
        uint8_t *clone_stack = NULL;
        host_child_ctx cctx;
        const lv_os_permission_profile *prof = spec->deployment->os_permissions;
        if (prof != NULL) {
            use_userns = (prof->namespace_mask & (uint32_t)LV_OS_NAMESPACE_USER) != 0u;
            use_pidns = (prof->namespace_mask & (uint32_t)LV_OS_NAMESPACE_PID) != 0u;
        }
        if (use_userns) {
            uid_t ou = getuid();
            gid_t og = getgid();
            if ((prof->euid >= 0 && prof->euid != prof->uid) ||
                (prof->egid >= 0 && prof->egid != prof->gid)) {
                return host_args(host, diag);
            }
            if (ou != 0 && (prof->uid != (int64_t)ou ||
                            prof->gid != (int64_t)og)) {
                return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_HOST_DETAIL_ISOLATION_UNAVAILABLE);
            }
        }
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_SPAWN_FAILED);
        }
        cctx.slot = slot;
        cctx.spec = spec;
        cctx.wfd = sv[1];
        if (use_userns || use_pidns) {
            clone_stack = (uint8_t *)malloc(HOST_CHILD_CLONE_STACK);
            if (clone_stack == NULL) {
                (void)close(sv[0]);
                (void)close(sv[1]);
                return host_fail_at(host, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                    LVMPS_HOST_DETAIL_CAPACITY);
            }
            pid = (pid_t)clone(host_child_entry,
                               clone_stack + HOST_CHILD_CLONE_STACK - 16u,
                               (use_userns ? CLONE_NEWUSER : 0) |
                                   (use_pidns ? CLONE_NEWPID : 0) | SIGCHLD,
                               &cctx);
        } else {
            pid = fork();
        }
        if (pid < 0) {
            int saved_errno = errno;
            (void)close(sv[0]);
            (void)close(sv[1]);
            free(clone_stack);
            if (saved_errno == EPERM || saved_errno == EINVAL ||
                saved_errno == ENOSYS) {
                return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_HOST_DETAIL_ISOLATION_UNAVAILABLE);
            }
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_SPAWN_FAILED);
        }
        if (pid == 0) {
            (void)close(sv[0]);
            host_child_exec(slot, spec, sv[1]);
            _exit(126);
        }
        (void)close(sv[1]);
        if (use_userns) {
            char mapbuf[96];
            int map_ok = 0;
            if (getuid() == 0) {
                map_ok |= host_write_proc_map((int64_t)pid, "setgroups",
                                              "deny\n") == 0 ? 1 : 0;
                map_ok |= host_write_proc_map((int64_t)pid, "gid_map",
                                              "0 0 65536\n") == 0 ? 1 : 0;
                map_ok |= host_write_proc_map((int64_t)pid, "uid_map",
                                              "0 0 65536\n") == 0 ? 1 : 0;
            } else {
                map_ok |= host_write_proc_map((int64_t)pid, "setgroups",
                                              "deny\n") == 0 ? 1 : 0;
                (void)snprintf(mapbuf, sizeof(mapbuf), "%u %u 1\n",
                               (unsigned)prof->gid, (unsigned)getgid());
                map_ok |= host_write_proc_map((int64_t)pid, "gid_map",
                                              mapbuf) == 0 ? 1 : 0;
                (void)snprintf(mapbuf, sizeof(mapbuf), "%u %u 1\n",
                               (unsigned)prof->uid, (unsigned)getuid());
                map_ok |= host_write_proc_map((int64_t)pid, "uid_map",
                                              mapbuf) == 0 ? 1 : 0;
            }
            if (map_ok != 1 || send(sv[0], "M", 1u, MSG_NOSIGNAL) != 1) {
                (void)kill(pid, SIGKILL);
                (void)waitpid(pid, &child_status, 0);
                (void)close(sv[0]);
                free(clone_stack);
                return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_HOST_DETAIL_ISOLATION_UNAVAILABLE);
            }
        }
        memset(&rep, 0, sizeof(rep));
        got = 0;
        for (;;) {
            host_child_report tmp;
            ssize_t n = recv(sv[0], &tmp, sizeof(tmp), 0);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                break;
            }
            if (n != (ssize_t)sizeof(tmp)) {
                break;
            }
            rep = tmp;
            got = 1;
            break;
        }
        if (!got || rep.magic != HOST_CHILD_REPORT_MAGIC) {
            (void)close(sv[0]);
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, &child_status, 0);
            free(clone_stack);
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_SPAWN_FAILED);
        }
        if (rep.stage == HOST_CHILD_EXEC_FAIL) {
            (void)close(sv[0]);
            (void)waitpid(pid, &child_status, 0);
            free(clone_stack);
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_SPAWN_FAILED);
        }
        if (rep.stage != 0u) {
            (void)close(sv[0]);
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, &child_status, 0);
            free(clone_stack);
            return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_MODE_VIOLATION,
                                LVMPS_HOST_DETAIL_ISOLATION_NOT_APPLIED);
        }
        if (!host_proc_start_time((int64_t)pid, &start_time)) {
            (void)close(sv[0]);
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, &child_status, 0);
            free(clone_stack);
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_SPAWN_FAILED);
        }
        /* Independently observe the actual OS state of the still-blocked
         * child from /proc before making the admission decision: the child
         * report alone is never treated as enforcement evidence. */
        memset(&obs, 0, sizeof(obs));
        host_observe_proc((int64_t)pid, &obs);
        memset(&actual, 0, sizeof(actual));
        actual.struct_size = (uint32_t)sizeof(actual);
        consistent = host_verify_observed(spec, &rep, &obs, &actual, &rc,
                                          (int64_t)pid);
        evidence = host_make_evidence(slot, &rep, &obs, &actual, consistent,
                                      (int64_t)pid);
        memset(&decision, 0, sizeof(decision));
        decision.struct_size = (uint32_t)sizeof(decision);
        err = lvmps_deployment_check(spec->deployment, host->cfg.operator_anchor,
                                     &actual, &decision, NULL);
        if (err != LV_OK) {
            (void)close(sv[0]);
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, &child_status, 0);
            free(clone_stack);
            return host_args(host, diag);
        }
        if (decision.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT) {
            const char *post_detail =
                host_postcheck_declared(spec->deployment, &actual);
            if (post_detail != NULL) {
                host_set_refusal(&decision, post_detail);
                if (decision.detail != NULL) {
                    err = decision.status;
                }
            }
        }
        memset(&now, 0, sizeof(now));
        if (host_now(host, &now) != LV_OK) {
            memset(&now, 0, sizeof(now));
        }
        if (decision.decision != (uint32_t)LV_DEPLOY_DECISION_ADMIT) {
            (void)close(sv[0]);
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, &child_status, 0);
            free(clone_stack);
            rec.state = (uint32_t)LV_PROCESS_REFUSED;
            rec.role = spec->role;
            rec.control = spec->control;
            rec.instance_generation = spec->instance_generation;
            (void)snprintf(slot->image_commit, sizeof(slot->image_commit), "%s",
                           spec->image_commit);
            (void)snprintf(slot->artifact_name, sizeof(slot->artifact_name), "%s",
                           spec->artifact_name);
            rec.image_commit = slot->image_commit;
            rec.artifact_name = slot->artifact_name;
            rec.artifact_digest = computed;
            rec.artifact_verified = 1u;
            rec.isolation_form = actual.form;
            rec.applied_os_flags = actual.applied_os_flags;
            rec.applied_namespace_mask = actual.applied_namespace_mask;
            rec.applied_resource_entries = actual.applied_resource_entries;
            rec.observed_only = actual.observed_only;
            rec.admission = decision;
            rec.evidence = evidence;
            rec.identity.evidence = evidence;
            rec.last_error = decision.status;
            rec.reason = decision.reason;
            rec.detail = decision.detail;
            rec.started_at = now;
            rec.exited_at = now;
            slot->used = 1;
            slot->reaped = 1;
            slot->rec = rec;
            host->proc_count += 1u;
            *out = rec;
            /* admission strings are static tokens owned by trust.c */
            return host_fail_at(host, diag, decision.status, decision.reason,
                                decision.detail != NULL
                                    ? decision.detail
                                    : LVMPS_HOST_DETAIL_DEPLOYMENT_REFUSED);
        }
        /* ADMIT: release the child past the pre-exec barrier. */
        if (send(sv[0], "G", 1u, MSG_NOSIGNAL) != 1) {
            (void)close(sv[0]);
            (void)kill(pid, SIGKILL);
            (void)waitpid(pid, &child_status, 0);
            free(clone_stack);
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_SPAWN_FAILED);
        }
        (void)close(sv[0]);
        slot->clone_stack = clone_stack;
        clone_stack = NULL;
    }
    rec.state = (uint32_t)LV_PROCESS_RUNNING;
    rec.role = spec->role;
    rec.identity.struct_size = (uint32_t)sizeof(rec.identity);
    rec.identity.role = spec->role;
    rec.identity.issuance_domain = host->realm;
    rec.identity.boot_generation = host->boot_generation;
    rec.identity.pid = (int64_t)pid;
    rec.identity.start_time = start_time;
    rec.identity.control_generation = is_control != 0 ? spec->control.generation : 0u;
    rec.identity.instance_generation = spec->instance_generation;
    rec.identity.flags = 0u;
    rec.evidence = evidence;
    rec.identity.evidence = evidence;
    rec.control = spec->control;
    rec.instance_generation = spec->instance_generation;
    (void)snprintf(slot->image_commit, sizeof(slot->image_commit), "%s",
                   spec->image_commit);
    (void)snprintf(slot->artifact_name, sizeof(slot->artifact_name), "%s",
                   spec->artifact_name);
    rec.image_commit = slot->image_commit;
    rec.artifact_name = slot->artifact_name;
    rec.artifact_digest = computed;
    rec.artifact_verified = 1u;
    rec.isolation_form = actual.form;
    rec.applied_os_flags = actual.applied_os_flags;
    rec.applied_namespace_mask = actual.applied_namespace_mask;
    rec.applied_resource_entries = actual.applied_resource_entries;
    rec.observed_only = actual.observed_only;
    rec.admission = decision;
    rec.last_error = LV_OK;
    rec.reason = LV_REASON_NONE;
    rec.detail = NULL;
    rec.started_at = now;
    rec.restarts = 0u;
    slot->used = 1;
    slot->rec = rec;
    host->proc_count += 1u;
    if (is_control != 0) {
        host->have_control = 1;
        host->control_running = 1;
        host->control_generation = spec->control.generation;
        host->last_started_control_gen = spec->control.generation;
        if (spec->control.generation > host->max_seen_gen) {
            host->max_seen_gen = spec->control.generation;
        }
        host->started_any_control = 1;
    }
    host->updated_at = now;
    *out = rec;
    return LV_OK;
}

/* -------------------------------------------------------------- public */

lv_err lvmps_host_create(const lv_host_config *cfg, lv_host **out, lv_diag *diag)
{
    lv_host *host;
    lv_diag vd;
    lv_err err;
    lv_control_record rec;
    if (out == NULL) {
        return host_fail_at(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    *out = NULL;
    if (cfg == NULL || cfg->struct_size != (uint32_t)sizeof(*cfg)) {
        return host_fail_at(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (cfg->flags != 0u || cfg->reserved != 0u || cfg->arena == NULL ||
        cfg->realm == 0u || cfg->boot_generation == 0u ||
        cfg->runtime_dir == NULL || cfg->runtime_dir[0] == '\0' ||
        cfg->store == NULL || cfg->store_handle == NULL ||
        cfg->operator_anchor == NULL || cfg->deployment == NULL ||
        cfg->clock == NULL || cfg->max_children == 0u ||
        cfg->max_children > LVMPS_HOST_MAX_CHILDREN ||
        cfg->max_restarts > LVMPS_HOST_MAX_RESTARTS ||
        cfg->required_durability < (uint32_t)LV_AT2_MULTI_FILE ||
        cfg->required_durability > (uint32_t)LV_AT4_CROSS_REPO) {
        return host_fail_at(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if ((cfg->control != NULL && cfg->control_handle == NULL) ||
        (cfg->control == NULL && cfg->control_handle != NULL) ||
        (cfg->update != NULL && cfg->update_handle == NULL) ||
        (cfg->update == NULL && cfg->update_handle != NULL)) {
        return host_fail_at(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (cfg->control != NULL &&
        (cfg->control->api_version != LVMPS_CONTROL_API_VERSION ||
         cfg->control->struct_size != (uint32_t)sizeof(lv_control_ops))) {
        return host_fail_at(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    memset(&vd, 0, sizeof(vd));
    err = lvmps_trust_anchor_validate(cfg->operator_anchor, &vd);
    if (err != LV_OK) {
        return host_fail_at(NULL, diag, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_MISSING,
                            LVMPS_HOST_DETAIL_OPERATOR_ANCHOR);
    }
    memset(&vd, 0, sizeof(vd));
    err = lvmps_deployment_validate(cfg->deployment, &vd);
    if (err != LV_OK) {
        return host_fail_at(NULL, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_HOST_DETAIL_DEPLOYMENT_REFUSED);
    }
    host = (lv_host *)calloc(1u, sizeof(*host));
    if (host == NULL) {
        return host_fail_at(NULL, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                            LVMPS_HOST_DETAIL_CAPACITY);
    }
    host->cfg = *cfg;
    host->realm = cfg->realm;
    host->boot_generation = cfg->boot_generation;
    host->state = (uint32_t)LV_HOST_RUNNING;
    host->max_children = cfg->max_children;
    host->max_restarts = cfg->max_restarts;
    (void)pthread_mutex_init(&host->lock, NULL);
    if (host_now(host, &host->started_at) != LV_OK) {
        memset(&host->started_at, 0, sizeof(host->started_at));
    }
    host->updated_at = host->started_at;
    if (host_get_control_record(host, &rec) && rec.published != 0u) {
        host->max_seen_gen = rec.control.generation;
        host->last_started_control_gen = rec.control.generation;
    }
    *out = host;
    return LV_OK;
}

lv_err lvmps_host_close(lv_host *host, lv_diag *diag)
{
    uint32_t i;
    if (host == NULL) {
        return host_fail_at(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    host_refresh_control(host);
    for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
        host_proc *p = &host->procs[i];
        if (p->used && !p->reaped) {
            if (host_try_reap(host, p) == 0) {
                return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_HOST_DETAIL_NOT_READY);
            }
        }
    }
    (void)pthread_mutex_destroy(&host->lock);
    free(host);
    return LV_OK;
}

lv_err lvmps_host_allocate_control_generation(lv_host *host,
                                              uint64_t *out_generation,
                                              lv_diag *diag)
{
    lv_diag d;
    lv_err err;
    uint64_t gen = 0u;
    if (host == NULL || out_generation == NULL) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    *out_generation = 0u;
    if (host->state != (uint32_t)LV_HOST_RUNNING) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_NOT_READY);
    }
    if (host->cfg.control == NULL || host->cfg.control_handle == NULL ||
        host->cfg.control->allocate_generation == NULL) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_CONTROL_UNAVAILABLE);
    }
    memset(&d, 0, sizeof(d));
    err = host->cfg.control->allocate_generation(host->cfg.control_handle, &gen,
                                                 &d);
    if (err != LV_OK) {
        if (diag != NULL) {
            *diag = d;
        }
        host->last_error = err;
        host->last_reason = d.reason;
        host->last_detail = LVMPS_HOST_DETAIL_CONTROL_GEN;
        return err;
    }
    if (gen == 0u || (host->last_allocated_gen != 0u &&
                      gen <= host->last_allocated_gen)) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_CONTROL_GEN);
    }
    host->last_allocated_gen = gen;
    if (gen > host->max_seen_gen) {
        host->max_seen_gen = gen;
    }
    *out_generation = gen;
    return LV_OK;
}

lv_err lvmps_host_start_control(lv_host *host, const lv_process_spawn *spec,
                                lv_process_record *out, lv_diag *diag)
{
    lv_control_record crec;
    int have_rec;
    lv_err err;
    if (host == NULL || spec == NULL || out == NULL) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (spec->struct_size != (uint32_t)sizeof(*spec) ||
        spec->role != (uint32_t)LV_PROCESS_ROLE_CONTROL ||
        (spec->flags & (uint32_t)(LV_PROCESS_SPAWN_FLAG_CONTROL_CANDIDATE |
                                  LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL |
                                  LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART)) !=
            (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL) {
        return host_args(host, diag);
    }
    host_refresh_control(host);
    if (host->started_any_control || host->control_running != 0 ||
        (host->have_control && host->control_generation != 0u)) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_CONTROL_RUNNING);
    }
    if (spec->control.realm != host->realm ||
        spec->control.boot_generation != host->boot_generation ||
        spec->control.generation == 0u) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_CONTROL_GEN);
    }
    if (spec->control.generation <= host->last_started_control_gen &&
        host->last_started_control_gen != 0u) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_CONTROL_GEN);
    }
    have_rec = host_get_control_record(host, &crec);
    if (have_rec && crec.published != 0u) {
        if (spec->control.generation < crec.control.generation) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_CONTROL_GEN);
        }
        if (crec.holder.pid > 0 || crec.holder.role != 0u) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_CONTROL_RUNNING);
        }
        if (spec->control.generation != crec.control.generation) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_CONTROL_GEN);
        }
    } else if (host->last_allocated_gen != 0u &&
               spec->control.generation > host->last_allocated_gen) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_CONTROL_GEN);
    }
    err = host_spawn_common(host, spec, 1, out, diag);
    if (err != LV_OK) {
        return err;
    }
    return LV_OK;
}

static lv_err host_fence_old_control(lv_host *host, lv_diag *diag)
{
    lv_process_identity holder;
    lv_control_record crec;
    int have_holder = 0;
    int have_rec;
    uint32_t i;
    uint32_t waited = 0u;
    uint64_t st = 0u;
    memset(&holder, 0, sizeof(holder));
    host_refresh_control(host);
    if (host->have_control && host->control_running != 0) {
        for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
            host_proc *p = &host->procs[i];
            if (p->used && p->rec.role == (uint32_t)LV_PROCESS_ROLE_CONTROL &&
                !p->reaped &&
                p->rec.identity.control_generation == host->control_generation) {
                holder = p->rec.identity;
                have_holder = 1;
                break;
            }
        }
    }
    if (!have_holder) {
        have_rec = host_get_control_record(host, &crec);
        if (have_rec && crec.published != 0u && crec.holder.pid > 0) {
            holder = crec.holder;
            have_holder = 1;
        }
    }
    if (!have_holder) {
        host->control_running = 0;
        host->old_control_isolated = 1;
        return LV_OK;
    }
    /* A recorded holder is only the same process if its OS start identity
     * still matches; a reused PID is not the old control. */
    if (!host_proc_start_time(holder.pid, &st) || st != holder.start_time) {
        host->control_running = 0;
        host->old_control_isolated = 1;
        return LV_OK;
    }
    if (kill((pid_t)holder.pid, SIGTERM) != 0 && errno != ESRCH) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_OLD_CONTROL_UNCONFIRMED);
    }
    for (waited = 0u; waited < 2000u; waited += 10u) {
        int status = 0;
        pid_t r = waitpid((pid_t)holder.pid, &status, WNOHANG);
        if (r == (pid_t)holder.pid) {
            host->control_running = 0;
            host->old_control_isolated = 1;
            for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
                host_proc *p = &host->procs[i];
                if (p->used && p->rec.identity.pid == holder.pid &&
                    !p->reaped) {
                    host_finalize_exit(host, p, status);
                }
            }
            return LV_OK;
        }
        if (!host_proc_start_time(holder.pid, &st) || st != holder.start_time) {
            host->control_running = 0;
            host->old_control_isolated = 1;
            return LV_OK;
        }
        host_sleep_ms(10u);
    }
    (void)kill((pid_t)holder.pid, SIGKILL);
    for (waited = 0u; waited < 2000u; waited += 10u) {
        int status = 0;
        pid_t r = waitpid((pid_t)holder.pid, &status, WNOHANG);
        if (r == (pid_t)holder.pid) {
            host->control_running = 0;
            host->old_control_isolated = 1;
            for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
                host_proc *p = &host->procs[i];
                if (p->used && p->rec.identity.pid == holder.pid &&
                    !p->reaped) {
                    host_finalize_exit(host, p, status);
                }
            }
            return LV_OK;
        }
        if (!host_proc_start_time(holder.pid, &st) || st != holder.start_time) {
            host->control_running = 0;
            host->old_control_isolated = 1;
            return LV_OK;
        }
        host_sleep_ms(10u);
    }
    return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_HOST_DETAIL_OLD_CONTROL_UNCONFIRMED);
}

lv_err lvmps_host_restart_control(lv_host *host, const lv_process_spawn *spec,
                                  lv_process_record *out, lv_diag *diag)
{
    lv_control_record crec;
    lv_process_spawn local;
    uint64_t old_gen;
    uint64_t new_gen;
    lv_diag d;
    lv_err err;
    int have_rec;
    if (host == NULL || spec == NULL || out == NULL) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (spec->struct_size != (uint32_t)sizeof(*spec) ||
        spec->role != (uint32_t)LV_PROCESS_ROLE_CONTROL ||
        (spec->flags & (uint32_t)(LV_PROCESS_SPAWN_FLAG_CONTROL_CANDIDATE |
                                  LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL |
                                  LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART)) !=
            (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART) {
        return host_args(host, diag);
    }
    if (spec->control.realm != host->realm ||
        spec->control.boot_generation != host->boot_generation) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_CONTROL_GEN);
    }
    host_refresh_control(host);
    if (host->state == (uint32_t)LV_HOST_STOPPING ||
        host->state == (uint32_t)LV_HOST_STOPPED) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_STOPPING);
    }
    if (spec->control.generation != 0u) {
        lv_control_record pre;
        uint64_t pre_old = 0u;
        if (host_get_control_record(host, &pre) && pre.published != 0u) {
            pre_old = pre.control.generation;
        }
        if (spec->control.generation <= pre_old ||
            spec->control.generation <= host->last_started_control_gen ||
            spec->control.generation < host->max_seen_gen) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_CONTROL_GEN);
        }
    }
    err = host_fence_old_control(host, diag);
    if (err != LV_OK) {
        return err;
    }
    have_rec = host_get_control_record(host, &crec);
    old_gen = 0u;
    if (have_rec && crec.published != 0u) {
        old_gen = crec.control.generation;
    }
    if (old_gen == 0u && host->last_started_control_gen != 0u) {
        old_gen = host->last_started_control_gen;
    }
    new_gen = spec->control.generation;
    if (new_gen == 0u) {
        uint64_t alloc_gen = 0u;
        if (host->cfg.control == NULL || host->cfg.control_handle == NULL ||
            host->cfg.control->allocate_generation == NULL) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_CONTROL_UNAVAILABLE);
        }
        memset(&d, 0, sizeof(d));
        err = host->cfg.control->allocate_generation(host->cfg.control_handle,
                                                      &alloc_gen, &d);
        if (err != LV_OK) {
            if (diag != NULL) {
                *diag = d;
            }
            host->last_error = err;
            host->last_reason = d.reason;
            host->last_detail = LVMPS_HOST_DETAIL_CONTROL_GEN;
            return err;
        }
        new_gen = alloc_gen;
        if (new_gen <= host->last_allocated_gen &&
            host->last_allocated_gen != 0u) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_CONTROL_GEN);
        }
        host->last_allocated_gen = new_gen;
    }
    if (new_gen == 0u || new_gen <= old_gen ||
        new_gen <= host->last_started_control_gen ||
        new_gen < host->max_seen_gen) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_CONTROL_GEN);
    }
    local = *spec;
    local.control.generation = new_gen;
    local.flags = (local.flags & ~(uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART) |
                  (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART;
    err = host_spawn_common(host, &local, 1, out, diag);
    if (err != LV_OK) {
        return err;
    }
    host->control_restarts += 1u;
    host->old_control_isolated = 1;
    if (new_gen > host->max_seen_gen) {
        host->max_seen_gen = new_gen;
    }
    return LV_OK;
}

lv_err lvmps_host_spawn(lv_host *host, const lv_process_spawn *spec,
                        lv_process_record *out, lv_diag *diag)
{
    if (host == NULL || spec == NULL || out == NULL) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (spec->struct_size != (uint32_t)sizeof(*spec)) {
        return host_args(host, diag);
    }
    if (spec->role == (uint32_t)LV_PROCESS_ROLE_CONTROL) {
        if (spec->flags != (uint32_t)LV_PROCESS_SPAWN_FLAG_CONTROL_CANDIDATE) {
            return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_HOST_DETAIL_PROCESS_ROLE);
        }
    } else if (spec->role == (uint32_t)LV_PROCESS_ROLE_WORKER ||
               spec->role == (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER) {
        if (spec->flags != 0u) {
            return host_args(host, diag);
        }
    } else {
        return host_fail_at(host, diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                            LVMPS_HOST_DETAIL_PROCESS_ROLE);
    }
    return host_spawn_common(host, spec, 0, out, diag);
}

lv_err lvmps_host_wait(lv_host *host, const lv_process_identity *process,
                       uint32_t timeout_ms, lv_process_exit *out, lv_diag *diag)
{
    host_proc *p;
    int reuse = 0;
    uint32_t waited = 0u;
    if (host == NULL || process == NULL || out == NULL) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (process->struct_size != (uint32_t)sizeof(*process)) {
        return host_args(host, diag);
    }
    p = host_find_by_identity(host, process, &reuse);
    if (p == NULL) {
        return host_fail_at(host, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            reuse != 0 ? LVMPS_HOST_DETAIL_PID_REUSE
                                       : LVMPS_HOST_DETAIL_PROCESS_UNKNOWN);
    }
    for (;;) {
        if (host_try_reap(host, p) != 0) {
            break;
        }
        if (timeout_ms != 0u && waited >= timeout_ms) {
            return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_HOST_DETAIL_WAIT_TIMEOUT);
        }
        host_sleep_ms(5u);
        waited += 5u;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = p->rec.state;
    out->identity = p->rec.identity;
    out->exit_code = p->rec.exit_code;
    out->exit_signal = p->rec.exit_signal;
    out->last_error = p->rec.last_error;
    out->reason = p->rec.reason;
    out->detail = p->rec.detail;
    out->exited_at = p->rec.exited_at;
    out->evidence = p->rec.evidence;
    return LV_OK;
}

lv_err lvmps_host_terminate(lv_host *host, const lv_process_identity *process,
                            uint32_t signal, uint32_t timeout_ms, lv_diag *diag)
{
    host_proc *p;
    int reuse = 0;
    uint32_t waited = 0u;
    uint64_t st = 0u;
    int sig = (int)signal;
    if (host == NULL || process == NULL || signal == 0u || signal > 64u) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (process->struct_size != (uint32_t)sizeof(*process)) {
        return host_args(host, diag);
    }
    p = host_find_by_identity(host, process, &reuse);
    if (p == NULL) {
        return host_fail_at(host, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            reuse != 0 ? LVMPS_HOST_DETAIL_PID_REUSE
                                       : LVMPS_HOST_DETAIL_PROCESS_UNKNOWN);
    }
    if (p->reaped) {
        return LV_OK;
    }
    if (host_try_reap(host, p) != 0) {
        return LV_OK;
    }
    if (!host_proc_start_time(p->rec.identity.pid, &st) ||
        st != p->rec.identity.start_time) {
        return host_fail_at(host, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            LVMPS_HOST_DETAIL_PID_REUSE);
    }
    if (kill((pid_t)p->rec.identity.pid, sig) != 0) {
        if (errno == ESRCH) {
            (void)host_try_reap(host, p);
            return LV_OK;
        }
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_TERMINATE);
    }
    if (timeout_ms == 0u) {
        return LV_OK;
    }
    for (;;) {
        if (host_try_reap(host, p) != 0) {
            return LV_OK;
        }
        if (waited >= timeout_ms) {
            break;
        }
        host_sleep_ms(5u);
        waited += 5u;
    }
    return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                        LVMPS_HOST_DETAIL_STOP_TIMEOUT);
}

lv_err lvmps_host_get_process(lv_host *host, const lv_process_identity *process,
                              lv_process_record *out, lv_diag *diag)
{
    host_proc *p;
    int reuse = 0;
    if (host == NULL || process == NULL || out == NULL) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (process->struct_size != (uint32_t)sizeof(*process)) {
        return host_args(host, diag);
    }
    p = host_find_by_identity(host, process, &reuse);
    if (p == NULL) {
        return host_fail_at(host, diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                            reuse != 0 ? LVMPS_HOST_DETAIL_PID_REUSE
                                       : LVMPS_HOST_DETAIL_PROCESS_UNKNOWN);
    }
    (void)host_try_reap(host, p);
    *out = p->rec;
    return LV_OK;
}

lv_err lvmps_host_list_processes(lv_host *host, lv_process_record *out,
                                 uint32_t cap, uint32_t *out_count,
                                 lv_diag *diag)
{
    uint32_t i;
    uint32_t total = 0u;
    uint32_t n = 0u;
    if (host == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
        host_proc *p = &host->procs[i];
        if (!p->used) {
            continue;
        }
        if (p->rec.role == (uint32_t)LV_PROCESS_ROLE_CONTROL) {
            (void)host_try_reap(host, p);
        }
        total += 1u;
        if (n < cap) {
            out[n] = p->rec;
            out[n].struct_size = (uint32_t)sizeof(out[n]);
            n += 1u;
        }
    }
    *out_count = total;
    if (total > cap) {
        return host_fail_at(host, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                            LVMPS_HOST_DETAIL_CAPACITY);
    }
    return LV_OK;
}

lv_err lvmps_host_status(lv_host *host, lv_host_status *out, lv_diag *diag)
{
    lv_control_record crec;
    uint32_t i;
    uint32_t running = 0u;
    if (host == NULL || out == NULL) {
        return host_fail_at(host, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (out->struct_size != 0u && out->struct_size != (uint32_t)sizeof(*out)) {
        return host_args(host, diag);
    }
    host_refresh_control(host);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = host->state;
    out->realm = host->realm;
    out->boot_generation = host->boot_generation;
    memset(&crec, 0, sizeof(crec));
    (void)host_get_control_record(host, &crec);
    out->control = crec;
    out->control_running = (uint32_t)host->control_running;
    out->control_restarts = host->control_restarts;
    out->old_control_isolated = (uint32_t)host->old_control_isolated;
    for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
        host_proc *p = &host->procs[i];
        if (!p->used) {
            continue;
        }
        if (p->rec.role == (uint32_t)LV_PROCESS_ROLE_CONTROL &&
            p->rec.identity.control_generation == host->control_generation &&
            host->have_control) {
            out->control_process = p->rec.identity;
        }
        if (!p->reaped && (p->rec.state == (uint32_t)LV_PROCESS_RUNNING ||
                           p->rec.state == (uint32_t)LV_PROCESS_STARTING ||
                           p->rec.state == (uint32_t)LV_PROCESS_STOPPING)) {
            running += 1u;
        }
    }
    out->processes = host->proc_count;
    out->running_children = running;
    out->last_error = host->last_error;
    out->reason = host->last_reason;
    out->detail = host->last_detail;
    out->started_at = host->started_at;
    out->updated_at = host->updated_at;
    return LV_OK;
}

lv_err lvmps_host_stop(lv_host *host, uint32_t timeout_ms, lv_diag *diag)
{
    uint32_t i;
    uint32_t waited = 0u;
    int remaining = 0;
    if (host == NULL) {
        return host_fail_at(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (host->state == (uint32_t)LV_HOST_STOPPED) {
        return LV_OK;
    }
    host->state = (uint32_t)LV_HOST_STOPPING;
    host_refresh_control(host);
    for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
        host_proc *p = &host->procs[i];
        if (p->used && !p->reaped && host_try_reap(host, p) == 0) {
            if (kill((pid_t)p->rec.identity.pid, SIGTERM) != 0 && errno != ESRCH) {
                /* ESRCH: gone; other errors are retried by the kill sweep */
            }
        }
    }
    for (;;) {
        remaining = 0;
        for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
            host_proc *p = &host->procs[i];
            if (p->used && !p->reaped && host_try_reap(host, p) == 0) {
                remaining += 1;
            }
        }
        if (remaining == 0 || waited >= timeout_ms) {
            break;
        }
        host_sleep_ms(5u);
        waited += 5u;
    }
    if (remaining != 0) {
        for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
            host_proc *p = &host->procs[i];
            if (p->used && !p->reaped) {
                (void)kill((pid_t)p->rec.identity.pid, SIGKILL);
            }
        }
        for (waited = 0u; waited < 1000u; waited += 5u) {
            remaining = 0;
            for (i = 0u; i < LVMPS_HOST_MAX_CHILDREN; ++i) {
                host_proc *p = &host->procs[i];
                if (p->used && !p->reaped && host_try_reap(host, p) == 0) {
                    remaining += 1;
                }
            }
            if (remaining == 0) {
                break;
            }
            host_sleep_ms(5u);
        }
    }
    if (remaining != 0) {
        return host_fail_at(host, diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                            LVMPS_HOST_DETAIL_STOP_TIMEOUT);
    }
    host->control_running = 0;
    host->state = (uint32_t)LV_HOST_STOPPED;
    return LV_OK;
}

lv_err lvmps_host_admit(const lv_host *host,
                        const lv_deployment_record *deployment,
                        const lv_isolation_applied *actual,
                        lv_deployment_decision *out, lv_diag *diag)
{
    if (host == NULL || deployment == NULL || out == NULL) {
        return host_fail_at(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_HOST_DETAIL_ARGS);
    }
    if (out->struct_size == 0u) {
        out->struct_size = (uint32_t)sizeof(*out);
    }
    return lvmps_deployment_check(deployment, host->cfg.operator_anchor, actual,
                                  out, diag);
}
