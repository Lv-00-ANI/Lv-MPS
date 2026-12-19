/* lv-MPS v1.11 public contract: Stage-0 boot / initial material loading.
 *
 * Layer: kernel ABI / supply primitive + Stage-0 host. Maturity: M0 skeleton
 * (select/verify/load initial/commit/abort/status); A1-A3 candidate checks,
 * old-generation retention and rollback are M6c.
 *
 * Stage-0 is the supervisor/boot host. It selects a trusted commit/tag image,
 * verifies the image (never a working tree), loads the first core kernel
 * plugin(s) through the loader, and only then activates. Initial material is
 * loaded from the trusted image in dependency order and is not proven by the
 * candidate's own rules. M0 records A0 (loadable) only; A1-A3 bits are not set
 * and must not be claimed until M6c implements them.
 *
 * State transitions:
 *   create -> SELECTED
 *   select: SELECTED -> VERIFYING (on failure -> REJECTED)
 *   verify_image: VERIFYING -> STAGING (sets A0; failure -> REJECTED)
 *   load_initial: STAGING (one or more initial plugins; failure -> FAILED)
 *   commit: STAGING -> CHECKED -> COMMITTED -> ACTIVE (requires >= 1 loaded
 *           initial plugin; failure -> REJECTED/FAILED)
 *   abort: any pre-COMMITTED stage -> ABORTED; after COMMITTED -> E_NOT_READY
 */
#ifndef LVMPS_KERNEL_BOOT_H
#define LVMPS_KERNEL_BOOT_H

#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lv_boot lv_boot;

typedef struct lv_boot_config {
    lv_arena *arena;
    lv_cell_core *cells;
    lv_handle_table *handles;
    lv_plugin_loader *loader;
    lv_fault_log *faults;
    const lv_mechanism_table *mechanisms;
    const char *trusted_commit; /* required; image.commit must match exactly */
    uint64_t issuance_domain;   /* non-zero */
    uint32_t flags;             /* must be 0 */
    uint32_t reserved;
} lv_boot_config;

lv_err lvmps_boot_create(const lv_boot_config *cfg, lv_boot **out);

/* Select a ProgramImage. The image commit must equal trusted_commit; the image
 * flag/signature-reference consistency, format, ABI, codec and type-schema
 * versions are checked. Strings in image are borrowed and must remain valid
 * for the boot attempt. On failure stage becomes REJECTED. */
lv_err lvmps_boot_select(lv_boot *boot, const lv_program_image *image,
                         lv_diag *out_diag);

/* Verify the selected image's loadable properties (A0): commit identity,
 * format/ABI/codec/type-schema, dev-unsigned or release-signed reference rule,
 * non-empty artifact list with SHA-256 digests. Does NOT verify signatures.
 * On success stage -> STAGING and checks_passed gains LV_BOOT_CHECK_A0. */
lv_err lvmps_boot_verify_image(lv_boot *boot, lv_diag *out_diag);

/* Load an initial kernel plugin from the verified image. Only allowed in
 * STAGING; role must be LV_PLUGIN_ROLE_KERNEL. On failure stage -> FAILED. */
lv_err lvmps_boot_load_initial(lv_boot *boot, const char *path,
                               const lv_plugin_load_spec *spec,
                               lv_plugin_load_record *out_record,
                               lv_diag *out_diag);

/* Commit the boot attempt: STAGING -> CHECKED -> COMMITTED -> ACTIVE.
 * Requires at least one successfully loaded initial plugin. M0 claims A0 only;
 * A1-A3 are not run or reported. After COMMITTED the attempt cannot be aborted;
 * roll-forward/rollback produce new generations (M6c). */
lv_err lvmps_boot_commit(lv_boot *boot, lv_diag *out_diag);

/* Abort before COMMITTED. Post-commit abort returns LV_E_NOT_READY. */
lv_err lvmps_boot_abort(lv_boot *boot, lv_diag *out_diag);

/* Snapshot the current attempt record. */
lv_err lvmps_boot_status(const lv_boot *boot, lv_boot_attempt *out);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_BOOT_H */
