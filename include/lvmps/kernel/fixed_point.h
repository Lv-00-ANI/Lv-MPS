/* lv-MPS v1.11 public contract: fixed-point mechanisms (arena, handles, clock).
 *
 * Layer: kernel ABI / fixed point. Maturity: M0 target (freeze pending lead review).
 *
 * These mechanisms are not plugins and cannot be replaced or disabled by
 * plugins: bounded memory, identity/generation/mode handles, monotonic clock.
 * They carry no authorization policy, type catalogue or business semantics.
 *
 * Concurrency contract:
 *   - lv_arena instances are single-owner and NOT internally synchronized;
 *     use a per-call or per-instance arena from one thread at a time.
 *   - lv_handle_table operations are linearizable and safe for concurrent use;
 *     no plugin, interpreter or callback is invoked while holding its lock.
 *   - clock reads are safe for concurrent use.
 *
 * Error mapping (see common.h):
 *   invalid arguments / misaligned storage / bad marks -> LV_E_INTERNAL
 *   capacity exhausted or caller storage too small      -> LV_E_ARENA_FULL
 *   stale/invalid/mutated handle token                  -> LV_E_STALE_HANDLE
 *   wrong type tag                                      -> LV_E_TYPE_MISMATCH
 *   actor is not the owner                              -> LV_E_OWNER_MISMATCH
 *   mode escalation / mode mismatch                     -> LV_E_OUT_OF_SCOPE
 */
#ifndef LVMPS_KERNEL_FIXED_POINT_H
#define LVMPS_KERNEL_FIXED_POINT_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------- arena */

#define LVMPS_ARENA_ALIGNMENT 64u
#define LVMPS_ARENA_MIN_SIZE 256u

/* Create a bounded arena inside caller-provided storage. memory must be
 * aligned to LVMPS_ARENA_ALIGNMENT and size >= LVMPS_ARENA_MIN_SIZE. The
 * arena never falls back to heap allocation. */
lv_err lvmps_arena_create(void *memory, size_t size, lv_arena **out);

/* Allocate size bytes aligned to align (power of two, 1..LVMPS_ARENA_ALIGNMENT).
 * On failure *out is unchanged and the arena state is unchanged (strong
 * guarantee). size == 0 returns a valid aligned pointer without consuming
 * space. */
lv_err lvmps_arena_alloc(lv_arena *arena, size_t size, size_t align, void **out);

/* Mark/rewind the call-period boundary. mark returns the current used offset;
 * a mark is valid only for the same arena and while used >= mark. rewind
 * invalidates every pointer allocated after mark. */
size_t lvmps_arena_mark(const lv_arena *arena);
lv_err lvmps_arena_rewind(lv_arena *arena, size_t mark);
size_t lvmps_arena_used(const lv_arena *arena);
size_t lvmps_arena_capacity(const lv_arena *arena);

/* --------------------------------------------------------------- handle table */

typedef struct lv_handle_table lv_handle_table;

typedef struct lv_handle_config {
    uint64_t issuance_domain; /* non-zero */
    uint64_t boot_generation; /* non-zero; must match lvmps_boot_generation() */
    uint64_t pool_epoch;      /* caller-chosen epoch, carried in every token */
    uint32_t capacity;        /* maximum live handles, >= 1 */
    uint32_t reserved;
} lv_handle_config;

/* Create a handle table in arena memory. arena must outlive the table. */
lv_err lvmps_handle_table_create(lv_arena *arena, const lv_handle_config *cfg,
                                 lv_handle_table **out);

/* Issue a fresh root capability. Resource id and generation are assigned by
 * the table; the returned token is the only proof of the issued slot. */
lv_err lvmps_handle_issue(lv_handle_table *table, const lv_handle_spec *spec,
                          lv_handle *out);

/* Derive a child capability from a live parent. The parent link is recorded
 * and the child is marked LV_HANDLE_FLAG_DERIVED. A restricted parent can only
 * derive restricted children (mode escalation -> LV_E_OUT_OF_SCOPE). Retiring
 * a handle invalidates it and all descendants transitively. */
lv_err lvmps_handle_derive(lv_handle_table *table, const lv_handle *parent,
                           const lv_handle_spec *spec, lv_handle *out);

/* Validate a token and return a read-only description (no internal pointers).
 * Every token field participates in validation; a mutated token is stale. */
lv_err lvmps_handle_resolve(lv_handle_table *table, const lv_handle *handle,
                            lv_obj_info *out);

/* Resolve + require expected properties. expected_type == 0 skips the type
 * check; expected_mode == LVMPS_MODE_ANY skips the mode check; actor == NULL
 * skips the owner check. On failure out_diag (if non-NULL) carries the reason. */
lv_err lvmps_handle_require(lv_handle_table *table, const lv_handle *handle,
                            uint32_t expected_type, uint32_t expected_mode,
                            const lv_cell_id *actor, lv_obj_info *out_info,
                            lv_diag *out_diag);

/* Retire a live handle. Retirement is permanent: the token and all derived
 * tokens fail with LV_E_STALE_HANDLE from then on; the slot may be reused with
 * a higher generation and a new resource id. Retiring an already stale handle
 * returns LV_E_STALE_HANDLE and changes nothing. */
lv_err lvmps_handle_retire(lv_handle_table *table, const lv_handle *handle);

/* -------------------------------------------------------------------- clock */

/* Monotonic clock scoped by the process boot generation. ns is non-decreasing
 * within one boot; boot_generation is non-zero and changes across restarts.
 * Reads do not allocate. Failure returns LV_E_INTERNAL and leaves output
 * unchanged. */
lv_err lvmps_clock_mono(lv_mono_time *out);
lv_err lvmps_clock_wall(lv_wall_time *out);

/* Process boot generation; equals the boot_generation returned by
 * lvmps_clock_mono() and is non-zero. */
uint64_t lvmps_boot_generation(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_FIXED_POINT_H */
