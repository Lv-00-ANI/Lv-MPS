/* lv-MPS v1.11 public contract: standard git access (supply primitive).
 *
 * Layer: kernel ABI / supply primitive. Maturity: M0 read-only subset frozen;
 * append-only M6b extension adds repository creation, direct object commits,
 * compare-and-swap ref updates, rollback (new commit, never history rewrite),
 * segment archive and segment-chain verification (Continues-From anchors).
 * The M0 read functions and their error mapping are unchanged.
 *
 * The repository is a standard git repository interoperable with the git CLI.
 * The mechanism wraps the system git CLI behind this interface (replaceable by
 * libgit2 without changing semantics); git is a low-frequency path, never a
 * business hot path. The primitive carries no policy: it does not decide
 * ownership, authorization, signature validity or trust. It never loads an
 * uncommitted working tree and never rewrites history.
 *
 * M0 error mapping:
 *   unknown commit/path or non-repository -> LV_E_STALE_HANDLE (HANDLE_STALE)
 *   path escaping the commit root          -> LV_E_OUT_OF_SCOPE
 *   output buffer too small                -> LV_E_ARENA_FULL (out->len = required)
 *   git unavailable / execution failure    -> LV_E_NOT_READY (or E_INTERNAL)
 *
 * M6b write extension rules (D13 v1.11 12.1/12.2/12.4/18.3):
 *   - History is append-only. Every write path creates new objects/commits and
 *     advances a ref only by compare-and-swap (expected_old). There is no
 *     force update, no ref delete, no history rewrite and no working-tree
 *     checkout: commits are built from explicit file contents via git object
 *     plumbing, so an uncommitted working tree is never consulted or changed.
 *   - Lock-free concurrent writers: if the ref no longer equals expected_old,
 *     the update fails with LV_E_STALE_HANDLE (git.ref_stale) and no partial
 *     commit is visible on the ref; unreferenced objects are harmless garbage.
 *   - Branches advance fast-forward only (new commit parent == expected_old).
 *     Tags are create-only; annotated tags are created without any signature
 *     creation or verification (signing/trust is deployment/user policy).
 *   - Rollback creates a NEW commit on the branch whose tree equals the target
 *     commit's tree; the old commits remain reachable as history. It never
 *     moves the ref backwards and never rewrites commits.
 *   - Segment archive: old segment commits are copied into the standard git
 *     repository <archive_root>/<segment_name>.git. The source repository is
 *     never modified or pruned; archiving never deletes source history or
 *     unsettled evidence.
 *   - Continues-From: the first commit of a new segment carries exactly one
 *     trailer line in its commit message body:
 *         Continues-From: <old-segment-name>#<old-tail-commit-id>
 *     This is a standard RFC-822-style git trailer (interoperable with git log
 *     and git interpret-trailers), not a commit header. It must be set only on
 *     the first commit of a non-root segment and must name the previous
 *     segment's archived tail commit. lvmps_git_verify_segment_chain checks
 *     the anchor order, parent continuity, trailer presence/format, absence of
 *     merges/gaps and the archive copies; missing anchors or skipped segments
 *     are rejected, never papered over.
 *
 * M6b write error mapping (detail tokens are stable diag.detail values):
 *   arguments/struct_size/flags/reserved, empty or malformed
 *     path/ref/message/name/email, duplicate or conflicting paths
 *                                             -> LV_E_INTERNAL (git.args,
 *                                                git.path, git.identity, git.message)
 *   path escaping the root (absolute or '..'),
 *     ref outside refs/heads|refs/tags, force or non-fast-forward update,
 *     tag already exists, rollback on a non-branch ref
 *                                             -> LV_E_OUT_OF_SCOPE
 *                                                (git.path, git.ref_namespace,
 *                                                 git.not_fast_forward,
 *                                                 git.tag_exists, git.ref_kind)
 *   compare-and-swap mismatch, unknown commit/tag/path,
 *     missing ref, deleting an absent path, missing archive
 *                                             -> LV_E_STALE_HANDLE
 *                                                (git.ref_stale,
 *                                                 git.unknown_commit,
 *                                                 git.path_missing,
 *                                                 git.archive_missing)
 *   not a standard repository / corrupt object -> LV_E_STALE_HANDLE (git.not_repo)
 *   segment anchor/trailer/gap/merge mismatch, archive conflict,
 *     rollback with unchanged tree, tip mismatch
 *                                             -> LV_E_TYPE_MISMATCH
 *                                                (VERSION_MISMATCH for anchors/tip;
 *                                                 git.segment_anchor,
 *                                                 git.segment_trailer,
 *                                                 git.segment_gap,
 *                                                 git.segment_linear,
 *                                                 git.archive_conflict,
 *                                                 git.no_change,
 *                                                 git.segment_tip)
 *   git unavailable / spawn / I/O failure     -> LV_E_NOT_READY (git.unavailable,
 *                                                git.io) or LV_E_INTERNAL
 *   "zeroed lv_git_oid" (all bytes 0) means "no commit" (e.g. root commit,
 *   created ref); it is never a valid commit id.
 */
#ifndef LVMPS_KERNEL_GIT_H
#define LVMPS_KERNEL_GIT_H

#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_GIT_OID_HEX_MAX 64u

/* Stable diag.detail tokens for the M6b write extension (the M0 read
 * functions keep their original mapping and do not promise tokens). */
#define LVMPS_GIT_DETAIL_ARGS "git.args"
#define LVMPS_GIT_DETAIL_PATH "git.path"
#define LVMPS_GIT_DETAIL_PATH_CONFLICT "git.path_conflict"
#define LVMPS_GIT_DETAIL_PATH_MISSING "git.path_missing"
#define LVMPS_GIT_DETAIL_IDENTITY "git.identity"
#define LVMPS_GIT_DETAIL_MESSAGE "git.message"
#define LVMPS_GIT_DETAIL_REF_NAMESPACE "git.ref_namespace"
#define LVMPS_GIT_DETAIL_REF_KIND "git.ref_kind"
#define LVMPS_GIT_DETAIL_REF_STALE "git.ref_stale"
#define LVMPS_GIT_DETAIL_NOT_FAST_FORWARD "git.not_fast_forward"
#define LVMPS_GIT_DETAIL_TAG_EXISTS "git.tag_exists"
#define LVMPS_GIT_DETAIL_UNKNOWN_COMMIT "git.unknown_commit"
#define LVMPS_GIT_DETAIL_NOT_REPO "git.not_repo"
#define LVMPS_GIT_DETAIL_EXISTS "git.exists"
#define LVMPS_GIT_DETAIL_NO_CHANGE "git.no_change"
#define LVMPS_GIT_DETAIL_ARCHIVE_MISSING "git.archive_missing"
#define LVMPS_GIT_DETAIL_ARCHIVE_CONFLICT "git.archive_conflict"
#define LVMPS_GIT_DETAIL_ARCHIVE_MISMATCH "git.archive_mismatch"
#define LVMPS_GIT_DETAIL_SEGMENT_ANCHOR "git.segment_anchor"
#define LVMPS_GIT_DETAIL_SEGMENT_TRAILER "git.segment_trailer"
#define LVMPS_GIT_DETAIL_SEGMENT_GAP "git.segment_gap"
#define LVMPS_GIT_DETAIL_SEGMENT_LINEAR "git.segment_linear"
#define LVMPS_GIT_DETAIL_SEGMENT_TIP "git.segment_tip"
#define LVMPS_GIT_DETAIL_UNAVAILABLE "git.unavailable"
#define LVMPS_GIT_DETAIL_IO "git.io"

/* Hex object id (lowercase), NUL-terminated. Supports SHA-1 (40) and SHA-256
 * (64) repositories. */
typedef struct lv_git_oid {
    char hex[LVMPS_GIT_OID_HEX_MAX + 1u];
} lv_git_oid;

/* Resolve a revision to a commit id without consulting the working tree
 * (git rev-parse --verify <rev>^{commit}). */
lv_err lvmps_git_resolve(const char *repo_path, const char *rev,
                         lv_git_oid *out_oid, lv_diag *out_diag);

/* Verify that commit exists and is a commit object (and the repository is a
 * standard git repository). Does not verify signatures. */
lv_err lvmps_git_verify_commit(const char *repo_path, const char *commit,
                               lv_diag *out_diag);

/* Read a file blob at <commit>:<path> (git show). path is relative to the
 * commit root; absolute paths and any '..' component are rejected. Output uses
 * the standard lv_bytes_out contract through a pointer: on insufficient cap the
 * callee writes nothing, sets out->len to the required size and returns
 * LV_E_ARENA_FULL (partial writes are never reported as success). out must be
 * non-NULL. */
lv_err lvmps_git_read_file(const char *repo_path, const char *commit,
                           const char *path, lv_bytes_out *out,
                           lv_diag *out_diag);

/* True iff repo_path is inside a standard git repository (git rev-parse
 * --git-dir succeeds). */
lv_err lvmps_git_is_repo(const char *repo_path, bool *out_is_repo,
                         lv_diag *out_diag);

/* ==========================================================================
 * M6b write / ref / rollback / segment-archive extension (append-only)
 * ========================================================================== */

#define LVMPS_GIT_MESSAGE_MAX 8192u
#define LVMPS_GIT_NAME_MAX 128u
#define LVMPS_GIT_EMAIL_MAX 128u
#define LVMPS_GIT_PATH_MAX 512u
#define LVMPS_GIT_REF_MAX 255u
#define LVMPS_GIT_FILE_MAX 256u
#define LVMPS_GIT_SEGMENT_NAME_MAX 128u
#define LVMPS_GIT_CONTINUES_FROM_KEY "Continues-From"
#define LVMPS_GIT_CONTINUES_FROM_FORMAT "<old-segment-name>#<old-tail-commit-id>"
#define LVMPS_GIT_AUTHOR_NAME_MAX LVMPS_GIT_NAME_MAX

/* Identity for a new commit/tag. Name and email are always explicit
 * (non-empty, bounded, no control characters or '<'/'>' in the email); the
 * primitive never guesses an identity from a working-tree configuration.
 * when_seconds == 0 means "current wall time"; a non-zero value pins the
 * timestamp for deterministic/reproducible commit creation. tz_offset_minutes
 * is in [-840, 840]; 0 means UTC. flags must be 0. */
typedef struct lv_git_identity {
    const char *name;
    const char *email;
    int64_t when_seconds;
    int32_t tz_offset_minutes;
    uint32_t flags;
} lv_git_identity;

/* One path change in a direct-object commit. path is relative to the repository
 * root: no leading '/', no '..' or '.' component, no empty component, bounded
 * by LVMPS_GIT_PATH_MAX (the same relative rule as lvmps_git_read_file).
 * DELETE removes an existing path and requires data.len == 0; otherwise data is
 * the complete new blob content (zero-length blobs are allowed). EXECUTABLE
 * selects mode 100755 instead of 100644. Two changes must not name the same
 * path or conflict as file vs directory. */
enum {
    LV_GIT_FILE_FLAG_NONE = 0,
    LV_GIT_FILE_FLAG_DELETE = 1u << 0,
    LV_GIT_FILE_FLAG_EXECUTABLE = 1u << 1,
    LV_GIT_FILE_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_git_file_change {
    uint32_t struct_size;
    uint32_t flags; /* LV_GIT_FILE_FLAG_* */
    const char *path;
    lv_bytes_in data; /* borrowed for the call */
} lv_git_file_change;

enum {
    LV_GIT_REPO_FLAG_NONE = 0,
    LV_GIT_REPO_FLAG_BARE = 1u << 0, /* bare repository (default: standard non-bare) */
    LV_GIT_REPO_FLAG_RESERVED_MASK = ~1u
};

/* Create a standard git repository at repo_path with an explicit initial
 * branch (non-empty, valid branch name). The path must not already be a
 * repository or contain one; an existing non-empty directory is not silently
 * reused (no overwrite, no history rewrite). Git identity config is not
 * required: commits always carry explicit identities. Error mapping:
 *   bad args/path/branch/flags            -> LV_E_INTERNAL
 *   path exists or is a repository        -> LV_E_NOT_READY (git.exists)
 *   git unavailable or cannot initialize  -> LV_E_NOT_READY (git.unavailable/git.io) */
lv_err lvmps_git_create_repo(const char *repo_path,
                             const char *initial_branch, uint32_t flags,
                             lv_diag *out_diag);

/* Direct-object commit request. ref must be a full ref name under
 * refs/heads/ (branch update/create) or refs/tags/ (create only; tag refs are
 * never moved). expected_old is a commit id (hex, 40 or 64 chars):
 *   - non-empty: compare-and-swap update; the ref must currently resolve to
 *     exactly expected_old and the new commit's parent is expected_old
 *     (fast-forward only);
 *   - empty/NULL: create the ref; it must not exist. parent may then be empty
 *     (root commit) or an existing commit id to start from.
 * For updates parent must be empty/NULL (parent is always expected_old).
 * message is non-empty and bounded. changes is non-NULL with 1..FILE_MAX
 * entries; an empty change set is rejected (use lvmps_git_rollback only when
 * the target tree differs). When continues_from_segment is set,
 * continues_from_commit must also be set: both are non-empty, the segment name
 * is safe (letters/digits/'-'/'_'/'.', no '/', <= SEGMENT_NAME_MAX), the commit
 * is the previous segment's tail, and the commit is the first commit of a new
 * segment. They are written as the single Continues-From trailer in the commit
 * message body. Values are borrowed for the call. */
typedef struct lv_git_commit_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *repo_path;
    const char *ref;
    const char *expected_old;
    const char *parent;
    const char *message;
    lv_git_identity author;
    lv_git_identity committer;
    const lv_git_file_change *changes;
    uint32_t change_count;
    const char *continues_from_segment;
    const char *continues_from_commit;
    uint32_t reserved;
    uint32_t reserved2;
} lv_git_commit_request;

enum {
    LV_GIT_COMMIT_RESULT_FLAG_NONE = 0,
    LV_GIT_COMMIT_RESULT_FLAG_CREATED_REF = 1u << 0,
    LV_GIT_COMMIT_RESULT_FLAG_CONTINUES_FROM = 1u << 1,
    LV_GIT_COMMIT_RESULT_FLAG_RESERVED_MASK = ~3u
};

/* Result of a commit/rollback. commit is the new commit id; parent is the new
 * commit's parent (zeroed oid for a root commit); old_ref is the previous ref
 * value (zeroed oid when the ref was created); files_applied counts file
 * changes (for rollback: 0, the tree is restored wholesale). Zeroed oid means
 * "no commit". On failure anything published before the failure is unreferenced
 * garbage only: the ref is never partially advanced. */
typedef struct lv_git_commit_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_GIT_COMMIT_RESULT_FLAG_* */
    lv_git_oid commit;
    lv_git_oid parent;
    lv_git_oid old_ref;
    uint32_t files_applied;
    uint32_t reserved;
} lv_git_commit_result;

/* Create a commit from explicit file contents without touching a working tree
 * or index. Error mapping is in the header comment plus: deleting a path that
 * does not exist in expected_old's tree -> LV_E_STALE_HANDLE
 * (git.path_missing); a change conflict -> LV_E_INTERNAL (git.path_conflict);
 * ref CAS mismatch -> LV_E_STALE_HANDLE (git.ref_stale); ref namespace or
 * fast-forward violation -> LV_E_OUT_OF_SCOPE; not a repository ->
 * LV_E_STALE_HANDLE (git.not_repo). */
lv_err lvmps_git_commit(const char *repo_path,
                        const lv_git_commit_request *request,
                        lv_git_commit_result *out, lv_diag *out_diag);

/* Compare-and-swap ref update without creating a commit.
 *   - refs/heads/<name>: expected_old empty/NULL creates the branch (ref must
 *     not exist) at new_commit; otherwise the branch must currently equal
 *     expected_old and new_commit must be a descendant of it (fast-forward
 *     only). Force updates and history rewrites are rejected.
 *   - refs/tags/<name>: create only (expected_old must be empty/NULL; an
 *     existing tag is rejected, tags are never overwritten).
 *   - any other namespace or deletion semantics: rejected.
 * out_old receives the ref's previous value (zeroed oid when created) or is
 * left zeroed on failure. Missing ref/commit -> LV_E_STALE_HANDLE; CAS/force
 * violations -> LV_E_STALE_HANDLE (git.ref_stale) / LV_E_OUT_OF_SCOPE
 * (git.not_fast_forward). */
lv_err lvmps_git_update_ref(const char *repo_path, const char *ref,
                            const char *new_commit, const char *expected_old,
                            lv_git_oid *out_old, lv_diag *out_diag);

/* Create an annotated tag object refs/tags/<tag_name> pointing at commit. The
 * tag name is a short name (no refs/tags/ prefix; non-empty, bounded, valid,
 * '/' allowed for hierarchical names). tagger is required (explicit
 * identity/timestamp); message may be NULL/empty. Creating an existing tag is
 * rejected (never rewritten). No signature is created or verified; a signed
 * tag must be produced by the release process outside this primitive. out_tag
 * receives the tag object id. */
lv_err lvmps_git_create_tag(const char *repo_path, const char *tag_name,
                            const char *commit, const lv_git_identity *tagger,
                            const char *message, lv_git_oid *out_tag,
                            lv_diag *out_diag);

/* True iff ancestor is an ancestor of (or equal to) descendant in the commit
 * graph. Used for history-prefix/archive checks and to reject non-fast-forward
 * updates. Unknown commit -> LV_E_STALE_HANDLE; non-repository ->
 * LV_E_STALE_HANDLE. Never mutates the repository. */
lv_err lvmps_git_is_ancestor(const char *repo_path, const char *ancestor,
                             const char *descendant, bool *out_is_ancestor,
                             lv_diag *out_diag);

/* Rollback: create a NEW commit on branch ref whose tree is exactly the tree of
 * target_commit. The new commit's parent is expected_current (which must equal
 * the ref's current commit; CAS). It is a normal fast-forward commit, so
 * history is retained and no old commit is rewritten or deleted. ref must be
 * refs/heads/<name>; target_commit must resolve to an existing commit; message
 * is required and records the rollback intent. If the target tree equals the
 * current tree the rollback is a no-op and is rejected with LV_E_TYPE_MISMATCH
 * (TYPE_MISMATCH, git.no_change) rather than creating a misleading empty commit. */
typedef struct lv_git_rollback_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *repo_path;
    const char *ref;              /* refs/heads/<name> */
    const char *target_commit;    /* commit/tag/rev resolving to a commit */
    const char *expected_current; /* required CAS: current ref commit */
    const char *message;          /* non-empty rollback message */
    lv_git_identity author;
    lv_git_identity committer;
    uint32_t reserved;
    uint32_t reserved2;
} lv_git_rollback_request;

typedef struct lv_git_rollback_result {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_git_oid commit;   /* new rollback commit */
    lv_git_oid parent;   /* expected_current */
    lv_git_oid target;   /* resolved target commit */
    lv_git_oid old_ref;  /* previous ref value (== expected_current) */
    uint32_t reserved;
    uint32_t reserved2;
} lv_git_rollback_result;

lv_err lvmps_git_rollback(const char *repo_path,
                          const lv_git_rollback_request *request,
                          lv_git_rollback_result *out, lv_diag *out_diag);

/* Segment archive request. An old segment named segment_name is archived into
 * the standard repository <archive_root>/<segment_name>.git containing the
 * complete history reachable from tail_commit (a self-contained prefix, so
 * the archive is valid on its own and keeps original commit ids). first_commit
 * is optional: when non-empty it must be an ancestor of tail_commit and is
 * recorded as the segment's first commit. The source repository is read-only
 * for this operation and is never pruned or rewritten. If the archive already
 * exists it is verified: the same tail (and first) with the same commit chain
 * is idempotent (ALREADY_PRESENT); any mismatch or non-repository is rejected,
 * never overwritten. segment_name must be safe as a path component (no '/',
 * no leading '.', no '..'). */
enum {
    LV_GIT_ARCHIVE_RESULT_FLAG_NONE = 0,
    LV_GIT_ARCHIVE_RESULT_FLAG_CREATED = 1u << 0,
    LV_GIT_ARCHIVE_RESULT_FLAG_ALREADY_PRESENT = 1u << 1,
    LV_GIT_ARCHIVE_RESULT_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_git_archive_segment_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *repo_path;
    const char *segment_name;
    const char *archive_root;
    const char *first_commit; /* optional (empty/NULL allowed) */
    const char *tail_commit;  /* required */
    uint32_t reserved;
    uint32_t reserved2;
} lv_git_archive_segment_request;

typedef struct lv_git_archive_segment_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_GIT_ARCHIVE_RESULT_FLAG_* */
    lv_git_oid first_commit; /* resolved first commit (input or history root) */
    lv_git_oid tail_commit;
    uint32_t commit_count;   /* commits in the archived prefix reachable from tail */
    uint32_t reserved;
} lv_git_archive_segment_result;

lv_err lvmps_git_archive_segment(const char *repo_path,
                                 const lv_git_archive_segment_request *request,
                                 lv_git_archive_segment_result *out,
                                 lv_diag *out_diag);

/* Segment chain anchor as recorded by the structure layer. anchors describe
 * consecutive segments in chronological order; the first anchor has empty
 * continues_from_segment/continues_from_commit (root segment). archive_ref, if
 * non-empty, is the archive repository path (<archive_root>/<segment>.git)
 * that must contain the segment's tail. */
typedef struct lv_git_segment_anchor {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *segment_name;
    const char *first_commit;
    const char *tail_commit;
    const char *continues_from_segment; /* empty/NULL for root */
    const char *continues_from_commit;  /* empty/NULL for root */
    const char *archive_ref;            /* optional; must exist if non-empty */
    uint32_t reserved;
    uint32_t reserved2;
} lv_git_segment_anchor;

typedef struct lv_git_segment_verify_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *repo_path;
    const char *tip_commit; /* optional; empty/NULL = last anchor's tail */
    const lv_git_segment_anchor *anchors;
    uint32_t anchor_count; /* >= 1 */
    uint32_t reserved;
    uint32_t reserved2;
} lv_git_segment_verify_request;

typedef struct lv_git_segment_verify_result {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t segments_verified;
    uint32_t commits_verified;
    lv_git_oid root_commit;
    lv_git_oid tip_commit;
    uint32_t reserved;
    uint32_t reserved2;
} lv_git_segment_verify_result;

/* Verify a recorded segment chain against the repository and existing archive
 * copies. Checks, in order: argument/anchor shape; unique, valid segment names;
 * for i > 0, anchor i.continues_from_segment == anchor i-1.segment_name and
 * continues_from_commit == anchor i-1.tail_commit; anchor i.first_commit is an
 * ancestor of anchor i.tail_commit; the first commit of every non-root segment
 * has exactly one Continues-From trailer of the form
 * "<previous-segment>#<previous-tail>", its parent is the previous tail, and
 * no other commit in the chain carries a Continues-From trailer; root segment
 * first commit has no parent and no trailer; every consecutive commit in the
 * chain is a single-parent linear step (no merge, no gap); the union covers
 * anchor root..last tail with no skipped commits; the final tail equals tip_commit
 * (or the last anchor's tail when tip_commit is empty); every non-empty
 * archive_ref is a valid standard repository containing the anchor's tail and
 * first commit.
 * Rejections: malformed anchor/duplicate/name/order -> E_TYPE_MISMATCH /
 * TYPE_MISMATCH (git.segment_anchor); trailer missing/mismatched/extra ->
 * E_TYPE_MISMATCH/TYPE_MISMATCH (git.segment_trailer); parent/ancestor/linearity
 * violation -> E_TYPE_MISMATCH/TYPE_MISMATCH (git.segment_gap /
 * git.segment_linear); tip mismatch -> E_TYPE_MISMATCH/VERSION_MISMATCH
 * (git.segment_tip); unknown commit -> E_STALE_HANDLE (git.unknown_commit);
 * missing/mismatched archive -> E_STALE_HANDLE (git.archive_missing) /
 * E_TYPE_MISMATCH (git.archive_mismatch); not a repository -> E_STALE_HANDLE. */
lv_err lvmps_git_verify_segment_chain(const char *repo_path,
                                      const lv_git_segment_verify_request *request,
                                      lv_git_segment_verify_result *out,
                                      lv_diag *out_diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_GIT_H */
