/* lv-MPS D13 v1.2: trusted deterministic value-transducer profile.
 * Control faces are for the trusted owner. Only invoke is an execution face;
 * subject is authenticated by the transport, not by a plugin. No implicit I/O,
 * background work, pointers retained by plugins or out-of-band state allowed.
 * Handles and snapshots are local to a live cell. Caller excludes concurrent
 * destruction. All pointer arguments borrowed until return, declarations
 * copied. */
#ifndef LV_RUNTIME_H
#define LV_RUNTIME_H
#include "kernel/constraint.h"
#define LV_VALUE_MAX 1024
#define LV_OP_MAX 16
#define LV_NAME_MAX 64
#define LV_VALUE_ABI 2u

typedef struct {
  size_t len;
  uint8_t bytes[LV_VALUE_MAX];
} lv_value;
/* A method has one required capability bit per ordinal. Target comes from
 * the authority's table, never the caller. Mutation is task-local replacement.
 */
typedef struct {
  char name[LV_NAME_MAX], target[LV_NAME_MAX];
  uint32_t max_in, max_out;
  bool mutates;
} lv_method;
typedef struct {
  char id[LV_NAME_MAX];
  uint32_t major, minor, codec, count;
  uint64_t semantics; /* authority's versioned postcondition identity */
  lv_method methods[LV_OP_MAX];
} lv_definition;
typedef struct {
  lv_value output, next;
} lv_result;
/* init must leave a closable object on partial failure. apply is pure: the
 * only commit point is the runtime's publication of next. A failed fini keeps
 * the instance owned for retry. accept validates canonical state on import. */
typedef struct {
  uint32_t abi;
  const lv_definition *definition;
  lv_err (*init)(void **instance);
  lv_err (*accept)(void *instance, const lv_value *state);
  lv_err (*apply)(void *instance, uint32_t method, const lv_value *input,
                  const lv_value *state, const lv_value *dependency,
                  lv_result *result);
  lv_err (*fini)(void *instance);
} lv_value_plugin;
/* Export const lv_value_plugin lv_mps_value_v2. Python file exports Plugin
 * with definition() classmethod and accept(bytes), apply(int,bytes,bytes,bytes)
 * -> (bytes,bytes), fini()->True. Owner only supplies trusted absolute files.
 */
typedef enum { LV_NATIVE, LV_PYTHON, LV_STATIC } lv_language;
typedef struct {
  lv_language language;
  const char *path;
  const lv_value_plugin *linked;
} lv_source;
typedef struct lv_cell lv_cell;
typedef struct {
  uint64_t realm, instance, issuer, quota;
  const lv_definition *definition;
  const lv_cs *ceiling;
  lv_source source;
  uint32_t max_groups, max_tasks;
} lv_cell_spec;
typedef struct {
  uint64_t realm, instance, issuer, group, subject, revision, quota, expiry_ns;
  const lv_cs *rights;
} lv_grant;
typedef struct {
  uint64_t realm, instance, group, subject, revision, task;
} lv_task_ref;
/* Local service keys are nonzero. A consumer borrows its provider's published
 * state by value. Each task is an independent contribution; parents own
 * children. */
typedef struct {
  uint64_t parent, provides, requires, mask;
  lv_value initial;
} lv_plan;
typedef struct {
  lv_state state;
  uint64_t generation, started, committed, inflight, used, live_tasks;
} lv_cell_view;
typedef struct {
  lv_state state;
  uint64_t desired, committed, retiring, cycle;
  lv_value value;
} lv_task_view;
/* Bad shapes => E_TYPE_MISMATCH, absent evidence => E_UNJUDGED, stale
 * generations => E_STALE_HANDLE. create may return a cleanup-only cell after
 * failed fini. close never frees until all outstanding responsibilities settle.
 */
lv_err lv_cell_create(const lv_cell_spec *spec, lv_cell **out);
lv_err lv_cell_close(lv_cell **cell);
lv_err lv_cell_status(lv_cell *cell, lv_cell_view *out);
lv_err lv_cell_bind(lv_cell *cell, const lv_grant *grant, uint64_t previous);
lv_err lv_cell_spawn(lv_cell *cell, const lv_task_ref *ref,
                     const lv_plan *plan);
lv_err lv_cell_stop(lv_cell *cell, const lv_task_ref *ref);
lv_err lv_cell_task(lv_cell *cell, uint64_t task, lv_task_view *out);
/* Cost is one successful invocation. Rejections and failed pure proposals
 * do not consume quota or modify out. One callback in flight per cell. */
lv_err lv_cell_invoke(lv_cell *cell, const lv_task_ref *ref,
                      uint64_t generation, uint32_t method,
                      const lv_value *input, lv_value *out);
/* prepare closes admission, fence validates task states on the new instance.
 * No trial effects before commit. Abort preserves latest grants. Once decided,
 * retire is retriable separately; stale commands cannot reverse the decision.
 */
lv_err lv_cell_prepare(lv_cell *cell, uint64_t generation,
                       const lv_source *source);
lv_err lv_cell_fence(lv_cell *cell, uint64_t generation);
lv_err lv_cell_decide(lv_cell *cell, uint64_t generation, bool commit);
lv_err lv_cell_retire(lv_cell *cell);
/* Process owner only; never finalizes a borrowed external interpreter. */
lv_err lv_runtime_python_shutdown(void);
#endif
