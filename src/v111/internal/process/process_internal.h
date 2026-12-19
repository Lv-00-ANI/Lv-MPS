/* lv-MPS v1.11 internal contract: cross-process transport and control
 * (M6c). NOT public ABI. Shared by the kernel/process sources, the
 * kplug.control wrapper and the M6c implementation-side tests.
 * ASCII-only. */
#ifndef LVMPS_INTERNAL_PROCESS_H
#define LVMPS_INTERNAL_PROCESS_H

#include <lvmps/kernel/process.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_CONTROL_COMPONENT "lvmps.kernel.control"
#define LVMPS_CONTROL_PLUGIN_ID "kplug.control"

/* Logical frame kinds used by the remote-face call/reply pair. */
#define LVMPS_CONTROL_FRAME_CALL 1u
#define LVMPS_CONTROL_FRAME_REPLY 2u

/* Remote call body carried in lv_channel_frame.payload:
 *   u64 face_id | u32 op_kind | u32 body_flags | payload bytes
 * The frame carries the operation id, target instance/generation, minimal
 * proof reference, deadline and sender scope. */
#define LVMPS_CONTROL_CALL_BODY_HEADER 16u

/* Origin-location stamp used in diagnostics; never part of a decision. */
#define LVMPS_CONTROL_DETAIL_INTERNAL "process.args"

/* Return the local process identity a channel was configured with (for
 * sender scope filling and proof verification against the transport-derived
 * sender). Returns LV_E_INTERNAL on argument errors. */
lv_err lvmps_xproc_local_identity(const lv_xproc_channel *channel,
                                  lv_process_identity *out);

/* Publish a process identity record for the runtime socket path (the same
 * registration listen/connect/accept use). Returns 1 on success. */
int lvmps_xproc_register_identity(const char *socket_path,
                                  const lv_process_identity *id);

/* Canonical takeover list digest (update.h canonical hash inputs): FNV-1a 64
 * over u32 count || sorted-by-(realm,instance,generation) entries:
 * u64 realm || u64 instance || u64 generation || u64 instance_generation ||
 * u64 execution_generation || str image_commit || i64 pid || u64 start_time
 * || u64 boot_generation. The digest covers the complete list; a missing or
 * altered list does not match. */
lv_err lvmps_control_takeover_digest(const lv_control_instance *instances,
                                     uint32_t count, uint64_t *out_digest);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_PROCESS_H */