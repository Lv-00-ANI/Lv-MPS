/* lv-MPS v1.11 internal: kernel plugin manifest dependency validation
 * (M10 C6 / WP-07 rework). NOT a public ABI.
 *
 * lvmps_kernel_plugin_manifest() validates its static table before returning
 * it, so a malformed declared dependency set fails closed (LV_E_INTERNAL).
 * The validator is internal so tests can exercise the rejection paths with
 * synthetic manifest entries without mutating the static manifest.
 *
 * Rules enforced (canonical id order is ascending and unique):
 *   - entries non-NULL, count in 1..LVMPS_KPLUG_MANIFEST_MAX;
 *   - entry id non-zero and strictly greater than the previous entry's id;
 *   - dependency_count > 0 requires depends_on != NULL;
 *   - every dependency id is non-zero, strictly earlier than the entry id
 *     (therefore never self and never a future id), present among the earlier
 *     entries, and not repeated within the same entry.
 */
#ifndef LVMPS_INTERNAL_INITIAL_MANIFEST_INTERNAL_H
#define LVMPS_INTERNAL_INITIAL_MANIFEST_INTERNAL_H

#include <lvmps/common.h>
#include <lvmps/kernel/initial.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_KPLUG_MANIFEST_MAX 32u

lv_err lvmps_initial_manifest_validate_dependencies(
    const lv_kernel_plugin_manifest_entry *entries, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_INITIAL_MANIFEST_INTERNAL_H */
