/* lv-MPS v1.11 public contract: cross-process transport, remote faces,
 * control generations, control-endpoint handover and meta-process rebuild
 * (kplug.control + host transport supply).
 *
 * Layer: kernel (kernel plugin kplug.control; provider exports
 * LVMPS_CONTROL_OPS_SYMBOL) plus host supply primitives (lvmps_xproc_*).
 * Maturity: M6c contract (pending lead freeze). Not part of the user plugin
 * ABI.
 *
 * D13 v1.11 10.4/10.6/11.2-11.3/12 and P-013 D6; MPS-12/48/51 (trust/isolation
 * axis in trust.h). Cross-process calls are boundary/slow-path mechanisms;
 * they are never hidden inside a per-operation local check and are never a
 * hot path. No cross-machine distributed consistency is promised.
 *
 * 1. PROCESS IDENTITY. A process is identified by (issuance_domain,
 *    boot_generation, pid, start_time, role), where start_time is the OS
 *    process start identity (e.g. /proc/<pid>/stat starttime) that defeats PID
 *    reuse. A bare PID is never an identity. Sender identity is derived from
 *    the transport context/OS credentials (e.g. SO_PEERCRED) and registered
 *    process facts, never from a claim in the payload.
 *
 * 2. CONTROL GENERATION. The control (meta) process is replaceable; the
 *    control generation is monotonic per realm, never reused and allocated
 *    durably (allocate_generation; allocation unknown/failed -> no generation
 *    returned). At most one control generation may be published/valid. The
 *    control generation is separate from instance generation, execution
 *    generation and service binding generation: replacing the control process
 *    does NOT replace plugin instances, does not reload ProgramImages, does not
 *    transfer business resource ownership, and does not change kernel bindings
 *    (kernel update is the update.h path).
 *
 * 3. CROSS-PROCESS CHANNEL / FRAMES / SCM_RIGHTS. Transport: Unix domain
 *    sockets + versioned wire frames + SCM_RIGHTS descriptor passing. The
 *    logical frame is lv_channel_frame (kernel/channel.h): the wire form is a
 *    versioned little-endian codec with magic LVMPS-XF; C struct layout is
 *    never the wire format, no kernel pointer is transferred, payloads are
 *    bounded, and the four remote outcomes are lv_delivery_state
 *    (NOT_DELIVERED / ACCEPTED / EXECUTED / UNKNOWN). "Sent/accepted" never
 *    implies executed; UNKNOWN never implies zero effect. Frames carry the
 *    operation id, target instance and target generation, minimal
 *    authorization proof reference, deadline and reply correlation. Sender
 *    scope is authenticated from transport. Receiver re-validates sender,
 *    target generation, proof, deadline, budget, type/ownership/constraint/
 *    authorization/disposal before executing through the local gate.
 *    Descriptors (control endpoint, shared memory) are passed by SCM_RIGHTS
 *    only over a verified channel to the intended peer, explicitly and with
 *    expected kind/id/generation; never in payload bytes and never as a raw
 *    integer. Unexpected/extra/received-on-failure descriptors are closed.
 *
 * 4. SHARED MEMORY. A shared-memory grant is explicit: region id, grant id and
 *    generation, size/offset, mapping permissions (read/read-write; never
 *    execute), descriptor owner, creator, owner/target cells, authorizing
 *    operation and authorization reference, optional expiry, and declared
 *    revocation conditions. It is not a raw cross-process pointer. Revocation
 *    invalidates the grant generation and refuses new mappings/attaches; it
 *    cannot retract bytes already read - sensitive data must be lifetime-bound
 *    and the recipient must re-check the grant before use. Kernel pointers or
 *    authority-bearing data must never be placed in shared memory.
 *
 * 5. REMOTE FACE / MINIMAL AUTHORIZATION PROOF. A remote face exposes selected
 *    governed operations of a target instance (face_id, target instance and
 *    generation, protocol content hash, allowed operation kinds, deadline,
 *    slow path only). A call carries an operation id (idempotency key), face,
 *    target/generation, deadline, payload and a minimal authorization proof.
 *    The proof is a minimal, holder-bound, single-operation (or bounded)
 *    reference: proof id, referenced authorization ref, issuer/subject,
 *    subject process identity, target instance/generation, operation id/kind,
 *    mode, policy/binding generation, validity and evidence. It is not a
 *    grant/ACL/capability structure, not transferable, not reusable beyond its
 *    op/deadline, and never replaces the receiver's local type/ownership/
 *    constraint/authorization/disposal checks or gate. A receiver verifies the
 *    proof against transport-derived sender identity and local current state
 *    and re-runs the gate; a valid proof never means "allow".
 *    Outcomes: NOT_DELIVERED (not accepted), ACCEPTED (received/admitted,
 *    execution pending), EXECUTED (settlement observed, receipt evidence),
 *    UNKNOWN (may have executed; responsibility retained, reconcile via
 *    recovery/outbox; never zero effect, never blind replay). Duplicate
 *    operation ids return the existing outcome or a conflict; a non-idempotent
 *    operation is never executed twice.
 *
 * 6. CONTROL ENDPOINT HANDOVER (old control alive). prepare (old still
 *    serves; candidate gets the takeover list read-only; no candidate root
 *    published) -> inner_stable (surviving instances confirm local
 *    generation/image/refs; unchanged bindings are not rebuilt) -> transfer
 *    (control endpoint and needed descriptors move over a verified
 *    cross-process channel; unconfirmed keeps the old state) -> switch (single
 *    atomic publish of the unique new control generation; survivors reject the
 *    old generation; old stays read-only for transferred parts) -> release
 *    (only after the new control serves independently and responsibilities are
 *    complete). Abort is allowed only before switch; if a generation was
 *    invalidated, the old controller is restored under a NEW control
 *    generation (never reusing an invalidated generation); after switch only a
 *    new reverse handover/commit is possible.
 *
 * 7. META-PROCESS REBUILD (old control abruptly dead, no normal receipt).
 *    The new control first isolates the old control generation (old commands
 *    rejected; if isolation cannot be proven, rebuild refuses and no new
 *    control is published). From persistent registration + live instance
 *    facts it classifies every instance as ALIVE / LOST / UNVERIFIABLE
 *    (lv_recovery_instance_state, kernel/recovery.h):
 *      ALIVE:   execution context survives; keep local views/authorizations;
 *               verify instance generation, image, control endpoint; do not
 *               restart it and do not re-issue exclusive rights;
 *      LOST:    rebuild long-term material from snapshot + registration
 *               (recovery); it must obtain NEW short-lived authorization
 *               through the normal gate path; never resurrect old task auth;
 *      UNVERIFIABLE: cannot prove alive or stopped; issue NO exclusive rights
 *               and no second copy; keep blocked/pending (fail closed);
 *      only actually lost cells may be re-authorized; a survivor task must not
 *      be restarted or re-authorized; no second exclusive right may be issued
 *      while liveness/stopping is unproven.
 *    Rebuild then runs recovery.h (anchor/snapshot/bindings/registration/
 *    artifacts/pending/probes) and publishes the unique new generation only
 *    when the classification is complete and the recovery result is
 *    acceptable: missing/corrupt/version-mismatched bindings, image or
 *    registration block the affected instances/operations (never default
 *    allow); snapshot/material isolation blocks publication until resolved;
 *    pending/external effects are reconciled by read-only probes and
 *    responsibility transfer, never replayed; kernel bindings are not changed;
 *    old control references are released only after the new generation serves
 *    independently and responsibilities are complete.
 *    The takeover list must be complete (persistent registration +
 *    live instance facts; takeover_list_ref/digest, digest over the complete
 *    list as pinned in update.h canonical hash inputs): without it no
 *    candidate root is published (rebuild.registration_list_missing). rebuild_publish requires the classification to be
 *    complete and a recovery report: report ISOLATED -> refuse publication;
 *    report INCOMPLETE/BLOCKED -> publish only with ALLOW_BLOCKED_AFFECTED,
 *    with the affected instances/operations blocked and no default allow
 *    (blocked != success; pending retained). kernel_bindings_changed is always
 *    0. Provider/plugin retire holds (retire.h) that belong to surviving
 *    instances stay; control never releases/drops holds it does not own and
 *    never retires old kernel material (that is the update.h path).
 *
 * Integration: channel.h (logical frame + delivery states), recovery.h
 * (ALIVE/LOST/UNVERIFIABLE, binding/image/artifact verification, pending,
 * probes, report), binding.h (restored bindings; missing AuthBinding fails
 * closed), retire.h (existing holds protect providers/plugins; control does
 * not add retire target kinds), update.h (kernel updates are a different
 * path; rebuild never changes kernel bindings), trust.h (untrusted processes
 * need admitted isolation; control never infers trust).
 *
 * Error mapping (closed lv_err/lv_reason set; stable detail tokens):
 *   bad args / struct_size / flags / reserved / bounds       -> LV_E_INTERNAL
 *                                                               (process.args, xproc.args,
 *                                                                shm.args, proof.args,
 *                                                                face.args, control.args,
 *                                                                rebuild.args)
 *   capacity exhausted                                      -> LV_E_ARENA_FULL or
 *                                                               LV_E_POOL_FULL
 *                                                               (xproc.capacity,
 *                                                                face.capacity,
 *                                                                control.capacity)
 *   wire magic/version/codec/malformed/oversize/trailing    -> LV_E_TYPE_MISMATCH/
 *                                                               VERSION_MISMATCH or
 *                                                               TYPE_MISMATCH
 *                                                               (xproc.wire, xproc.version,
 *                                                                xproc.codec, xproc.malformed,
 *                                                                xproc.payload)
 *   peer/sender identity mismatch or missing OS credentials -> LV_E_OUT_OF_SCOPE/
 *                                                               OWNER_MISMATCH
 *                                                               (xproc.peer, xproc.sender_mismatch)
 *   deadline expired / boot generation mismatch             -> LV_E_LEASE_EXPIRED
 *                                                               (xproc.deadline,
 *                                                                proof.expired, face.deadline)
 *   descriptor kind/count/generation mismatch or transfer
 *     failure                                                -> LV_E_TYPE_MISMATCH or
 *                                                               LV_E_NOT_READY
 *                                                               (xproc.fd, xproc.fd_capacity)
 *   transport closed/unavailable/IO                         -> LV_E_NOT_READY
 *                                                               (xproc.io, xproc.closed)
 *   proof unknown/expired/revoked/replayed/subject/process/
 *     target/generation/policy/binding mismatch             -> LV_E_OUT_OF_SCOPE or
 *                                                               LV_E_LEASE_EXPIRED or
 *                                                               LV_E_CONSTRAINT_CHANGED
 *                                                               (proof.unknown, proof.expired,
 *                                                                proof.revoked, proof.replay,
 *                                                                proof.subject_mismatch,
 *                                                                proof.process_mismatch,
 *                                                                proof.target_mismatch,
 *                                                                proof.generation_mismatch,
 *                                                                proof.policy_stale,
 *                                                                proof.binding_stale,
 *                                                                proof.unauthorized)
 *   face unknown/unavailable/operation not allowed/target
 *     mismatch/duplicate-conflict                            -> LV_E_STALE_HANDLE or
 *                                                               LV_E_OUT_OF_SCOPE or
 *                                                               LV_E_TYPE_MISMATCH
 *                                                               (face.unknown, face.unavailable,
 *                                                                face.op_denied, face.target_mismatch,
 *                                                                face.duplicate, face.conflict)
 *   remote outcome unknown / not delivered / not executed    -> LV_E_NOT_READY/
 *                                                               UNKNOWN_OUTCOME or
 *                                                               NOT_READY (out->state carries
 *                                                               the outcome; never reported as
 *                                                               completion)
 *                                                               (xproc.delivery, xproc.unknown)
 *   shared memory missing/permission/expired/revoked/
 *     generation/owner/target mismatch                       -> LV_E_STALE_HANDLE,
 *                                                               LV_E_OUT_OF_SCOPE,
 *                                                               LV_E_LEASE_EXPIRED or
 *                                                               LV_E_CONSTRAINT_CHANGED
 *                                                               (shm.missing, shm.permission,
 *                                                                shm.expired, shm.revoked,
 *                                                                shm.generation, shm.owner_mismatch,
 *                                                                shm.target_mismatch)
 *   control generation not allocated/not published/two
 *     active/old generation/endpoint/identity mismatch      -> LV_E_NOT_READY,
 *                                                               LV_E_OUT_OF_SCOPE or
 *                                                               LV_E_CONSTRAINT_CHANGED
 *                                                               (control.not_ready,
 *                                                                control.not_published,
 *                                                                control.two_active,
 *                                                                control.old_generation,
 *                                                                control.endpoint_mismatch,
 *                                                                control.identity_mismatch)
 *   handover/rebuild phase or evidence invalid              -> LV_E_NOT_READY
 *                                                               (control.handover_phase,
 *                                                                control.handover_unconfirmed,
 *                                                                rebuild.old_alive,
 *                                                                rebuild.old_not_isolated,
 *                                                                rebuild.phase, rebuild.evidence)
 *   old control still alive/unconfirmed or release blocked  -> LV_E_NOT_READY
 *                                                               (control.release_blocked,
 *                                                                rebuild.release_blocked)
 *   instance ALIVE/LOST/UNVERIFIABLE handling violation     -> LV_E_OUT_OF_SCOPE or
 *                                                               LV_E_NOT_READY
 *                                                               (rebuild.instance_mismatch,
 *                                                                rebuild.duplicate_task,
 *                                                                rebuild.regrant_survivor,
 *                                                                rebuild.unverifiable_exclusive,
 *                                                                rebuild.registration_missing,
 *                                                                rebuild.artifact_mismatch)
 *   recovery blocked/isolated/incomplete                    -> LV_E_NOT_READY,
 *                                                               LV_E_TYPE_MISMATCH or
 *                                                               LV_E_OUT_OF_SCOPE
 *                                                               (rebuild.recovery_blocked,
 *                                                                rebuild.recovery_isolated,
 *                                                                rebuild.recovery_incomplete,
 *                                                                recovery.*)
 *   missing binding / image / registration (affected)       -> LV_E_NOT_READY/
 *                                                               MISSING_COVERAGE, or
 *                                                               LV_E_TYPE_MISMATCH
 *                                                               (control.binding_missing,
 *                                                                rebuild.binding_missing,
 *                                                                recovery.auth_binding, ...)
 *   kernel binding change attempted                         -> LV_E_OUT_OF_SCOPE/
 *                                                               OUT_OF_SCOPE
 *                                                               (control.kernel_binding_change)
 *   wrong/unknown txn/control/process                      -> LV_E_STALE_HANDLE
 *                                                               (control.unknown,
 *                                                                process.unknown)
 */
#ifndef LVMPS_KERNEL_PROCESS_H
#define LVMPS_KERNEL_PROCESS_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/channel.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/retire.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_CONTROL_API_VERSION 1u
#define LVMPS_CONTROL_OPS_SYMBOL "lvmps_control_ops_v1"
#define LVMPS_CONTROL_MAX_INSTANCES 256u
#define LVMPS_CONTROL_MAX_TXNS 32u
#define LVMPS_CONTROL_MAX_FACES 256u
#define LVMPS_CONTROL_MAX_PROOFS 1024u
#define LVMPS_CONTROL_MAX_SHM 256u
#define LVMPS_CONTROL_MAX_OP_KINDS 64u
#define LVMPS_CONTROL_REF_MAX 256u
#define LVMPS_CONTROL_TEXT_MAX 512u
#define LVMPS_PROOF_EVIDENCE_MAX 256u

#define LVMPS_XPROC_WIRE_MAGIC "LVMPS-XF"
#define LVMPS_XPROC_WIRE_MAGIC_LEN 8u
#define LVMPS_XPROC_WIRE_VERSION 1u
#define LVMPS_XPROC_MAX_PAYLOAD (1u * 1024u * 1024u)
#define LVMPS_XPROC_MAX_FDS 4u
#define LVMPS_XPROC_PATH_MAX 107u
#define LVMPS_XPROC_MAX_FRAME_BYTES (LVMPS_XPROC_MAX_PAYLOAD + 4096u)
#define LVMPS_REMOTE_PATH_CLASS_SLOW 2u

/* Stable diag.detail tokens. */
#define LVMPS_PROCESS_DETAIL_ARGS "process.args"
#define LVMPS_PROCESS_DETAIL_UNKNOWN "process.unknown"
#define LVMPS_PROCESS_DETAIL_IDENTITY "process.identity"
#define LVMPS_PROCESS_DETAIL_ROLE "process.role"
#define LVMPS_PROCESS_DETAIL_CAPACITY "process.capacity"

#define LVMPS_XPROC_DETAIL_ARGS "xproc.args"
#define LVMPS_XPROC_DETAIL_CAPACITY "xproc.capacity"
#define LVMPS_XPROC_DETAIL_WIRE "xproc.wire"
#define LVMPS_XPROC_DETAIL_VERSION "xproc.version"
#define LVMPS_XPROC_DETAIL_CODEC "xproc.codec"
#define LVMPS_XPROC_DETAIL_MALFORMED "xproc.malformed"
#define LVMPS_XPROC_DETAIL_PAYLOAD "xproc.payload"
#define LVMPS_XPROC_DETAIL_PEER "xproc.peer"
#define LVMPS_XPROC_DETAIL_SENDER_MISMATCH "xproc.sender_mismatch"
#define LVMPS_XPROC_DETAIL_DEADLINE "xproc.deadline"
#define LVMPS_XPROC_DETAIL_FD "xproc.fd"
#define LVMPS_XPROC_DETAIL_FD_CAPACITY "xproc.fd_capacity"
#define LVMPS_XPROC_DETAIL_IO "xproc.io"
#define LVMPS_XPROC_DETAIL_CLOSED "xproc.closed"
#define LVMPS_XPROC_DETAIL_DELIVERY "xproc.delivery"
#define LVMPS_XPROC_DETAIL_UNKNOWN "xproc.unknown"

#define LVMPS_SHM_DETAIL_ARGS "shm.args"
#define LVMPS_SHM_DETAIL_MISSING "shm.missing"
#define LVMPS_SHM_DETAIL_PERMISSION "shm.permission"
#define LVMPS_SHM_DETAIL_EXPIRED "shm.expired"
#define LVMPS_SHM_DETAIL_REVOKED "shm.revoked"
#define LVMPS_SHM_DETAIL_GENERATION "shm.generation"
#define LVMPS_SHM_DETAIL_OWNER_MISMATCH "shm.owner_mismatch"
#define LVMPS_SHM_DETAIL_TARGET_MISMATCH "shm.target_mismatch"
#define LVMPS_SHM_DETAIL_CAPACITY "shm.capacity"

#define LVMPS_PROOF_DETAIL_ARGS "proof.args"
#define LVMPS_PROOF_DETAIL_UNKNOWN "proof.unknown"
#define LVMPS_PROOF_DETAIL_EXPIRED "proof.expired"
#define LVMPS_PROOF_DETAIL_REVOKED "proof.revoked"
#define LVMPS_PROOF_DETAIL_REPLAY "proof.replay"
#define LVMPS_PROOF_DETAIL_SUBJECT_MISMATCH "proof.subject_mismatch"
#define LVMPS_PROOF_DETAIL_PROCESS_MISMATCH "proof.process_mismatch"
#define LVMPS_PROOF_DETAIL_TARGET_MISMATCH "proof.target_mismatch"
#define LVMPS_PROOF_DETAIL_GENERATION_MISMATCH "proof.generation_mismatch"
#define LVMPS_PROOF_DETAIL_POLICY_STALE "proof.policy_stale"
#define LVMPS_PROOF_DETAIL_BINDING_STALE "proof.binding_stale"
#define LVMPS_PROOF_DETAIL_UNAUTHORIZED "proof.unauthorized"
#define LVMPS_PROOF_DETAIL_CAPACITY "proof.capacity"

#define LVMPS_FACE_DETAIL_ARGS "face.args"
#define LVMPS_FACE_DETAIL_UNKNOWN "face.unknown"
#define LVMPS_FACE_DETAIL_UNAVAILABLE "face.unavailable"
#define LVMPS_FACE_DETAIL_OP_DENIED "face.op_denied"
#define LVMPS_FACE_DETAIL_TARGET_MISMATCH "face.target_mismatch"
#define LVMPS_FACE_DETAIL_DEADLINE "face.deadline"
#define LVMPS_FACE_DETAIL_DUPLICATE "face.duplicate"
#define LVMPS_FACE_DETAIL_CONFLICT "face.conflict"
#define LVMPS_FACE_DETAIL_CAPACITY "face.capacity"

#define LVMPS_CONTROL_DETAIL_ARGS "control.args"
#define LVMPS_CONTROL_DETAIL_CAPACITY "control.capacity"
#define LVMPS_CONTROL_DETAIL_NOT_READY "control.not_ready"
#define LVMPS_CONTROL_DETAIL_NOT_PUBLISHED "control.not_published"
#define LVMPS_CONTROL_DETAIL_TWO_ACTIVE "control.two_active"
#define LVMPS_CONTROL_DETAIL_OLD_GENERATION "control.old_generation"
#define LVMPS_CONTROL_DETAIL_ENDPOINT_MISMATCH "control.endpoint_mismatch"
#define LVMPS_CONTROL_DETAIL_IDENTITY_MISMATCH "control.identity_mismatch"
#define LVMPS_CONTROL_DETAIL_HANDOVER_PHASE "control.handover_phase"
#define LVMPS_CONTROL_DETAIL_HANDOVER_UNCONFIRMED "control.handover_unconfirmed"
#define LVMPS_CONTROL_DETAIL_RELEASE_BLOCKED "control.release_blocked"
#define LVMPS_CONTROL_DETAIL_BINDING_MISSING "control.binding_missing"
#define LVMPS_CONTROL_DETAIL_KERNEL_BINDING_CHANGE "control.kernel_binding_change"
#define LVMPS_CONTROL_DETAIL_UNKNOWN "control.unknown"
#define LVMPS_CONTROL_DETAIL_DURABILITY "control.durability"

#define LVMPS_REBUILD_DETAIL_ARGS "rebuild.args"
#define LVMPS_REBUILD_DETAIL_OLD_ALIVE "rebuild.old_alive"
#define LVMPS_REBUILD_DETAIL_OLD_NOT_ISOLATED "rebuild.old_not_isolated"
#define LVMPS_REBUILD_DETAIL_PHASE "rebuild.phase"
#define LVMPS_REBUILD_DETAIL_EVIDENCE "rebuild.evidence"
#define LVMPS_REBUILD_DETAIL_INSTANCE_MISMATCH "rebuild.instance_mismatch"
#define LVMPS_REBUILD_DETAIL_DUPLICATE_TASK "rebuild.duplicate_task"
#define LVMPS_REBUILD_DETAIL_REGRANT_SURVIVOR "rebuild.regrant_survivor"
#define LVMPS_REBUILD_DETAIL_UNVERIFIABLE_EXCLUSIVE "rebuild.unverifiable_exclusive"
#define LVMPS_REBUILD_DETAIL_REGISTRATION_MISSING "rebuild.registration_missing"
#define LVMPS_REBUILD_DETAIL_ARTIFACT_MISMATCH "rebuild.artifact_mismatch"
#define LVMPS_REBUILD_DETAIL_RECOVERY_BLOCKED "rebuild.recovery_blocked"
#define LVMPS_REBUILD_DETAIL_RECOVERY_ISOLATED "rebuild.recovery_isolated"
#define LVMPS_REBUILD_DETAIL_RECOVERY_INCOMPLETE "rebuild.recovery_incomplete"
#define LVMPS_REBUILD_DETAIL_BINDING_MISSING "rebuild.binding_missing"
#define LVMPS_REBUILD_DETAIL_RELEASE_BLOCKED "rebuild.release_blocked"
#define LVMPS_REBUILD_DETAIL_PUBLISH "rebuild.publish"
#define LVMPS_REBUILD_DETAIL_REGISTRATION_LIST_MISSING "rebuild.registration_list_missing"

/* ------------------------------------------------------- process identity */

typedef enum lv_process_role {
    LV_PROCESS_ROLE_NONE = 0,
    LV_PROCESS_ROLE_STAGE0 = 1,          /* supervisor/boot host (Stage-0) */
    LV_PROCESS_ROLE_CONTROL = 2,         /* control/meta process */
    LV_PROCESS_ROLE_WORKER = 3,          /* business cells/tasks; may host the Python bridge */
    LV_PROCESS_ROLE_ISOLATED_WORKER = 4  /* untrusted native/Python; min OS permissions + enforced resource entry */
} lv_process_role;

/* Process identity. All fields participate; PID alone is never an identity.
 * start_time is the OS process start identity (e.g. /proc/<pid>/stat
 * starttime); boot_generation is this lv-MPS boot/session. control_generation
 * is the current control generation for a control process (0 otherwise);
 * instance_generation is non-zero when the process is bound to one instance.
 * Evidence may carry OS credential/registration evidence; it is not authority
 * by itself. */
typedef struct lv_process_identity {
    uint32_t struct_size;
    uint32_t role;              /* lv_process_role */
    uint64_t issuance_domain;   /* non-zero */
    uint64_t boot_generation;   /* non-zero */
    int64_t pid;                /* > 0 */
    uint64_t start_time;        /* non-zero; OS process start identity */
    uint64_t control_generation;/* 0 for non-control */
    uint64_t instance_generation; /* 0 if not bound to one instance */
    uint32_t flags;             /* must be 0 */
    uint32_t reserved;
    lv_evidence evidence;
} lv_process_identity;

/* Control generation identity. realm + boot_generation + generation; the
 * generation is monotonic per realm/boot, never reused, allocated durably. */
typedef struct lv_control_id {
    uint64_t realm;           /* non-zero */
    uint64_t boot_generation; /* non-zero */
    uint64_t generation;      /* non-zero; monotonic, never reused */
} lv_control_id;

/* Control endpoint identity: the exact control process/endpoint holding a
 * control generation. Only the current published generation/endpoint may
 * issue valid control commands. */
typedef struct lv_control_endpoint {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_control_id control;
    uint64_t endpoint_id;   /* non-zero; unique */
    uint64_t channel_id;    /* transport channel identity */
    uint64_t image_ref;     /* opaque ProgramImage reference */
    const char *image_commit;
    lv_process_identity holder;
    lv_evidence evidence;
    uint64_t reserved;
} lv_control_endpoint;

/* ------------------------------------------------ cross-process transport */

/* Descriptor kinds passed by SCM_RIGHTS. Kinds other than control endpoint and
 * shared memory are opaque and receiver-validated. expected_id/expected_
 * generation pin what the receiver expects; a mismatch closes the descriptor
 * and rejects. fd is valid on send; on receive it holds the received fd (owned
 * by the caller until closed). */
typedef enum lv_fd_grant_kind {
    LV_FD_GRANT_NONE = 0,
    LV_FD_GRANT_CONTROL_ENDPOINT = 1,
    LV_FD_GRANT_SHARED_MEMORY = 2,
    LV_FD_GRANT_SHM_HANDLE = 3,
    LV_FD_GRANT_OTHER = 4
} lv_fd_grant_kind;

typedef struct lv_xproc_fd_grant {
    uint32_t struct_size;
    uint32_t kind;  /* lv_fd_grant_kind */
    int32_t fd;     /* >= 0; received fd on receive */
    uint32_t flags; /* must be 0 */
    uint64_t expected_id;         /* control endpoint id / shm id; 0 = not checked */
    uint64_t expected_generation; /* control/shm generation; 0 = not checked */
    lv_digest digest;             /* optional descriptor payload/region digest */
    uint32_t has_digest;
    uint32_t reserved;
} lv_xproc_fd_grant;

typedef struct lv_xproc_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *socket_path; /* required for listen/connect; <= LVMPS_XPROC_PATH_MAX; Unix domain socket */
    lv_process_identity local; /* required; local process identity */
    uint32_t max_payload;    /* 1..LVMPS_XPROC_MAX_PAYLOAD */
    uint32_t max_frames;     /* >= 1; bounded queue */
    uint32_t backlog;        /* listen backlog; >= 1 */
    uint32_t reserved;
} lv_xproc_config;

typedef struct lv_xproc_channel lv_xproc_channel;

/* Transport supply primitives (host-level; not hot path). listen/connect
 * create a channel; accept returns a connected peer channel plus the peer
 * process identity derived from OS credentials and local registration
 * (missing/unverifiable peer -> LV_E_OUT_OF_SCOPE/xproc.peer). */
lv_err lvmps_xproc_listen(const lv_xproc_config *cfg,
                          lv_xproc_channel **out, lv_diag *diag);
lv_err lvmps_xproc_connect(const lv_xproc_config *cfg,
                           lv_xproc_channel **out, lv_diag *diag);
lv_err lvmps_xproc_accept(lv_xproc_channel *listener,
                          lv_xproc_channel **out_peer,
                          lv_process_identity *out_peer_identity,
                          lv_diag *diag);

/* Send one frame. The frame fields are validated (version/codec/deadline/
 * boot generation/payload bounds/target identity) and encoded with the
 * LVMPS-XF wire codec; sender_issuance_domain/sender_boot_generation are
 * filled from the local identity (a caller-supplied different value is
 * rejected: xproc.sender_mismatch). message_id is assigned by the transport
 * and returned. fds (if any) are passed by SCM_RIGHTS atomically with the
 * frame; fd_count <= LVMPS_XPROC_MAX_FDS. LV_OK means accepted by the
 * transport, NOT executed. Any failure means not delivered. */
lv_err lvmps_xproc_send(lv_xproc_channel *channel,
                        const lv_channel_frame *frame,
                        const lv_xproc_fd_grant *fds, uint32_t fd_count,
                        uint64_t *out_message_id, lv_diag *diag);

/* Receive one frame. out_frame and its payload are borrowed until the next
 * receive/close on the channel. Sender identity is derived from transport and
 * must match frame.sender_* (mismatch -> xproc.sender_mismatch). Received fds
 * are written to out_fds[0..count-1] and are owned by the caller (must be
 * closed); if fd_cap is insufficient, all received fds are closed and the
 * call fails (xproc.fd_capacity) - never silently truncated. Empty ->
 * LV_E_NOT_READY. Malformed/oversize/deadline/version -> explicit error. */
lv_err lvmps_xproc_receive(lv_xproc_channel *channel,
                           const lv_channel_frame **out_frame,
                           lv_xproc_fd_grant *out_fds, uint32_t fd_cap,
                           uint32_t *out_fd_count,
                           lv_process_identity *out_sender,
                           lv_diag *diag);

lv_err lvmps_xproc_pending(const lv_xproc_channel *channel,
                           uint32_t *out_count, lv_diag *diag);

/* Close the channel. Received-but-unconsumed frames/fds are released; a
 * pending send with unknown outcome is not reported as delivered. */
lv_err lvmps_xproc_close(lv_xproc_channel *channel, lv_diag *diag);

/* ------------------------------------------------- minimal authorization proof */

/* Minimal authorization proof: a holder-bound, operation-scoped reference to
 * an issuer's authorization. It is NOT a grant/ACL/capability structure, not
 * transferable, not reusable beyond op/deadline, and never replaces the
 * receiver's local checks or gate. proof_id is the reference carried in
 * frame.auth_ref; the proof record travels with the call over the trusted
 * channel (or is resolved by proof_id). Evidence is minimal claims (bounded,
 * <= LVMPS_PROOF_EVIDENCE_MAX); no full grant structure is copied. */
enum {
    LV_MIN_PROOF_FLAG_NONE = 0,
    LV_MIN_PROOF_FLAG_BOUND_DEADLINE = 1u << 0, /* always set: expires_at/deadline bound */
    LV_MIN_PROOF_FLAG_SINGLE_OP = 1u << 1,      /* single operation; no reuse */
    LV_MIN_PROOF_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_min_auth_proof {
    uint32_t struct_size;
    uint32_t flags;               /* LV_MIN_PROOF_FLAG_* */
    uint64_t proof_id;            /* non-zero; unique per issuance domain/boot generation */
    uint64_t auth_ref;            /* reference to the issuer's authorization record (not a grant copy) */
    lv_cell_id issuer;            /* issuing authority cell; valid */
    lv_cell_id subject;           /* actor cell; valid */
    lv_process_identity subject_process; /* holder-bound sender identity; must match transport-derived sender */
    lv_cell_id target_instance;   /* target instance cell; valid */
    uint64_t target_generation;   /* exact target instance/execution generation; non-zero */
    lv_op_id op;                  /* operation id; non-zero */
    uint32_t op_kind;             /* operation kind (protocol/face-defined) */
    uint32_t mode;                /* lv_mode; proof never upgrades mode */
    uint64_t control_generation;  /* for control-plane ops: required control gen; 0 = not control-plane */
    uint64_t policy_version;      /* authorization policy version at issue */
    uint64_t binding_generation;  /* auth binding generation at issue */
    lv_mono_time issued_at;
    lv_mono_time expires_at;      /* now >= expires_at -> expired; same boot generation */
    lv_evidence evidence;         /* minimal claims; borrowed; <= LVMPS_PROOF_EVIDENCE_MAX */
} lv_min_auth_proof;

typedef struct lv_min_auth_proof_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_MIN_PROOF_RESULT_* */
    uint32_t valid; /* 1 iff proof is valid for this sender/frame/current state; 0 otherwise */
    uint32_t replay;/* 1 iff the operation id was already executed/recorded (no re-execution) */
    uint32_t must_revalidate_gate; /* always 1: proof never replaces local gate/type/ownership/constraints */
    uint32_t reserved;
    lv_err status;
    lv_reason reason;
    const char *detail; /* stable token or NULL */
    lv_evidence evidence;
    lv_mono_time checked_at;
} lv_min_auth_proof_result;

enum {
    LV_MIN_PROOF_RESULT_FLAG_NONE = 0,
    LV_MIN_PROOF_RESULT_FLAG_VALID = 1u << 0,
    LV_MIN_PROOF_RESULT_FLAG_REPLAY = 1u << 1,
    LV_MIN_PROOF_RESULT_FLAG_REVALIDATE_GATE = 1u << 2, /* always set */
    LV_MIN_PROOF_RESULT_FLAG_RESERVED_MASK = ~7u
};

/* ---------------------------------------------------------------- remote face */

/* Remote face: selected governed operations of a target instance exposed to
 * remote callers. path_class is always slow (LVMPS_REMOTE_PATH_CLASS_SLOW);
 * remote calls are never a hot path. Each face pins target instance and
 * generation and the protocol content hash. op_kinds lists allowed operation
 * kinds (non-empty, bounded). */
enum {
    LV_FACE_FLAG_NONE = 0,
    LV_FACE_FLAG_REQUIRE_PROOF = 1u << 0, /* always set: remote calls require a minimal proof */
    LV_FACE_FLAG_RESERVED_MASK = ~1u
};

typedef struct lv_remote_face_spec {
    uint32_t struct_size;
    uint32_t flags; /* LV_FACE_FLAG_* */
    uint64_t face_id; /* non-zero; unique per realm */
    uint64_t realm;
    lv_cell_id target;             /* target instance; valid */
    uint64_t target_generation;    /* non-zero */
    uint64_t protocol_content_hash;/* protocol definition content identity */
    const uint32_t *op_kinds;      /* allowed operation kinds; non-empty */
    uint32_t op_count;             /* 1..LVMPS_CONTROL_MAX_OP_KINDS */
    uint32_t max_payload;          /* 1..LVMPS_XPROC_MAX_PAYLOAD */
    uint64_t default_deadline_ns;  /* > 0; relative deadline bound */
    uint32_t path_class;           /* must be LVMPS_REMOTE_PATH_CLASS_SLOW */
    uint32_t reserved;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_remote_face_spec;

typedef struct lv_remote_face_record {
    uint32_t struct_size;
    uint32_t flags;                 /* LV_FACE_FLAG_* */
    uint32_t registered;            /* 1 iff face registered */
    uint32_t path_class;            /* always slow */
    uint64_t face_id;
    uint64_t realm;
    lv_cell_id target;
    uint64_t target_generation;
    uint64_t protocol_content_hash;
    uint64_t endpoint_id;           /* control endpoint/channel serving the face */
    lv_control_id control;          /* control generation at registration */
    uint32_t op_count;
    uint32_t max_payload;
    uint64_t default_deadline_ns;
    const uint32_t *op_kinds;       /* borrowed from service storage */
    lv_evidence evidence;
    uint64_t reserved;
} lv_remote_face_record;

/* Remote call request. proof travels with the call (borrowed); frame.auth_ref
 * must equal proof.proof_id. payload is bounded by the face max_payload and
 * the codec version; it carries no kernel pointers. deadline must be in the
 * future, same boot generation and <= proof.expires_at. */
typedef struct lv_remote_call {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;    /* non-zero; idempotency key */
    uint64_t face_id;
    lv_cell_id target;
    uint64_t target_generation;
    uint32_t op_kind;
    uint32_t payload_kind; /* lv_value_kind */
    lv_mono_time deadline;
    uint64_t auth_ref;     /* must equal proof->proof_id */
    const lv_min_auth_proof *proof;
    lv_bytes_in payload;
    uint64_t reserved;
} lv_remote_call;

/* Remote outcome. state is lv_delivery_state:
 *   NOT_DELIVERED: not accepted; no effect (never sent, or rejected before accept)
 *   ACCEPTED:      received and admitted; execution pending/unknown
 *   EXECUTED:      settlement observed; receipt_id/evidence required; effect_state known
 *   UNKNOWN:       may have executed; responsibility retained; never zero effect
 * effect_state: 0 = known no effect, 1 = known effect occurred, 2 = unknown.
 * EXECUTED with effect_state 2 is never produced as success; UNKNOWN must be
 * reconciled (query/recovery/outbox) and never blindly replayed.
 * face_call returns LV_OK whenever an outcome was recorded (NOT_DELIVERED or
 * ACCEPTED); local validation/proof/args failures return non-OK (out is filled
 * with NOT_DELIVERED when out != NULL). EXECUTED/UNKNOWN are observed later via
 * query_call / the reply; face_call does not block on remote execution. */
enum {
    LV_REMOTE_RESULT_FLAG_NONE = 0,
    LV_REMOTE_RESULT_FLAG_RECEIPT_CONFIRMED = 1u << 0,
    LV_REMOTE_RESULT_FLAG_RESPONSIBILITY_RETAINED = 1u << 1,
    LV_REMOTE_RESULT_FLAG_REPLAY_REJECTED = 1u << 2,
    LV_REMOTE_RESULT_FLAG_RESERVED_MASK = ~7u
};

typedef struct lv_remote_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_REMOTE_RESULT_FLAG_* */
    uint32_t state; /* lv_delivery_state */
    uint32_t effect_state; /* 0/1/2 as above */
    lv_op_id op;
    lv_cell_id target;
    uint64_t target_generation;
    uint64_t message_id;
    uint64_t receipt_id; /* non-zero iff ACCEPTED/EXECUTED with receipt */
    lv_err status;       /* receiver operation status; non-OK is never success */
    lv_reason reason;
    const char *detail;  /* stable token or NULL */
    lv_evidence evidence;
    lv_mono_time observed_at;
    uint64_t reserved;
} lv_remote_result;

/* Receiver-side acceptance decision returned by face_receive. accepted == 0
 * means the frame was rejected before execution (no gate invoke, no effect);
 * accepted == 1 means the receiver must run the local gate/target and then
 * call face_reply. must_revalidate_gate is always 1. */
typedef struct lv_remote_accept {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t accepted; /* 0/1 */
    uint32_t must_revalidate_gate; /* always 1 */
    uint64_t receipt_id; /* assigned on accept */
    lv_err status;
    lv_reason reason;
    const char *detail;
    lv_evidence evidence;
    uint64_t reserved;
} lv_remote_accept;

/* ------------------------------------------------------------- shared memory */

enum {
    LV_SHM_PERM_NONE = 0,
    LV_SHM_PERM_READ = 1u << 0,
    LV_SHM_PERM_WRITE = 1u << 1, /* never execute */
    LV_SHM_PERM_MASK = 0x3u
};

enum {
    LV_SHM_FLAG_NONE = 0,
    LV_SHM_FLAG_CREATE = 1u << 0,
    LV_SHM_FLAG_REVOKED = 1u << 1, /* out: grant revoked */
    LV_SHM_FLAG_EXPIRED = 1u << 2, /* out: expiry passed / clock basis invalid */
    LV_SHM_FLAG_RESERVED_MASK = ~7u
};

/* Revocation conditions (declared at grant time). A grant is revoked when any
 * declared condition occurs; revocation is explicit via shm_revoke and/or the
 * owning subsystem applying the declared condition. It never retracts bytes
 * already read. */
enum {
    LV_SHM_REVOKE_ON_NONE = 0,
    LV_SHM_REVOKE_ON_EXPIRY = 1u << 0,
    LV_SHM_REVOKE_ON_OP_END = 1u << 1,
    LV_SHM_REVOKE_ON_OWNER = 1u << 2,
    LV_SHM_REVOKE_ON_TARGET_END = 1u << 3,
    LV_SHM_REVOKE_ON_CONTROL_CHANGE = 1u << 4,
    LV_SHM_REVOKE_ON_MASK = 0x1Fu
};

typedef struct lv_shm_grant {
    uint32_t struct_size;
    uint32_t flags; /* LV_SHM_FLAG_* */
    uint64_t shm_id;      /* non-zero; region identity */
    uint64_t grant_id;    /* non-zero; grant identity */
    uint64_t generation;  /* grant generation; revoke bumps/invalidates */
    uint64_t size;        /* region bytes; > 0 */
    uint64_t offset;      /* mapping offset; 0 for whole region */
    uint32_t permissions; /* LV_SHM_PERM_* (READ/WRITE); never execute */
    uint32_t revoke_on;   /* LV_SHM_REVOKE_ON_* */
    lv_cell_id owner_cell;/* resource owner; valid */
    lv_cell_id target_cell;/* recipient; valid */
    uint64_t creator_id;  /* creator issuance domain/process identity reference */
    uint64_t descriptor_owner; /* identity owning the descriptor/mapping */
    lv_process_identity target_process; /* recipient process identity; holder-bound */
    lv_op_id op;          /* authorizing operation; non-zero */
    uint64_t auth_ref;    /* authorization/proof reference; non-zero */
    lv_mono_time expires_at; /* optional; zero = none; same boot generation */
    lv_evidence evidence;
    uint64_t reserved;
} lv_shm_grant;

/* ------------------------------------------------------------ control state */

typedef enum lv_control_phase {
    LV_CONTROL_PHASE_NONE = 0,
    LV_CONTROL_PHASE_HANDOVER_PREPARED = 1,
    LV_CONTROL_PHASE_HANDOVER_INNER_STABLE = 2,
    LV_CONTROL_PHASE_HANDOVER_TRANSFERRED = 3,
    LV_CONTROL_PHASE_HANDOVER_SWITCHED = 4,
    LV_CONTROL_PHASE_HANDOVER_RELEASED = 5,
    LV_CONTROL_PHASE_HANDOVER_ABORTED = 6,
    LV_CONTROL_PHASE_REBUILD_FENCED = 7,
    LV_CONTROL_PHASE_REBUILD_CLASSIFIED = 8,
    LV_CONTROL_PHASE_REBUILD_RECOVERED = 9,
    LV_CONTROL_PHASE_REBUILD_PUBLISHED = 10,
    LV_CONTROL_PHASE_REBUILD_FINISHED = 11,
    LV_CONTROL_PHASE_REBUILD_ABORTED = 12
} lv_control_phase;

typedef enum lv_control_txn_kind {
    LV_CONTROL_TXN_NONE = 0,
    LV_CONTROL_TXN_HANDOVER = 1, /* old control alive; planned handover */
    LV_CONTROL_TXN_REBUILD = 2   /* old control dead/unavailable; rebuild */
} lv_control_txn_kind;

enum {
    LV_CONTROL_STEP_FLAG_NONE = 0,
    LV_CONTROL_STEP_FLAG_ALLOW_BLOCKED_AFFECTED = 1u << 0, /* rebuild_publish: publish while affected instances stay blocked */
    LV_CONTROL_STEP_FLAG_RESERVED_MASK = ~1u
};

/* Control-instance relationship record: which instance is governed by which
 * control generation/endpoint and where its execution context lives. Liveness
 * uses lv_recovery_instance_state: ALIVE (context survives), LOST (needs
 * rebuild + new authorization), UNVERIFIABLE (no exclusive rights). */
typedef struct lv_control_instance {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;              /* instance/root cell; valid */
    uint64_t instance_generation; /* non-zero */
    uint64_t execution_generation;/* non-zero */
    uint64_t image_ref;
    const char *image_commit;     /* pinned ProgramImage commit */
    lv_process_identity process;  /* hosting process; required for ALIVE */
    uint64_t endpoint_id;         /* control endpoint/channel identity; 0 if none */
    lv_control_id control;        /* control generation governing the instance */
    uint32_t liveness;            /* lv_recovery_instance_state */
    uint32_t reserved;
    lv_evidence evidence;         /* liveness/fence evidence */
    uint64_t reserved2;
} lv_control_instance;

typedef struct lv_control_governance {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;    /* gate-admitted operation id */
    lv_cell_id actor; /* actor cell */
    uint64_t auth_version; /* non-zero */
    uint64_t control_gen;  /* current control generation */
    lv_evidence evidence;
} lv_control_governance;

/* Common step request for handover and rebuild. Required fields depend on the
 * step (documented at each op); txn_id is 0 for the first step and the
 * returned txn_id for subsequent steps. old/new control generations must be
 * non-zero and new > old; new_control_generation comes from
 * allocate_generation (never reused). instances are the control relationship
 * records; recovery_instances are the corresponding recovery classification
 * inputs (registration anchor/digest/image). pending/anchor/probes are passed
 * to recovery for rebuild_recover. Required fields per step:
 *   handover_prepare:   gov, domain, execution_generation, old/new control
 *                       gen, old/new image commit, old/new endpoint, old/new
 *                       holder, takeover_list_ref/digest (complete list),
 *                       instances (takeover list), required_durability
 *   handover_inner:     gov, txn_id, instances (local confirmations), evidence
 *   handover_transfer:  gov, txn_id, old/new endpoint+holder, evidence
 *                       (receipt/confirmation; unconfirmed keeps old state)
 *   handover_switch:    gov, txn_id, evidence (decision), new holder
 *   handover_release:   gov, txn_id, evidence (independent service +
 *                       responsibilities complete)
 *   handover_abort:     gov, txn_id, evidence (candidate stopped)
 *   rebuild_begin:      gov, domain, execution_generation, old/new control
 *                       gen, old/new image commit, old_endpoint, old holder,
 *                       isolation_ref/isolation_evidence,
 *                       takeover_list_ref/digest (complete registration list),
 *                       instances, required_durability
 *   rebuild_classify:   gov, txn_id, instances (liveness from persistent
 *                       registration + live facts), evidence
 *   rebuild_recover:    gov, txn_id, recovery_instances, pending, anchor,
 *                       probes, evidence, required_durability
 *   rebuild_publish:    gov, txn_id, new_holder, new_endpoint, evidence;
 *                       optional ALLOW_BLOCKED_AFFECTED
 *   rebuild_finish:     gov, txn_id, evidence (new serves independently +
 *                       responsibilities complete)
 *   rebuild_abort:      gov, txn_id, evidence
 */
typedef struct lv_control_step {
    uint32_t struct_size;
    uint32_t flags; /* LV_CONTROL_STEP_FLAG_* */
    lv_control_governance gov;
    uint64_t txn_id;    /* 0 for first step */
    lv_cell_id domain;  /* valid root domain */
    uint64_t execution_generation;
    uint64_t old_control_generation;
    uint64_t new_control_generation;
    const char *old_image_commit;
    const char *new_image_commit;
    const char *takeover_list_ref;    /* persistent registration/takeover list reference; required */
    uint64_t takeover_list_digest;    /* digest of the complete takeover list; non-zero */
    uint64_t old_endpoint_id;
    uint64_t new_endpoint_id;
    lv_process_identity old_holder;
    lv_process_identity new_holder;
    const char *isolation_ref;
    lv_evidence isolation_evidence;
    const lv_control_instance *instances;
    uint32_t instance_count;
    uint32_t reserved0;
    const lv_recovery_instance *recovery_instances;
    uint32_t recovery_instance_count;
    uint32_t reserved1;
    const lv_pending_item *pending;
    uint32_t pending_count;
    uint32_t reserved2;
    const lv_recovery_anchor *anchor;
    const lv_recovery_probe *probes;
    uint32_t probe_count;
    uint32_t required_durability;
    uint32_t reserved3;
    uint32_t reserved4;
    uint32_t reserved5;
    uint32_t reserved6;
    lv_evidence evidence; /* phase-specific confirmations/decision/stop evidence */
    uint64_t reserved7;
} lv_control_step;

/* Control transaction record (handover or rebuild). Counts only advance on
 * the corresponding step; old_command_accepts must stay 0 after switch/fence;
 * kernel_bindings_changed is always 0. */
typedef struct lv_control_txn {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t txn_id; /* assigned; non-zero */
    uint32_t kind;   /* lv_control_txn_kind */
    uint32_t phase;  /* lv_control_phase */
    lv_cell_id domain;
    uint64_t execution_generation;
    uint64_t old_control_generation;
    uint64_t new_control_generation;
    const char *old_image_commit;
    const char *new_image_commit;
    const char *takeover_list_ref;
    uint64_t takeover_list_digest;
    uint64_t old_endpoint_id;
    uint64_t new_endpoint_id;
    lv_process_identity old_holder;
    lv_process_identity new_holder;
    uint32_t instance_count;
    uint32_t alive_instances;
    uint32_t lost_instances;
    uint32_t unverifiable_instances;
    uint32_t blocked_instances;
    uint32_t reauthorized_lost;      /* only lost cells re-authorized via normal gate */
    uint32_t duplicate_task_rejects;
    uint32_t old_command_accepts;    /* must be 0 after fence/switch */
    uint32_t old_command_rejects;
    uint32_t new_command_accepts;
    uint32_t binding_missing;        /* affected instances blocked (never default allow) */
    uint32_t pending_items;
    uint32_t residual_items;
    uint32_t flags_observed;         /* LV_CONTROL_TXN_OBS_* */
    uint32_t reserved;
    const char *isolation_ref;
    lv_evidence isolation_evidence;
    lv_evidence recovery_evidence;
    lv_evidence release_evidence;
    lv_evidence evidence;
    lv_mono_time created_at;
    lv_mono_time updated_at;
    uint64_t reserved2;
} lv_control_txn;

enum {
    LV_CONTROL_TXN_OBS_NONE = 0,
    LV_CONTROL_TXN_OBS_OLD_ISOLATED = 1u << 0,
    LV_CONTROL_TXN_OBS_SURVIVORS_KEPT = 1u << 1,
    LV_CONTROL_TXN_OBS_LOST_REAUTH_ONLY = 1u << 2,
    LV_CONTROL_TXN_OBS_PENDING_RECONCILED = 1u << 3,
    LV_CONTROL_TXN_OBS_KERNEL_BINDINGS_UNCHANGED = 1u << 4,
    LV_CONTROL_TXN_OBS_OLD_RELEASED = 1u << 5,
    LV_CONTROL_TXN_OBS_BLOCKED_AFFECTED = 1u << 6,
    LV_CONTROL_TXN_OBS_RESERVED_MASK = ~0x7Fu
};

/* Current published control state for a realm. At most one generation is
 * published/valid; previous generation is isolated/fenced and released only
 * after the new one serves independently and responsibilities are complete. */
typedef struct lv_control_record {
    uint32_t struct_size;
    uint32_t flags; /* LV_CONTROL_RECORD_FLAG_* */
    uint32_t published; /* 1 iff a unique active control generation is published */
    uint32_t phase; /* current/last txn phase */
    uint64_t txn_id;
    lv_control_id control;
    uint64_t previous_generation;
    lv_cell_id domain;
    uint64_t execution_generation;
    uint64_t endpoint_id;
    lv_process_identity holder;
    const char *image_commit;
    uint64_t image_ref;
    uint32_t old_isolated;
    uint32_t old_released;
    uint32_t alive_instances;
    uint32_t lost_instances;
    uint32_t unverifiable_instances;
    uint32_t blocked_instances;
    uint32_t kernel_bindings_changed; /* always 0 */
    uint32_t reserved;
    lv_mono_time published_at;
    lv_mono_time released_at;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_control_record;

enum {
    LV_CONTROL_RECORD_FLAG_NONE = 0,
    LV_CONTROL_RECORD_FLAG_PUBLISHED = 1u << 0,
    LV_CONTROL_RECORD_FLAG_OLD_ISOLATED = 1u << 1,
    LV_CONTROL_RECORD_FLAG_OLD_RELEASED = 1u << 2,
    LV_CONTROL_RECORD_FLAG_BLOCKED_AFFECTED = 1u << 3,
    LV_CONTROL_RECORD_FLAG_RESERVED_MASK = ~0x0Fu
};

/* Control command admission check. sender is transport-derived; control is
 * the claimed generation; endpoint/target/generation/deadline are compared
 * against the unique published control generation and instance facts. Old
 * generations are rejected after fence/switch; before publish old is accepted
 * only while still current (handover) and rejected after rebuild fence. */
typedef struct lv_control_command {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_control_id control;
    uint64_t endpoint_id;
    lv_process_identity sender;
    lv_op_id op;
    lv_cell_id target;
    uint64_t target_generation;
    uint64_t auth_ref; /* minimal proof reference; 0 if not required by op */
    lv_mono_time deadline;
    uint32_t kind;     /* command kind */
    uint32_t reserved;
} lv_control_command;

enum {
    LV_CONTROL_COMMAND_RESULT_FLAG_NONE = 0,
    LV_CONTROL_COMMAND_RESULT_FLAG_ACCEPTED = 1u << 0,
    LV_CONTROL_COMMAND_RESULT_FLAG_OLD_GENERATION = 1u << 1,
    LV_CONTROL_COMMAND_RESULT_FLAG_NOT_PUBLISHED = 1u << 2,
    LV_CONTROL_COMMAND_RESULT_FLAG_RESERVED_MASK = ~7u
};

typedef struct lv_control_command_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_CONTROL_COMMAND_RESULT_FLAG_* */
    uint32_t accepted; /* 1 iff the command may be processed under the current control generation */
    uint32_t reserved;
    lv_control_id current_control; /* current published control generation */
    lv_err status;
    lv_reason reason;
    const char *detail;
} lv_control_command_result;

typedef struct lv_control_stats {
    uint64_t transactions;
    uint64_t handovers;
    uint64_t rebuilds;
    uint64_t generations_allocated;
    uint64_t published;
    uint64_t old_commands_rejected;
    uint64_t duplicate_tasks_rejected;
    uint64_t regrant_survivors_rejected;
    uint64_t proofs_issued;
    uint64_t proofs_verified;
    uint64_t proof_rejections;
    uint64_t remote_calls;
    uint64_t remote_unknown;
    uint64_t faces;
    uint64_t shm_grants;
    uint64_t shm_revoked;
} lv_control_stats;

/* --------------------------------------------------------------- config/ops */

typedef struct lv_control_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;                /* required */
    uint64_t realm;                 /* non-zero */
    uint64_t boot_generation;       /* non-zero */
    const lv_store_ops *store;      /* required: control generation/records/registration persistence */
    lv_store *store_handle;         /* required */
    const lv_recovery_ops *recovery;/* required for rebuild recovery */
    lv_recovery *recovery_handle;   /* required for rebuild recovery */
    const lv_artifact_ops *artifacts; /* optional; used for LOST instance artifact verification */
    const lv_retire_guard_ops *retire; /* optional: provider/plugin holds survive rebuild; control never drops them */
    uint32_t required_durability;   /* control generation/records durability */
    uint32_t max_instances;         /* 1..LVMPS_CONTROL_MAX_INSTANCES */
    uint32_t max_txns;              /* 1..LVMPS_CONTROL_MAX_TXNS */
    lv_err (*clock)(void *ctx, lv_mono_time *out); /* required */
    void *clock_ctx;
    uint64_t reserved;
} lv_control_config;

typedef struct lv_control lv_control;

/* kplug.control operations (symbol LVMPS_CONTROL_OPS_SYMBOL). No operation
 * publishes two active control generations, accepts old-generation commands
 * after fence/switch, restarts/regrants a surviving task, issues exclusive
 * rights to an UNVERIFIABLE instance, changes kernel bindings, or treats an
 * UNKNOWN remote outcome as zero effect. */
typedef struct lv_control_ops {
    uint32_t api_version; /* LVMPS_CONTROL_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    lv_err (*open)(void *ctx, const lv_control_config *cfg,
                   lv_control **out, lv_diag *diag);
    lv_err (*close)(lv_control *control, lv_diag *diag);

    /* Allocate the next monotonic control generation for the realm. Durable;
     * on failure/unknown no generation is returned (never guess/reuse). */
    lv_err (*allocate_generation)(lv_control *control,
                                  uint64_t *out_generation, lv_diag *diag);

    /* Planned handover (old control alive). Strict phase order; abort only
     * before switch; switch is the single publish point. */
    lv_err (*handover_prepare)(lv_control *control,
                               const lv_control_step *step,
                               lv_control_txn *out, lv_diag *diag);
    lv_err (*handover_inner_stable)(lv_control *control,
                                    const lv_control_step *step,
                                    lv_control_txn *out, lv_diag *diag);
    lv_err (*handover_transfer)(lv_control *control,
                                const lv_control_step *step,
                                lv_control_txn *out, lv_diag *diag);
    lv_err (*handover_switch)(lv_control *control,
                              const lv_control_step *step,
                              lv_control_txn *out, lv_diag *diag);
    lv_err (*handover_release)(lv_control *control,
                               const lv_control_step *step,
                               lv_control_txn *out, lv_diag *diag);
    lv_err (*handover_abort)(lv_control *control,
                             const lv_control_step *step,
                             lv_control_txn *out, lv_diag *diag);

    /* Rebuild (old control dead/unavailable). begin fences/isolates the old
     * generation before anything else; classify computes ALIVE/LOST/
     * UNVERIFIABLE counts; recover runs recovery.h; publish atomically
     * publishes the unique new generation; finish releases old references;
     * abort is pre-publish only. */
    lv_err (*rebuild_begin)(lv_control *control,
                            const lv_control_step *step,
                            lv_control_txn *out, lv_diag *diag);
    lv_err (*rebuild_classify)(lv_control *control,
                               const lv_control_step *step,
                               lv_control_txn *out, lv_diag *diag);
    lv_err (*rebuild_recover)(lv_control *control,
                              const lv_control_step *step,
                              lv_control_txn *out_txn,
                              lv_recovery_report *out_report,
                              lv_diag *diag);
    lv_err (*rebuild_publish)(lv_control *control,
                              const lv_control_step *step,
                              lv_control_txn *out, lv_diag *diag);
    lv_err (*rebuild_finish)(lv_control *control,
                             const lv_control_step *step,
                             lv_control_txn *out, lv_diag *diag);
    lv_err (*rebuild_abort)(lv_control *control,
                            const lv_control_step *step,
                            lv_control_txn *out, lv_diag *diag);

    /* Observation / command admission. */
    lv_err (*get_txn)(const lv_control *control, uint64_t txn_id,
                      lv_control_txn *out, lv_diag *diag);
    lv_err (*get_control)(const lv_control *control,
                          lv_control_record *out, lv_diag *diag);
    lv_err (*list_instances)(const lv_control *control,
                             lv_control_instance *out, uint32_t cap,
                             uint32_t *out_count, lv_diag *diag);
    lv_err (*authorize_command)(const lv_control *control,
                                const lv_control_command *cmd,
                                lv_control_command_result *out,
                                lv_diag *diag);

    /* Remote faces and minimal proofs. */
    lv_err (*register_face)(lv_control *control,
                            const lv_remote_face_spec *spec,
                            lv_remote_face_record *out, lv_diag *diag);
    lv_err (*unregister_face)(lv_control *control, uint64_t face_id,
                              lv_diag *diag);
    lv_err (*resolve_face)(const lv_control *control, uint64_t face_id,
                           lv_remote_face_record *out, lv_diag *diag);
    lv_err (*issue_proof)(lv_control *control,
                          const lv_min_auth_proof *request,
                          lv_min_auth_proof *out, lv_diag *diag);
    lv_err (*verify_proof)(lv_control *control,
                           const lv_min_auth_proof *proof,
                           const lv_channel_frame *frame,
                           const lv_process_identity *sender,
                           lv_min_auth_proof_result *out, lv_diag *diag);
    lv_err (*face_call)(lv_control *control, lv_xproc_channel *channel,
                        const lv_remote_call *call,
                        lv_remote_result *out, lv_diag *diag);
    lv_err (*face_receive)(lv_control *control, lv_xproc_channel *channel,
                           lv_remote_call *out_call,
                           lv_process_identity *out_sender,
                           lv_remote_accept *out_accept, lv_diag *diag);
    lv_err (*face_reply)(lv_control *control, lv_xproc_channel *channel,
                         const lv_remote_result *result, lv_diag *diag);
    lv_err (*query_call)(const lv_control *control, lv_op_id op,
                         lv_remote_result *out, lv_diag *diag);

    /* Shared memory grants. shm_create returns a newly created descriptor
     * (out_fd) to be passed by SCM_RIGHTS; shm_attach validates a received
     * descriptor against an existing grant and returns the updated grant;
     * shm_revoke invalidates the grant generation; shm_close releases the
     * local mapping/descriptor. */
    lv_err (*shm_create)(lv_control *control, const lv_shm_grant *request,
                         lv_shm_grant *out, int32_t *out_fd, lv_diag *diag);
    lv_err (*shm_attach)(lv_control *control, const lv_shm_grant *grant,
                         int32_t fd, lv_shm_grant *out, lv_diag *diag);
    lv_err (*shm_revoke)(lv_control *control, const lv_shm_grant *grant,
                         lv_diag *diag);
    lv_err (*shm_close)(lv_control *control, const lv_shm_grant *grant,
                        lv_diag *diag);

    lv_err (*stats)(const lv_control *control, lv_control_stats *out,
                    lv_diag *diag);
} lv_control_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_PROCESS_H */
