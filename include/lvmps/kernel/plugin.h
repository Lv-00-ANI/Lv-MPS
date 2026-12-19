/* lv-MPS v1.11 public contract: kernel C plugin ABI and loader (supply primitive).
 *
 * Layer: kernel ABI (kernel plugins, kernel image). Maturity: M0 target (freeze pending lead review) for
 * load/record/cleanup; dependency-ordered activation and kernel-update
 * replacement are M3/M6c.
 *
 * Kernel plugins are loaded from the trusted kernel image, managed by the
 * kernel authorization plugin and executed as Cells under the same type,
 * ownership, authorization, gate and lifecycle rules as every other Cell.
 * Kernel identity grants no implicit privilege. The loader is a supply
 * primitive: it validates ABI/symbols/metadata and dispatches init/fini; it
 * does not decide authorization policy, type compatibility or business order
 * (those are checked by the meta loader through the gate).
 *
 * Loading:
 *   validate path/role/spec -> dlopen -> resolve lvmps_kernel_plugin_v1 ->
 *   validate descriptor (api version, ABI, id/id_hash, expected id/version,
 *   required mechanisms) -> create Cell -> CREATED->LOADING -> init(env) ->
 *   LOADING->READY. The loader leaves the Cell READY; the meta loader makes it
 *   RUNNING when activation completes. init/fini run without the loader lock.
 *   If init fails, fini is still invoked (init may fail after partial setup);
 *   the Cell is failed and destroyed when cleanup succeeds. If fini fails, the
 *   record keeps the failure (LV_PLUGIN_RECORD_FINI_FAILED) and unload can
 *   retry cleanup; no half-initialized state is reported as success.
 *
 * Unloading:
 *   requires no in-flight admissions and no live children; the Cell is drained
 *   and destroyed; fini failure leaves state UNLOAD_FAILED with the Cell
 *   DRAINED so cleanup can be retried. Unloaded plugins cannot be reused.
 *
 * The user plugin ABI is separate (lvmps/plugin/ headers); user plugins never use
 * this entry point.
 */
#ifndef LVMPS_KERNEL_PLUGIN_H
#define LVMPS_KERNEL_PLUGIN_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/mechanism.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_KERNEL_PLUGIN_API_VERSION 1u
#define LVMPS_KERNEL_PLUGIN_SYMBOL "lvmps_kernel_plugin_v1"

/* Kernel plugin kinds are an extensible registry; M0 ships GENERIC and
 * DECIDER fixtures only. The kind does not confer permission. */
typedef enum lv_kernel_plugin_kind {
    LV_KPLUG_KIND_GENERIC = 0,
    LV_KPLUG_KIND_DECIDER = 1
} lv_kernel_plugin_kind;

typedef enum lv_plugin_role {
    LV_PLUGIN_ROLE_KERNEL = 1,
    LV_PLUGIN_ROLE_USER = 2
} lv_plugin_role;

typedef enum lv_plugin_state {
    LV_PLUGIN_LOADING = 0,
    LV_PLUGIN_ACTIVE = 1,
    LV_PLUGIN_UNLOADING = 2,
    LV_PLUGIN_UNLOAD_FAILED = 3,
    LV_PLUGIN_UNLOADED = 4,
    LV_PLUGIN_FAILED = 5
} lv_plugin_state;

enum {
    LV_PLUGIN_RECORD_NONE = 0,
    LV_PLUGIN_RECORD_FINI_FAILED = 1u << 0,
    LV_PLUGIN_RECORD_RESERVED_MASK = ~1u
};

typedef struct lv_kernel_plugin_env lv_kernel_plugin_env;

typedef struct lv_kernel_plugin_desc {
    uint32_t api_version; /* LVMPS_KERNEL_PLUGIN_API_VERSION */
    uint32_t kind;        /* lv_kernel_plugin_kind */
    uint32_t version;     /* plugin version, non-zero */
    uint32_t flags;       /* must be 0 */
    const char *plugin_id;    /* non-empty, e.g. "kplug.synthetic"; static */
    uint64_t plugin_id_hash;  /* FNV-1a 64 of plugin_id */
    uint32_t abi_major;
    uint32_t abi_minor;
    uint64_t required_mechanisms; /* LV_MECH_* bits required from env */
    const char *const *dependencies; /* optional kernel plugin ids */
    uint32_t dependency_count;
    uint32_t reserved;
    const char *build_id;     /* optional artifact digest/commit, borrowed */
    lv_err (*init)(const lv_kernel_plugin_env *env, void **instance_state);
    lv_err (*fini)(void *instance_state); /* optional; called even after init fail */
} lv_kernel_plugin_desc;

/* Environment passed to init. Pointers are borrowed for the plugin lifetime;
 * kernel plugins must treat the mechanism table as read-only. */
struct lv_kernel_plugin_env {
    uint32_t api_version; /* LVMPS_KERNEL_PLUGIN_API_VERSION */
    uint32_t struct_size;
    lv_cell_id cell;
    lv_arena *arena;     /* plugin instance arena */
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_gate *gate;       /* may be NULL if loader config had none */
    lv_fault_log *faults;/* may be NULL if loader config had none */
    lv_judge *judge;     /* may be NULL */
    const lv_mechanism_table *mechanisms;
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t flags;
};

/* Entry point exported by a kernel plugin .so:
 *   const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void); */
typedef const lv_kernel_plugin_desc *(*lv_kernel_plugin_entry_fn)(void);

typedef struct lv_plugin_loader lv_plugin_loader;

typedef struct lv_plugin_loader_config {
    lv_arena *arena;
    lv_cell_core *cells;
    lv_handle_table *handles;
    lv_gate *gate;              /* optional; NULL means env.gate == NULL */
    lv_fault_log *faults;       /* optional; NULL means env.faults == NULL */
    lv_judge *judge;            /* optional; NULL means env.judge == NULL */
    const lv_mechanism_table *mechanisms; /* required */
    uint64_t issuance_domain;   /* non-zero */
    uint32_t max_plugins;       /* >= 1; load records including failed attempts */
    uint32_t flags;             /* must be 0 */
} lv_plugin_loader_config;

/* Load request. expected_* checks are skipped when zero; expected_id skips the
 * id check when NULL. M0 supports role LV_PLUGIN_ROLE_KERNEL only; USER fails
 * with LV_E_OUT_OF_SCOPE (user plugin loader is M3). cell_max_inflight must be
 * >= 1. parent == {0,0,0} loads as a root Cell. */
typedef struct lv_plugin_load_spec {
    const char *expected_id;
    uint64_t expected_id_hash;
    uint32_t expected_version;
    uint32_t role;
    lv_cell_id parent;
    uint32_t cell_max_inflight;
    uint32_t flags;
    uint64_t cell_quota_units;
    uint32_t reserved;
} lv_plugin_load_spec;

/* Load record. plugin_id is copied into loader-owned storage and remains valid
 * for the loader lifetime (including after unload). */
typedef struct lv_plugin_load_record {
    uint64_t load_id;
    lv_cell_id cell;
    uint64_t plugin_id_hash;
    const char *plugin_id;
    uint32_t plugin_version;
    uint32_t kind;
    uint32_t state;      /* lv_plugin_state */
    uint32_t flags;      /* LV_PLUGIN_RECORD_* */
    lv_err last_error;
    uint32_t reason;     /* lv_reason */
    uint32_t reserved;
} lv_plugin_load_record;

lv_err lvmps_plugin_loader_create(const lv_plugin_loader_config *cfg,
                                  lv_plugin_loader **out);

/* Load and initialize a kernel plugin. On failure a FAILED record is stored
 * (when capacity allows) and out_record is filled if non-NULL; the original
 * error is returned. out_diag (if non-NULL) carries component/version/reason.
 * Loader table full -> LV_E_POOL_FULL and no record. */
lv_err lvmps_plugin_loader_load(lv_plugin_loader *loader, const char *path,
                                const lv_plugin_load_spec *spec,
                                lv_plugin_load_record *out_record,
                                lv_diag *out_diag);

/* Unload by load id. Unknown id -> LV_E_STALE_HANDLE. ACTIVE: drain/invoke
 * fini/destroy; failure -> LV_PLUGIN_UNLOAD_FAILED (retryable). UNLOAD_FAILED:
 * retry fini; success -> UNLOADED. FAILED with FINI_FAILED: retry fini and
 * destroy cell. Other states -> LV_E_NOT_READY. */
lv_err lvmps_plugin_loader_unload(lv_plugin_loader *loader, uint64_t load_id,
                                  lv_diag *out_diag);

/* Read a load record. Unknown load id -> LV_E_STALE_HANDLE. */
lv_err lvmps_plugin_loader_get(const lv_plugin_loader *loader, uint64_t load_id,
                               lv_plugin_load_record *out);

/* Resolve an optional auxiliary exported symbol from a loaded kernel plugin
 * (M1 contract change L0-02). The loader is a supply primitive: it resolves
 * the symbol with dlsym and returns the plugin-owned pointer, valid until the
 * plugin is unloaded; it does not interpret the symbol. M1 uses this for
 * initial material service entry symbols (e.g. lvmps_type_system_ops_v1,
 * lvmps_decider_cic_v1) after the plugin has been loaded.
 *   unknown load id            -> LV_E_STALE_HANDLE
 *   plugin not ACTIVE          -> LV_E_NOT_READY
 *   NULL symbol/out            -> LV_E_INTERNAL
 *   symbol absent              -> LV_E_OUT_OF_SCOPE
 *     (reason MISSING_COVERAGE) */
lv_err lvmps_plugin_loader_resolve(lv_plugin_loader *loader, uint64_t load_id,
                                   const char *symbol, void **out);

/* Number of load records (including failed attempts). */
lv_err lvmps_plugin_loader_count(const lv_plugin_loader *loader,
                                 uint32_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_PLUGIN_H */
