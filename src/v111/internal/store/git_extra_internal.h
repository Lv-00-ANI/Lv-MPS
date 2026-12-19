/* lv-MPS v1.11 internal git helpers for the store lane (NOT public ABI).
 *
 * The public git.h contract covers read-only access (M0), direct-object
 * commits, CAS ref updates, annotated tags, rollback, segment archive and
 * segment-chain verification (M6b). The store structure plane additionally
 * needs to enumerate paths in an immutable commit tree (snapshots, bindings,
 * retirement records) for append-only history and anchored lookups. That
 * helper is internal to the kernel implementation, implemented by
 * src/v111/boot/git_cli.c and never exposed through a public header.
 */
#ifndef LVMPS_INTERNAL_STORE_GIT_EXTRA_H
#define LVMPS_INTERNAL_STORE_GIT_EXTRA_H

#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

/* List regular-file paths in <commit>'s tree matching prefix (NULL/empty =
 * whole tree), returned as a malloc'ed array of NUL-terminated relative paths
 * sorted in bytewise ascending order. The caller frees with
 * lvmps_git_internal_free_paths(). A missing/unknown commit or non-repository
 * returns LV_E_STALE_HANDLE; a prefix with no matching file returns LV_OK with
 * *out_count == 0. */
lv_err lvmps_git_internal_list_paths(const char *repo_path, const char *commit,
                                     const char *prefix, char ***out_paths,
                                     size_t *out_count, lv_diag *out_diag);
void lvmps_git_internal_free_paths(char **paths, size_t count);

/* Resolve ref to a commit id (peeling annotated tags) without rolling back to
 * a working tree. Returns LV_E_STALE_HANDLE when the ref does not exist. */
lv_err lvmps_git_internal_resolve_ref(const char *repo_path, const char *ref,
                                      lv_git_oid *out_oid, lv_diag *out_diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_STORE_GIT_EXTRA_H */
