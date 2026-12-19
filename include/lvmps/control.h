/* lv-MPS v1.11 public contract: embedding/control read-only observation.
 *
 * Layer: control (host/embedding/diagnostics). Maturity: M0 target (freeze pending lead review) (runtime
 * info); control handover and remote control surfaces belong to kplug.control
 * and are M6c/M8.
 *
 * This surface is read-only. It exposes version/build identity and observation
 * data useful to independent verification. It never returns a mutable object
 * that can alter service rights and never changes a verdict. Control-gen
 * handover, old-control rejection and meta-process rebuild are implemented by
 * kplug.control through the gate, not here.
 */
#ifndef LVMPS_CONTROL_H
#define LVMPS_CONTROL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_CONTROL_API_VERSION 1u

enum {
    LV_BUILD_FLAG_NONE = 0,
    LV_BUILD_FLAG_DEV = 1u << 0,      /* development build: no guarantee */
    LV_BUILD_FLAG_UNSIGNED = 1u << 1, /* dev images are force-unsigned */
    LV_BUILD_FLAG_RESERVED_MASK = ~3u
};

/* Runtime identity for embedding/diagnostics. interface_hash is a 64-bit
 * FNV-1a digest of the ABI interface descriptor; it is a compatibility aid,
 * never a security proof or sole basis for trust. */
typedef struct lv_runtime_info {
    lv_versions versions;
    uint64_t interface_hash;
    uint32_t build_flags;
    uint32_t control_api_version; /* LVMPS_CONTROL_API_VERSION */
} lv_runtime_info;

/* Fill runtime info. out must be non-NULL. */
void lvmps_runtime_info(lv_runtime_info *out);

/* Current ABI interface hash (same value as lv_runtime_info.interface_hash). */
uint64_t lvmps_interface_hash(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_CONTROL_H */
