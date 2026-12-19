/* lv-MPS v1.11 internal contract: kplug.control service state (M6c).
 * NOT public ABI. Shared by src/v111/kernel/process/control_core.c and
 * control_remote.c. ASCII-only. */
#ifndef LVMPS_INTERNAL_CONTROL_H
#define LVMPS_INTERNAL_CONTROL_H

#include <lvmps/kernel/process.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/retire.h>

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CTL_COMPONENT "lvmps.kernel.control"
#define CTL_COMPONENT_VERSION 1u
#define CTL_STR_IMAGE 160u
#define CTL_STR_REF 264u
#define CTL_EV_MAX 256u
#define CTL_MAX_CALLS 512u
#define CTL_DETAIL_MAX 128u

typedef struct ctl_inst {
    lv_control_instance v;
    char image_commit[CTL_STR_IMAGE];
    uint8_t ev[CTL_EV_MAX];
} ctl_inst;

typedef struct ctl_txn {
    int used;
    lv_control_txn t;
    char old_image[CTL_STR_IMAGE];
    char new_image[CTL_STR_IMAGE];
    char list_ref[CTL_STR_REF];
    char isolation_ref[CTL_STR_REF];
    uint8_t ev[512];
    uint8_t is_ev[512];
    uint8_t rec_ev[512];
    uint8_t rel_ev[512];
    uint8_t recov_ev[512];
    ctl_inst *insts;
    uint32_t inst_count;
    int recovery_ran;
    uint32_t recovery_state;
    uint32_t report_blocked;
    uint32_t report_pending;
    uint32_t report_residual;
    uint32_t report_alive;
    uint32_t report_rebuilt;
    uint32_t report_auth_state;
    uint32_t report_type_state;
    int blocked_allowed;
} ctl_txn;

typedef struct ctl_face {
    int used;
    lv_remote_face_record rec;
    uint32_t op_kinds[LVMPS_CONTROL_MAX_OP_KINDS];
    uint8_t ev[CTL_EV_MAX];
} ctl_face;

typedef struct ctl_proof {
    int used;
    lv_min_auth_proof p;
    uint8_t ev[LVMPS_PROOF_EVIDENCE_MAX];
} ctl_proof;

typedef struct ctl_call {
    int used;
    lv_op_id op;
    uint64_t face_id;
    uint32_t op_kind;
    uint32_t state;
    uint32_t effect_state;
    uint32_t flags;
    lv_cell_id target;
    uint64_t target_generation;
    uint64_t message_id;
    uint64_t receipt_id;
    uint64_t reply_message_id;
    uint64_t proof_id;
    lv_err status;
    lv_reason reason;
    char detail[CTL_DETAIL_MAX];
    uint8_t ev[CTL_EV_MAX];
    size_t ev_len;
    lv_mono_time observed_at;
} ctl_call;

typedef struct ctl_shm {
    int used;
    int revoked;
    int attached;
    int fd;
    lv_shm_grant g;
} ctl_shm;

struct lv_control {
    lv_control_config cfg;
    pthread_mutex_t lock;
    uint64_t realm;
    uint64_t boot_generation;
    uint64_t writer_id;
    uint64_t last_gen;
    uint64_t max_instances;
    uint64_t max_txns;
    int have_published;
    lv_control_record rec;
    char rec_image[CTL_STR_IMAGE];
    uint64_t next_txn_id;
    uint64_t next_proof_id;
    uint64_t next_receipt_id;
    uint64_t current_policy_version;
    uint64_t current_binding_version;
    int fenced;
    uint64_t fenced_gen;
    ctl_txn txns[LVMPS_CONTROL_MAX_TXNS];
    ctl_face faces[LVMPS_CONTROL_MAX_FACES];
    ctl_proof proofs[LVMPS_CONTROL_MAX_PROOFS];
    ctl_call calls[CTL_MAX_CALLS];
    ctl_shm shms[LVMPS_CONTROL_MAX_SHM];
    lv_control_stats stats;
    uint32_t call_count;
};

/* shared helpers (control_core.c) */
lv_err ctl_fail(lv_diag *diag, lv_err status, lv_reason reason,
                const char *detail);
void ctl_ev_copy(lv_evidence *dst, uint8_t *buf, size_t cap,
                 const lv_evidence *src);
int ctl_now_ns(const lv_control *h, uint64_t *out_ns);
ctl_call *ctl_find_call(lv_control *h, lv_op_id op);
ctl_call *ctl_new_call(lv_control *h);
ctl_proof *ctl_find_proof(lv_control *h, uint64_t proof_id);
ctl_txn *ctl_find_txn(lv_control *h, uint64_t txn_id);
void ctl_fill_result(const ctl_call *c, lv_remote_result *out);


/* implementation entry points (no ctx; wrapped by control_ops.c) */
lv_err lvmps_control_open(const lv_control_config *cfg, lv_control **out, lv_diag *diag);
lv_err lvmps_control_close(lv_control *control, lv_diag *diag);
lv_err lvmps_control_allocate_generation(lv_control *control, uint64_t *out_generation, lv_diag *diag);
lv_err lvmps_control_handover_prepare(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_handover_inner_stable(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_handover_transfer(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_handover_switch(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_handover_release(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_handover_abort(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_rebuild_begin(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_rebuild_classify(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_rebuild_recover(lv_control *control, const lv_control_step *step, lv_control_txn *out_txn, lv_recovery_report *out_report, lv_diag *diag);
lv_err lvmps_control_rebuild_publish(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_rebuild_finish(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_rebuild_abort(lv_control *control, const lv_control_step *step, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_get_txn(const lv_control *control, uint64_t txn_id, lv_control_txn *out, lv_diag *diag);
lv_err lvmps_control_get_control(const lv_control *control, lv_control_record *out, lv_diag *diag);
lv_err lvmps_control_list_instances(const lv_control *control, lv_control_instance *out, uint32_t cap, uint32_t *out_count, lv_diag *diag);
lv_err lvmps_control_authorize_command(const lv_control *control, const lv_control_command *cmd, lv_control_command_result *out, lv_diag *diag);
lv_err lvmps_control_register_face(lv_control *control, const lv_remote_face_spec *spec, lv_remote_face_record *out, lv_diag *diag);
lv_err lvmps_control_unregister_face(lv_control *control, uint64_t face_id, lv_diag *diag);
lv_err lvmps_control_resolve_face(const lv_control *control, uint64_t face_id, lv_remote_face_record *out, lv_diag *diag);
lv_err lvmps_control_issue_proof(lv_control *control, const lv_min_auth_proof *request, lv_min_auth_proof *out, lv_diag *diag);
lv_err lvmps_control_verify_proof(lv_control *control, const lv_min_auth_proof *proof, const lv_channel_frame *frame, const lv_process_identity *sender, lv_min_auth_proof_result *out, lv_diag *diag);
lv_err lvmps_control_face_call(lv_control *control, lv_xproc_channel *channel, const lv_remote_call *call, lv_remote_result *out, lv_diag *diag);
lv_err lvmps_control_face_receive(lv_control *control, lv_xproc_channel *channel, lv_remote_call *out_call, lv_process_identity *out_sender, lv_remote_accept *out_accept, lv_diag *diag);
lv_err lvmps_control_face_reply(lv_control *control, lv_xproc_channel *channel, const lv_remote_result *result, lv_diag *diag);
lv_err lvmps_control_query_call(const lv_control *control, lv_op_id op, lv_remote_result *out, lv_diag *diag);
lv_err lvmps_control_shm_create(lv_control *control, const lv_shm_grant *request, lv_shm_grant *out, int32_t *out_fd, lv_diag *diag);
lv_err lvmps_control_shm_attach(lv_control *control, const lv_shm_grant *grant, int32_t fd, lv_shm_grant *out, lv_diag *diag);
lv_err lvmps_control_shm_revoke(lv_control *control, const lv_shm_grant *grant, lv_diag *diag);
lv_err lvmps_control_shm_close(lv_control *control, const lv_shm_grant *grant, lv_diag *diag);
lv_err lvmps_control_stats(const lv_control *control, lv_control_stats *out, lv_diag *diag);

lv_err ctl_persist_publish(lv_control *h, const lv_control_record *rec, const char *image, lv_diag *diag);
int ctl_str_ok(const char *s, size_t max);
void ctl_txn_free(ctl_txn *t);

const lv_control_ops *lvmps_control_ops_v1(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_CONTROL_H */