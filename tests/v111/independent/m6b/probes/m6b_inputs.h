/* M6b independent verification: documented input-construction codecs.
 *
 * D-3 instance registration record and D-4 retirement record are versioned
 * implementation records whose byte layout / construction helpers are
 * documented by the M6b implementation reports (lead rulings D-3/D-4). This
 * local header only declares those documented helpers and their public input
 * structs so probes can build valid structure-plane inputs black-box; it does
 * NOT include any implementation-internal header and it is never used as an
 * oracle. Oracle expectations come from D13/T5 and the frozen public headers.
 */
#ifndef M6B_INPUTS_H
#define M6B_INPUTS_H

#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/store.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- D-3 instance registration (store_internal.h documented layout) ---- */
#define M6B_STORE_REGISTRATION_MAGIC "LVMPS-IR"
#define M6B_STORE_REGISTRATION_FORMAT_V1 1u
#define M6B_STORE_INSTANCE_NAMESPACE "instances"

typedef struct m6b_registration_artifact {
    const char *name;
    lv_digest digest;
    uint64_t size;
} m6b_registration_artifact;

typedef struct m6b_instance_registration {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t format;
    uint32_t reserved;
    lv_cell_id cell;
    uint64_t instance_generation;
    const char *instance_name;
    const char *image_repo;
    const char *image_commit;
    uint32_t image_flags;
    uint32_t image_format;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t abi_patch;
    uint32_t codec_version;
    uint32_t type_schema_version;
    const char *manifest_root;
    const char *compat_manifest;
    const char *signature_ref;
    const m6b_registration_artifact *artifacts;
    uint32_t artifact_count;
    uint32_t reserved2;
    uint64_t registered_at_ns;
    uint64_t registration_generation;
    const char *registered_by;
} m6b_instance_registration;

lv_err lvmps_store_registration_encode(const m6b_instance_registration *rec,
                                       lv_bytes_out *out, lv_diag *diag);

/* ---- D-4 retirement record (recovery_internal.h documented helper) ---- */
#define M6B_RETIREMENT_MAGIC "LVMPS-RT"
#define M6B_RETIREMENT_FORMAT_V1 1u
#define M6B_RETIREMENT_PATH_NS "retirement"
#define M6B_RETIREMENT_KIND_TYPE 1u
#define M6B_RETIREMENT_KIND_CHECKER 2u
#define M6B_RETIREMENT_STR_MAX 256u
#define M6B_RETIREMENT_EVIDENCE_MAX 256u
#define M6B_BINDING_CHECKER_ID_MAX 96u

typedef struct m6b_retirement {
    uint32_t kind;
    uint32_t reserved;
    uint64_t generation;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t type_content_hash;
    char checker_id[M6B_BINDING_CHECKER_ID_MAX + 1u];
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t checker_path_class;
    uint64_t checker_content_hash;
    lv_mono_time retired_at;
    char retired_by[M6B_RETIREMENT_STR_MAX];
    char reason[M6B_RETIREMENT_STR_MAX];
    char anchor_commit[65];
    lv_evidence evidence;
    uint8_t evidence_buf[M6B_RETIREMENT_EVIDENCE_MAX];
} m6b_retirement;

void lvmps_recovery_retirement_init(m6b_retirement *rec, uint32_t kind);
void lvmps_recovery_retirement_path(const m6b_retirement *rec, char *name, size_t cap);
lv_err lvmps_recovery_retirement_publish(const lv_store_ops *ops, lv_store *store,
                                         const m6b_retirement *rec,
                                         lv_store_write_result *out, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* M6B_INPUTS_H */
