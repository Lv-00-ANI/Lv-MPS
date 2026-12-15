#ifndef LV_OUTBOX_H
#define LV_OUTBOX_H
#include "kernel/recovery.h"
#include "kernel/store_fs.h"
#include "runtime/runtime.h"
/* A slow-path outbound method returns the bytes to send as a pure proposal;
 * it must be declared mutating but cannot also change task state. The owner
 * binds its destination once before issuing grants. A receipt is a nonzero
 * application evidence ID. Zero means unknown; never resend automatically.
 * Operation IDs are permanent, unique per private realm store. */
typedef struct {
  uint64_t operation, generation, owner, destination, disposition, evidence;
  lv_task_ref task;
  uint32_t method, impact;
  lv_resolution resolution;
  lv_value payload;
} lv_delivery;
typedef uint64_t (*lv_deliver_fn)(const lv_delivery *record, void *ctx);
typedef struct {
  lv_store_fs_io *store;
  uint64_t owner, destination, disposition;
  uint32_t impact;
  lv_deliver_fn send, compensate;
  void *ctx;
} lv_route;
/* Store and callbacks must outlive the cell. A route can be reconstructed
 * separately after crash from authenticated owner configuration. */
lv_err lv_cell_route(lv_cell *c, uint32_t method, const lv_route *route);
lv_err lv_cell_deliver(lv_cell *c, const lv_task_ref *r, uint64_t generation,
                       uint32_t method, const lv_value *input,
                       uint64_t operation);
/* Trusted recovery owner only, after isolation of all original writers. */
lv_err lv_delivery_read(lv_store_fs_io *store, uint64_t operation,
                        lv_delivery *out);
typedef lv_err (*lv_pending_fn)(const lv_delivery *pending, void *ctx);
lv_err lv_delivery_pending(lv_store_fs_io *store, lv_pending_fn visit,
                           void *ctx);
/* The owner verifies evidence externally before calling resolve. Conflicting
 * evidence is rejected. Compensation is itself a distinct, one-shot action. */
lv_err lv_delivery_resolve(const lv_route *route, uint64_t operation,
                           lv_resolution resolution, uint64_t evidence);
lv_err lv_delivery_compensate(const lv_route *route, uint64_t operation);
#endif
