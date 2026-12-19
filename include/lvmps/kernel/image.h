/* lv-MPS v1.11 public contract: ProgramImage and boot attempt records.
 *
 * Layer: kernel ABI / supply primitives. Maturity: M0 target (freeze pending lead review) records; full
 * A0-A3 candidate checks and old-generation retention are M6c. M6b appends
 * release identity records (detached signature reference, canonical release
 * manifest and its hashes). All M0 fields, values and boot rules are unchanged.
 *
 * A ProgramImage fixes a running instance to (repo, commit, artifact digests,
 * image format, ABI/codec/type-schema versions, manifests, compat declaration,
 * signature reference). The kernel never loads an uncommitted working tree and
 * never treats the presence of a signature as trust; signature verification and
 * trust anchors belong to deployment/operator/user policy.
 *
 * Dev images are forced unsigned (LV_IMAGE_FLAG_DEV_UNSIGNED, no signature
 * reference); release images must be reproducible and signed
 * (LV_IMAGE_FLAG_RELEASE_SIGNED, signature reference present). The mechanism
 * validates the flag/reference consistency only; it does not verify signatures.
 *
 * M6b release/development rules (D13 v1.11 12.1/12.3/18.3, P-013 D5):
 *   - Dev artifacts live in a local cache, are forced unsigned, carry no
 *     reproducibility or retention guarantee and never enter the release area.
 *     A dev ProgramImage has LV_IMAGE_FLAG_DEV_UNSIGNED, signature_ref == NULL
 *     and no release manifest; manifest_root may be NULL or a local manifest
 *     reference.
 *   - Release artifacts live in an independent artifact area. A release
 *     ProgramImage has LV_IMAGE_FLAG_RELEASE_SIGNED, a non-empty signature_ref
 *     (opaque reference to a detached signature over the canonical release
 *     manifest), a non-empty manifest_root (the lowercase hex SHA-256
 *     content digest of the canonical release manifest bytes), and an artifact
 *     list equal to the manifest's artifact set (name + SHA-256 digest).
 *     Release publication requires two independent clean-build attestations
 *     with identical artifact digests (reproducibility) before a release
 *     manifest is written; the manifest records
 *     LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE.
 *   - A detached signature signs the canonical release manifest bytes; the
 *     signed value is lv_release_manifest_info.content_digest (SHA-256 of the
 *     full canonical manifest bytes). lv_signature_ref records the scheme/key
 *     reference/locator and that digest. The kernel checks shape and consistency
 *     only: it never verifies the signature, never resolves keys/trust anchors
 *     and never derives trust from presence. Signature verification is
 *     deployment/operator/user policy (MPS-32 external evidence U2/U4).
 *   - compat_manifest is a structure/artifact reference to the compatibility
 *     declaration (actual dependencies, not version ordering); M6c/M6b checks
 *     it, M0 boot only carries it.
 *
 * Release manifest container v1 (canonical bytes, not a C struct; little-endian,
 * no padding, no pointers, no handles; hashes are FNV-1a 64 as in M2 snapshots
 * and are traceability/integrity aids, not cryptographic security; SHA-256 is
 * the content digest used for artifact identity and signing):
 *   Header, 64 bytes:
 *     0..7    magic "LVMPS-RM" (8 bytes, NUL-free)
 *     8..11   format u32 (LVMPS_RELEASE_MANIFEST_FORMAT_V1)
 *     12..15  schema u32 (LVMPS_RELEASE_MANIFEST_SCHEMA_V1)
 *     16..19  flags u32 (LV_RELEASE_MANIFEST_FLAG_*)
 *     20..23  artifact_count u32 (<= LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS)
 *     24..31  payload_len u64 (<= LVMPS_RELEASE_MANIFEST_MAX_BYTES)
 *     32..39  payload_hash u64 = FNV-1a 64(payload)
 *     40..55  reserved (must be zero)
 *     56..63  manifest_hash u64 = FNV-1a 64(header[0..55] || payload)
 *   Payload (exact length payload_len; no trailing bytes):
 *     str repo                 u32 len + bytes (len 0 allowed; relative name/URL
 *                              length <= LVMPS_RELEASE_TEXT_MAX)
 *     str commit               u32 len + bytes; lowercase hex, 40 or 64 chars
 *     u32 image_format, abi_major, abi_minor, abi_patch, codec_version,
 *         type_schema_version (six u32 in this order)
 *     digest recipe_digest     40 bytes: algorithm u32 = LVMPS_DIGEST_SHA256,
 *                              reserved u32 = 0, 32 bytes SHA-256 of the build
 *                              recipe bytes committed in git
 *     digest environment_digest 40 bytes: SHA-256 of the pinned build
 *                              environment/toolchain declaration
 *     u32 artifact_count       must equal the header count
 *     for each artifact, sorted ascending by name bytes (bytewise unsigned),
 *     unique names:
 *       str name               relative artifact name (no leading '/', no '..'
 *                              or '.' component, 1..NAME_MAX bytes)
 *       digest digest          SHA-256 content digest (algorithm 1, reserved 0,
 *                              non-zero 32 bytes)
 *       u64 size               artifact byte size
 *   str = u32 len (bytes, excluding NUL) followed by exactly len bytes; no NUL
 *   terminator, no padding. content_digest = SHA-256 over the full canonical
 *   container bytes (header || payload); it is computed, not stored in the
 *   header, and is the digest a detached signature signs. Decoders reject bad
 *   magic/format/schema, malformed/unsorted/duplicate/oversize fields, hash
 *   mismatch and trailing bytes; they never "repair" a manifest.
 */
#ifndef LVMPS_KERNEL_IMAGE_H
#define LVMPS_KERNEL_IMAGE_H

#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_DIGEST_SHA256 1u
#define LVMPS_DIGEST_BYTES 32u

typedef struct lv_digest {
    uint32_t algorithm; /* LVMPS_DIGEST_SHA256 */
    uint32_t reserved;
    uint8_t bytes[LVMPS_DIGEST_BYTES];
} lv_digest;

typedef struct lv_artifact {
    const char *name; /* relative artifact name, non-empty, borrowed */
    lv_digest digest;
} lv_artifact;

enum {
    LV_IMAGE_FLAG_NONE = 0,
    LV_IMAGE_FLAG_DEV_UNSIGNED = 1u << 0,   /* dev: unsigned, no guarantee */
    LV_IMAGE_FLAG_RELEASE_SIGNED = 1u << 1, /* release: signed, reproducible */
    LV_IMAGE_FLAG_RESERVED_MASK = ~3u
};

/* ProgramImage. Strings/arrays are borrowed and must remain valid for the
 * boot attempt lifetime. signature_ref may be NULL only for dev images. */
typedef struct lv_program_image {
    const char *repo;       /* optional repository identity/path */
    const char *commit;     /* full commit id, required */
    uint32_t image_format;  /* LVMPS_IMAGE_FORMAT_VERSION */
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t abi_patch;
    uint32_t codec_version;       /* LVMPS_CODEC_VERSION */
    uint32_t type_schema_version; /* LVMPS_TYPE_SCHEMA_VERSION */
    const lv_artifact *artifacts;
    uint32_t artifact_count;
    const char *manifest_root;
    const char *compat_manifest;
    const char *signature_ref; /* NULL for dev; opaque reference for release */
    uint32_t flags;            /* LV_IMAGE_FLAG_* */
    uint32_t reserved;
} lv_program_image;

/* Boot state machine (D13 v1.11 5.6/16):
 *   SELECTED -> VERIFYING -> STAGING -> CHECKED -> COMMITTED -> ACTIVE
 *   pre-commit failure -> REJECTED / FAILED; pre-commit abort -> ABORTED.
 * After COMMITTED, only new commits/roll-forward/rollback are possible; the
 * old generation is retained until the new one serves and responsibilities
 * are complete (M6c). */
typedef enum lv_boot_stage {
    LV_BOOT_SELECTED = 0,
    LV_BOOT_VERIFYING = 1,
    LV_BOOT_STAGING = 2,
    LV_BOOT_CHECKED = 3,
    LV_BOOT_COMMITTED = 4,
    LV_BOOT_ACTIVE = 5,
    LV_BOOT_REJECTED = 6,
    LV_BOOT_FAILED = 7,
    LV_BOOT_ABORTED = 8
} lv_boot_stage;

/* A0-A3 check bits (D13 v1.11 5.3). M0 Stage-0 records A0 only; A1-A3 are
 * implemented and claimed by M6c and must not be reported before then. */
enum {
    LV_BOOT_CHECK_A0 = 1u << 0, /* loadable: format/ABI/artifacts present */
    LV_BOOT_CHECK_A1 = 1u << 1, /* self-check runnable */
    LV_BOOT_CHECK_A2 = 1u << 2, /* product satisfies old rules */
    LV_BOOT_CHECK_A3 = 1u << 3, /* not a byte-copy of the old product */
    LV_BOOT_CHECK_MASK = 0x0Fu
};

typedef struct lv_boot_attempt {
    lv_boot_stage stage;
    lv_err last_error;
    lv_reason reason;
    uint32_t checks_passed; /* LV_BOOT_CHECK_* bits actually run and passed */
    uint32_t checks_failed;
    uint32_t flags;
    uint32_t reserved;
    const char *image_commit;
    const char *old_image_commit;
    const char *rules_ref;
    const char *kernel_auth_ref;
    lv_evidence evidence;
    lv_mono_time started_at;
    lv_mono_time updated_at;
} lv_boot_attempt;

/* ==========================================================================
 * M6b release identity: signature reference and release manifest (append-only)
 * ========================================================================== */

#define LVMPS_SIGNATURE_REF_FORMAT_V1 1u
#define LVMPS_SIGNATURE_SCHEME_MAX 64u
#define LVMPS_SIGNATURE_KEY_REF_MAX 256u
#define LVMPS_SIGNATURE_LOCATOR_MAX 512u

enum {
    LV_SIGNATURE_REF_FLAG_NONE = 0,
    LV_SIGNATURE_REF_FLAG_DETACHED = 1u << 0, /* signature is detached over the manifest */
    LV_SIGNATURE_REF_FLAG_RESERVED_MASK = ~1u
};

/* Detached signature reference over the canonical release manifest. scheme,
 * key_ref and locator are opaque, non-empty, bounded identifiers chosen by the
 * release process; key_ref names a key/trust anchor but is NOT a trust
 * decision. signed_digest is the SHA-256 content_digest of the canonical
 * release manifest bytes (algorithm must be LVMPS_DIGEST_SHA256, reserved 0).
 * The mechanism validates only format, bounds, flags and that signed_digest
 * equals the verified manifest's content_digest. It never reads signature
 * bytes, never calls a crypto verifier and never treats presence as trust. */
typedef struct lv_signature_ref {
    uint32_t struct_size;
    uint32_t format;  /* LVMPS_SIGNATURE_REF_FORMAT_V1 */
    uint32_t flags;   /* LV_SIGNATURE_REF_FLAG_* */
    uint32_t reserved;
    const char *scheme;  /* opaque non-empty scheme id, <= SCHEME_MAX */
    const char *key_ref; /* opaque non-empty key/trust-anchor reference */
    const char *locator; /* opaque non-empty detached signature location */
    lv_digest signed_digest; /* SHA-256 of canonical release manifest bytes */
    uint32_t reserved2;
    uint32_t reserved3;
} lv_signature_ref;

#define LVMPS_RELEASE_MANIFEST_FORMAT_V1 1u
#define LVMPS_RELEASE_MANIFEST_SCHEMA_V1 1u
#define LVMPS_RELEASE_MANIFEST_MAGIC "LVMPS-RM"
#define LVMPS_RELEASE_MANIFEST_MAGIC_LEN 8u
#define LVMPS_RELEASE_MANIFEST_HEADER_BYTES 64u
#define LVMPS_RELEASE_MANIFEST_MAX_BYTES (4u * 1024u * 1024u)
#define LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS 256u
#define LVMPS_RELEASE_ARTIFACT_NAME_MAX 256u
#define LVMPS_RELEASE_TEXT_MAX 512u
#define LVMPS_RELEASE_MANIFEST_HEX_LEN 64u /* lowercase hex SHA-256 digest */

enum {
    LV_RELEASE_MANIFEST_FLAG_NONE = 0,
    LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE = 1u << 0, /* backed by two independent clean-build attestations */
    LV_RELEASE_MANIFEST_FLAG_RESERVED_MASK = ~1u
};

/* One released artifact as recorded in a release manifest. name is relative,
 * non-empty and bounded; digest is the SHA-256 of the artifact bytes; size is
 * the artifact byte length. */
typedef struct lv_release_artifact {
    const char *name;
    lv_digest digest;
    uint64_t size;
} lv_release_artifact;

/* In-memory release manifest. It describes the signed content only; the
 * detached signature is an lv_signature_ref referenced by
 * ProgramImage.signature_ref and is not part of the canonical manifest bytes.
 * All pointers are borrowed for the call/operation that consumes the record. */
typedef struct lv_release_manifest {
    uint32_t struct_size;
    uint32_t format; /* LVMPS_RELEASE_MANIFEST_FORMAT_V1 */
    uint32_t schema; /* LVMPS_RELEASE_MANIFEST_SCHEMA_V1 */
    uint32_t flags;  /* LV_RELEASE_MANIFEST_FLAG_* */
    const char *repo;    /* optional repository identity, may be NULL/empty */
    const char *commit;  /* full lowercase hex commit id, required */
    uint32_t image_format;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t abi_patch;
    uint32_t codec_version;
    uint32_t type_schema_version;
    lv_digest recipe_digest;      /* SHA-256 of build recipe bytes in git */
    lv_digest environment_digest; /* SHA-256 of pinned environment declaration */
    const lv_release_artifact *artifacts;
    uint32_t artifact_count;
    uint32_t reserved;
} lv_release_manifest;

/* Computed identity of a canonical release manifest. payload_len/payload_hash
 * and manifest_hash are the FNV-1a 64 values stored in the container header;
 * content_digest is SHA-256 over the full canonical container bytes and is the
 * value a detached signature signs (compare with
 * lv_signature_ref.signed_digest). reserved fields are zero. */
typedef struct lv_release_manifest_info {
    uint32_t struct_size;
    uint32_t format;
    uint32_t schema;
    uint32_t artifact_count;
    uint32_t flags;
    uint32_t reserved;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t manifest_hash;
    lv_digest content_digest;
    uint64_t reserved2;
} lv_release_manifest_info;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_IMAGE_H */
