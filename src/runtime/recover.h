#ifndef LV_RECOVER_H
#define LV_RECOVER_H
#include "kernel/store_fs.h"
#include "runtime/protocol.h"
/* Cold reconstruction only. The owner supplies fresh instance identity,
 * issuer and remaining quota AFTER fencing the dead writer. One private store
 * per realm. Trusted registration pins the protocol semantics/major and
 * snapshot hash. No previous task, lease, spent quota or execution reference
 * is granted by recovery. Only pure, non-resumable task state may be dropped.
 * Migration checks require a matching cache; crash recovery may regenerate a
 * missing one but never silently overwrites a mismatch. */
typedef enum { LV_VERIFY_MIGRATION, LV_COLD_START } lv_start_mode;
typedef struct {
  bool rebuilt;
  lv_store_cache_diff diff;
} lv_start_report;
lv_err lv_protocols_restore(lv_protocols *system, lv_control token,
                            uint64_t key, uint64_t artifact, lv_store *store,
                            const lv_store_instance *registration,
                            const lv_cell_spec *fresh, lv_start_mode mode,
                            lv_start_report *report, lv_cell **out);
#endif
