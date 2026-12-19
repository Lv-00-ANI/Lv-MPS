/* M8 independent public-ABI-only fixture: real store/control/host setup,
 * trust/anchor/deployment builders and independent /proc readers. */
#ifndef M8V_FIXTURE_H
#define M8V_FIXTURE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/host.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/trust.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

const lv_store_ops *lvmps_store_ops_v1(void);
const lv_control_ops *lvmps_control_ops_v1(void);

typedef struct m8v_env {
    char root[256];
    char sock_path[300];
    const lv_store_ops *sops;
    lv_store *store;
    void *arena_mem;
    size_t arena_bytes;
    lv_arena *arena;
    const lv_control_ops *cops;
    lv_control *ctl;
    uint64_t realm;
    uint64_t boot;
    lv_trust_anchor anchor;
    lv_artifact host_art;
    lv_deployment_record host_dep;
    lv_diag host_diag;
} m8v_env;

void m8v_rm_tree(const char *path);
lv_err m8v_clock(void *ctx, lv_mono_time *out);
void m8v_anchor_init(lv_trust_anchor *a);
lv_err m8v_env_init(m8v_env *e, const char *tag);
void m8v_env_fini(m8v_env *e);

/* Deployment builder: all scalar/pointer fields borrowed from caller. */
void m8v_make_dep(lv_deployment_record *d, const char *deployment_id,
                  const char *image_commit, const lv_artifact *art,
                  uint32_t trust_class, uint32_t iso, uint32_t mode_axis,
                  const lv_os_permission_profile *osp,
                  const lv_resource_entry_decl *rent, uint32_t rent_n,
                  uint32_t flags);

/* /proc independent readers (parent-side; they never ask the child). */
int m8v_proc_status_field(int64_t pid, const char *field, char *out, size_t cap);
int m8v_proc_ns_inode(int64_t pid, const char *ns, uint64_t *out);
int m8v_proc_limit(int64_t pid, const char *name, unsigned long long *soft,
                   unsigned long long *hard);
int m8v_proc_cgroup(int64_t pid, char *out, size_t cap);
int m8v_proc_read_file(const char *path, char *out, size_t cap);
int m8v_pid_alive(int64_t pid);
int m8v_parse_u64_hex(const char *s, uint64_t *out);
int m8v_self_dir(char *out, size_t cap);
lv_err m8v_host_create(m8v_env *e, lv_host **out, uint32_t max_children);
void m8v_spawn_worker(lv_process_spawn *sp, const lv_deployment_record *dep,
                      const char *path, const lv_digest *dig, lv_digest *out_dig,
                      const char *const *argv, uint32_t argc,
                      const char *const *envp, uint32_t envc,
                      int fd_out);
#endif /* M8V_FIXTURE_H */
