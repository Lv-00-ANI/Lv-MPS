#ifndef LVMPS_PROBE_PORT_H
#define LVMPS_PROBE_PORT_H

/*
 * M0 independent verification port (semantic seam).
 *
 * Probes in tests/v111/independent/probes/ talk ONLY to this port and public
 * headers. The real adapter (port/real_adapter.c, added once include/lvmps is
 * frozen) maps the public ABI + public error codes onto these operations.
 *
 * port/probe_model.c is an independent reference model used ONLY for:
 *   (a) self-testing the probes' own logic, and
 *   (b) mutation controls proving a probe detects contract violations.
 * A model-backed pass is NOT v1.11 acceptance evidence.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROBE_TEXT_MAX 128

typedef enum {
  PROBE_OK = 0,
  PROBE_EINVAL = 1,
  PROBE_ECAPACITY = 2,
  PROBE_ESTALE = 3,
  PROBE_EMODE = 4,
  PROBE_ETYPE = 5,
  PROBE_EDENIED = 6,
  PROBE_EUNJUDGED = 7,
  PROBE_EFULL = 8,
  PROBE_EBUSY = 9,
  PROBE_ENOTFOUND = 10,
  PROBE_EABI = 11,
  PROBE_EIO = 12,
  PROBE_EINTERNAL = 13,
  PROBE_ENOTSUP = 14,
  PROBE_EFAULT = 15,
  PROBE_EINIT = 16
} probe_rc;

typedef enum {
  PROBE_MODE_RESTRICTED = 1,
  PROBE_MODE_UNRESTRICTED = 2
} probe_mode;

typedef enum {
  PROBE_DEC_ALLOW = 1,
  PROBE_DEC_DENY = 2,
  PROBE_DEC_UNKNOWN = 3
} probe_decision;

const char *probe_rc_name(probe_rc rc);
const char *probe_mode_name(probe_mode m);

/* ---------------------------------------------------------------- arena --- */

typedef struct probe_arena probe_arena;

typedef struct {
  probe_rc (*arena_create)(size_t capacity, probe_arena **out);
  probe_rc (*arena_alloc)(probe_arena *a, size_t size, size_t align, void **out);
  probe_rc (*arena_reset)(probe_arena *a);
  size_t (*arena_used)(const probe_arena *a);
  size_t (*arena_capacity)(const probe_arena *a);
  void (*arena_destroy)(probe_arena *a);
} probe_arena_api;

/* --------------------------------------------------------------- handle --- */

typedef struct probe_handle_table probe_handle_table;

typedef struct {
  uint64_t raw; /* opaque token; 0 is always invalid */
} probe_handle;

typedef struct {
  probe_rc (*handle_table_create)(size_t capacity, probe_handle_table **out);
  probe_rc (*handle_create)(probe_handle_table *t, uint32_t kind, probe_mode mode,
                            void *target, probe_handle *out);
  probe_rc (*handle_resolve)(probe_handle_table *t, probe_handle h,
                             uint32_t expect_kind, probe_mode expect_mode,
                             void **out_target);
  probe_rc (*handle_release)(probe_handle_table *t, probe_handle h);
  size_t (*handle_live_count)(const probe_handle_table *t);
  size_t (*handle_capacity)(const probe_handle_table *t);
  void (*handle_table_destroy)(probe_handle_table *t);
} probe_handle_api;

/* ---------------------------------------------------------------- fault --- */

typedef struct probe_fault_store probe_fault_store;

typedef struct {
  uint64_t id;
  uint32_t mode;      /* probe_mode */
  uint32_t effective; /* 0 = blocked before effect; 1 = effect already happened */
  char kind[PROBE_TEXT_MAX];
  char phase[PROBE_TEXT_MAX];
  char evidence[PROBE_TEXT_MAX];
  uint32_t disposed;  /* 0 = none, 1 = default, 2 = plugin */
} probe_fault_record;

typedef struct {
  probe_rc (*fault_create)(const char *path, size_t capacity,
                           probe_fault_store **out);
  void (*fault_destroy)(probe_fault_store *fs);
  probe_rc (*fault_emit)(probe_fault_store *fs, const probe_fault_record *in,
                         uint64_t *out_id);
  probe_rc (*fault_flush)(probe_fault_store *fs);
  probe_rc (*fault_get)(const probe_fault_store *fs, size_t index,
                        probe_fault_record *out);
  size_t (*fault_count)(const probe_fault_store *fs);
  size_t (*fault_capacity)(const probe_fault_store *fs);
  probe_rc (*fault_reopen)(const char *path, probe_fault_store **out);
} probe_fault_api;

/* ----------------------------------------------------------------- gate --- */

typedef struct probe_gate probe_gate;

typedef struct {
  const char *op;
  probe_handle target;
  probe_mode mode;
  uint32_t cost;
} probe_request;

/*
 * Decider hook: called for a request. Returns ALLOW / DENY / UNKNOWN.
 * Implementations must NOT hold the gate lock while invoking this hook.
 * A NULL decider means "fail closed" (deny).
 */
typedef probe_decision (*probe_decide_fn)(void *ctx, const probe_request *req,
                                          const char **reason);

/*
 * Effect callback: invoked exactly once by gate_commit() for a committed
 * ticket. Returns 0 on success, non-zero on effect failure. The gate must not
 * hold its internal lock while this runs (reentrancy / concurrent begin must
 * complete).
 */
typedef int (*probe_effect_fn)(void *ctx, uint64_t ticket,
                               const probe_request *req);

typedef struct {
  probe_rc (*gate_create)(size_t quota, probe_gate **out);
  void (*gate_destroy)(probe_gate *g);
  void (*gate_set_decider)(probe_gate *g, probe_decide_fn fn, void *ctx);
  probe_rc (*gate_set_fault_store)(probe_gate *g, probe_fault_store *fs);
  /* Decision + quota reservation in one atomic commit. */
  probe_rc (*gate_begin)(probe_gate *g, const probe_request *req,
                         uint64_t *out_ticket);
  /* One-shot commit; invokes effect exactly once; returns effect's rc. */
  probe_rc (*gate_commit)(probe_gate *g, uint64_t ticket, probe_effect_fn effect,
                          void *effect_ctx);
  /* Abort a RESERVED ticket (only before commit). */
  probe_rc (*gate_abort)(probe_gate *g, uint64_t ticket);
  /* Settle a COMMITTED ticket (release reservation); exactly once. */
  probe_rc (*gate_settle)(probe_gate *g, uint64_t ticket, probe_rc outcome);
  size_t (*gate_inflight)(const probe_gate *g);
  size_t (*gate_quota)(const probe_gate *g);
  size_t (*gate_available)(const probe_gate *g);
  size_t (*gate_reserved)(const probe_gate *g);
  size_t (*gate_begin_count)(const probe_gate *g);
  size_t (*gate_reject_count)(const probe_gate *g);
  size_t (*gate_decide_count)(const probe_gate *g);
  /* Number of violations whose fault record could not be persisted (e.g.
   * fault store full). Fail-closed must still hold; this is the observable
   * "unrecorded" flag/counter required by P-013 D3 / MPS-52. */
  size_t (*gate_unrecorded)(const probe_gate *g);
} probe_gate_api;

/* --------------------------------------------------------------- loader --- */

typedef struct probe_loader probe_loader;

typedef struct {
  char id[64];
  char version[32];
  char abi[32];
  uint32_t state; /* 0=absent, 1=active */
  uint64_t cell_generation;
} probe_plugin_info;

enum {
  PROBE_PLUGIN_FAIL_INIT = 1u << 0,
  PROBE_PLUGIN_BAD_ABI = 1u << 1,
  PROBE_PLUGIN_NO_METADATA = 1u << 2,
  PROBE_PLUGIN_REPLACE = 1u << 3
};

typedef struct {
  probe_rc (*loader_create)(const char *dir, probe_loader **out);
  void (*loader_destroy)(probe_loader *l);
  probe_rc (*loader_load)(probe_loader *l, const char *artifact_path,
                          const char *plugin_id, const char *version,
                          const char *abi, uint32_t flags);
  probe_rc (*loader_unload)(probe_loader *l, const char *plugin_id);
  size_t (*loader_count)(const probe_loader *l);
  probe_rc (*loader_get)(const probe_loader *l, size_t index,
                         probe_plugin_info *out);
  probe_rc (*loader_get_by_id)(const probe_loader *l, const char *id,
                               probe_plugin_info *out);
} probe_loader_api;

/* ------------------------------------------------------------- registry --- */

typedef struct {
  probe_arena_api arena;
  probe_handle_api handle;
  probe_fault_api fault;
  probe_gate_api gate;
  probe_loader_api loader;
  const char *backend; /* "real-abi" | "model-selftest" */
  /* Model-only mutation switch; real backend ignores / returns EINVAL. */
  probe_rc (*set_mutation)(const char *name);
} probe_api;

/*
 * Returns the selected backend. Probes link either probe_model.o, or
 * real_adapter.o; both provide probe_api_get(). A probe binary is bound to
 * exactly one backend at link time (no runtime selection in acceptance runs).
 */
const probe_api *probe_api_get(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PROBE_PORT_H */
