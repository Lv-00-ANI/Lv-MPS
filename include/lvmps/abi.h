/* lv-MPS v1.11 public contract: handles, versioned values, ABI compatibility.
 *
 * Layer: common/abi (shared). Maturity: M0 target (freeze pending lead review) (ABI major 1, minor 0).
 *
 * Struct byte layout is a same-domain, same-ABI-major interface only. It is
 * never a cross-process or cross-version wire format: cross-domain values use
 * the versioned codec (codec_version) and structural validation. Handles are
 * capability tokens; a handle value alone never proves that the underlying
 * right is still valid (the handle table is authoritative).
 */
#ifndef LVMPS_ABI_H
#define LVMPS_ABI_H

#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ----------------------------------------------------------------- handles */

/* Handle identity fields (D13 v1.11 15.1/8.1):
 *   issuance_domain + boot_generation : issuer scope
 *   pool_epoch + resource_id          : resource/table identity
 *   generation                        : per-resource generation (ABA guard)
 *   type                              : opaque type tag (non-zero; registered by kplug.type_system)
 *   mode                              : lv_mode tag; never trust/isolation
 *   flags                             : table-managed flags (bit 0 = DERIVED)
 * All bits participate in token validation: a mutated token is stale. */
typedef struct lv_handle {
    uint64_t issuance_domain;
    uint64_t boot_generation;
    uint64_t pool_epoch;
    uint64_t resource_id;
    uint32_t generation;
    uint32_t type;
    uint32_t mode;
    uint32_t flags;
} lv_handle;

enum {
    LV_HANDLE_FLAG_NONE = 0,
    LV_HANDLE_FLAG_DERIVED = 1u << 0, /* set by the table when issued via derive */
    LV_HANDLE_FLAG_RESERVED_MASK = ~1u
};

/* Issue request. owner must identify an existing execution domain; type must
 * be non-zero; mode must be LV_MODE_RESTRICTED or LV_MODE_UNRESTRICTED; flags
 * must be 0 at issue (DERIVED is set by the table). The table assigns
 * pool_epoch/resource_id/generation; callers never choose them. */
typedef struct lv_handle_spec {
    lv_cell_id owner;
    uint32_t type;
    uint32_t mode;
    uint32_t flags;
    uint32_t reserved;
} lv_handle_spec;

/* Resolved capability description. Contains no internal pointers. parent is
 * the exact parent token when has_parent != 0; parent links make derived
 * rights traceable and allow cascade invalidation. */
typedef struct lv_obj_info {
    lv_cell_id owner;
    uint64_t resource_id;
    uint32_t generation;
    uint32_t type;
    uint32_t mode;
    uint32_t flags;
    uint32_t has_parent;
    uint32_t depth;
    lv_handle parent;
} lv_obj_info;

/* ----------------------------------------------------------------- versions */

/* Version tuple that enters ProgramImage/compat checks. Compatibility is
 * decided from actual dependencies, never from version ordering alone. */
typedef struct lv_versions {
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t abi_patch;
    uint32_t image_format;
    uint32_t codec_version;
    uint32_t type_schema_version;
} lv_versions;

/* Query the running library's version tuple. out must be non-NULL. */
void lvmps_versions(lv_versions *out);

/* Pack/unpack (major, minor) into the packed ABI form. */
uint32_t lvmps_abi_pack(uint32_t major, uint32_t minor);

/* True iff a provider implementing packed ABI 'provider' can serve a consumer
 * requiring packed ABI 'required': same major and provider minor >= required
 * minor. Minor versions are additive; any other difference is incompatible.
 * This is necessary, not sufficient: capability/dependency checks still apply. */
bool lvmps_abi_compatible(uint32_t provider, uint32_t required);

/* ------------------------------------------------------------- value codec */

/* Versioned value reference (D13 v1.11 15.1/15.3). Payload interpretation is
 * codec_version + kind specific; never cast payload bytes to a C struct. */
typedef enum lv_value_kind {
    LV_VALUE_NONE = 0,
    LV_VALUE_BYTES = 1,
    LV_VALUE_INT = 2,
    LV_VALUE_BOOL = 3,
    LV_VALUE_HANDLE = 4,
    LV_VALUE_LIST = 5,
    LV_VALUE_MAP = 6
} lv_value_kind;

typedef struct lv_value_ref {
    uint32_t codec_version; /* LVMPS_CODEC_VERSION for this ABI */
    uint32_t kind;          /* lv_value_kind */
    lv_bytes_in bytes;
} lv_value_ref;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_ABI_H */
