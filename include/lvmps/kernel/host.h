/* lv-MPS v1.11 public contract: Stage-0 host, process supervision and
 * process/worker/isolation spawning (lvmpsd / host).
 *
 * Layer: host/Stage-0 supply (direct C API; consumed by lvmpsd, tests and
 * deployment tooling). Maturity: M6c contract (pending lead freeze). Not part
 * of the user plugin ABI.
 *
 * D13 v1.11 9.5/10.6/11.2-11.3/18 and P-013 D6; MPS-12/29/48/49/51.
 *
 * The Stage-0 host is the supervisor/boot host. It owns the fixed point, image
 * selection/boot (boot.h), kernel update orchestration (update.h), the
 * control-process lifecycle and control-generation uniqueness, and process
 * spawning with OS isolation. It does NOT interpret business goals, does not
 * put policy into the fixed point, does not execute business calls, and does
 * not publish a control generation itself (kplug.control does; host allocates
 * the unique generation through it). The supervisor is independent of the
 * supervised control process (separate process/OS principal): a control
 * process cannot supervise itself.
 *
 * Process roles (process.h): Stage-0 supervisor, control/meta process, worker
 * process and isolated worker process. Same-process multi-instance is limited
 * to host-trusted plugins; untrusted native/Python code must run in an
 * independent or isolated process with minimal OS permissions and an actually
 * enforced resource entry. The host validates the deployment declaration
 * against the operator trust anchor (trust.h), applies the declared OS
 * permissions/resource entries at spawn, records what was ACTUALLY enforced,
 * and refuses loading when the requirements are not met. A spawn that fails
 * admission (or whose actual isolation is weaker than required) is terminated
 * and never reported RUNNING; there is no silent downgrade to same-process or
 * weaker isolation. Observation/audit alone never counts as enforcement.
 *
 * Supervision:
 *   - unique control generation: allocated durably through kplug.control
 *     (allocate_generation), monotonic, never reused; host passes the assigned
 *     generation to the control process. Two control processes with valid
 *     commands are never allowed.
 *   - start_control: first control process for the realm (no prior active
 *     control generation, or the previous one is fenced by a Stage-0 restart).
 *   - restart_control: the control process failed/hung. The host first fences/
 *     terminates the old control process and confirms it can no longer issue
 *     commands; if that cannot be confirmed, no new control is spawned (avoid
 *     two valid control generations). Then it allocates a new generation and
 *     spawns the new control process, which performs the rebuild in
 *     process.h (old control isolated; survivors verified; only lost cells
 *     re-authorized; pending reconciled). The supervisor never resumes old
 *     temporary authorizations and never restarts a surviving task.
 *   - planned handover: the host may spawn a candidate control process
 *     (CONTROL_CANDIDATE) while the old control is alive; kplug.control
 *     performs prepare/inner_stable/transfer/switch/release or abort.
 *   - workers: a worker failure is reported and handled by isolation/recovery/
 *     resource owners; the host does not blindly respawn a failed worker with
 *     its former rights.
 *   - Stage-0 itself: a Stage-0 crash is a kernel-level failure; the OS/
 *     deployment restarts Stage-0 and it re-bootstraps from the fixed point +
 *     trusted initial root. Old control generations are not valid; temporary
 *     authorizations are not resurrected; unresolved effects stay with
 *     recovery/outbox.
 *
 * Spawning rules:
 *   - no shell; explicit argv/envp/cwd; no implicit environment inheritance;
 *     executable/artifact comes from the pinned ProgramImage and is verified
 *     against the deployment artifact digest before exec;
 *   - role CONTROL requires a unique control generation and a control endpoint
 *     fd; role WORKER/ISOLATED_WORKER requires the deployment record;
 *     ISOLATED_WORKER or untrusted deployments require independent/isolated
 *     form + minimal OS permissions + enforced resource entries;
 *   - the host applies OS controls (uid/gid/capabilities/no_new_privs/seccomp/
 *     namespaces/cgroup/rlimits as available) and builds lv_isolation_applied
 *     from what the OS actually enforced; lvmps_deployment_check must ADMIT or
 *     the child is terminated and no RUNNING record is returned;
 *   - explicitly requested isolation that cannot be achieved is refused with
 *     the concrete unsatisfied requirement; requirements conflict is reported,
 *     never silently resolved to lower isolation.
 *
 * Integration: boot.h (Stage-0 image/boot), update.h (kernel update path;
 * host does not change kernel bindings), process.h (control generation,
 * handover/rebuild, transport, remote faces), trust.h (deployment record and
 * admission), recovery.h (pending/unknown after process loss), lifecycle/
 * handover (instances are owned by kplug.lifecycle/slots, not by the host).
 *
 * Error mapping (closed lv_err/lv_reason set; stable detail tokens):
 *   bad args / struct_size / flags / reserved / bounds        -> LV_E_INTERNAL
 *                                                               (host.args)
 *   capacity/process-table limit                             -> LV_E_ARENA_FULL or
 *                                                               LV_E_POOL_FULL
 *                                                               (host.capacity)
 *   deployment / anchor / admission refused or isolation
 *     insufficient/unavailable/not actually enforced         -> LV_E_OUT_OF_SCOPE/
 *                                                               MODE_VIOLATION or
 *                                                               MISSING_COVERAGE
 *                                                               (host.deployment_refused,
 *                                                                host.operator_anchor,
 *                                                                host.isolation_required,
 *                                                                host.isolation_insufficient,
 *                                                                host.isolation_not_applied,
 *                                                                deploy.* from trust.h)
 *   artifact missing/digest mismatch/unverified              -> LV_E_STALE_HANDLE or
 *                                                               LV_E_TYPE_MISMATCH
 *                                                               (host.artifact)
 *   control generation unavailable/not unique/already
 *     running/not running/old not isolated                   -> LV_E_NOT_READY or
 *                                                               LV_E_OUT_OF_SCOPE
 *                                                               (host.control_unavailable,
 *                                                                host.control_gen,
 *                                                                host.control_running,
 *                                                                host.control_not_running,
 *                                                                host.old_control_unconfirmed,
 *                                                                control.* from process.h)
 *   process spawn/exec failure                               -> LV_E_NOT_READY
 *                                                               (host.spawn_failed)
 *   unknown/wrong-role/PID-reused process                    -> LV_E_STALE_HANDLE
 *                                                               (host.process_unknown,
 *                                                                host.pid_reuse,
 *                                                                host.process_role)
 *   wait/terminate timeout or signal failure                 -> LV_E_NOT_READY or
 *                                                               LV_E_LEASE_EXPIRED
 *                                                               (host.wait_timeout,
 *                                                                host.stop_timeout,
 *                                                                host.terminate)
 *   stop/host state not ready                                -> LV_E_NOT_READY
 *                                                               (host.not_ready,
 *                                                                host.stopping)
 *   isolation OS mechanism required but unavailable          -> LV_E_OUT_OF_SCOPE/
 *                                                               MISSING_COVERAGE
 *                                                               (host.isolation_unavailable)
 */
#ifndef LVMPS_KERNEL_HOST_H
#define LVMPS_KERNEL_HOST_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/trust.h>
#include <lvmps/kernel/update.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_HOST_API_VERSION 1u
#define LVMPS_HOST_MAX_CHILDREN 128u
#define LVMPS_HOST_MAX_RESTARTS 8u
#define LVMPS_HOST_MAX_ARGS 64u
#define LVMPS_HOST_MAX_ENV 64u
#define LVMPS_HOST_TOKEN_MAX 64u

/* Stable diag.detail tokens. */
#define LVMPS_HOST_DETAIL_ARGS "host.args"
#define LVMPS_HOST_DETAIL_CAPACITY "host.capacity"
#define LVMPS_HOST_DETAIL_NOT_READY "host.not_ready"
#define LVMPS_HOST_DETAIL_STOPPING "host.stopping"
#define LVMPS_HOST_DETAIL_DEPLOYMENT_REFUSED "host.deployment_refused"
#define LVMPS_HOST_DETAIL_OPERATOR_ANCHOR "host.operator_anchor"
#define LVMPS_HOST_DETAIL_ARTIFACT "host.artifact"
#define LVMPS_HOST_DETAIL_ISOLATION_REQUIRED "host.isolation_required"
#define LVMPS_HOST_DETAIL_ISOLATION_INSUFFICIENT "host.isolation_insufficient"
#define LVMPS_HOST_DETAIL_ISOLATION_NOT_APPLIED "host.isolation_not_applied"
#define LVMPS_HOST_DETAIL_ISOLATION_UNAVAILABLE "host.isolation_unavailable"
#define LVMPS_HOST_DETAIL_CONTROL_UNAVAILABLE "host.control_unavailable"
#define LVMPS_HOST_DETAIL_CONTROL_GEN "host.control_gen"
#define LVMPS_HOST_DETAIL_CONTROL_RUNNING "host.control_running"
#define LVMPS_HOST_DETAIL_CONTROL_NOT_RUNNING "host.control_not_running"
#define LVMPS_HOST_DETAIL_OLD_CONTROL_UNCONFIRMED "host.old_control_unconfirmed"
#define LVMPS_HOST_DETAIL_SPAWN_FAILED "host.spawn_failed"
#define LVMPS_HOST_DETAIL_PROCESS_UNKNOWN "host.process_unknown"
#define LVMPS_HOST_DETAIL_PID_REUSE "host.pid_reuse"
#define LVMPS_HOST_DETAIL_PROCESS_ROLE "host.process_role"
#define LVMPS_HOST_DETAIL_WAIT_TIMEOUT "host.wait_timeout"
#define LVMPS_HOST_DETAIL_STOP_TIMEOUT "host.stop_timeout"
#define LVMPS_HOST_DETAIL_TERMINATE "host.terminate"

typedef struct lv_host lv_host;

typedef enum lv_host_state {
    LV_HOST_INIT = 0,
    LV_HOST_BOOTSTRAPPING = 1,
    LV_HOST_RUNNING = 2,
    LV_HOST_RESTARTING = 3,
    LV_HOST_STOPPING = 4,
    LV_HOST_STOPPED = 5,
    LV_HOST_FAILED = 6
} lv_host_state;

typedef enum lv_process_state {
    LV_PROCESS_STARTING = 1,
    LV_PROCESS_RUNNING = 2,
    LV_PROCESS_STOPPING = 3,
    LV_PROCESS_EXITED = 4,    /* process exited (code/signal recorded) */
    LV_PROCESS_FAILED = 5,    /* process failed/crashed; cleanup/recovery needed */
    LV_PROCESS_REFUSED = 6    /* never started/admitted (deployment/isolation/artifact refusal) */
} lv_process_state;

/* Host configuration. operator_anchor is supplied by the operator/deployment
 * and is required; deployment declares the Stage-0 supervisor's own
 * deployment (it must be a host-trusted component). store persists the
 * control-generation counter/records; control ops provide the unique
 * generation allocator (kplug.control); update is the kernel update service
 * (optional for pure supervision). */
typedef struct lv_host_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;             /* required */
    uint64_t realm;              /* non-zero */
    uint64_t boot_generation;    /* non-zero */
    const char *runtime_dir;     /* required; Unix socket/control endpoint directory */
    const lv_store_ops *store;   /* required: control generation/records persistence */
    lv_store *store_handle;      /* required */
    uint32_t required_durability;/* >= AT2 for control-generation/registration records */
    const lv_trust_anchor *operator_anchor; /* required; explicit operator anchor */
    const lv_deployment_record *deployment; /* required; Stage-0's own deployment */
    const lv_control_ops *control; /* required for control generation allocation/fencing */
    lv_control *control_handle;    /* required with control */
    const lv_update_ops *update;   /* optional; kernel update path */
    lv_update *update_handle;      /* required with update */
    uint32_t max_children;         /* 1..LVMPS_HOST_MAX_CHILDREN */
    uint32_t max_restarts;         /* 0..LVMPS_HOST_MAX_RESTARTS; bounded */
    lv_err (*clock)(void *ctx, lv_mono_time *out); /* required */
    void *clock_ctx;
    uint64_t reserved;
} lv_host_config;

enum {
    LV_PROCESS_SPAWN_FLAG_NONE = 0,
    LV_PROCESS_SPAWN_FLAG_CONTROL_CANDIDATE = 1u << 0, /* planned-handover candidate; old control alive */
    LV_PROCESS_SPAWN_FLAG_CONTROL_INITIAL = 1u << 1,   /* first control process */
    LV_PROCESS_SPAWN_FLAG_CONTROL_RESTART = 1u << 2,   /* replacement after fence/termination of old control */
    LV_PROCESS_SPAWN_FLAG_RESERVED_MASK = ~7u
};

/* Process spawn request. Executable/artifact is pinned to image_commit and
 * verified against artifact_digest and the deployment record. argv/envp/cwd
 * are explicit; no shell and no implicit environment inheritance. stdio_fds:
 * -1 = /dev/null (no host stdio), >= 0 = explicit inherited fd. control_fd is
 * the inherited control endpoint fd for control/worker roles (-1 if none).
 * role CONTROL requires a non-zero spec.control (unique generation allocated
 * through kplug.control) and the matching control-candidate/initial/restart
 * flag; WORKER/ISOLATED_WORKER must not carry a control role flag. os
 * permissions and resource entries come from deployment (trust.h). */
typedef struct lv_process_spawn {
    uint32_t struct_size;
    uint32_t flags; /* LV_PROCESS_SPAWN_FLAG_* */
    uint32_t role;  /* lv_process_role; STAGE0 cannot be spawned */
    uint32_t reserved;
    const char *image_commit;   /* required; pinned ProgramImage commit */
    const char *artifact_name;  /* required; artifact name in the deployment/image */
    const char *artifact_path;  /* required; resolved path; verified before exec */
    lv_digest artifact_digest;  /* required for untrusted/isolated; verified when has_artifact_digest */
    uint32_t has_artifact_digest;
    uint32_t reserved2;
    const char *const *argv;    /* required; explicit arguments; no shell */
    uint32_t argc;              /* 1..LVMPS_HOST_MAX_ARGS */
    uint32_t reserved3;
    const char *const *envp;    /* explicit environment; may be empty; no implicit inheritance */
    uint32_t envc;              /* 0..LVMPS_HOST_MAX_ENV */
    uint32_t reserved4;
    const char *cwd;            /* required; explicit working directory */
    uint64_t instance_generation; /* 0 if the process hosts many instances */
    lv_control_id control;      /* required for CONTROL; zero for workers */
    uint64_t control_endpoint_id; /* control endpoint id for CONTROL; 0 otherwise */
    int32_t control_fd;         /* inherited control endpoint fd; -1 if none */
    int32_t stdio_fds[3];       /* -1 = /dev/null; >= 0 = explicit fd */
    const lv_deployment_record *deployment; /* required; component deployment declaration */
    uint32_t max_restarts;      /* 0..max; bounded */
    uint32_t reserved5;
    lv_evidence evidence;
} lv_process_spawn;

/* Process record. Actual applied isolation is reported from what the host
 * applied/verified (never merely declared). application_decision is the
 * trust.h admission decision that admitted the spawn (REFUSE never produces a
 * RUNNING record). */
typedef struct lv_process_record {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t state; /* lv_process_state */
    uint32_t role;  /* lv_process_role */
    lv_process_identity identity;
    lv_control_id control;
    uint64_t instance_generation;
    const char *image_commit;
    const char *artifact_name;
    lv_digest artifact_digest;
    uint32_t artifact_verified; /* 1 iff verified against deployment digest */
    uint32_t isolation_form;    /* actual applied lv_isolation_form */
    uint32_t applied_os_flags;  /* actual enforced OS permission bits */
    uint32_t applied_namespace_mask;
    uint32_t applied_resource_entries; /* count actually enforced */
    uint32_t observed_only;     /* 1 if any required control is observation-only */
    uint32_t restarts;
    uint32_t reserved;
    lv_err last_error;
    lv_reason reason;
    const char *detail;         /* stable token or NULL */
    lv_deployment_decision admission; /* admission decision; borrowed strings */
    lv_mono_time started_at;
    lv_mono_time exited_at;
    uint32_t exit_code;         /* valid when EXITED */
    uint32_t exit_signal;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_process_record;

typedef struct lv_process_exit {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t state; /* LV_PROCESS_EXITED or LV_PROCESS_FAILED */
    uint32_t reserved;
    lv_process_identity identity;
    uint32_t exit_code;
    uint32_t exit_signal;
    lv_err last_error;
    lv_reason reason;
    const char *detail;
    lv_mono_time exited_at;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_process_exit;

/* Host status snapshot. control is the last observed kplug.control record
 * (borrowed until the next call/close); control_running reports whether the
 * supervised control process is currently alive. */
typedef struct lv_host_status {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t state; /* lv_host_state */
    uint32_t reserved;
    uint64_t realm;
    uint64_t boot_generation;
    lv_control_record control;
    uint32_t control_running;
    uint32_t control_restarts;
    lv_process_identity control_process;
    uint32_t old_control_isolated; /* 1 iff old control gen fenced/not command-valid */
    uint32_t processes;
    uint32_t running_children;
    uint32_t reserved2;
    lv_err last_error;
    lv_reason reason;
    const char *detail;
    lv_mono_time started_at;
    lv_mono_time updated_at;
    lv_evidence evidence;
    uint64_t reserved3;
} lv_host_status;

/* Create the Stage-0 host. Validates the operator anchor and the Stage-0
 * deployment declaration; does not spawn anything. */
lv_err lvmps_host_create(const lv_host_config *cfg, lv_host **out,
                         lv_diag *diag);

/* Close the host. Does not silently kill running children or report unresolved
 * work complete; stop children first (lvmps_host_stop). */
lv_err lvmps_host_close(lv_host *host, lv_diag *diag);

/* Allocate the next unique control generation through kplug.control
 * (durable, monotonic, never reused). The returned generation is passed in
 * lv_process_spawn.control.generation. Failure/unknown -> no generation. */
lv_err lvmps_host_allocate_control_generation(lv_host *host,
                                              uint64_t *out_generation,
                                              lv_diag *diag);

/* Start the initial control process (CONTROL_INITIAL). The assigned control
 * generation must be uniquely allocated and greater than any prior published
 * generation; a live control process/generation already present is refused
 * (host.control_running). The process is verified/admitted/spawned; the host
 * does not publish the control generation (kplug.control in the child does). */
lv_err lvmps_host_start_control(lv_host *host,
                                const lv_process_spawn *spec,
                                lv_process_record *out, lv_diag *diag);

/* Restart the control process after failure/hang. The host first fences/
 * terminates the old control process and confirms it can no longer issue
 * commands; if that cannot be confirmed, no new control is spawned
 * (host.old_control_unconfirmed) so two valid control generations can never
 * coexist. Then a new unique generation is allocated (spec.control.generation
 * must be zero or the freshly allocated generation), and the new control
 * process is spawned to perform rebuild (process.h). Temporary
 * authorizations are not resumed. */
lv_err lvmps_host_restart_control(lv_host *host,
                                  const lv_process_spawn *spec,
                                  lv_process_record *out, lv_diag *diag);

/* Spawn a worker or isolated worker (or a CONTROL_CANDIDATE for planned
 * handover). CONTROL_INITIAL/CONTROL_RESTART must use start_control /
 * restart_control. The deployment is validated against the operator anchor;
 * the artifact is verified; OS controls are applied; actual isolation is
 * checked; REFUSE terminates the child and returns an error with no RUNNING
 * record. */
lv_err lvmps_host_spawn(lv_host *host, const lv_process_spawn *spec,
                        lv_process_record *out, lv_diag *diag);

/* Blocking wait for process exit on the supervisor path (never hot path).
 * timeout_ms == 0 waits indefinitely. Timeout -> LV_E_NOT_READY
 * (host.wait_timeout) and the process stays tracked. */
lv_err lvmps_host_wait(lv_host *host, const lv_process_identity *process,
                       uint32_t timeout_ms, lv_process_exit *out,
                       lv_diag *diag);

/* Send a termination signal to a tracked process (identity-checked: PID reuse
 * is rejected). timeout_ms bounds the graceful wait. A timeout retains cleanup
 * responsibility and never reports the process stopped. */
lv_err lvmps_host_terminate(lv_host *host,
                            const lv_process_identity *process,
                            uint32_t signal, uint32_t timeout_ms,
                            lv_diag *diag);

lv_err lvmps_host_get_process(lv_host *host,
                              const lv_process_identity *process,
                              lv_process_record *out, lv_diag *diag);

/* List tracked processes. *out_count = total; insufficient cap fills cap
 * entries and returns LV_E_ARENA_FULL. */
lv_err lvmps_host_list_processes(lv_host *host, lv_process_record *out,
                                 uint32_t cap, uint32_t *out_count,
                                 lv_diag *diag);

lv_err lvmps_host_status(lv_host *host, lv_host_status *out, lv_diag *diag);

/* Stop the host: stop accepting spawns, terminate children in a bounded
 * order, record outcomes. In-flight/pending responsibility is left with
 * recovery/outbox (not silently completed); a stop timeout retains cleanup
 * responsibility. Old control generations are never restored to write. */
lv_err lvmps_host_stop(lv_host *host, uint32_t timeout_ms, lv_diag *diag);

/* Admission helper: validate deployment + operator anchor + host-reported
 * actual isolation using trust.h. Returns LV_OK with an ADMIT/REFUSE decision;
 * callers refuse loading on REFUSE. The host uses this before/after spawn. */
lv_err lvmps_host_admit(const lv_host *host,
                        const lv_deployment_record *deployment,
                        const lv_isolation_applied *actual,
                        lv_deployment_decision *out, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_HOST_H */
