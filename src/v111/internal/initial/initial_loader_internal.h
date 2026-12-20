/* lv-MPS v1.11 internal: boot loader record enumeration for the kernel plugin
 * manifest (M10 C6 / WP-07). NOT a public ABI.
 *
 * The public kernel/plugin.h surface exposes get-by-load-id and count but not
 * enumeration of every record. The kernel plugin manifest snapshot must
 * enumerate ALL real loader records (ACTIVE, FAILED, UNLOADED and attempts in
 * progress) without loading or unloading anything. The boot loader implements
 * this single internal accessor; it is declared here and only used by the
 * kernel/initial manifest implementation.
 *
 * Contract:
 *   - loader/out_count NULL, or out NULL with cap != 0 -> LV_E_INTERNAL.
 *   - Fills up to cap records (oldest load_id first) into out; *out_count is
 *     always the total number of used loader records.
 *   - Returns LV_OK when total <= cap (including count-only out==NULL/cap==0),
 *     LV_E_ARENA_FULL when total > cap (cap entries still filled).
 *   - Records are copies of the loader records; plugin_id remains owned by the
 *     loader and valid for the loader lifetime. No plugin callback runs; the
 *     loader mutex is held only while copying.
 */
#ifndef LVMPS_INTERNAL_INITIAL_LOADER_INTERNAL_H
#define LVMPS_INTERNAL_INITIAL_LOADER_INTERNAL_H

#include <lvmps/common.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

lv_err lvmps_initial_loader_snapshot_records(const lv_plugin_loader *loader,
                                             lv_plugin_load_record *out,
                                             uint32_t cap,
                                             uint32_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_INITIAL_LOADER_INTERNAL_H */
