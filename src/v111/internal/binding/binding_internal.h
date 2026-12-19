/* lv-MPS v1.11 internal header: binding canonical codec/service helpers (M4).
 *
 * Shared between the binding codec/store (src/v111/kernel/binding) and the
 * kernel default authorization model (src/v111/kernel/auth). Never included
 * by public headers or user plugins. The pure record helpers
 * (lvmps_binding_content_hash/encode/decode/validate) are public
 * (kernel/binding.h); this header only adds key comparison, a small in-memory
 * append-only binding store used for AuthBinding records by the authorization
 * host, and shared diagnostic helpers.
 */
#ifndef LVMPS_INTERNAL_BINDING_H
#define LVMPS_INTERNAL_BINDING_H

#include <lvmps/common.h>
#include <lvmps/kernel/binding.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_BINDING_INTERNAL_MAX_RECORDS 128u

/* Component id used in binding diagnostics. */
#define LVMPS_BINDING_COMPONENT "lvmps.kernel.binding"

/* Shared diagnostic setter (dup of the mechanism helper; kept local so the
 * binding/auth code does not depend on cell internals). */
static inline void lvmps_binding_diag_set(lv_diag *diag, lv_err status,
                                          lv_reason reason,
                                          const char *location,
                                          const char *detail) {
    if (diag == NULL) {
        return;
    }
    lvmps_diag_clear(diag);
    diag->status = status;
    diag->reason = reason;
    diag->component = LVMPS_BINDING_COMPONENT;
    diag->component_version = 1u;
    diag->location = location;
    diag->detail = detail;
}

/* Deep-copy helpers used by the in-memory store. Return LV_OK or
 * LV_E_INTERNAL for NULL. Pointers in the destination are taken from the
 * caller-provided scratch buffers / destination record itself. */
lv_err lvmps_binding_key_check(uint32_t kind, const lv_binding_key *key,
                               lv_diag *diag);
bool lvmps_binding_key_equal(const lv_binding_key *a, const lv_binding_key *b);
bool lvmps_binding_key_all_zero(const lv_binding_key *key);

/* FNV-1a 64 over a NUL-terminated string (len excludes NUL). */
uint64_t lvmps_binding_hash_str(const char *s);

/* In-memory append-only binding store (current generation + history).
 * Generation is assigned by the store: first record 1, each changed content
 * bumps by one; identical active content is idempotent. put/revoke require
 * valid persisted records (request generation 0, hash 0, issued_at 0); they
 * assign those fields from the current clock. */
typedef struct lv_binding_store lv_binding_store;

lv_err lvmps_binding_store_create(lv_binding_store **out);
void lvmps_binding_store_destroy(lv_binding_store *st);

/* Validate and append the record. request->record_generation must be 0,
 * content_hash 0 and issued_at_ns 0 (service request form); the stored record
 * gets generation, issued_at_ns (now->ns or clock when now NULL), content_hash.
 * Identical active content for the key returns the existing record (no new
 * generation); different content, or a revoked current generation, appends
 * generation+1. On failure no record is appended. out is zeroed first and
 * filled on LV_OK. */
lv_err lvmps_binding_store_put(lv_binding_store *st,
                               const lv_binding_record *request,
                               lv_binding_record *out, lv_diag *diag);

/* Current generation for (kind,key), or exact generation when generation != 0.
 * Missing key -> LV_E_NOT_READY/NOT_READY (binding.absent). A corrupt stored
 * record -> LV_E_TYPE_MISMATCH/TYPE_MISMATCH (binding.corrupt); expired/revoked
 * records are returned as LV_OK with out filled (callers evaluate state with
 * lvmps_binding_validate and map binding.expired/binding.revoked). */
lv_err lvmps_binding_store_get(lv_binding_store *st, uint32_t kind,
                               const lv_binding_key *key, uint64_t generation,
                               lv_binding_record *out, lv_diag *diag);

/* Append a REVOKED generation for key. expected_generation 0 = current, else
 * exact CAS (mismatch -> LV_E_CONSTRAINT_CHANGED/BINDING_STALE
 * binding.generation). A missing key -> LV_E_NOT_READY/binding.absent. If the
 * current generation is already revoked this is idempotent (out = current).
 * out (may be NULL) receives the revoked record. Revoker authority is checked
 * by the calling service, not the store. */
lv_err lvmps_binding_store_revoke(lv_binding_store *st, uint32_t kind,
                                  const lv_binding_key *key,
                                  uint64_t expected_generation,
                                  lv_binding_record *out, lv_diag *diag);

/* List current generations of kind. filter NULL = all keys; otherwise exact
 * key. out_count receives the total; fills up to cap entries; cap short ->
 * LV_E_ARENA_FULL with out_count = total. */
lv_err lvmps_binding_store_list(lv_binding_store *st, uint32_t kind,
                                const lv_binding_key *filter,
                                lv_binding_record *out, size_t cap,
                                size_t *out_count, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_BINDING_H */
