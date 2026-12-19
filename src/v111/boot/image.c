/* lv-MPS v1.11 ProgramImage validation (Stage-0 supply primitive, M0 A0).
 *
 * A ProgramImage fixes a running instance to (repo, commit, artifact digests,
 * image format, ABI/codec/type-schema versions, manifests, compat declaration,
 * signature reference). This translation unit implements the record-level
 * checks used by Stage-0 select/verify:
 *   - commit identity must equal the operator's trusted commit exactly; no
 *     working tree is consulted and no git object is loaded here;
 *   - dev images are forced unsigned (LV_IMAGE_FLAG_DEV_UNSIGNED and no
 *     signature reference); release images require LV_IMAGE_FLAG_RELEASE_SIGNED
 *     and a non-empty signature reference;
 *   - image format, ABI compatibility, codec version and type-schema version
 *     are checked structurally (never by version ordering alone for ABI);
 *   - A0 additionally requires a non-empty artifact list where every artifact
 *     is a relative name with a SHA-256 digest value.
 * The presence of signature_ref is NOT verification: no signature is checked
 * and the reference never implies trust. Trust anchors and signature
 * verification belong to deployment/operator/user policy.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/image.h>

#include "../internal/boot/boot_internal.h"

static bool digest_is_zero(const lv_digest *digest)
{
    size_t i;
    for (i = 0u; i < LVMPS_DIGEST_BYTES; ++i) {
        if (digest->bytes[i] != 0u) {
            return false;
        }
    }
    return true;
}

lv_err lvmps_boot_image_check_base(const lv_program_image *image,
                                   const char *trusted_commit,
                                   lv_diag *out_diag)
{
    bool dev;
    bool release;
    uint32_t host_abi;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (image == NULL || trusted_commit == NULL || trusted_commit[0] == '\0') {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "image or trusted commit argument is missing");
    }
    if (image->commit == NULL || image->commit[0] == '\0') {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "program image commit is missing");
    }

    /* Commit identity: an image that is not pinned to the trusted commit is
     * rejected before any other property is considered. */
    if (strcmp(image->commit, trusted_commit) != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    "image commit is not the trusted commit");
    }

    /* Signature/dev-release profile consistency. Only the flag/reference
     * relationship is checked; signature bytes are never inspected. */
    if ((image->flags & LV_IMAGE_FLAG_RESERVED_MASK) != 0u) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    "image flags contain reserved bits");
    }
    dev = (image->flags & LV_IMAGE_FLAG_DEV_UNSIGNED) != 0u;
    release = (image->flags & LV_IMAGE_FLAG_RELEASE_SIGNED) != 0u;
    if (dev == release) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    "image must be exactly one of dev-unsigned or release-signed");
    }
    if (dev) {
        if (image->signature_ref != NULL) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                        LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                        "dev image must not carry a signature reference");
        }
    } else {
        if (image->signature_ref == NULL || image->signature_ref[0] == '\0') {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                        LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                        "release image requires a non-empty signature reference");
        }
    }

    /* Structural version checks. ABI compatibility is decided from the actual
     * required/provided tuple (same major, provided minor >= required minor);
     * version magnitudes alone never imply compatibility. */
    if (image->image_format != LVMPS_IMAGE_FORMAT_VERSION) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                                    "unsupported image format version");
    }
    host_abi = LVMPS_ABI_CURRENT;
    if (!lvmps_abi_compatible(host_abi,
                              lvmps_abi_pack(image->abi_major, image->abi_minor))) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE,
                                    "image ABI is incompatible with this host ABI");
    }
    if (image->codec_version != LVMPS_CODEC_VERSION) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                                    "unsupported codec version");
    }
    if (image->type_schema_version != LVMPS_TYPE_SCHEMA_VERSION) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                                    "unsupported type-schema version");
    }
    return LV_OK;
}

lv_err lvmps_boot_image_check_artifacts(const lv_program_image *image,
                                        lv_diag *out_diag)
{
    uint32_t i;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (image == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "image argument is missing");
    }
    if (image->artifacts == NULL || image->artifact_count == 0u) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                    LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                                    "image artifact list is empty");
    }
    for (i = 0u; i < image->artifact_count; ++i) {
        const lv_artifact *artifact = &image->artifacts[i];

        if (artifact->name == NULL || artifact->name[0] == '\0') {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        "artifact name is missing");
        }
        if (!lvmps_boot_relative_path_ok(artifact->name)) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                        LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                        "artifact name must be relative and must not contain ..");
        }
        if (artifact->digest.algorithm != LVMPS_DIGEST_SHA256 ||
            artifact->digest.reserved != 0u) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        "artifact digest must be a plain SHA-256 digest");
        }
        if (digest_is_zero(&artifact->digest)) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_STAGE0,
                                        LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                                        "artifact digest value is missing");
        }
    }
    return LV_OK;
}
