/* lv-MPS v1.11 M10 WP-07 independent verification common helpers.
 * Public ABI only; the oracle manifest table is derived independently from
 * P-013 D1, the frozen kernel/initial.h contract and the public ops headers.
 * NOT part of the implementation or of any implementation test fixture. */
#ifndef WP07_COMMON_H
#define WP07_COMMON_H

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/revocation.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/update.h>
#include <lvmps/kernel/type.h>
#include <stddef.h>
#include <stdint.h>

#define WP07_ORACLE_COUNT 25u
#define WP07_REQ_AVAIL ((uint32_t)(LV_KPLUG_MANIFEST_FLAG_REQUIRED | \
                                       LV_KPLUG_MANIFEST_FLAG_AVAILABLE))

typedef struct wp07_oracle_entry {
    uint32_t id;
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_class;
    uint32_t flags;
    const char *artifact;
    const char *ops_symbol;
} wp07_oracle_entry;

extern const wp07_oracle_entry wp07_oracle[WP07_ORACLE_COUNT];

const wp07_oracle_entry *wp07_oracle_find(const char *plugin_id);
uint32_t wp07_oracle_index(const char *plugin_id);
uint32_t wp07_expected_kind(const wp07_oracle_entry *e);
uint64_t wp07_fnv1a64(const char *s, size_t n);
const char *wp07_kplug_dir(void);
const char *wp07_fixture_dir(void);

/* JSON-lines case emitter with expected/checked/pass/fail accounting. */
void wp07_begin(const char *probe, const char *name);
void wp07_failf(const char *fmt, ...);
void wp07_notef(const char *fmt, ...);
void wp07_end(void);
int wp07_finish(const char *probe);

/* Minimal real loader environment built from public ABI only. */
typedef struct wp07_env {
    void *mem;
    size_t mem_size;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_judge *judge;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
} wp07_env;

int wp07_env_init(wp07_env *e, uint32_t max_plugins);
void wp07_env_fini(wp07_env *e);
int wp07_cell_nonzero(const lv_cell_id *cell);
lv_err wp07_load(wp07_env *e, const char *path, const char *expected_id,
                 uint64_t expected_hash, uint32_t expected_version,
                 uint32_t role, lv_plugin_load_record *out_rec,
                 lv_diag *out_diag);
lv_err wp07_load_oracle(wp07_env *e, const wp07_oracle_entry *ent,
                        lv_plugin_load_record *out_rec, lv_diag *out_diag);
int wp07_load_required_except(wp07_env *e, uint32_t skip_a, uint32_t skip_b,
                              uint32_t *out_loaded);
void wp07_unload_all(wp07_env *e);
/* Cross-check a loaded snapshot against loader_get/loader_count and against
 * the independent oracle (id/flags/expected_version/matches/duplicate). */
int wp07_audit_snapshot(wp07_env *e, const lv_kernel_plugin_loaded_entry *snap,
                        uint32_t n, char *why, size_t why_cap);

#endif /* WP07_COMMON_H */