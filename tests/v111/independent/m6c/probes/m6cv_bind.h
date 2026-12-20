/* M6c P06 independent verification: structure-plane input builders (public
 * semantics, documented D-3 registration codec helper declared locally; adapted
 * from the M6b independent verification helpers; never an oracle). */
#ifndef M6CV_BIND_H
#define M6CV_BIND_H

#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/store.h>
#include <stddef.h>
#include <stdint.h>

void m6cv_bind_auth_default(lv_binding_record *r, uint64_t realm, uint64_t domain, uint64_t gen);
void m6cv_bind_disposal_default(lv_binding_record *r, uint64_t realm, uint64_t domain,
                                uint64_t gen, uint64_t issuer_id_hash);
void m6cv_bind_mode_grant(lv_binding_record *r, uint64_t realm, uint64_t domain,
                          uint64_t gen, uint64_t grantor_id_hash);
void m6cv_bind_type_match(lv_binding_record *r, const lv_type_record *type,
                          const lv_cell_id *cell, uint64_t gen);
void m6cv_bind_type_foreign(lv_binding_record *r, const lv_cell_id *cell, uint64_t gen);

/* Documented D-3 instance registration codec (same declared helper M6b used). */
#define M6CV_REG_FORMAT_V1 1u
#define M6CV_STORE_INSTANCE_NAMESPACE "instances"
typedef struct m6cv_registration_artifact {
    const char *name;
    lv_digest digest;
    uint64_t size;
} m6cv_registration_artifact;
typedef struct m6cv_instance_registration {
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
    const m6cv_registration_artifact *artifacts;
    uint32_t artifact_count;
    uint32_t reserved2;
    uint64_t registered_at_ns;
    uint64_t registration_generation;
    const char *registered_by;
} m6cv_instance_registration;

lv_err lvmps_store_registration_encode(const m6cv_instance_registration *rec,
                                       lv_bytes_out *out, lv_diag *diag);

#endif /* M6CV_BIND_H */
