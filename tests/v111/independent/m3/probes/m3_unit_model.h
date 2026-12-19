/* Independent unit canonical hash and reachable-set hash model (O8 / MPS-21).
 * Probe-local FNV-1a; never calls implementation helpers. */
#ifndef M3_UNIT_MODEL_H
#define M3_UNIT_MODEL_H

#include <lvmps/kernel/unit.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct m3_reach_entry {
    const char *unit_id;
    uint64_t unit_version;
    uint64_t content_hash;
} m3_reach_entry;

uint64_t m3_um_content_hash(const lv_unit_declaration *decl);
uint64_t m3_um_reachable_hash(const m3_reach_entry *entries, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* M3_UNIT_MODEL_H */
