/* lv-MPS v1.11 public contract: artifact area, reproducible build and release.
 *
 * Layer: kernel (artifact/Release supply; provider is the artifact/boot supply
 * or a kernel service exporting LVMPS_ARTIFACT_OPS_SYMBOL; user plugins never
 * replace it). Maturity: M6b contract (pending lead freeze). Not part of the
 * user plugin ABI.
 *
 * D13 v1.11 12.1/12.3/18.3 and P-013 D5 split artifacts into two zones:
 *   - DEV_LOCAL: development outputs in a local cache. Forced unsigned, no
 *     reproducibility or retention guarantee, never admitted to the release
 *     area. Dev builds may be volatile (AT0) and must be reported as such.
 *   - RELEASE: published outputs in an independent artifact area (target
 *     GitHub Releases or an equivalent operator-provided area; transport is
 *     external evidence U2). Artifacts are immutable, content-addressed by
 *     SHA-256 digest and listed in a canonical release manifest; runtime
 *     instances locate artifacts by digest.
 *
 * This service does NOT execute builds, sign or verify signatures, fetch keys,
 * contact a release platform or decide trust. The release process (outside the
 * kernel) builds twice from a clean checkout with pinned environment/time
 * (SOURCE_DATE_EPOCH etc.), records two lv_build_attestation records, signs the
 * canonical release manifest bytes, and supplies a detached lv_signature_ref.
 * The service records/compares the attestations, refuses a release that is not
 * reproducible, writes artifacts + canonical manifest into the release area and
 * checks signature-reference shape/consistency only. signature_verified is
 * ALWAYS 0 and LV_RELEASE_VERIFY_FLAG_UNVERIFIED_SIGNATURE is always reported:
 * signature verification and trust anchors are deployment/operator/user policy
 * (MPS-32 U2/U4). Presence of a signature reference is never trust.
 *
 * Reproducibility rule: at least two independent clean-build runs (distinct
 * non-zero run_id, mode RELEASE, flags CLEAN_TREE | PINNED_ENV | PINNED_TIME)
 * must agree on commit, recipe_digest, environment_digest and on the complete
 * artifact set (name, SHA-256 digest, size; order-insensitive); a release
 * manifest may carry LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE only when this
 * comparison succeeded. Any mismatch or insufficient/duplicate runs means NOT
 * reproducible and release publication is refused (never downgraded to a
 * warning or a dev release).
 *
 * Canonical release manifest bytes: see kernel/image.h (magic "LVMPS-RM",
 * 64-byte header, deterministic payload, FNV-1a 64 payload/manifest hashes and
 * SHA-256 content_digest over the full bytes; that content_digest is what a
 * detached signature signs and what ProgramImage.manifest_root records in
 * lowercase hex). Decoders reject non-canonical/tampered manifests and never
 * repair them.
 *
 * Error mapping (status/reason, stable diag.detail tokens):
 *   bad arguments/struct_size/flags/reserved, malformed commit or digest
 *     fields, duplicate/conflicting artifact names
 *                                             -> LV_E_INTERNAL
 *                                                (artifact.args, artifact.name,
 *                                                 release.args, release.record)
 *   artifact name absolute/escaping (leading '/', '..', '.',
 *     empty component)                        -> LV_E_OUT_OF_SCOPE
 *                                                (artifact.name)
 *   artifact missing (not in zone / path)     -> LV_E_STALE_HANDLE
 *                                                (artifact.missing)
 *   artifact digest mismatch / tampered bytes -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (artifact.digest)
 *   artifact size mismatch                    -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (artifact.size)
 *   immutable name already exists with different content
 *                                             -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (artifact.conflict)
 *   unreadable source / I/O failure           -> LV_E_NOT_READY (artifact.io)
 *   image flags/zone inconsistency (dev vs release, wrong zone)
 *                                             -> LV_E_OUT_OF_SCOPE
 *                                                (artifact.zone, release.dev_image)
 *   output buffer too small                   -> LV_E_ARENA_FULL (out.len=required;
 *                                                release.size, artifact.path_size)
 *   manifest magic                            -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (release.magic)
 *   manifest format/schema unsupported        -> LV_E_TYPE_MISMATCH /
 *                                                VERSION_MISMATCH (release.version)
 *   manifest truncated/trailing/unsorted/duplicate/reserved/oversize
 *                                             -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (release.malformed)
 *   payload_hash/manifest_hash mismatch       -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (release.hash)
 *   manifest commit differs from image        -> LV_E_OUT_OF_SCOPE
 *                                                (release.commit)
 *   manifest versions differ from image       -> LV_E_TYPE_MISMATCH /
 *                                                VERSION_MISMATCH (release.version)
 *   manifest artifact set differs from image / build outputs
 *                                             -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (release.artifacts)
 *   image.manifest_root differs from canonical manifest content digest
 *                                             -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (release.manifest_ref)
 *   release image lacks signature reference   -> LV_E_OUT_OF_SCOPE
 *                                                (release.signature_missing)
 *   signature ref shape / signed_digest mismatch
 *                                             -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (release.signature)
 *   image.signature_ref differs from signature locator
 *                                             -> LV_E_TYPE_MISMATCH /
 *                                                TYPE_MISMATCH (release.signature_ref)
 *   manifest not flagged reproducible / build evidence not reproducible
 *                                             -> LV_E_OUT_OF_SCOPE
 *                                                (release.not_reproducible,
 *                                                 build.not_reproducible)
 *   fewer than two runs or duplicate run_id   -> LV_E_NOT_READY /
 *                                                MISSING_COVERAGE
 *                                                (build.runs_not_independent)
 *   storage durability insufficient (e.g. release publication below AT2)
 *                                             -> LV_E_OUT_OF_SCOPE /
 *                                                MISSING_COVERAGE
 *                                                (store.durability_insufficient)
 *   storage unavailable / write failure       -> LV_E_NOT_READY (store.*)
 *   published but sync/commit result unknown  -> LV_E_NOT_READY /
 *                                                UNKNOWN_OUTCOME
 *                                                (store.sync_unknown;
 *                                                 never reported as success)
 *   LV_OK means the requested artifact/release operation completed at the
 *   required durability, except where an explicit result flag says otherwise
 *   (signature_verified is always 0; signature verification is not an operation
 *   of this service).
 */
#ifndef LVMPS_KERNEL_ARTIFACT_H
#define LVMPS_KERNEL_ARTIFACT_H

#include <lvmps/common.h>
#include <lvmps/kernel/image.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_ARTIFACT_API_VERSION 1u
#define LVMPS_ARTIFACT_OPS_SYMBOL "lvmps_artifact_ops_v1"
#define LVMPS_ARTIFACT_PATH_MAX 1024u
#define LVMPS_BUILD_MIN_RUNS 2u
#define LVMPS_BUILD_MAX_RUNS 8u

/* Stable diag.detail tokens (status/reason are primary). */
#define LVMPS_ARTIFACT_DETAIL_ARGS "artifact.args"
#define LVMPS_ARTIFACT_DETAIL_NAME "artifact.name"
#define LVMPS_ARTIFACT_DETAIL_MISSING "artifact.missing"
#define LVMPS_ARTIFACT_DETAIL_DIGEST "artifact.digest"
#define LVMPS_ARTIFACT_DETAIL_SIZE "artifact.size"
#define LVMPS_ARTIFACT_DETAIL_CONFLICT "artifact.conflict"
#define LVMPS_ARTIFACT_DETAIL_IO "artifact.io"
#define LVMPS_ARTIFACT_DETAIL_ZONE "artifact.zone"
#define LVMPS_ARTIFACT_DETAIL_PATH_SIZE "artifact.path_size"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_ARGS "release.args"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_RECORD "release.record"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_MAGIC "release.magic"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_VERSION "release.version"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_MALFORMED "release.malformed"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_HASH "release.hash"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_COMMIT "release.commit"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_ARTIFACTS "release.artifacts"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_MANIFEST_REF "release.manifest_ref"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_SIZE "release.size"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_DEV_IMAGE "release.dev_image"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE_MISSING "release.signature_missing"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE "release.signature"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_SIGNATURE_REF "release.signature_ref"
#define LVMPS_ARTIFACT_DETAIL_RELEASE_NOT_REPRODUCIBLE "release.not_reproducible"
#define LVMPS_ARTIFACT_DETAIL_BUILD_NOT_REPRODUCIBLE "build.not_reproducible"
#define LVMPS_ARTIFACT_DETAIL_BUILD_RUNS "build.runs_not_independent"
#define LVMPS_ARTIFACT_DETAIL_STORE_DURABILITY "store.durability_insufficient"
#define LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN "store.sync_unknown"

typedef enum lv_artifact_zone {
    LV_ARTIFACT_ZONE_DEV_LOCAL = 1, /* dev local cache: unsigned, no guarantee */
    LV_ARTIFACT_ZONE_RELEASE = 2    /* independent release artifact area */
} lv_artifact_zone;

typedef enum lv_artifact_kind {
    LV_ARTIFACT_KIND_UNSPECIFIED = 0,
    LV_ARTIFACT_KIND_BINARY = 1,
    LV_ARTIFACT_KIND_PLUGIN = 2,
    LV_ARTIFACT_KIND_DATA = 3,
    LV_ARTIFACT_KIND_RECIPE = 4,
    LV_ARTIFACT_KIND_MANIFEST = 5
} lv_artifact_kind;

enum {
    LV_ARTIFACT_RECORD_FLAG_NONE = 0,
    LV_ARTIFACT_RECORD_FLAG_DEV_UNSIGNED = 1u << 0, /* dev zone: forced unsigned, no guarantee */
    LV_ARTIFACT_RECORD_FLAG_RELEASE = 1u << 1,      /* release zone */
    LV_ARTIFACT_RECORD_FLAG_RESERVED_MASK = ~3u
};

/* Stored artifact description. name points to the caller's request name or to
 * service-owned storage and is valid for the call/lifetime documented by the
 * operation; digest is the SHA-256 content digest; size is the byte length. */
typedef struct lv_artifact_record {
    uint32_t struct_size;
    uint32_t zone;  /* lv_artifact_zone */
    uint32_t kind;  /* lv_artifact_kind */
    uint32_t flags; /* LV_ARTIFACT_RECORD_FLAG_* */
    const char *name;
    lv_digest digest;
    uint64_t size;
    uint32_t durability; /* achieved lv_at_level for put; 0 for lookup results */
    uint32_t persisted;  /* 1 only for durable completion (>= AT1); dev AT0 may be 0 */
    uint64_t reserved;
} lv_artifact_record;

/* Put request. Exactly one content source: source_path non-empty (ingest the
 * existing built file) with data.ptr == NULL and data.len == 0, or inline data
 * (data.ptr may be NULL only for a zero-byte artifact). name is relative
 * (validated: no leading '/', no '..'/'.'/empty component, <= NAME_MAX).
 * Immutable content-addressed publication: an existing name with identical
 * digest/size is idempotent; different content is a conflict and never
 * overwrites. DEV_LOCAL accepts required_durability >= AT0 and reports the
 * achieved level (may be volatile, never a guarantee); RELEASE requires
 * required_durability >= AT1. */
typedef struct lv_artifact_put {
    uint32_t struct_size;
    uint32_t zone;
    uint32_t kind;
    uint32_t flags; /* must be 0 */
    const char *name;
    const char *source_path;
    lv_bytes_in data;
    uint32_t required_durability; /* lv_at_level */
    uint32_t reserved;
} lv_artifact_put;

typedef struct lv_artifact_verify_request {
    uint32_t struct_size;
    uint32_t zone;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
    const char *name;               /* optional expected name */
    lv_digest expected_digest;      /* required SHA-256 digest */
    uint64_t expected_size;         /* optional; 0 = size unchecked */
    const char *path;               /* optional explicit local file path */
} lv_artifact_verify_request;

typedef struct lv_artifact_verify_result {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t matched; /* 1 iff digest (and size when given) matched */
    uint32_t reserved;
    lv_digest actual_digest;
    uint64_t actual_size;
    uint64_t reserved2;
} lv_artifact_verify_result;

typedef struct lv_artifact_locate_request {
    uint32_t struct_size;
    uint32_t zone;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
    const char *name; /* optional for release (digest-addressed); required for dev */
    lv_digest digest; /* required SHA-256 content digest */
} lv_artifact_locate_request;

/* Per-image artifact verification result. first_failure_name borrows from the
 * image's artifact array. Counts satisfy matched + missing + mismatched ==
 * artifact_count on completion; on failure the first failing artifact is
 * identified and verification stops (fail closed; never continue to run with a
 * mismatched artifact). */
enum {
    LV_IMAGE_ARTIFACT_RESULT_FLAG_NONE = 0,
    LV_IMAGE_ARTIFACT_RESULT_FLAG_VERIFIED = 1u << 0,
    LV_IMAGE_ARTIFACT_RESULT_FLAG_RESERVED_MASK = ~1u
};

typedef struct lv_image_artifact_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_IMAGE_ARTIFACT_RESULT_FLAG_* */
    uint32_t artifact_count;
    uint32_t matched;
    uint32_t missing;
    uint32_t mismatched;
    uint32_t reserved;
    uint32_t reserved2;
    const char *first_failure_name;
    lv_digest first_failure_expected;
    lv_digest first_failure_actual;
} lv_image_artifact_result;

typedef enum lv_build_mode {
    LV_BUILD_MODE_DEV = 1,
    LV_BUILD_MODE_RELEASE = 2
} lv_build_mode;

enum {
    LV_BUILD_ATTESTATION_FLAG_NONE = 0,
    LV_BUILD_ATTESTATION_FLAG_CLEAN_TREE = 1u << 0,   /* built from a clean checkout of commit */
    LV_BUILD_ATTESTATION_FLAG_PINNED_ENV = 1u << 1,   /* declared toolchain/environment pins applied */
    LV_BUILD_ATTESTATION_FLAG_PINNED_TIME = 1u << 2,  /* SOURCE_DATE_EPOCH / timestamps pinned */
    LV_BUILD_ATTESTATION_FLAG_RESERVED_MASK = ~7u
};

/* One observed build run. The mechanism does not run builds; the build driver
 * (outside the kernel) records what was built from which commit/recipe and
 * environment. run_id is non-zero and distinct across independent runs.
 * artifacts is the complete output set (name, SHA-256, size) and must be
 * non-empty with valid unique names. Reproducibility comparison requires all
 * runs to be mode RELEASE with CLEAN_TREE|PINNED_ENV|PINNED_TIME and identical
 * commit/recipe_digest/environment_digest. */
typedef struct lv_build_attestation {
    uint32_t struct_size;
    uint32_t mode;  /* lv_build_mode */
    uint32_t flags; /* LV_BUILD_ATTESTATION_FLAG_* */
    uint32_t reserved;
    uint64_t run_id;
    const char *commit;
    const char *recipe_ref; /* optional recipe path/name in git */
    lv_digest recipe_digest;
    lv_digest environment_digest;
    const lv_release_artifact *artifacts;
    uint32_t artifact_count;
    uint32_t reserved2;
} lv_build_attestation;

enum {
    LV_REPRO_DIFF_NONE = 0,
    LV_REPRO_DIFF_INPUT = 1,            /* commit/recipe/env/flags/mode differ */
    LV_REPRO_DIFF_ARTIFACT_MISSING = 2, /* artifact in run 0 absent in a later run */
    LV_REPRO_DIFF_ARTIFACT_EXTRA = 3,   /* artifact in a later run absent in run 0 */
    LV_REPRO_DIFF_DIGEST = 4,
    LV_REPRO_DIFF_SIZE = 5
};

enum {
    LV_REPRO_RESULT_FLAG_NONE = 0,
    LV_REPRO_RESULT_FLAG_NOT_REPRODUCIBLE = 1u << 0,
    LV_REPRO_RESULT_FLAG_INPUT_MISMATCH = 1u << 1,
    LV_REPRO_RESULT_FLAG_ARTIFACT_SET_MISMATCH = 1u << 2,
    LV_REPRO_RESULT_FLAG_DIGEST_MISMATCH = 1u << 3,
    LV_REPRO_RESULT_FLAG_INSUFFICIENT_RUNS = 1u << 4,
    LV_REPRO_RESULT_FLAG_RUNS_NOT_INDEPENDENT = 1u << 5,
    LV_REPRO_RESULT_FLAG_RESERVED_MASK = ~0x3Fu
};

/* Comparison result. reproducible == 1 iff >= 2 independent clean runs were
 * compared and every input and artifact (name/digest/size) matched. On a
 * difference, first_diff_index is the artifact index in the first run (or
 * 0xFFFFFFFF for an input/extra-artifact difference) and first_diff_artifact
 * borrows from the runs (NULL when not artifact-specific). reason is NONE when
 * reproducible, otherwise the closed lv_reason that best describes the
 * rejection. */
typedef struct lv_reproducibility_result {
    uint32_t struct_size;
    uint32_t flags;        /* LV_REPRO_RESULT_FLAG_* */
    uint32_t reproducible; /* 1 = release evidence complete and equal */
    uint32_t runs_compared;
    uint32_t artifact_count;
    uint32_t first_diff_index;
    const char *first_diff_artifact;
    uint32_t first_diff_kind; /* LV_REPRO_DIFF_* */
    uint32_t reason;          /* lv_reason */
    uint64_t reserved;
} lv_reproducibility_result;

enum {
    LV_RELEASE_VERIFY_FLAG_NONE = 0,
    LV_RELEASE_VERIFY_FLAG_UNVERIFIED_SIGNATURE = 1u << 0, /* always set: signature not verified */
    LV_RELEASE_VERIFY_FLAG_REPRODUCIBLE_CLAIMED = 1u << 1,
    LV_RELEASE_VERIFY_FLAG_RESERVED_MASK = ~3u
};

/* Release verification result. signature_ref_consistent == 1 only means the
 * detached signature reference is well-formed and its signed_digest equals the
 * canonical manifest content_digest; signature_verified is ALWAYS 0. Callers
 * and deployment policy must verify the signature themselves before trusting a
 * release. */
typedef struct lv_release_verify_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_RELEASE_VERIFY_FLAG_* */
    uint32_t artifact_count;
    uint32_t artifacts_verified;
    uint32_t signature_ref_consistent;
    uint32_t signature_verified; /* always 0 */
    lv_release_manifest_info manifest;
} lv_release_verify_result;

/* One local built artifact to publish. name must match a manifest artifact;
 * path points to the local built file (clean build output) and is ingested
 * immutably; the digest/size are computed and compared to the manifest. */
typedef struct lv_release_source {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *name;
    const char *path;
} lv_release_source;

enum {
    LV_RELEASE_PUBLISH_FLAG_NONE = 0,
    LV_RELEASE_PUBLISH_FLAG_UNVERIFIED_SIGNATURE = 1u << 0, /* always set */
    LV_RELEASE_PUBLISH_FLAG_REPRODUCIBLE = 1u << 1,
    LV_RELEASE_PUBLISH_FLAG_MANIFEST_UNKNOWN = 1u << 2, /* manifest publish outcome unknown; recheck */
    LV_RELEASE_PUBLISH_FLAG_RESERVED_MASK = ~7u
};

/* Publish a release. Requirements and order:
 *   1. manifest is a complete release manifest (commit, versions, recipe and
 *      environment digests, non-empty artifact set, flag REPRODUCIBLE);
 *      image is a release ProgramImage (LV_IMAGE_FLAG_RELEASE_SIGNED, dev flag
 *      clear) whose commit/versions/artifact set/artifact names+digests agree
 *      with the manifest and the builds;
 *   2. builds[] contains at least two independent clean RELEASE runs
 *      (distinct run_id) whose comparison is reproducible and whose artifact
 *      set equals the manifest's;
 *   3. signature ref is well-formed and its signed_digest equals the canonical
 *      manifest content_digest; image.signature_ref equals signature.locator;
 *      image.manifest_root equals the lowercase hex content_digest;
 *   4. sources[] provides exactly one local built file per manifest artifact;
 *      artifacts are ingested into the release area (immutable, content
 *      verified) and the canonical manifest is written last as the logical
 *      commit point (AT2 multi-file logical transaction; partial artifacts are
 *      harmless immutable objects and are reused on idempotent retry).
 * The signature is never verified. On failure before the manifest write no
 * release is claimed; if the manifest write/sync outcome is unknown, the call
 * fails with LV_E_NOT_READY/UNKNOWN_OUTCOME and sets MANIFEST_UNKNOWN (never
 * success). required_durability must be >= AT2. */
typedef struct lv_release_publish {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const lv_release_manifest *manifest;
    const lv_program_image *image;
    const lv_build_attestation *builds;
    uint32_t build_count; /* 2..LVMPS_BUILD_MAX_RUNS */
    const lv_release_source *sources;
    uint32_t source_count;
    const lv_signature_ref *signature;
    uint32_t required_durability; /* lv_at_level; >= AT2 */
    uint32_t reserved;
} lv_release_publish;

typedef struct lv_release_publish_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_RELEASE_PUBLISH_FLAG_* */
    uint32_t artifact_count;
    uint32_t artifacts_written;
    uint32_t artifacts_reused;
    uint32_t reserved;
    lv_release_manifest_info manifest;
    uint64_t reserved2;
} lv_release_publish_result;

/* Artifact/release service operations. ctx is provider-private and opaque.
 * All requests are validated before any side effect; outputs follow the
 * standard zero-write-on-insufficient-capacity lv_bytes_out rule where used. */
typedef struct lv_artifact_ops {
    uint32_t api_version; /* LVMPS_ARTIFACT_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    /* Store an artifact in the given zone (dev local cache or release area). */
    lv_err (*put)(void *ctx, const lv_artifact_put *spec,
                  lv_artifact_record *out, lv_diag *diag);

    /* Verify an artifact's SHA-256 digest (and optional size) at the given
     * zone/name/path. Mismatch is rejected, never returned as success. */
    lv_err (*verify)(void *ctx, const lv_artifact_verify_request *spec,
                     lv_artifact_verify_result *out, lv_diag *diag);

    /* Locate a stored artifact by digest (release) or name+digest (dev). The
     * locator path is written into out_path as bytes (not NUL-terminated);
     * insufficient capacity returns LV_E_ARENA_FULL with out_path->len set to
     * the required size and writes nothing. */
    lv_err (*locate)(void *ctx, const lv_artifact_locate_request *spec,
                     lv_bytes_out *out_path, lv_artifact_record *out,
                     lv_diag *diag);

    /* Verify every artifact listed by a ProgramImage in the zone implied by
     * its dev/release flags (dev -> DEV_LOCAL, release -> RELEASE; a mismatch
     * is rejected). Rejects missing artifacts and digest mismatches; never
     * verifies signatures and never validates the release manifest (use
     * verify_release for that). */
    lv_err (*verify_image_artifacts)(void *ctx, const lv_program_image *image,
                                     lv_image_artifact_result *out,
                                     lv_diag *diag);

    /* Encode a release manifest into canonical bytes (deterministic; artifact
     * entries are canonicalised by ascending name). out follows lv_bytes_out
     * (size query via buf=NULL/cap=0 returns LV_E_ARENA_FULL with required
     * len); info may be NULL. */
    lv_err (*encode_release_manifest)(void *ctx,
                                      const lv_release_manifest *manifest,
                                      lv_bytes_out *out,
                                      lv_release_manifest_info *info,
                                      lv_diag *diag);

    /* Verify canonical release manifest bytes against a release ProgramImage
     * and detached signature reference, and verify every artifact in the
     * release area. Checks manifest_root == content digest, commit/versions/
     * artifact set equality, REPRODUCIBLE flag, signature ref shape and
     * signed_digest == content_digest. NEVER verifies the signature (result
     * always reports signature_verified=0 and UNVERIFIED_SIGNATURE). */
    lv_err (*verify_release)(void *ctx, lv_bytes_in manifest_bytes,
                             const lv_program_image *image,
                             const lv_signature_ref *signature,
                             lv_release_verify_result *out, lv_diag *diag);

    /* Compare independent build attestations for reproducibility. Returns
     * LV_OK iff runs >= 2, independent, all clean/pinned RELEASE runs and all
     * inputs and artifacts match. Not reproducible -> LV_E_OUT_OF_SCOPE/
     * OUT_OF_SCOPE (build.not_reproducible); insufficient/duplicate runs ->
     * LV_E_NOT_READY/MISSING_COVERAGE (build.runs_not_independent); out is
     * populated in both cases. */
    lv_err (*check_reproducible)(void *ctx,
                                 const lv_build_attestation *runs,
                                 uint32_t run_count,
                                 lv_reproducibility_result *out,
                                 lv_diag *diag);

    /* Publish a reproducible signed release (signature referenced, not
     * verified). See lv_release_publish for the exact requirements. */
    lv_err (*publish_release)(void *ctx, const lv_release_publish *spec,
                              lv_release_publish_result *out, lv_diag *diag);
} lv_artifact_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_ARTIFACT_H */