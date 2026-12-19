/* lv-MPS v1.11 internal header: slot handover (M3, kplug.slots_handover
 * handover part).
 *
 * Shared only between the handover service, the slots service and the
 * kplug.slots_handover wrapper source. Never included by public headers or
 * user plugins. The handover service shares one lv_slots_service with the
 * slots ops of the same plugin instance; lock order is always handover lock
 * then slots lock. Callback functions (revalidate/probe/state export/restore)
 * are never invoked while either lock is held.
 */
#ifndef LVMPS_INTERNAL_HANDOVER_H
#define LVMPS_INTERNAL_HANDOVER_H

#include <lvmps/kernel/handover.h>
#include <lvmps/kernel/plugin.h>

#include "../slots/slots_internal.h"

#include <pthread.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_HANDOVER_COMPONENT "lvmps.kernel.handover"
#define LVMPS_HANDOVER_EVIDENCE_MAX 64u
#define LVMPS_HANDOVER_TEXT_MAX 256u

typedef struct lv_handover_evbuf {
    uint8_t bytes[LVMPS_HANDOVER_EVIDENCE_MAX];
} lv_handover_evbuf;

/* One handover record. Evidence payloads are copied into owned buffers and
 * the lv_evidence.data pointers of the stored records are rebound to those
 * buffers so get()/callback snapshots stay valid for the service lifetime.
 * baseline points to a heap buffer freed at service destroy (or never if the
 * baseline was not frozen). */
typedef struct lv_handover_record {
    uint32_t used;
    uint32_t busy;
    uint32_t phase;
    uint32_t handover_class;
    uint64_t handover_id;
    uint64_t slot_id;
    uint64_t slot_epoch;
    uint64_t old_binding_gen;
    uint64_t new_binding_gen;
    uint64_t restored_binding_gen;
    uint32_t old_provider_kind;
    uint32_t new_provider_kind;
    lv_cell_id old_provider;
    lv_cell_id candidate;
    lv_handover_compat compat;
    lv_handover_evbuf compat_ctrl_ev;
    lv_handover_evbuf compat_add_ev;
    lv_handover_baseline_decl baseline_decl;
    char exclusions[LVMPS_HANDOVER_TEXT_MAX + 1u];
    lv_handover_control prepare_ctl;
    lv_handover_control drain_ctl;
    lv_handover_control fence_ctl;
    lv_handover_control commit_ctl;
    lv_handover_control abort_ctl;
    lv_handover_control retire_ctl;
    lv_handover_evbuf prepare_ctl_ev;
    lv_handover_evbuf drain_ctl_ev;
    lv_handover_evbuf fence_ctl_ev;
    lv_handover_evbuf commit_ctl_ev;
    lv_handover_evbuf abort_ctl_ev;
    lv_handover_evbuf retire_ctl_ev;
    lv_op_id decision_op;
    lv_evidence decision_evidence;
    lv_handover_evbuf decision_ev;
    lv_evidence takeover_evidence;
    lv_handover_evbuf takeover_ev;
    lv_evidence abort_evidence;
    lv_handover_evbuf abort_ev;
    lv_evidence retire_evidence;
    lv_handover_evbuf retire_ev;
    lv_evidence candidate_stopped_evidence;
    lv_handover_evbuf candidate_stopped_ev;
    lv_handover_counts last_counts;
    lv_handover_evbuf last_counts_ev;
    lv_hook_decision last_revalidate;
    lv_handover_evbuf last_reval_ev;
    lv_err last_error;
    uint32_t last_reason;
    uint32_t retire_pending;
    uint32_t baseline_frozen;
    uint64_t residual_items;
    uint64_t cleanup_ref;
    lv_mono_time created_at;
    lv_mono_time drained_at;
    lv_mono_time fenced_at;
    lv_mono_time committed_at;
    lv_mono_time retired_at;
    lv_mono_time aborted_at;
    lv_mono_time updated_at;
    uint8_t *baseline;
    uint64_t baseline_len;
    uint64_t baseline_format;
    uint64_t baseline_digest_algo;
    uint64_t baseline_digest;
} lv_handover_record;

typedef struct lv_handover_service {
    lv_handover_ops ops; /* first member: ops.ctx == this */
    pthread_mutex_t lock;
    uint32_t configured;
    lv_slots_service *slots;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    lv_err (*revalidate)(void *ctx, const lv_handover_info *info,
                         const lv_handover_compat *compat, uint32_t point,
                         lv_hook_decision *out);
    void *revalidate_ctx;
    lv_err (*probe)(void *ctx, const lv_handover_info *info,
                    lv_handover_counts *out);
    void *probe_ctx;
    lv_err (*state_export)(void *ctx, const lv_handover_info *info,
                           lv_bytes_out *out, lv_diag *diag);
    lv_err (*state_restore)(void *ctx, const lv_handover_info *info,
                            lv_bytes_in state, lv_diag *diag);
    void *state_ctx;
    uint32_t cap_handovers;
    uint64_t next_handover_id;
    lv_handover_record *records;
    uint64_t prepared;
    uint64_t drained;
    uint64_t fenced_total;
    uint64_t committed_total;
    uint64_t retired_total;
    uint64_t aborted_total;
    uint64_t isolated_total;
    uint64_t prepare_rejects;
    uint64_t revalidate_rejects;
    uint64_t drain_pending_observations;
    uint64_t abort_rejects;
    uint64_t capacity_rejects;
} lv_handover_service;

typedef struct lv_slots_handover_bundle {
    lv_slots_service *slots;
    lv_handover_service *handover;
} lv_slots_handover_bundle;

/* Combined host entry points called by the kplug.slots_handover wrapper .so.
 * init() creates one slots service and one handover service over the same
 * slots registry; the two ops pointers stay valid until fini(). Both services
 * start unconfigured (their ops.configure must be called). On failure no
 * state is retained. fini() accepts the state returned by init() and frees
 * everything; no callbacks are invoked. */
lv_err lvmps_slots_handover_service_init(const lv_kernel_plugin_env *env,
                                         void **out_state,
                                         lv_slots_ops **out_slots_ops,
                                         lv_handover_ops **out_handover_ops);
void lvmps_slots_handover_service_fini(void *state);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_HANDOVER_H */
