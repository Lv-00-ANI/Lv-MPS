/* lv-MPS v1.11: lvmps_control_ops_v1 ops table (kplug.control, M6c).
 * Thin wrappers over the control service implementation (ctx unused; the
 * handle is created per config by open). ASCII-only. */
#include "internal/process/control_internal.h"

#include <stdint.h>

static lv_err op_open(void *ctx, const lv_control_config *cfg, lv_control **out,
                      lv_diag *diag)
{
    (void)ctx;
    return lvmps_control_open(cfg, out, diag);
}
static lv_err op_close(lv_control *control, lv_diag *diag)
{
    return lvmps_control_close(control, diag);
}
static lv_err op_allocate_generation(lv_control *control,
                                     uint64_t *out_generation, lv_diag *diag)
{
    return lvmps_control_allocate_generation(control, out_generation, diag);
}
static lv_err op_handover_prepare(lv_control *control,
                                  const lv_control_step *step,
                                  lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_handover_prepare(control, step, out, diag);
}
static lv_err op_handover_inner_stable(lv_control *control,
                                       const lv_control_step *step,
                                       lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_handover_inner_stable(control, step, out, diag);
}
static lv_err op_handover_transfer(lv_control *control,
                                   const lv_control_step *step,
                                   lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_handover_transfer(control, step, out, diag);
}
static lv_err op_handover_switch(lv_control *control,
                                 const lv_control_step *step,
                                 lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_handover_switch(control, step, out, diag);
}
static lv_err op_handover_release(lv_control *control,
                                  const lv_control_step *step,
                                  lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_handover_release(control, step, out, diag);
}
static lv_err op_handover_abort(lv_control *control,
                                const lv_control_step *step,
                                lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_handover_abort(control, step, out, diag);
}
static lv_err op_rebuild_begin(lv_control *control,
                               const lv_control_step *step,
                               lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_rebuild_begin(control, step, out, diag);
}
static lv_err op_rebuild_classify(lv_control *control,
                                  const lv_control_step *step,
                                  lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_rebuild_classify(control, step, out, diag);
}
static lv_err op_rebuild_recover(lv_control *control,
                                 const lv_control_step *step,
                                 lv_control_txn *out_txn,
                                 lv_recovery_report *out_report, lv_diag *diag)
{
    return lvmps_control_rebuild_recover(control, step, out_txn, out_report, diag);
}
static lv_err op_rebuild_publish(lv_control *control,
                                 const lv_control_step *step,
                                 lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_rebuild_publish(control, step, out, diag);
}
static lv_err op_rebuild_finish(lv_control *control,
                                const lv_control_step *step,
                                lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_rebuild_finish(control, step, out, diag);
}
static lv_err op_rebuild_abort(lv_control *control,
                               const lv_control_step *step,
                               lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_rebuild_abort(control, step, out, diag);
}
static lv_err op_get_txn(const lv_control *control, uint64_t txn_id,
                         lv_control_txn *out, lv_diag *diag)
{
    return lvmps_control_get_txn(control, txn_id, out, diag);
}
static lv_err op_get_control(const lv_control *control,
                             lv_control_record *out, lv_diag *diag)
{
    return lvmps_control_get_control(control, out, diag);
}
static lv_err op_list_instances(const lv_control *control,
                                lv_control_instance *out, uint32_t cap,
                                uint32_t *out_count, lv_diag *diag)
{
    return lvmps_control_list_instances(control, out, cap, out_count, diag);
}
static lv_err op_authorize_command(const lv_control *control,
                                   const lv_control_command *cmd,
                                   lv_control_command_result *out, lv_diag *diag)
{
    return lvmps_control_authorize_command(control, cmd, out, diag);
}
static lv_err op_register_face(lv_control *control,
                               const lv_remote_face_spec *spec,
                               lv_remote_face_record *out, lv_diag *diag)
{
    return lvmps_control_register_face(control, spec, out, diag);
}
static lv_err op_unregister_face(lv_control *control, uint64_t face_id,
                                 lv_diag *diag)
{
    return lvmps_control_unregister_face(control, face_id, diag);
}
static lv_err op_resolve_face(const lv_control *control,
                              uint64_t face_id, lv_remote_face_record *out,
                              lv_diag *diag)
{
    return lvmps_control_resolve_face(control, face_id, out, diag);
}
static lv_err op_issue_proof(lv_control *control,
                             const lv_min_auth_proof *request,
                             lv_min_auth_proof *out, lv_diag *diag)
{
    return lvmps_control_issue_proof(control, request, out, diag);
}
static lv_err op_verify_proof(lv_control *control,
                              const lv_min_auth_proof *proof,
                              const lv_channel_frame *frame,
                              const lv_process_identity *sender,
                              lv_min_auth_proof_result *out, lv_diag *diag)
{
    return lvmps_control_verify_proof(control, proof, frame, sender, out, diag);
}
static lv_err op_face_call(lv_control *control,
                           lv_xproc_channel *channel, const lv_remote_call *call,
                           lv_remote_result *out, lv_diag *diag)
{
    return lvmps_control_face_call(control, channel, call, out, diag);
}
static lv_err op_face_receive(lv_control *control,
                              lv_xproc_channel *channel, lv_remote_call *out_call,
                              lv_process_identity *out_sender,
                              lv_remote_accept *out_accept, lv_diag *diag)
{
    return lvmps_control_face_receive(control, channel, out_call, out_sender,
                                      out_accept, diag);
}
static lv_err op_face_reply(lv_control *control,
                            lv_xproc_channel *channel,
                            const lv_remote_result *result, lv_diag *diag)
{
    return lvmps_control_face_reply(control, channel, result, diag);
}
static lv_err op_query_call(const lv_control *control, lv_op_id op,
                            lv_remote_result *out, lv_diag *diag)
{
    return lvmps_control_query_call(control, op, out, diag);
}
static lv_err op_shm_create(lv_control *control,
                            const lv_shm_grant *request, lv_shm_grant *out,
                            int32_t *out_fd, lv_diag *diag)
{
    return lvmps_control_shm_create(control, request, out, out_fd, diag);
}
static lv_err op_shm_attach(lv_control *control,
                            const lv_shm_grant *grant, int32_t fd,
                            lv_shm_grant *out, lv_diag *diag)
{
    return lvmps_control_shm_attach(control, grant, fd, out, diag);
}
static lv_err op_shm_revoke(lv_control *control,
                            const lv_shm_grant *grant, lv_diag *diag)
{
    return lvmps_control_shm_revoke(control, grant, diag);
}
static lv_err op_shm_close(lv_control *control,
                           const lv_shm_grant *grant, lv_diag *diag)
{
    return lvmps_control_shm_close(control, grant, diag);
}
static lv_err op_stats(const lv_control *control,
                       lv_control_stats *out, lv_diag *diag)
{
    return lvmps_control_stats(control, out, diag);
}

static const lv_control_ops g_control_ops = {
    LVMPS_CONTROL_API_VERSION,
    (uint32_t)sizeof(lv_control_ops),
    NULL,
    op_open,
    op_close,
    op_allocate_generation,
    op_handover_prepare,
    op_handover_inner_stable,
    op_handover_transfer,
    op_handover_switch,
    op_handover_release,
    op_handover_abort,
    op_rebuild_begin,
    op_rebuild_classify,
    op_rebuild_recover,
    op_rebuild_publish,
    op_rebuild_finish,
    op_rebuild_abort,
    op_get_txn,
    op_get_control,
    op_list_instances,
    op_authorize_command,
    op_register_face,
    op_unregister_face,
    op_resolve_face,
    op_issue_proof,
    op_verify_proof,
    op_face_call,
    op_face_receive,
    op_face_reply,
    op_query_call,
    op_shm_create,
    op_shm_attach,
    op_shm_revoke,
    op_shm_close,
    op_stats
};

const lv_control_ops *lvmps_control_ops_v1(void)
{
    return &g_control_ops;
}