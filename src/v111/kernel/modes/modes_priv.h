/* lv-MPS v1.11 private header: mode service internals (M4).
 *
 * Shared by the sources in src/v111/kernel/modes/. Never included by public headers, user
 * plugins or other kernel plugins. See modes_internal.h for the host-side
 * create/destroy/lifecycle/authority-registry API.
 */
#ifndef LVMPS_MODES_PRIV_H
#define LVMPS_MODES_PRIV_H

#include <lvmps/common.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/auth.h>

#include "../../internal/cell/cell_internal.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_MODES_COMPONENT "lvmps.kernel.modes"
#define LVMPS_MODES_HOOK_ID "kplug.kernel_auth.mode"
#define LVMPS_MODES_HOOK_VERSION 1u
#define LVMPS_MODES_MAGIC UINT64_C(0x4D4F444553563131)
#define LVMPS_MODES_MAX_GRANTS 192u
#define LVMPS_MODES_MAX_AUTHORITIES 32u
#define LVMPS_MODES_MAX_LIFECYCLE 64u
#define LVMPS_MODES_MAX_DOMAINS 32u
#define LVMPS_MODES_MAX_DEPTH 256u
#define LVMPS_MODES_MAX_PROOF LVMPS_BINDING_PROOF_MAX
#define LVMPS_MODES_MAX_COND LVMPS_BINDING_CONDITIONS_MAX
#define LVMPS_MODES_SNAPSHOT_RETRIES 8u

/* Lifecycle block states (monotonic severity; see modes_lifecycle_apply). */
enum {
    MODES_LIFE_NONE = 0,
    MODES_LIFE_STOPPED = 1,
    MODES_LIFE_CLOSED = 2,
    MODES_LIFE_STALE = 3,
    MODES_LIFE_FAILED = 4,
    MODES_LIFE_DESTROYED = 5
};

/* One stored ModeGrant generation. Slots are append-only up to capacity; the
 * newest generation for a logical key is current. rec pointers borrow from
 * proof/cond in the same slot (stable while the slot exists). The f_* scalars
 * mirror the fields the gate hook needs, published under the seqlock seq so
 * the hot path can read without taking the mutex or allocating. */
typedef struct modes_grant_slot {
    _Atomic uint32_t seq;
    _Atomic uint32_t used;
    lv_binding_record rec;
    uint8_t proof[LVMPS_MODES_MAX_PROOF];
    uint8_t cond[LVMPS_MODES_MAX_COND];
    _Atomic uint32_t f_scope;
    _Atomic uint64_t f_realm;
    _Atomic uint64_t f_domain;
    _Atomic uint64_t f_cell_realm;
    _Atomic uint64_t f_cell_instance;
    _Atomic uint64_t f_cell_generation;
    _Atomic uint32_t f_flags;
    _Atomic uint32_t f_mode;
    _Atomic uint64_t f_generation;
    _Atomic uint64_t f_expires_ns;
    _Atomic uint64_t f_boot_generation;
    _Atomic uint64_t f_content_hash;
} modes_grant_slot;

/* Per-instance authority registration (assembly / domain owner). */
typedef struct modes_authority_slot {
    uint8_t used;
    uint32_t kind;
    uint64_t boot_generation;
    uint64_t realm;
    uint64_t domain;
    uint64_t authority_id_hash;
    lv_cell_id authority_cell;
    uint64_t evidence_len;
    uint64_t evidence_digest;
} modes_authority_slot;

/* Per-instance lifecycle block table with lock-free reads for the gate hook. */
typedef struct modes_lifecycle_slot {
    _Atomic uint32_t seq;
    _Atomic uint32_t used;
    _Atomic uint64_t realm;
    _Atomic uint64_t instance;
    _Atomic uint64_t generation;
    _Atomic uint32_t state;
} modes_lifecycle_slot;

/* Root Cell -> externally named domain ID (only for unrestricted root Cells
 * created by cell_add with a DOMAIN-scope grant; a restricted root owns its
 * own instance as its domain). */
typedef struct modes_domain_slot {
    uint8_t used;
    lv_cell_id root;
    uint64_t domain;
} modes_domain_slot;

typedef struct modes_hook_token {
    _Atomic(struct lv_mode_state *) state;
} modes_hook_token;

struct lv_mode_state {
    lv_mode_service_ops ops; /* first member: ops.ctx == state */
    uint64_t magic;
    pthread_mutex_t lock;
    _Atomic uint32_t active;
    uint64_t boot_generation;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_handle_table *handles;
    lv_fault_log *faults;
    lvmps_modes_auth_host host;
    bool has_host;
    modes_hook_token *hook_token;
    modes_grant_slot grants[LVMPS_MODES_MAX_GRANTS];
    modes_authority_slot authorities[LVMPS_MODES_MAX_AUTHORITIES];
    modes_lifecycle_slot lifecycle[LVMPS_MODES_MAX_LIFECYCLE];
    modes_domain_slot domains[LVMPS_MODES_MAX_DOMAINS];
    _Atomic uint64_t grants_issued;
    _Atomic uint64_t grants_revoked;
    _Atomic uint64_t grants_expired;
    _Atomic uint64_t self_grants_denied;
    _Atomic uint64_t plugin_declares_denied;
    _Atomic uint64_t restricted_parent_denied;
    _Atomic uint64_t cells_created_unrestricted;
    _Atomic uint64_t checks;
    _Atomic uint64_t cross_denied;
    _Atomic uint64_t capability_launder_denied;
};

typedef struct lv_mode_state lv_mode_state;

/* Deep copy of a mode grant record with caller-owned proof/condition storage.
 * Pointers in out->rec are redirected into out->proof/out->cond. */
typedef struct modes_record_copy {
    lv_binding_record rec;
    uint8_t proof[LVMPS_MODES_MAX_PROOF];
    uint8_t cond[LVMPS_MODES_MAX_COND];
} modes_record_copy;

/* Lock-free snapshot of the governing grant used by the gate hook. */
typedef struct modes_fast_grant {
    uint32_t state; /* lv_binding_state; ABSENT when found == false */
    uint32_t mode;
    uint32_t key_scope;
    uint32_t flags;
    uint64_t generation;
    uint64_t content_hash;
    uint64_t expires_ns;
    uint64_t boot_generation;
    uint64_t key_domain;
    lv_cell_id key_cell;
} modes_fast_grant;

/* ------------------------------------------------------------------ diag */

static inline lv_err modes_fail(lv_diag *diag, lv_err err, lv_reason reason,
                                const char *location, const char *detail) {
    lvmps_mk_diag_set(diag, err, reason, 0u, LVMPS_MODES_COMPONENT, location);
    if (diag != NULL) {
        diag->detail = detail;
    }
    return err;
}

/* --------------------------------------------------------- shared helpers */

static inline bool modes_state_usable(const lv_mode_state *st) {
    return st != NULL && st->magic == LVMPS_MODES_MAGIC &&
           atomic_load_explicit((_Atomic uint32_t *)&st->active,
                                memory_order_acquire) != 0u;
}

static inline lv_err modes_now(lv_mono_time *out) {
    lv_err err = lvmps_clock_mono(out);
    if (err != LV_OK || out->boot_generation == 0u) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

bool modes_cell_id_eq(lv_cell_id a, lv_cell_id b);
bool modes_cell_id_zero(lv_cell_id a);
bool modes_mode_known(uint32_t mode);
bool modes_key_valid(const lv_binding_key *key);

/* Resolve a cell's CellCore info and root (walking parents). Unknown cell ->
 * LV_E_STALE_HANDLE. Either output pointer may be NULL (out_info is required
 * internally for the root walk; pass non-NULL to receive state/mode). */
lv_err modes_cell_context(lv_mode_state *st, const lv_cell_id *cell,
                          lv_cell_info *out_info, lv_cell_id *out_root);

/* Domain helpers. A root Cell created unrestricted through cell_add carries
 * the externally named domain ID from its DOMAIN-scope grant; every other root
 * owns its own instance as its domain. modes_cell_domain() is the domain
 * identity of a cell (0 for a root without a recorded domain); the root's owned
 * domain is what DOMAIN_OWNER root-path grants must match. */
bool modes_root_recorded_domain(lv_mode_state *st, const lv_cell_id *root,
                                uint64_t *out_domain);
uint64_t modes_root_owned_domain(lv_mode_state *st, const lv_cell_id *root);
uint64_t modes_cell_domain(lv_mode_state *st, const lv_cell_id *cell,
                           const lv_cell_id *root);

/* Lifecycle block helpers. */
uint32_t modes_lifecycle_state_locked(lv_mode_state *st,
                                      const lv_cell_id *cell);
uint32_t modes_lifecycle_state_fast(lv_mode_state *st, const lv_cell_id *cell);
void modes_lifecycle_apply(lv_mode_state *st, const lv_cell_id *cell,
                           uint32_t state);
void modes_lifecycle_error(uint32_t life_state, lv_err *out_err,
                           lv_reason *out_reason, const char **out_detail);

/* Grant lookup (control path). exact: all fields of key match. cell: governing
 * grant of cell (CELL scope first, then DOMAIN scope for domain). Found copies
 * the current generation into out. */
bool modes_grant_current_exact_locked(lv_mode_state *st,
                                      const lv_binding_key *key, uint32_t *idx);
void modes_grant_copy_locked(lv_mode_state *st, uint32_t idx,
                             modes_record_copy *out);
bool modes_grant_lookup_exact_copy(lv_mode_state *st, const lv_binding_key *key,
                                   modes_record_copy *out);
bool modes_grant_lookup_cell_copy(lv_mode_state *st, const lv_cell_id *cell,
                                  uint64_t domain, modes_record_copy *out,
                                  uint32_t *out_scope);
void modes_fast_cell_grant(lv_mode_state *st, const lv_cell_id *cell,
                           const lv_cell_id *root, uint64_t domain,
                           modes_fast_grant *out);
void modes_fast_grant_reset(modes_fast_grant *out);

/* Authority + restricted-parent validation for a MODE_GRANT record.
 *   child_add: validating a creation (cell_add); a derived grant requires a
 *              known unrestricted parent (root creation cannot be derived).
 *   parent_known/parent/parent_id: immediate parent Cell of the subject/child.
 *   subject_domain: derived domain of the subject (child domain for cell_add,
 *              root instance for CELL keys, key.domain for DOMAIN keys).
 *   call_provider: invoke the bound domain auth plugin decide_m4 (grant_issue);
 *              false re-verifies the binding hash/proof/relations only. */
lv_err modes_authority_validate(lv_mode_state *st,
                                const lv_binding_record *rec,
                                const lv_mono_time *now, bool child_add,
                                bool parent_known, const lv_cell_info *parent,
                                const lv_cell_id *parent_id,
                                uint64_t subject_domain, bool call_provider,
                                lv_diag *diag);

/* L0-M4-09 authority-binding revalidation.
 *   modes_plugin_binding_valid: true when rec is not DOMAIN_AUTH_PLUGIN, or
 *     when the current domain AuthBinding still matches the grant's pinned
 *     authority_binding_hash/provider identity/caps and owner proof.
 *   modes_revalidate_one: re-verify the current generation of key (expected
 *     generation). On mismatch it appends a REVOKED generation; *invalidated
 *     is set. Returns true if a current ACTIVE record was examined.
 *   modes_revalidate_all_bindings: scan all current DOMAIN_AUTH_PLUGIN grants
 *     and invalidate the stale ones (used by notify_lifecycle and the host
 *     helper; never called with st->lock held). */
bool modes_plugin_binding_valid(lv_mode_state *st,
                                const lv_binding_record *rec, lv_diag *diag);
bool modes_revalidate_one(lv_mode_state *st, const lv_binding_key *key,
                          uint64_t expected_generation, bool *out_invalidated,
                          lv_diag *diag);
lv_err modes_revalidate_all_bindings(lv_mode_state *st, lv_diag *diag);

/* Cell mode evaluation shared by cell_mode, grant_check(CELL) and (indirectly)
 * the hook. Fills out; counts no stats itself. */
lv_err modes_cell_eval(lv_mode_state *st, const lv_cell_id *cell,
                       const lv_mono_time *now_opt, lv_mode_check_result *out,
                       lv_diag *diag);

/* Boundary operations implemented in modes_boundary.c and referenced by the
 * ops table / hook registration in modes_service.c. */
lv_err modes_cell_add(void *ctx, lv_cell_core *cells, const lv_cell_spec *spec,
                      const lv_binding_key *grant_key,
                      uint64_t grant_generation, lv_cell_id *out_id,
                      lv_diag *diag);
lv_err modes_cell_mode(void *ctx, const lv_cell_id *cell,
                       lv_mode_check_result *out, lv_diag *diag);
lv_err modes_cross_check(void *ctx, const lv_mode_cross_check *request,
                         lv_diag *diag);
lv_err lvmps_mode_gate_evaluate(void *ctx, const lv_gate_request *request,
                                lv_hook_decision *out);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_MODES_PRIV_H */
