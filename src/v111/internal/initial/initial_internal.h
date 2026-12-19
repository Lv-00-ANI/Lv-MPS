/* lv-MPS v1.11 internal initial-material helpers (NOT public ABI).
 *
 * Shared by the initial-material module files only:
 *   src/v111/initial/initial_plan.c   (catalogue + plan validation)
 *   src/v111/initial/initial_group.c  (dependency-ordered group load/wiring)
 *
 * This header is included as "internal/initial/initial_internal.h" and must
 * never be included by a public header or by user plugin ABI code.
 */
#ifndef LVMPS_INTERNAL_INITIAL_H
#define LVMPS_INTERNAL_INITIAL_H

#include <lvmps/common.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/plugin.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Component identifiers used in lv_diag.component (static strings). */
#define LVMPS_INITIAL_COMPONENT "kplug.initial"
#define LVMPS_INITIAL_COMPONENT_VERSION 1u

/* The catalogue has eight entries (seven M1 required + reserved boot_update);
 * a validated M1 plan can contain at most the seven available entries. */
#define LVMPS_INITIAL_CATALOG_MAX 8u
#define LVMPS_INITIAL_PLAN_MAX LVMPS_INITIAL_CATALOG_MAX

/* Cell geometry for initial-material kernel plugins. They are kernel material
 * Cells, not user-admitted tasks; max_inflight 1 reflects the single kernel
 * instance per material and quota 1 is the minimal non-zero budget (the M1
 * startup path never admits requests against these Cells). */
#define LVMPS_INITIAL_GROUP_CELL_MAX_INFLIGHT 1u
#define LVMPS_INITIAL_GROUP_CELL_QUOTA_UNITS 1u

/* Record a precise initial-material diagnostic (clears out_diag first) and
 * return err. detail must be a static/borrowed string. */
lv_err lvmps_initial_internal_fail(lv_diag *out_diag, lv_err err,
                                   lv_reason reason, const char *detail);

/* Static catalogue lookup by material id; NULL when the id is unknown. */
const lv_initial_material_desc *lvmps_initial_internal_desc(uint32_t id);

/* Static catalogue entries and count (the same array returned by
 * lvmps_initial_catalog). count is always the full catalogue size. */
const lv_initial_material_desc *lvmps_initial_internal_catalog(
    uint32_t *out_count);

/* Index of a catalogue entry in the static catalogue, or
 * LVMPS_INITIAL_CATALOG_MAX when desc does not belong to it. */
size_t lvmps_initial_internal_index(const lv_initial_material_desc *desc);

#endif /* LVMPS_INTERNAL_INITIAL_H */
