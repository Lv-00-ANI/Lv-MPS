/* Independent protocol/group canonical hash model for M3 verification (O1).
 * Implements the canonical byte rules pinned in include/lvmps/protocol.h with
 * probe-local FNV-1a; never calls implementation hash helpers. */
#ifndef M3_PROTO_MODEL_H
#define M3_PROTO_MODEL_H

#include <lvmps/protocol.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t m3_pm_interface_hash(const lv_protocol_definition *def);
uint64_t m3_pm_content_hash(const lv_protocol_definition *def);
uint64_t m3_pm_group_hash(const lv_module_group *group);

#ifdef __cplusplus
}
#endif

#endif /* M3_PROTO_MODEL_H */
