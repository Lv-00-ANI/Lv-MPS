#define _GNU_SOURCE 1
#include "m8v_fixture.h"
#include "m8v_model.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void m8v_rm_tree(const char *path)
{
    DIR *d;
    struct dirent *en;
    char child[1024];
    struct stat st;
    if (path == NULL || path[0] == '\0') return;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) { (void)unlink(path); return; }
    d = opendir(path);
    if (d != NULL) {
        while ((en = readdir(d)) != NULL) {
            if (strcmp(en->d_name, ".") == 0 || strcmp(en->d_name, "..") == 0) continue;
            (void)snprintf(child, sizeof(child), "%s/%s", path, en->d_name);
            m8v_rm_tree(child);
        }
        (void)closedir(d);
    }
    (void)rmdir(path);
}

lv_err m8v_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}

void m8v_anchor_init(lv_trust_anchor *a)
{
    memset(a, 0, sizeof(*a));
    a->struct_size = (uint32_t)sizeof(*a);
    a->kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    a->flags = (uint32_t)LV_TRUST_ANCHOR_FLAG_DEV_LOCAL;
    a->anchor_id = "anchor.m8v";
    a->operator_id = "operator.m8v";
    a->policy_ref = "policy:dev-local";
    a->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    a->evidence.version = 1u;
    a->evidence.digest = UINT64_C(0x55);
}

void m8v_make_dep(lv_deployment_record *d, const char *deployment_id,
                  const char *image_commit, const lv_artifact *art,
                  uint32_t trust_class, uint32_t iso, uint32_t mode_axis,
                  const lv_os_permission_profile *osp,
                  const lv_resource_entry_decl *rent, uint32_t rent_n,
                  uint32_t flags)
{
    memset(d, 0, sizeof(*d));
    d->struct_size = (uint32_t)sizeof(*d);
    d->flags = (flags != 0u) ? flags : (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    d->deployment_id = deployment_id;
    d->operator_id = "operator.m8v";
    d->trust_anchor_ref = "anchor.m8v";
    d->mode_axis = mode_axis;
    d->trust_class = trust_class;
    d->isolation_form = iso;
    d->language = (uint32_t)LV_COMPONENT_LANG_C;
    d->signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    d->failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    d->image_commit = image_commit;
    d->artifacts = art;
    d->artifact_count = 1u;
    d->failure_conditions = "refuse on any unmet trust/isolation requirement";
    d->verification_responsibility = "operator/deployment policy owner";
    d->os_permissions = osp;
    d->resource_entries = rent;
    d->resource_entry_count = rent_n;
    d->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    d->evidence.version = 1u;
    d->evidence.digest = UINT64_C(0x66);
    d->evidence.data = (const uint8_t *)"m8v deployment evidence";
    d->evidence.len = 23u;
}

lv_err m8v_env_init(m8v_env *e, const char *tag)
{
    char tmpl[160];
    lv_store_open_config sc;
    lv_control_config cfg;
    lv_diag d;
    lv_err err;
    lv_artifact ha;
    const char *safe = (tag != NULL && tag[0] != '\0') ? tag : "env";
    memset(e, 0, sizeof(*e));
    (void)snprintf(tmpl, sizeof(tmpl), "/var/tmp/m8v-%s-XXXXXX", safe);
    if (mkdtemp(tmpl) == NULL) return LV_E_NOT_READY;
    (void)snprintf(e->root, sizeof(e->root), "%s", tmpl);
    (void)snprintf(e->sock_path, sizeof(e->sock_path), "%s/xproc.sock", e->root);
    e->sops = lvmps_store_ops_v1();
    e->realm = 0x88u;
    e->boot = lvmps_boot_generation();
    e->cops = lvmps_control_ops_v1();
    if (e->sops == NULL || e->cops == NULL || e->cops->open == NULL) return LV_E_NOT_READY;
    memset(&sc, 0, sizeof(sc));
    sc.struct_size = (uint32_t)sizeof(sc);
    sc.root_path = e->root;
    sc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&d, 0, sizeof(d));
    err = e->sops->open(&sc, &e->store, &d);
    if (err != LV_OK) return err;
    e->arena_bytes = 1u * 1024u * 1024u;
    e->arena_mem = aligned_alloc(64u, e->arena_bytes);
    if (e->arena_mem == NULL) return LV_E_NOT_READY;
    if (lvmps_arena_create(e->arena_mem, e->arena_bytes, &e->arena) != LV_OK) return LV_E_NOT_READY;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e->arena;
    cfg.realm = e->realm;
    cfg.boot_generation = e->boot;
    cfg.store = e->sops;
    cfg.store_handle = e->store;
    cfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    cfg.max_instances = 32u;
    cfg.max_txns = 8u;
    cfg.clock = m8v_clock;
    cfg.clock_ctx = NULL;
    memset(&d, 0, sizeof(d));
    err = e->cops->open(NULL, &cfg, &e->ctl, &d);
    if (err != LV_OK) return err;
    m8v_anchor_init(&e->anchor);
    memset(&ha, 0, sizeof(ha));
    ha.name = "sleep";
    (void)m8v_sha256_file("/bin/sleep", &ha.digest);
    e->host_art = ha;
    m8v_make_dep(&e->host_dep, "dep.m8v.host", "img-m8v-1", &e->host_art,
                 (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST, (uint32_t)LV_ISOLATION_SAME_PROCESS,
                 (uint32_t)LV_MODE_RESTRICTED, NULL, NULL, 0u, 0u);
    return LV_OK;
}

void m8v_env_fini(m8v_env *e)
{
    if (e == NULL) return;
    if (e->ctl != NULL && e->cops != NULL && e->cops->close != NULL) {
        (void)e->cops->close(e->ctl, NULL);
        e->ctl = NULL;
    }
    if (e->store != NULL && e->sops != NULL) { (void)e->sops->close(e->store, NULL); e->store = NULL; }
    if (e->root[0] != '\0') m8v_rm_tree(e->root);
    free(e->arena_mem);
    memset(e, 0, sizeof(*e));
}

lv_err m8v_host_create(m8v_env *e, lv_host **out, uint32_t max_children)
{
    lv_host_config hc;
    lv_diag d;
    memset(&hc, 0, sizeof(hc));
    hc.struct_size = (uint32_t)sizeof(hc);
    hc.arena = e->arena;
    hc.realm = e->realm;
    hc.boot_generation = e->boot;
    hc.runtime_dir = e->root;
    hc.store = e->sops;
    hc.store_handle = e->store;
    hc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    hc.operator_anchor = &e->anchor;
    hc.deployment = &e->host_dep;
    hc.control = e->cops;
    hc.control_handle = e->ctl;
    hc.max_children = max_children;
    hc.max_restarts = 4u;
    hc.clock = m8v_clock;
    hc.clock_ctx = NULL;
    memset(&d, 0, sizeof(d));
    return lvmps_host_create(&hc, out, &d);
}

void m8v_spawn_worker(lv_process_spawn *sp, const lv_deployment_record *dep,
                      const char *path, const lv_digest *dig, lv_digest *out_dig,
                      const char *const *argv, uint32_t argc,
                      const char *const *envp, uint32_t envc,
                      int fd_out)
{
    memset(sp, 0, sizeof(*sp));
    sp->struct_size = (uint32_t)sizeof(*sp);
    sp->role = (uint32_t)LV_PROCESS_ROLE_ISOLATED_WORKER;
    sp->image_commit = dep->image_commit;
    sp->artifact_name = "m8v_child";
    sp->artifact_path = path;
    if (dig != NULL) { sp->artifact_digest = *dig; sp->has_artifact_digest = 1u; }
    if (out_dig != NULL) *out_dig = *dig;
    sp->argv = argv;
    sp->argc = argc;
    sp->envp = envp;
    sp->envc = envc;
    sp->cwd = "/tmp";
    sp->control_fd = -1;
    sp->stdio_fds[0] = -1;
    sp->stdio_fds[1] = fd_out;
    sp->stdio_fds[2] = -1;
    sp->deployment = dep;
    sp->max_restarts = 0u;
}

/* ---------------------------------------------------------- /proc readers */

int m8v_proc_read_file(const char *path, char *out, size_t cap)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n;
    size_t used = 0u;
    if (fd < 0) return -1;
    while (used + 1u < cap) {
        n = read(fd, out + used, cap - 1u - used);
        if (n <= 0) break;
        used += (size_t)n;
    }
    (void)close(fd);
    out[used] = '\0';
    return used > 0u ? 0 : -1;
}

int m8v_proc_status_field(int64_t pid, const char *field, char *out, size_t cap)
{
    char path[64];
    char buf[8192];
    size_t flen = strlen(field);
    char *line, *save;
    (void)snprintf(path, sizeof(path), "/proc/%lld/status", (long long)pid);
    if (m8v_proc_read_file(path, buf, sizeof(buf)) != 0) return -1;
    for (line = strtok_r(buf, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save)) {
        if (strncmp(line, field, flen) == 0 && line[flen] == ':') {
            char *v = line + flen + 1;
            while (*v == ' ' || *v == '\t') ++v;
            (void)snprintf(out, cap, "%s", v);
            return 0;
        }
    }
    return -1;
}

int m8v_proc_ns_inode(int64_t pid, const char *ns, uint64_t *out)
{
    char path[96];
    struct stat st;
    (void)snprintf(path, sizeof(path), "/proc/%lld/ns/%s", (long long)pid, ns);
    if (stat(path, &st) != 0) return -1;
    *out = (uint64_t)st.st_ino;
    return 0;
}

int m8v_proc_limit(int64_t pid, const char *name, unsigned long long *soft,
                   unsigned long long *hard)
{
    char path[64];
    char buf[8192];
    char *line, *save;
    (void)snprintf(path, sizeof(path), "/proc/%lld/limits", (long long)pid);
    if (m8v_proc_read_file(path, buf, sizeof(buf)) != 0) return -1;
    for (line = strtok_r(buf, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save)) {
        size_t n = strlen(name);
        if (strncmp(line, name, n) == 0) {
            char *p = line + n;
            unsigned long long a, b;
            while (*p == ' ' || *p == '\t') ++p;
            if (sscanf(p, "%llu %llu", &a, &b) == 2) {
                if (soft != NULL) *soft = a;
                if (hard != NULL) *hard = b;
                return 0;
            }
        }
    }
    return -1;
}

int m8v_proc_cgroup(int64_t pid, char *out, size_t cap)
{
    char path[64];
    (void)snprintf(path, sizeof(path), "/proc/%lld/cgroup", (long long)pid);
    return m8v_proc_read_file(path, out, cap);
}

int m8v_pid_alive(int64_t pid)
{
    char path[64];
    struct stat st;
    if (pid <= 0) return 0;
    if (kill((pid_t)pid, 0) != 0 && errno == ESRCH) return 0;
    (void)snprintf(path, sizeof(path), "/proc/%lld", (long long)pid);
    return stat(path, &st) == 0 ? 1 : 0;
}

int m8v_parse_u64_hex(const char *s, uint64_t *out)
{
    char *end = NULL;
    unsigned long long v;
    while (*s == ' ' || *s == '\t') ++s;
    errno = 0;
    v = strtoull(s, &end, 16);
    if (end == s || errno != 0) return -1;
    *out = (uint64_t)v;
    return 0;
}

int m8v_self_dir(char *out, size_t cap)
{
    char buf[1024];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    char *slash;
    if (n <= 0) return -1;
    buf[n] = '\0';
    slash = strrchr(buf, '/');
    if (slash == NULL) return -1;
    *slash = '\0';
    (void)snprintf(out, cap, "%s", buf);
    return 0;
}
