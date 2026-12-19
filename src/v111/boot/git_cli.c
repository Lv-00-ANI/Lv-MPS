/* lv-MPS v1.11 standard git access: read-only subset (supply primitive).
 *
 * The mechanism wraps the system git CLI behind kernel/git.h. It is a
 * low-frequency path, carries no policy and never decides ownership,
 * authorization, signature validity or trust. It never reads an uncommitted
 * working tree: every read addresses an immutable commit object, and history
 * is never rewritten.
 *
 * Implementation notes:
 *   - argv is passed directly to posix_spawnp (no shell), so repository paths,
 *     revisions and file paths cannot be interpreted as shell syntax;
 *   - revisions are resolved with "rev-parse --verify --quiet
 *     --end-of-options <rev>^{commit}", so a revision beginning with '-' is
 *     treated as a revision, not as an option;
 *   - read_file resolves the commit to an immutable oid, validates the path as
 *     relative with no ".." component, confirms the object is a blob, reads
 *     the blob size, and only writes to the caller buffer when cap is
 *     sufficient (standard lv_bytes_out contract);
 *   - git unavailable / spawn failure -> LV_E_NOT_READY;
 *     non-repository, unknown commit, missing path or non-blob -> LV_E_STALE_HANDLE;
 *     absolute or escaping path -> LV_E_OUT_OF_SCOPE;
 *     insufficient output buffer -> LV_E_ARENA_FULL with out->len = required.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/git.h>

#include "../internal/boot/boot_internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

#define GIT_ARGV_MAX 16
#define GIT_OID_CAPTURE_MAX 128u
#define GIT_SMALL_CAPTURE_MAX 128u

/* Run git with the given subcommand arguments. Captures stdout into out (up
 * to out_cap bytes; total bytes are reported in out_len) and discards stderr.
 * Returns LV_OK when git was spawned and reaped (regardless of its exit code);
 * exit_code receives the numeric exit status. Spawn/setup failures return
 * LV_E_NOT_READY or LV_E_INTERNAL and are reported in out_diag. */
static lv_err git_run(const char *repo, const char *const *args,
                      uint8_t *out, size_t out_cap, size_t *out_len,
                      int *exit_code, lv_diag *out_diag)
{
    char *argv[GIT_ARGV_MAX];
    size_t argc = 0u;
    size_t i;
    int pipefd[2] = {-1, -1};
    int devnull = -1;
    posix_spawn_file_actions_t actions;
    pid_t pid = 0;
    int spawn_rc;
    size_t total = 0u;
    int status = 0;
    lv_err rc = LV_OK;

    if (out_len != NULL) {
        *out_len = 0u;
    }
    if (exit_code != NULL) {
        *exit_code = -1;
    }
    if (out == NULL && out_cap != 0u) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "output capture buffer is missing");
    }
    if (exit_code == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "exit status output is missing");
    }

    argv[argc++] = "git";
    argv[argc++] = "--no-optional-locks";
    argv[argc++] = "-C";
    argv[argc++] = (char *)repo;
    for (i = 0u; args[i] != NULL; ++i) {
        if (argc + 1u >= GIT_ARGV_MAX) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        "git argument list too long");
        }
        argv[argc++] = (char *)args[i];
    }
    argv[argc] = NULL;

    if (pipe(pipefd) != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "cannot create git output pipe");
    }
    if (fcntl(pipefd[0], F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(pipefd[1], F_SETFD, FD_CLOEXEC) != 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "cannot configure git output pipe");
    }
    devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (devnull < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "cannot open /dev/null for git stderr");
    }

    spawn_rc = posix_spawn_file_actions_init(&actions);
    if (spawn_rc != 0) {
        close(devnull);
        close(pipefd[0]);
        close(pipefd[1]);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "cannot initialize spawn actions");
    }
    spawn_rc = posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    if (spawn_rc == 0) {
        spawn_rc = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO,
                                                    "/dev/null", O_WRONLY, 0);
    }
    if (spawn_rc == 0 && pipefd[0] != STDOUT_FILENO && pipefd[0] != STDERR_FILENO) {
        spawn_rc = posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    }
    if (spawn_rc == 0 && pipefd[1] != STDOUT_FILENO && pipefd[1] != STDERR_FILENO) {
        spawn_rc = posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    }
    if (spawn_rc == 0 && devnull != STDIN_FILENO && devnull != STDOUT_FILENO &&
        devnull != STDERR_FILENO) {
        spawn_rc = posix_spawn_file_actions_addclose(&actions, devnull);
    }
    if (spawn_rc == 0) {
        spawn_rc = posix_spawnp(&pid, "git", &actions, NULL, argv, environ);
    }
    posix_spawn_file_actions_destroy(&actions);
    close(devnull);
    close(pipefd[1]);
    devnull = -1;

    if (spawn_rc != 0) {
        close(pipefd[0]);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    "git could not be executed");
    }

    for (;;) {
        uint8_t chunk[4096];
        ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                      LV_E_NOT_READY, LV_REASON_NOT_READY,
                                      "reading git output failed");
            break;
        }
        if (n == 0) {
            break;
        }
        if (out != NULL && total < out_cap) {
            size_t avail = out_cap - total;
            size_t copy = ((size_t)n < avail) ? (size_t)n : avail;
            memcpy(out + total, chunk, copy);
        }
        if (total > (size_t)-1 - (size_t)n) {
            rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                      LV_E_INTERNAL, LV_REASON_INTERNAL,
                                      "git output size overflow");
            break;
        }
        total += (size_t)n;
    }
    close(pipefd[0]);

    for (;;) {
        pid_t w = waitpid(pid, &status, 0);
        if (w == pid) {
            break;
        }
        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (rc == LV_OK) {
            rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                      LV_E_NOT_READY, LV_REASON_NOT_READY,
                                      "waiting for git failed");
        }
        break;
    }

    if (out_len != NULL) {
        *out_len = total;
    }
    if (rc == LV_OK) {
        if (WIFEXITED(status)) {
            *exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            *exit_code = 128 + WTERMSIG(status);
        } else {
            *exit_code = 128;
        }
        if (out_diag != NULL) {
            lvmps_diag_clear(out_diag);
        }
    }
    return rc;
}

static bool oid_text_valid(const uint8_t *buf, size_t len)
{
    size_t i;
    if (len != 40u && len != 64u) {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        uint8_t c = buf[i];
        if (!((c >= (uint8_t)'0' && c <= (uint8_t)'9') ||
              (c >= (uint8_t)'a' && c <= (uint8_t)'f'))) {
            return false;
        }
    }
    return true;
}

/* Resolve rev to a commit oid. Internal shared helper; out_diag detail
 * describes whether the revision was unknown or git failed. */
static lv_err git_resolve_commit(const char *repo_path, const char *rev,
                                 lv_git_oid *out_oid, lv_diag *out_diag)
{
    char *revspec = NULL;
    size_t rev_len;
    uint8_t capture[GIT_OID_CAPTURE_MAX];
    size_t captured = 0u;
    int exit_code = 0;
    size_t trimmed;
    const char *args[6];
    lv_err run_err;
    lv_err rc = LV_OK;

    if (out_oid != NULL) {
        memset(out_oid, 0, sizeof(*out_oid));
    }
    if (repo_path == NULL || repo_path[0] == '\0' || rev == NULL ||
        rev[0] == '\0' || out_oid == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "git resolve argument is missing");
    }
    rev_len = strlen(rev);
    if (rev_len > (size_t)-1 - sizeof("^{commit}")) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "revision string is too long");
    }
    revspec = (char *)malloc(rev_len + sizeof("^{commit}"));
    if (revspec == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "cannot allocate revision spec");
    }
    memcpy(revspec, rev, rev_len);
    memcpy(revspec + rev_len, "^{commit}", sizeof("^{commit}"));

    args[0] = "rev-parse";
    args[1] = "--verify";
    args[2] = "--quiet";
    args[3] = "--end-of-options";
    args[4] = revspec;
    args[5] = NULL;

    run_err = git_run(repo_path, args, capture, sizeof(capture), &captured,
                      &exit_code, out_diag);
    free(revspec);
    if (run_err != LV_OK) {
        return run_err;
    }
    if (exit_code != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    "commit or repository not found");
    }
    if (captured >= sizeof(capture)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "git resolve output is oversized");
    }
    trimmed = captured;
    while (trimmed > 0u && (capture[trimmed - 1u] == (uint8_t)'\n' ||
                            capture[trimmed - 1u] == (uint8_t)'\r' ||
                            capture[trimmed - 1u] == (uint8_t)' ')) {
        trimmed -= 1u;
    }
    if (!oid_text_valid(capture, trimmed)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "git returned a malformed object id");
    }
    memcpy(out_oid->hex, capture, trimmed);
    out_oid->hex[trimmed] = '\0';
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return rc;
}

lv_err lvmps_git_resolve(const char *repo_path, const char *rev,
                         lv_git_oid *out_oid, lv_diag *out_diag)
{
    return git_resolve_commit(repo_path, rev, out_oid, out_diag);
}

lv_err lvmps_git_verify_commit(const char *repo_path, const char *commit,
                               lv_diag *out_diag)
{
    lv_git_oid oid;
    lv_err err;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (repo_path == NULL || repo_path[0] == '\0' || commit == NULL ||
        commit[0] == '\0') {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "git verify argument is missing");
    }
    err = git_resolve_commit(repo_path, commit, &oid, out_diag);
    if (err != LV_OK && out_diag != NULL && out_diag->reason == LV_REASON_HANDLE_STALE) {
        /* Keep the same error/reason; make the detail specific to verify. */
        out_diag->detail = "commit object not found or not a commit";
    }
    return err;
}

lv_err lvmps_git_is_repo(const char *repo_path, bool *out_is_repo,
                         lv_diag *out_diag)
{
    const char *args[3];
    uint8_t capture[GIT_SMALL_CAPTURE_MAX];
    size_t captured = 0u;
    int exit_code = 0;
    lv_err err;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (out_is_repo != NULL) {
        *out_is_repo = false;
    }
    if (repo_path == NULL || repo_path[0] == '\0' || out_is_repo == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "git is_repo argument is missing");
    }
    args[0] = "rev-parse";
    args[1] = "--git-dir";
    args[2] = NULL;
    err = git_run(repo_path, args, capture, sizeof(capture), &captured,
                  &exit_code, out_diag);
    if (err != LV_OK) {
        return err;
    }
    if (exit_code == 0) {
        *out_is_repo = true;
        if (out_diag != NULL) {
            lvmps_diag_clear(out_diag);
        }
        return LV_OK;
    }
    /* git ran and reported that the path is not inside a standard repository:
     * that is an answer, not a failure. */
    *out_is_repo = false;
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

lv_err lvmps_git_read_file(const char *repo_path, const char *commit,
                           const char *path, lv_bytes_out *out,
                           lv_diag *out_diag)
{
    lv_git_oid oid;
    char *spec = NULL;
    size_t oid_len;
    size_t path_len;
    size_t spec_len;
    uint8_t small[GIT_SMALL_CAPTURE_MAX];
    size_t captured = 0u;
    size_t required = 0u;
    int exit_code = 0;
    const char *args[4];
    lv_err err;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (out == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "output descriptor is missing");
    }
    out->len = 0u;
    if (out->buf == NULL && out->cap != 0u) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "output buffer is NULL with non-zero capacity");
    }
    if (repo_path == NULL || repo_path[0] == '\0' || commit == NULL ||
        commit[0] == '\0' || path == NULL || path[0] == '\0') {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "git read_file argument is missing");
    }
    if (!lvmps_boot_relative_path_ok(path)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    "path must be relative to the commit root and must not contain ..");
    }

    err = git_resolve_commit(repo_path, commit, &oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    oid_len = strlen(oid.hex);
    path_len = strlen(path);
    spec_len = oid_len + 1u + path_len;
    if (spec_len < oid_len || spec_len < path_len) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "path is too long");
    }
    spec = (char *)malloc(spec_len + 1u);
    if (spec == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "cannot allocate object specification");
    }
    memcpy(spec, oid.hex, oid_len);
    spec[oid_len] = ':';
    memcpy(spec + oid_len + 1u, path, path_len + 1u);

    /* Check the object type first: a tree/commit path is not a file blob. */
    args[0] = "cat-file";
    args[1] = "-t";
    args[2] = spec;
    args[3] = NULL;
    err = git_run(repo_path, args, small, sizeof(small), &captured,
                  &exit_code, out_diag);
    if (err != LV_OK) {
        free(spec);
        return err;
    }
    if (exit_code != 0) {
        free(spec);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    "path does not exist in the commit");
    }
    if (captured != 5u || memcmp(small, "blob\n", 5u) != 0) {
        free(spec);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    "path in the commit is not a file blob");
    }

    /* Determine the required size before writing anything to the caller
     * buffer, so an insufficient buffer never receives a partial write. */
    args[0] = "cat-file";
    args[1] = "-s";
    args[2] = spec;
    args[3] = NULL;
    err = git_run(repo_path, args, small, sizeof(small), &captured,
                  &exit_code, out_diag);
    if (err != LV_OK) {
        free(spec);
        return err;
    }
    if (exit_code != 0) {
        free(spec);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    "path does not exist in the commit");
    }
    {
        size_t i;
        size_t digits = captured;
        if (digits > 0u && small[digits - 1u] == (uint8_t)'\n') {
            digits -= 1u;
        }
        if (digits == 0u || digits > 20u) {
            free(spec);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        "git returned a malformed blob size");
        }
        for (i = 0u; i < digits; ++i) {
            uint8_t c = small[i];
            size_t digit;
            if (c < (uint8_t)'0' || c > (uint8_t)'9') {
                free(spec);
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_INTERNAL, LV_REASON_INTERNAL,
                                            "git returned a malformed blob size");
            }
            digit = (size_t)(c - (uint8_t)'0');
            if (required > ((size_t)-1 - digit) / 10u) {
                free(spec);
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_INTERNAL, LV_REASON_INTERNAL,
                                            "blob size is out of range");
            }
            required = required * 10u + digit;
        }
    }
    if (required > out->cap) {
        free(spec);
        out->len = required;
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                    "output buffer is too small; len is the required size");
    }
    if (required == 0u) {
        free(spec);
        out->len = 0u;
        if (out_diag != NULL) {
            lvmps_diag_clear(out_diag);
        }
        return LV_OK;
    }

    args[0] = "cat-file";
    args[1] = "blob";
    args[2] = spec;
    args[3] = NULL;
    err = git_run(repo_path, args, out->buf, out->cap, &captured,
                  &exit_code, out_diag);
    free(spec);
    if (err != LV_OK) {
        return err;
    }
    if (exit_code != 0) {
        out->len = 0u;
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    "reading the blob at the commit failed");
    }
    if (captured != required) {
        out->len = 0u;
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "blob size changed between size and read");
    }
    out->len = required;
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

/* ==========================================================================
 * M6b write extension: repository creation, direct-object commits, CAS refs,
 * annotated tags, rollback, segment archive and segment-chain verification.
 *
 * All write paths use git plumbing over posix_spawnp (no shell, no working
 * tree, no index in the repository): blob/tree/commit/tag objects are written
 * explicitly, and refs are advanced only through compare-and-swap update-ref
 * with an explicit old value (zero oid for creation). No force update, no ref
 * deletion, no history rewrite and no checkout exists in this path.
 * ========================================================================== */

#include <lvmps/kernel/git.h>

#include "../internal/store/git_extra_internal.h"

#include <sys/stat.h>
#include <time.h>

#define GITW_ARGV_MAX 64
#define GITW_OUT_MAX (64u * 1024u * 1024u)
#define GITW_TMP_MAX 512u

typedef struct gitw_buf {
    uint8_t *data;
    size_t len;
    size_t cap;
} gitw_buf;

typedef struct gitw_env {
    const char *key;
    const char *value;
} gitw_env;

static void gitw_buf_free(gitw_buf *buf)
{
    free(buf->data);
    buf->data = NULL;
    buf->len = 0u;
    buf->cap = 0u;
}

static bool gitw_buf_reserve(gitw_buf *buf, size_t need)
{
    size_t new_cap;
    uint8_t *new_data;

    if (need <= buf->cap) {
        return true;
    }
    new_cap = buf->cap != 0u ? buf->cap : 256u;
    while (new_cap < need) {
        if (new_cap > ((size_t)-1) / 2u) {
            return false;
        }
        new_cap *= 2u;
    }
    new_data = (uint8_t *)realloc(buf->data, new_cap);
    if (new_data == NULL) {
        return false;
    }
    buf->data = new_data;
    buf->cap = new_cap;
    return true;
}

static bool gitw_buf_append(gitw_buf *buf, const void *data, size_t len)
{
    if (len == 0u) {
        return true;
    }
    if (buf->len > ((size_t)-1) - len || !gitw_buf_reserve(buf, buf->len + len)) {
        return false;
    }
    memcpy(buf->data + buf->len, data, len);
    buf->len += len;
    return true;
}

static bool gitw_oid_text_valid(const char *text)
{
    size_t len;
    size_t i;

    if (text == NULL) {
        return false;
    }
    len = strlen(text);
    if (len != 40u && len != 64u) {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool gitw_oid_is_zero(const lv_git_oid *oid)
{
    size_t i;
    for (i = 0u; i < sizeof(oid->hex); ++i) {
        if (oid->hex[i] != '\0') {
            return false;
        }
    }
    return true;
}

/* Run git for a write/plumbing operation. argv is passed without a shell.
 * Optional stdin bytes are fed through a pipe; stdout is captured into out
 * (bounded by GITW_OUT_MAX); stderr is discarded (diagnostics use stable
 * tokens, never raw git output). Returns LV_OK when git was spawned and
 * reaped; *exit_code carries its status. */
static lv_err gitw_run(const char *repo, const char *const *args,
                       const uint8_t *stdin_data, size_t stdin_len,
                       const gitw_env *envs, size_t env_count,
                       gitw_buf *out, int *exit_code, lv_diag *out_diag)
{
    char *argv[GITW_ARGV_MAX];
    size_t argc = 0u;
    size_t i;
    char **envp = NULL;
    char **env_strings = NULL;
    size_t environ_count = 0u;
    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int devnull = -1;
    posix_spawn_file_actions_t actions;
    pid_t pid = 0;
    int spawn_rc;
    int status = 0;
    lv_err rc = LV_OK;
    size_t total = 0u;
    bool wrote_stdin = false;

    if (out != NULL) {
        out->len = 0u;
    }
    if (exit_code != NULL) {
        *exit_code = -1;
    }
    if (repo == NULL || repo[0] == '\0' || args == NULL || exit_code == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "git execution argument is missing");
    }
    if (out == NULL && out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (out == NULL) {
        out = NULL;
    }

    argv[argc++] = "git";
    argv[argc++] = "--no-optional-locks";
    argv[argc++] = "-c";
    argv[argc++] = "commit.gpgsign=false";
    argv[argc++] = "-c";
    argv[argc++] = "tag.gpgsign=false";
    argv[argc++] = "-C";
    argv[argc++] = (char *)repo;
    for (i = 0u; args[i] != NULL; ++i) {
        if (argc + 1u >= GITW_ARGV_MAX) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        "git argument list too long");
        }
        argv[argc++] = (char *)args[i];
    }
    argv[argc] = NULL;

    while (environ[environ_count] != NULL) {
        environ_count += 1u;
    }
    envp = (char **)calloc(environ_count + env_count + 1u, sizeof(char *));
    env_strings = (char **)calloc(env_count + 1u, sizeof(char *));
    if (envp == NULL || env_strings == NULL) {
        free(envp);
        free(env_strings);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    "cannot allocate git environment");
    }
    for (i = 0u; i < environ_count; ++i) {
        envp[i] = environ[i];
    }
    for (i = 0u; i < env_count; ++i) {
        size_t key_len = strlen(envs[i].key);
        size_t val_len = strlen(envs[i].value);
        char *entry = (char *)malloc(key_len + val_len + 2u);
        if (entry == NULL) {
            free(envp);
            for (size_t k = 0u; k < i; ++k) {
                free(env_strings[k]);
            }
            free(env_strings);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        "cannot allocate git environment");
        }
        memcpy(entry, envs[i].key, key_len);
        entry[key_len] = '=';
        memcpy(entry + key_len + 1u, envs[i].value, val_len);
        entry[key_len + 1u + val_len] = '\0';
        env_strings[i] = entry;
        envp[environ_count + i] = entry;
    }
    envp[environ_count + env_count] = NULL;

    if (pipe(out_pipe) != 0) {
        rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                  LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "cannot create git output pipe");
        goto cleanup;
    }
    if (stdin_data != NULL && pipe(in_pipe) != 0) {
        rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                  LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "cannot create git input pipe");
        goto cleanup;
    }
    if (fcntl(out_pipe[0], F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(out_pipe[1], F_SETFD, FD_CLOEXEC) != 0 ||
        (stdin_data != NULL &&
         (fcntl(in_pipe[0], F_SETFD, FD_CLOEXEC) != 0 ||
          fcntl(in_pipe[1], F_SETFD, FD_CLOEXEC) != 0))) {
        rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                  LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "cannot configure git pipes");
        goto cleanup;
    }
    devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (devnull < 0) {
        rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                  LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "cannot open /dev/null for git stderr");
        goto cleanup;
    }
    spawn_rc = posix_spawn_file_actions_init(&actions);
    if (spawn_rc != 0) {
        rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                  LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "cannot initialize spawn actions");
        goto cleanup;
    }
    if (stdin_data != NULL) {
        spawn_rc = posix_spawn_file_actions_adddup2(&actions, in_pipe[0], STDIN_FILENO);
        if (spawn_rc == 0) {
            spawn_rc = posix_spawn_file_actions_addclose(&actions, in_pipe[0]);
        }
        if (spawn_rc == 0) {
            spawn_rc = posix_spawn_file_actions_addclose(&actions, in_pipe[1]);
        }
    } else {
        spawn_rc = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO,
                                                    "/dev/null", O_RDONLY, 0);
    }
    if (spawn_rc == 0) {
        spawn_rc = posix_spawn_file_actions_adddup2(&actions, out_pipe[1], STDOUT_FILENO);
    }
    if (spawn_rc == 0) {
        spawn_rc = posix_spawn_file_actions_addclose(&actions, out_pipe[0]);
    }
    if (spawn_rc == 0) {
        spawn_rc = posix_spawn_file_actions_addclose(&actions, out_pipe[1]);
    }
    if (spawn_rc == 0) {
        spawn_rc = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO,
                                                    "/dev/null", O_WRONLY, 0);
    }
    if (spawn_rc == 0 && devnull != STDIN_FILENO && devnull != STDOUT_FILENO &&
        devnull != STDERR_FILENO) {
        spawn_rc = posix_spawn_file_actions_addclose(&actions, devnull);
    }
    if (spawn_rc == 0) {
        spawn_rc = posix_spawnp(&pid, "git", &actions, NULL, argv, envp);
    }
    posix_spawn_file_actions_destroy(&actions);
    close(devnull);
    devnull = -1;
    close(out_pipe[1]);
    out_pipe[1] = -1;
    if (stdin_data != NULL) {
        close(in_pipe[0]);
        in_pipe[0] = -1;
    }
    if (spawn_rc != 0) {
        rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                  LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  "git could not be executed");
        goto cleanup;
    }

    if (stdin_data != NULL) {
        size_t off = 0u;
        bool write_failed = false;
        while (off < stdin_len) {
            ssize_t n = write(in_pipe[1], stdin_data + off, stdin_len - off);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EPIPE) {
                    break;
                }
                write_failed = true;
                break;
            }
            off += (size_t)n;
        }
        close(in_pipe[1]);
        in_pipe[1] = -1;
        if (write_failed) {
            rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                      LV_E_NOT_READY, LV_REASON_NOT_READY,
                                      "writing git input failed");
            wrote_stdin = true;
            goto reap;
        }
        wrote_stdin = true;
    }

    for (;;) {
        uint8_t chunk[8192];
        ssize_t n = read(out_pipe[0], chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                      LV_E_NOT_READY, LV_REASON_NOT_READY,
                                      "reading git output failed");
            break;
        }
        if (n == 0) {
            break;
        }
        if (out != NULL && total + (size_t)n <= GITW_OUT_MAX) {
            if (!gitw_buf_append(out, chunk, (size_t)n)) {
                rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                          LV_E_INTERNAL, LV_REASON_INTERNAL,
                                          "cannot grow git output buffer");
                break;
            }
        } else if (out != NULL) {
            rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                      LV_E_INTERNAL, LV_REASON_INTERNAL,
                                      "git output exceeds capture bound");
            break;
        }
        if (total > ((size_t)-1) - (size_t)n) {
            rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                      LV_E_INTERNAL, LV_REASON_INTERNAL,
                                      "git output size overflow");
            break;
        }
        total += (size_t)n;
    }
    close(out_pipe[0]);
    out_pipe[0] = -1;

reap:
    for (;;) {
        pid_t w = waitpid(pid, &status, 0);
        if (w == pid) {
            break;
        }
        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (rc == LV_OK) {
            rc = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                      LV_E_NOT_READY, LV_REASON_NOT_READY,
                                      "waiting for git failed");
        }
        break;
    }
    if (rc == LV_OK) {
        if (WIFEXITED(status)) {
            *exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            *exit_code = 128 + WTERMSIG(status);
        } else {
            *exit_code = 128;
        }
        (void)wrote_stdin;
    }

cleanup:
    if (in_pipe[0] >= 0) {
        close(in_pipe[0]);
    }
    if (in_pipe[1] >= 0) {
        close(in_pipe[1]);
    }
    if (out_pipe[0] >= 0) {
        close(out_pipe[0]);
    }
    if (out_pipe[1] >= 0) {
        close(out_pipe[1]);
    }
    if (devnull >= 0) {
        close(devnull);
    }
    for (i = 0u; i < env_count; ++i) {
        free(env_strings[i]);
    }
    free(env_strings);
    free(envp);
    return rc;
}

static lv_err gitw_run_simple(const char *repo, const char *const *args,
                              gitw_buf *out, int *exit_code, lv_diag *out_diag)
{
    return gitw_run(repo, args, NULL, 0u, NULL, 0u, out, exit_code, out_diag);
}

/* Trim trailing CR/LF/space from captured text in place; returns length. */
static size_t gitw_trim_tail(gitw_buf *buf)
{
    while (buf->len > 0u) {
        uint8_t c = buf->data[buf->len - 1u];
        if (c == (uint8_t)'\n' || c == (uint8_t)'\r' || c == (uint8_t)' ' ||
            c == (uint8_t)'\t') {
            buf->len -= 1u;
        } else {
            break;
        }
    }
    return buf->len;
}

static bool gitw_require_repo(const char *repo_path, lv_diag *out_diag)
{
    static const char *const args[] = {"rev-parse", "--git-dir", NULL};
    gitw_buf out;
    int exit_code = 0;
    lv_err err;

    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo_path, args, &out, &exit_code, out_diag);
    gitw_buf_free(&out);
    if (err != LV_OK) {
        return false;
    }
    if (exit_code != 0) {
        lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                             LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                             LVMPS_GIT_DETAIL_NOT_REPO);
        return false;
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return true;
}

static lv_err gitw_resolve(const char *repo_path, const char *rev,
                           lv_git_oid *out_oid, lv_diag *out_diag)
{
    lv_diag local;
    lv_err err;

    memset(&local, 0, sizeof(local));
    err = git_resolve_commit(repo_path, rev, out_oid, &local);
    if (err != LV_OK) {
        if (out_diag != NULL) {
            *out_diag = local;
            if (local.reason == LV_REASON_HANDLE_STALE) {
                out_diag->detail = LVMPS_GIT_DETAIL_UNKNOWN_COMMIT;
            } else {
                out_diag->detail = LVMPS_GIT_DETAIL_IO;
            }
        }
        return err;
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

static bool gitw_identity_valid(const lv_git_identity *id)
{
    size_t i;
    size_t len;

    if (id == NULL) {
        return false;
    }
    if (id->flags != 0u || id->tz_offset_minutes < -840 || id->tz_offset_minutes > 840) {
        return false;
    }
    if (id->name == NULL || id->email == NULL) {
        return false;
    }
    len = strlen(id->name);
    if (len == 0u || len > LVMPS_GIT_NAME_MAX) {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)id->name[i];
        if (c < 0x20u || c == 0x7fu || c == '<' || c == '>' || c == '\n') {
            return false;
        }
    }
    len = strlen(id->email);
    if (len == 0u || len > LVMPS_GIT_EMAIL_MAX) {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)id->email[i];
        if (c <= 0x20u || c == 0x7fu || c == '<' || c == '>') {
            return false;
        }
    }
    if (strchr(id->email, '@') == NULL) {
        return false;
    }
    return true;
}

static void gitw_format_date(int64_t when_seconds, int32_t tz_minutes,
                             char out[40])
{
    int64_t secs = when_seconds;
    int abs_tz = tz_minutes < 0 ? -tz_minutes : tz_minutes;
    char sign = tz_minutes < 0 ? '-' : '+';
    int hh = abs_tz / 60;
    int mm = abs_tz % 60;

    if (secs == 0) {
        secs = (int64_t)time(NULL);
    }
    (void)snprintf(out, 40u, "@%lld %c%02d%02d", (long long)secs, sign, hh, mm);
}

/* Identity environment variables for commit/tag creation. GIT_AUTHOR_DATE and
 * GIT_COMMITTER_DATE hold the same pinned/current timestamp; author and
 * committer identities are always explicit. */
static size_t gitw_identity_env(const lv_git_identity *author,
                                const lv_git_identity *committer,
                                gitw_env envs[6], char dates[2][40])
{
    gitw_format_date(author->when_seconds, author->tz_offset_minutes, dates[0]);
    gitw_format_date(committer->when_seconds, committer->tz_offset_minutes, dates[1]);
    envs[0].key = "GIT_AUTHOR_NAME";
    envs[0].value = author->name;
    envs[1].key = "GIT_AUTHOR_EMAIL";
    envs[1].value = author->email;
    envs[2].key = "GIT_AUTHOR_DATE";
    envs[2].value = dates[0];
    envs[3].key = "GIT_COMMITTER_NAME";
    envs[3].value = committer->name;
    envs[4].key = "GIT_COMMITTER_EMAIL";
    envs[4].value = committer->email;
    envs[5].key = "GIT_COMMITTER_DATE";
    envs[5].value = dates[1];
    return 6u;
}

/* Validate a relative path for git tree entries: non-empty, <= PATH_MAX, no
 * leading/trailing '/', no empty/'.'/'..' component, no control characters and
 * not starting with '-' (never interpreted as a git option). */
static bool gitw_path_valid(const char *path)
{
    const char *p;
    size_t len;

    if (path == NULL || path[0] == '\0' || path[0] == '/' || path[0] == '-') {
        return false;
    }
    len = strlen(path);
    if (len > LVMPS_GIT_PATH_MAX || path[len - 1u] == '/') {
        return false;
    }
    p = path;
    while (*p != '\0') {
        const char *seg = p;
        while (*p != '\0' && *p != '/') {
            unsigned char c = (unsigned char)*p;
            if (c < 0x20u || c == 0x7fu) {
                return false;
            }
            p += 1;
        }
        if (p == seg) {
            return false;
        }
        if ((size_t)(p - seg) == 1u && seg[0] == '.') {
            return false;
        }
        if ((size_t)(p - seg) == 2u && seg[0] == '.' && seg[1] == '.') {
            return false;
        }
        if (*p == '/') {
            p += 1;
            if (*p == '\0') {
                return false;
            }
        }
    }
    return true;
}

static bool gitw_segment_name_valid(const char *name)
{
    size_t len;
    size_t i;

    if (name == NULL || name[0] == '\0' || name[0] == '.') {
        return false;
    }
    len = strlen(name);
    if (len > LVMPS_GIT_SEGMENT_NAME_MAX) {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) {
            return false;
        }
    }
    return true;
}

static bool gitw_ref_and_name_valid(const char *ref, bool is_tag,
                                    const char **out_name)
{
    const char *prefix = is_tag ? "refs/tags/" : "refs/heads/";
    size_t prefix_len = strlen(prefix);
    const char *name;
    size_t len;
    size_t i;

    if (ref == NULL || strncmp(ref, prefix, prefix_len) != 0) {
        return false;
    }
    name = ref + prefix_len;
    len = strlen(name);
    if (len == 0u || len > LVMPS_GIT_REF_MAX - prefix_len || name[0] == '-' ||
        name[0] == '/' || name[len - 1u] == '/' || name[len - 1u] == '.') {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == 0x7fu || c == ' ' || c == '~' || c == '^' ||
            c == ':' || c == '?' || c == '*' || c == '[' || c == '\\' ||
            c == '@' || c == '{' || c == '}') {
            return false;
        }
        if (c == '.' && i + 1u < len && name[i + 1u] == '.') {
            return false;
        }
        if (c == '/' && i + 1u < len && name[i + 1u] == '/') {
            return false;
        }
    }
    /* Reject path components beginning with '.' or ending with ".lock". */
    {
        const char *seg = name;
        const char *end = name + len;
        while (seg < end) {
            const char *slash = strchr(seg, '/');
            size_t seg_len = slash != NULL ? (size_t)(slash - seg) : (size_t)(end - seg);
            if (seg_len == 0u || seg[0] == '.') {
                return false;
            }
            if (seg_len >= 5u && memcmp(seg + seg_len - 5u, ".lock", 5u) == 0) {
                return false;
            }
            if (slash == NULL) {
                break;
            }
            seg = slash + 1;
        }
    }
    if (out_name != NULL) {
        *out_name = name;
    }
    return true;
}

static bool gitw_tagger_name_valid(const char *name)
{
    size_t len;
    size_t i;

    if (name == NULL || name[0] == '\0' || name[0] == '/') {
        return false;
    }
    len = strlen(name);
    if (len > LVMPS_GIT_REF_MAX - (sizeof("refs/tags/") - 1u) || name[len - 1u] == '/') {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == 0x7fu || c == ' ' || c == '~' || c == '^' ||
            c == ':' || c == '?' || c == '*' || c == '[' || c == '\\' ||
            c == '@' || c == '{' || c == '}') {
            return false;
        }
        if (c == '.' && i + 1u < len && name[i + 1u] == '.') {
            return false;
        }
        if (c == '/' && i + 1u < len && name[i + 1u] == '/') {
            return false;
        }
    }
    if (name[0] == '.' || name[0] == '-') {
        return false;
    }
    return true;
}

/* Run update-ref with an explicit old value (zero oid = create). */
static lv_err gitw_update_ref_cas(const char *repo, const char *ref,
                                  const lv_git_oid *new_oid,
                                  const lv_git_oid *old_oid, lv_diag *out_diag)
{
    char stdin_line[512];
    char zero[LVMPS_GIT_OID_HEX_MAX + 1u];
    lv_git_oid zero_oid;
    const lv_git_oid *old = old_oid;
    static const char *const args[] = {"update-ref", "--stdin", NULL};
    int n;
    int exit_code = 0;
    lv_err err;
    gitw_buf out;

    memset(zero, '0', sizeof(zero) - 1u);
    zero[sizeof(zero) - 1u] = '\0';
    memset(&zero_oid, 0, sizeof(zero_oid));
    if (old == NULL) {
        memcpy(zero_oid.hex, zero, strlen(new_oid->hex));
        old = &zero_oid;
    }
    n = snprintf(stdin_line, sizeof(stdin_line), "update %s %s %s\n", ref,
                 new_oid->hex, old->hex);
    if (n <= 0 || (size_t)n >= sizeof(stdin_line)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    memset(&out, 0, sizeof(out));
    err = gitw_run(repo, args, (const uint8_t *)stdin_line, (size_t)n,
                   NULL, 0u, &out, &exit_code, out_diag);
    gitw_buf_free(&out);
    if (err != LV_OK) {
        return err;
    }
    if (exit_code != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_REF_STALE);
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

static bool gitw_ref_exists(const char *repo, const char *ref)
{
    const char *args[] = {"rev-parse", "--verify", "--quiet",
                          "--end-of-options", NULL, NULL};
    gitw_buf out;
    int exit_code = 0;
    lv_err err;

    args[4] = ref;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo, args, &out, &exit_code, NULL);
    gitw_buf_free(&out);
    return err == LV_OK && exit_code == 0;
}

/* Recursively create directories (mkdir -p). Returns LV_OK or E_NOT_READY. */
static lv_err gitw_mkdir_p(const char *path, lv_diag *out_diag)
{
    char tmp[GITW_TMP_MAX];
    size_t len;
    size_t i;

    if (path == NULL || path[0] == '\0') {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_PATH);
    }
    len = strlen(path);
    if (len >= sizeof(tmp)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_PATH);
    }
    memcpy(tmp, path, len + 1u);
    for (i = 1u; i < len; ++i) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_NOT_READY, LV_REASON_NOT_READY,
                                            LVMPS_GIT_DETAIL_IO);
            }
            tmp[i] = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_GIT_DETAIL_IO);
    }
    return LV_OK;
}

/* Create a temporary directory for an index/message file; caller removes. */
static bool gitw_make_tmpdir(char out[GITW_TMP_MAX])
{
    const char *base = getenv("TMPDIR");
    int n;

    if (base == NULL || base[0] == '\0') {
        base = "/tmp";
    }
    n = snprintf(out, GITW_TMP_MAX, "%s/lvmps-gitw-XXXXXX", base);
    if (n <= 0 || (size_t)n >= GITW_TMP_MAX) {
        return false;
    }
    return mkdtemp(out) != NULL;
}

/* Best-effort recursive removal of a temporary directory created by us. */
static void gitw_rm_rf_tmp(const char *path)
{
    struct stat st;

    if (path == NULL || stat(path, &st) != 0) {
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *dir = opendir(path);
        struct dirent *ent;
        if (dir != NULL) {
            while ((ent = readdir(dir)) != NULL) {
                char child[GITW_TMP_MAX];
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                    continue;
                }
                if (snprintf(child, sizeof(child), "%s/%s", path, ent->d_name) <
                    (int)sizeof(child)) {
                    gitw_rm_rf_tmp(child);
                }
            }
            closedir(dir);
        }
        (void)rmdir(path);
    } else {
        (void)unlink(path);
    }
}

/* ---------------------------------------------------------------- repo */

lv_err lvmps_git_create_repo(const char *repo_path, const char *initial_branch,
                             uint32_t flags, lv_diag *out_diag)
{
    struct stat st;
    bool bare;
    char init_arg[LVMPS_GIT_REF_MAX + 32u];
    const char *args[5];
    int exit_code = 0;
    lv_err err;
    gitw_buf out;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (repo_path == NULL || repo_path[0] == '\0' || initial_branch == NULL ||
        initial_branch[0] == '\0' ||
        initial_branch[0] == '-' || initial_branch[0] == '/' ||
        strchr(initial_branch, ' ') != NULL ||
        (flags & LV_GIT_REPO_FLAG_RESERVED_MASK) != 0u ||
        strlen(initial_branch) > LVMPS_GIT_REF_MAX - (sizeof("refs/heads/") - 1u)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    bare = (flags & LV_GIT_REPO_FLAG_BARE) != 0u;
    if (stat(repo_path, &st) == 0) {
        if (!S_ISDIR(st.st_mode)) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_NOT_READY, LV_REASON_NOT_READY,
                                        LVMPS_GIT_DETAIL_EXISTS);
        }
        {
            DIR *dir = opendir(repo_path);
            struct dirent *ent;
            bool non_empty = false;
            if (dir == NULL) {
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_NOT_READY, LV_REASON_NOT_READY,
                                            LVMPS_GIT_DETAIL_IO);
            }
            while ((ent = readdir(dir)) != NULL) {
                if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
                    non_empty = true;
                    break;
                }
            }
            closedir(dir);
            if (non_empty) {
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_NOT_READY, LV_REASON_NOT_READY,
                                            LVMPS_GIT_DETAIL_EXISTS);
            }
        }
    } else if (errno == ENOENT) {
        err = gitw_mkdir_p(repo_path, out_diag);
        if (err != LV_OK) {
            return err;
        }
    } else {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_GIT_DETAIL_IO);
    }

    (void)snprintf(init_arg, sizeof(init_arg), "--initial-branch=%s", initial_branch);
    args[0] = "init";
    args[1] = "--quiet";
    if (bare) {
        args[2] = "--bare";
        args[3] = NULL;
    } else {
        args[2] = init_arg;
        args[3] = NULL;
    }
    args[4] = NULL;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo_path, args, &out, &exit_code, out_diag);
    gitw_buf_free(&out);
    if (err != LV_OK) {
        return err;
    }
    if (exit_code != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_GIT_DETAIL_IO);
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

/* ----------------------------------------------------------- path state */

/* Inspect one path in a commit tree. *out_file: exact blob exists; *out_dir:
 * some entry lives below it; *out_ancestor_file: one of its parent components
 * is a blob. commit_hex empty/NULL means the empty tree. */
static lv_err gitw_path_state(const char *repo, const char *commit_hex,
                              const char *path, bool *out_file, bool *out_dir,
                              bool *out_ancestor_file, lv_diag *out_diag)
{
    const char *args[8];
    gitw_buf out;
    int exit_code = 0;
    lv_err err;
    size_t path_len = strlen(path);
    size_t off = 0u;

    *out_file = false;
    *out_dir = false;
    *out_ancestor_file = false;
    if (commit_hex == NULL || commit_hex[0] == '\0') {
        return LV_OK;
    }
    args[0] = "ls-tree";
    args[1] = "-r";
    args[2] = "-z";
    args[3] = "--name-only";
    args[4] = commit_hex;
    args[5] = NULL;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo, args, &out, &exit_code, out_diag);
    if (err != LV_OK) {
        gitw_buf_free(&out);
        return err;
    }
    if (exit_code != 0) {
        gitw_buf_free(&out);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
    }
    while (off < out.len) {
        const uint8_t *entry = out.data + off;
        size_t elen = 0u;
        while (off + elen < out.len && entry[elen] != 0u) {
            elen += 1u;
        }
        off += elen + 1u;
        if (elen == path_len && memcmp(entry, path, path_len) == 0) {
            *out_file = true;
        } else if (elen > path_len + 1u &&
                   memcmp(entry, path, path_len) == 0 && entry[path_len] == '/') {
            *out_dir = true;
        } else if (path_len > elen + 1u &&
                   memcmp(path, entry, elen) == 0 && path[elen] == '/') {
            *out_ancestor_file = true;
        }
    }
    gitw_buf_free(&out);
    return LV_OK;
}

/* ------------------------------------------------------------- commit */

lv_err lvmps_git_commit(const char *repo_path,
                        const lv_git_commit_request *request,
                        lv_git_commit_result *out, lv_diag *out_diag)
{
    bool is_tag;
    bool creating;
    bool has_continues;
    const char *ref_name = NULL;
    const char *base_hex = NULL;
    lv_git_oid base_oid;
    lv_git_oid parent_oid;
    lv_git_oid expected_oid;
    lv_git_oid new_oid;
    char tmpdir[GITW_TMP_MAX];
    char index_path[GITW_TMP_MAX];
    char msg_path[GITW_TMP_MAX];
    char tree_hex[LVMPS_GIT_OID_HEX_MAX + 1u];
    char *index_env_value = NULL;
    gitw_env envs[7];
    char dates[2][40];
    size_t env_count;
    const char *const *change_paths = NULL;
    char **sorted_paths = NULL;
    uint32_t i;
    uint32_t j;
    lv_err err = LV_OK;
    bool tmp_ready = false;
    bool index_ready = false;
    gitw_buf msg;
    int exit_code = 0;
    lv_git_file_change *changes = NULL;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (request == NULL || request->struct_size != sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u || request->reserved2 != 0u ||
        request->repo_path == NULL || request->repo_path[0] == '\0' ||
        request->ref == NULL || request->message == NULL ||
        request->message[0] == '\0' || strlen(request->message) > LVMPS_GIT_MESSAGE_MAX ||
        request->changes == NULL || request->change_count == 0u ||
        request->change_count > LVMPS_GIT_FILE_MAX || out == NULL ||
        !gitw_identity_valid(&request->author) ||
        !gitw_identity_valid(&request->committer)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    repo_path = request->repo_path;
    is_tag = strncmp(request->ref, "refs/tags/", 10u) == 0;
    if (strncmp(request->ref, "refs/heads/", 11u) != 0 && !is_tag) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_GIT_DETAIL_REF_NAMESPACE);
    }
    if (!gitw_ref_and_name_valid(request->ref, is_tag, &ref_name)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_GIT_DETAIL_REF_NAMESPACE);
    }
    (void)ref_name;
    creating = (request->expected_old == NULL || request->expected_old[0] == '\0');
    if (is_tag && !creating) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_GIT_DETAIL_REF_NAMESPACE);
    }
    if (!creating && !gitw_oid_text_valid(request->expected_old)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    if (!creating && !is_tag && request->parent != NULL && request->parent[0] != '\0') {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    has_continues = request->continues_from_segment != NULL &&
                    request->continues_from_segment[0] != '\0';
    if (has_continues || (request->continues_from_commit != NULL &&
                          request->continues_from_commit[0] != '\0')) {
        if (!has_continues || request->continues_from_commit == NULL ||
            request->continues_from_commit[0] == '\0' ||
            !gitw_segment_name_valid(request->continues_from_segment) ||
            !gitw_oid_text_valid(request->continues_from_commit)) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_GIT_DETAIL_ARGS);
        }
    }

    /* Validate every change path and detect duplicate/conflicting paths. */
    sorted_paths = (char **)calloc(request->change_count, sizeof(char *));
    if (sorted_paths == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    for (i = 0u; i < request->change_count; ++i) {
        const lv_git_file_change *ch = &request->changes[i];
        if (ch->struct_size != sizeof(*ch) ||
            (ch->flags & LV_GIT_FILE_FLAG_RESERVED_MASK) != 0u ||
            ch->path == NULL || !gitw_path_valid(ch->path) ||
            (ch->data.ptr == NULL && ch->data.len != 0u) ||
            ((ch->flags & LV_GIT_FILE_FLAG_DELETE) != 0u && ch->data.len != 0u)) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_GIT_DETAIL_PATH);
            goto cleanup;
        }
        sorted_paths[i] = (char *)ch->path;
    }
    for (i = 0u; i < request->change_count; ++i) {
        for (j = i + 1u; j < request->change_count; ++j) {
            if (strcmp(sorted_paths[i], sorted_paths[j]) == 0) {
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_INTERNAL, LV_REASON_INTERNAL,
                                           LVMPS_GIT_DETAIL_PATH_CONFLICT);
                goto cleanup;
            }
        }
    }
    for (i = 0u; i < request->change_count; ++i) {
        size_t alen = strlen(sorted_paths[i]);
        for (j = 0u; j < request->change_count; ++j) {
            if (i == j) {
                continue;
            }
            if (strncmp(sorted_paths[j], sorted_paths[i], alen) == 0 &&
                sorted_paths[j][alen] == '/') {
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_INTERNAL, LV_REASON_INTERNAL,
                                           LVMPS_GIT_DETAIL_PATH_CONFLICT);
                goto cleanup;
            }
        }
    }
    change_paths = (const char *const *)sorted_paths;
    (void)change_paths;
    changes = NULL;

    if (!gitw_require_repo(repo_path, out_diag)) {
        err = out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
        goto cleanup;
    }

    memset(&base_oid, 0, sizeof(base_oid));
    memset(&parent_oid, 0, sizeof(parent_oid));
    memset(&expected_oid, 0, sizeof(expected_oid));
    if (!creating) {
        err = gitw_resolve(repo_path, request->expected_old, &expected_oid, out_diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        base_hex = expected_oid.hex;
        parent_oid = expected_oid;
    } else if (request->parent != NULL && request->parent[0] != '\0') {
        err = gitw_resolve(repo_path, request->parent, &parent_oid, out_diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        base_hex = parent_oid.hex;
    } else {
        base_hex = NULL;
    }

    /* Delete/conflict checks against the base tree. */
    for (i = 0u; i < request->change_count; ++i) {
        const lv_git_file_change *ch = &request->changes[i];
        bool is_file = false;
        bool is_dir = false;
        bool ancestor_file = false;
        err = gitw_path_state(repo_path, base_hex, ch->path, &is_file, &is_dir,
                              &ancestor_file, out_diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        if ((ch->flags & LV_GIT_FILE_FLAG_DELETE) != 0u) {
            if (!is_file || is_dir) {
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                           LVMPS_GIT_DETAIL_PATH_MISSING);
                goto cleanup;
            }
        } else if (is_dir || ancestor_file) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_GIT_DETAIL_PATH_CONFLICT);
            goto cleanup;
        }
    }

    if (!gitw_make_tmpdir(tmpdir)) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_GIT_DETAIL_IO);
        goto cleanup;
    }
    tmp_ready = true;
    if (snprintf(index_path, sizeof(index_path), "%s/index", tmpdir) >=
            (int)sizeof(index_path) ||
        snprintf(msg_path, sizeof(msg_path), "%s/msg", tmpdir) >=
            (int)sizeof(msg_path)) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_GIT_DETAIL_ARGS);
        goto cleanup;
    }
    index_env_value = (char *)malloc(strlen(index_path) + 1u);
    if (index_env_value == NULL) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_GIT_DETAIL_ARGS);
        goto cleanup;
    }
    memcpy(index_env_value, index_path, strlen(index_path) + 1u);

    /* Populate a private index from the base tree (or leave it absent for a
     * root commit), then apply explicit changes. The repository's index and
     * working tree are never touched. */
    envs[6].key = "GIT_INDEX_FILE";
    envs[6].value = index_env_value;
    if (base_hex != NULL) {
        const char *read_tree_args[] = {"read-tree", NULL, NULL};
        gitw_buf cap_rt;
        read_tree_args[1] = base_hex;
        memset(&cap_rt, 0, sizeof(cap_rt));
        err = gitw_run(repo_path, read_tree_args, NULL, 0u, envs + 6, 1u,
                       &cap_rt, &exit_code, out_diag);
        gitw_buf_free(&cap_rt);
        if (err != LV_OK) {
            goto cleanup;
        }
        if (exit_code != 0) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                       LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
            goto cleanup;
        }
    }
    index_ready = true;

    for (i = 0u; i < request->change_count; ++i) {
        const lv_git_file_change *ch = &request->changes[i];
        if ((ch->flags & LV_GIT_FILE_FLAG_DELETE) != 0u) {
            const char *rm_args[] = {"update-index", "--force-remove",
                                     NULL, NULL};
            gitw_buf cap_rm;
            rm_args[2] = ch->path;
            memset(&cap_rm, 0, sizeof(cap_rm));
            err = gitw_run(repo_path, rm_args, NULL, 0u, envs + 6, 1u, &cap_rm,
                           &exit_code, out_diag);
            gitw_buf_free(&cap_rm);
            if (err != LV_OK) {
                goto cleanup;
            }
            if (exit_code != 0) {
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                           LVMPS_GIT_DETAIL_PATH_MISSING);
                goto cleanup;
            }
        } else {
            static const char *const hash_args[] = {"hash-object", "-w", "--stdin", NULL};
            const char *add_args[] = {"update-index", "--add",
                                      "--cacheinfo", NULL, NULL, NULL, NULL};
            char mode[8];
            gitw_buf cap_hash;
            gitw_buf cap_add;
            memset(&cap_hash, 0, sizeof(cap_hash));
            err = gitw_run(repo_path, hash_args, ch->data.ptr, ch->data.len,
                           NULL, 0u, &cap_hash, &exit_code, out_diag);
            if (err != LV_OK) {
                gitw_buf_free(&cap_hash);
                goto cleanup;
            }
            (void)gitw_trim_tail(&cap_hash);
            if (exit_code != 0 || !gitw_buf_append(&cap_hash, "", 1u) ||
                !gitw_oid_text_valid((const char *)cap_hash.data)) {
                gitw_buf_free(&cap_hash);
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_NOT_READY, LV_REASON_NOT_READY,
                                           LVMPS_GIT_DETAIL_IO);
                goto cleanup;
            }
            (void)snprintf(mode, sizeof(mode), "%s",
                           (ch->flags & LV_GIT_FILE_FLAG_EXECUTABLE) != 0u ? "100755"
                                                                         : "100644");
            add_args[3] = mode;
            add_args[4] = (const char *)cap_hash.data;
            add_args[5] = ch->path;
            memset(&cap_add, 0, sizeof(cap_add));
            err = gitw_run(repo_path, add_args, NULL, 0u, envs + 6, 1u, &cap_add,
                           &exit_code, out_diag);
            gitw_buf_free(&cap_add);
            gitw_buf_free(&cap_hash);
            if (err != LV_OK) {
                goto cleanup;
            }
            if (exit_code != 0) {
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_INTERNAL, LV_REASON_INTERNAL,
                                           LVMPS_GIT_DETAIL_PATH_CONFLICT);
                goto cleanup;
            }
        }
    }

    /* write-tree: capture the tree id; the message file is written later. */
    {
        static const char *const wt_args[] = {"write-tree", NULL};
        gitw_buf cap_wt;
        memset(&cap_wt, 0, sizeof(cap_wt));
        err = gitw_run(repo_path, wt_args, NULL, 0u, envs + 6, 1u, &cap_wt,
                       &exit_code, out_diag);
        if (err != LV_OK) {
            gitw_buf_free(&cap_wt);
            goto cleanup;
        }
        (void)gitw_trim_tail(&cap_wt);
        if (exit_code != 0 ||
            (cap_wt.len != 40u && cap_wt.len != 64u) ||
            cap_wt.len > LVMPS_GIT_OID_HEX_MAX) {
            gitw_buf_free(&cap_wt);
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_GIT_DETAIL_IO);
            goto cleanup;
        }
        memcpy(tree_hex, cap_wt.data, cap_wt.len);
        tree_hex[cap_wt.len] = '\0';
        gitw_buf_free(&cap_wt);
        if (!gitw_oid_text_valid(tree_hex)) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_GIT_DETAIL_IO);
            goto cleanup;
        }
    }

    /* Build the commit message; a non-root segment first commit carries
     * exactly one Continues-From trailer at the end of the message body. */
    memset(&msg, 0, sizeof(msg));
    if (!gitw_buf_append(&msg, request->message, strlen(request->message))) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_GIT_DETAIL_ARGS);
        goto cleanup_msg;
    }
    if (has_continues) {
        const char *scan = request->message;
        while (*scan != '\0') {
            if (strncmp(scan, "Continues-From:", 15u) == 0 &&
                (scan == request->message || scan[-1] == '\n')) {
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_INTERNAL, LV_REASON_INTERNAL,
                                           LVMPS_GIT_DETAIL_MESSAGE);
                goto cleanup_msg;
            }
            scan = strchr(scan, '\n');
            if (scan == NULL) {
                break;
            }
            scan += 1;
        }
        if (msg.len > 0u && msg.data[msg.len - 1u] != (uint8_t)'\n' &&
            !gitw_buf_append(&msg, "\n", 1u)) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_GIT_DETAIL_ARGS);
            goto cleanup_msg;
        }
        if (!gitw_buf_append(&msg, "\nContinues-From: ", 17u) ||
            !gitw_buf_append(&msg, request->continues_from_segment,
                             strlen(request->continues_from_segment)) ||
            !gitw_buf_append(&msg, "#", 1u) ||
            !gitw_buf_append(&msg, request->continues_from_commit,
                             strlen(request->continues_from_commit)) ||
            !gitw_buf_append(&msg, "\n", 1u)) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_GIT_DETAIL_ARGS);
            goto cleanup_msg;
        }
    } else {
        if (msg.len > 0u && msg.data[msg.len - 1u] != (uint8_t)'\n' &&
            !gitw_buf_append(&msg, "\n", 1u)) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_GIT_DETAIL_ARGS);
            goto cleanup_msg;
        }
    }
    {
        int fd = open(msg_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        size_t off = 0u;
        bool write_ok = fd >= 0;
        while (write_ok && off < msg.len) {
            ssize_t n = write(fd, msg.data + off, msg.len - off);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                write_ok = false;
                break;
            }
            off += (size_t)n;
        }
        if (fd >= 0 && close(fd) != 0) {
            write_ok = false;
        }
        if (!write_ok) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_GIT_DETAIL_IO);
            goto cleanup_msg;
        }
    }

    /* commit-tree */
    {
        const char *ct_args[8];
        size_t argc = 0u;
        gitw_buf cap_ct;
        env_count = gitw_identity_env(&request->author, &request->committer,
                                      envs, dates);
        ct_args[argc++] = "commit-tree";
        ct_args[argc++] = tree_hex;
        if (!gitw_oid_is_zero(&parent_oid)) {
            ct_args[argc++] = "-p";
            ct_args[argc++] = parent_oid.hex;
        }
        ct_args[argc++] = "-F";
        ct_args[argc++] = msg_path;
        ct_args[argc] = NULL;
        memset(&cap_ct, 0, sizeof(cap_ct));
        err = gitw_run(repo_path, ct_args, NULL, 0u, envs, env_count, &cap_ct,
                       &exit_code, out_diag);
        if (err != LV_OK) {
            gitw_buf_free(&cap_ct);
            goto cleanup_msg;
        }
        (void)gitw_trim_tail(&cap_ct);
        if (exit_code != 0 || !gitw_buf_append(&cap_ct, "", 1u) ||
            !gitw_oid_text_valid((const char *)cap_ct.data)) {
            gitw_buf_free(&cap_ct);
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_GIT_DETAIL_IO);
            goto cleanup_msg;
        }
        memcpy(new_oid.hex, cap_ct.data, strlen((const char *)cap_ct.data) + 1u);
        gitw_buf_free(&cap_ct);
    }
    gitw_buf_free(&msg);

    /* Advancing the ref is the commit point: explicit compare-and-swap. */
    err = gitw_update_ref_cas(repo_path, request->ref, &new_oid,
                              creating ? NULL : &expected_oid, out_diag);
    if (err != LV_OK) {
        if (out_diag != NULL && out_diag->detail != NULL &&
            strcmp(out_diag->detail, LVMPS_GIT_DETAIL_REF_STALE) == 0) {
            if (creating && is_tag) {
                out_diag->status = LV_E_OUT_OF_SCOPE;
                out_diag->reason = LV_REASON_OUT_OF_SCOPE;
                out_diag->detail = LVMPS_GIT_DETAIL_TAG_EXISTS;
            } else if (creating) {
                out_diag->detail = LVMPS_GIT_DETAIL_REF_STALE;
            }
        }
        goto cleanup;
    }

    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->flags = (creating ? LV_GIT_COMMIT_RESULT_FLAG_CREATED_REF : 0u) |
                 (has_continues ? LV_GIT_COMMIT_RESULT_FLAG_CONTINUES_FROM : 0u);
    out->commit = new_oid;
    out->parent = parent_oid;
    if (!creating) {
        out->old_ref = expected_oid;
    }
    out->files_applied = request->change_count;
    err = LV_OK;
    goto cleanup;

cleanup_msg:
    gitw_buf_free(&msg);
cleanup:
    free(index_env_value);
    free(sorted_paths);
    (void)index_ready;
    (void)changes;
    if (tmp_ready) {
        gitw_rm_rf_tmp(tmpdir);
    }
    return err;
}

/* ------------------------------------------------------- refs and tags */

lv_err lvmps_git_update_ref(const char *repo_path, const char *ref,
                            const char *new_commit, const char *expected_old,
                            lv_git_oid *out_old, lv_diag *out_diag)
{
    bool is_tag;
    bool creating;
    lv_git_oid expected_oid;
    lv_git_oid new_oid;
    lv_err err;
    bool is_anc = false;

    if (out_old != NULL) {
        memset(out_old, 0, sizeof(*out_old));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (repo_path == NULL || repo_path[0] == '\0' || ref == NULL ||
        new_commit == NULL || new_commit[0] == '\0' || out_old == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    is_tag = strncmp(ref, "refs/tags/", 10u) == 0;
    if (!is_tag && strncmp(ref, "refs/heads/", 11u) != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_GIT_DETAIL_REF_NAMESPACE);
    }
    if (!gitw_ref_and_name_valid(ref, is_tag, NULL)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_GIT_DETAIL_REF_NAMESPACE);
    }
    creating = (expected_old == NULL || expected_old[0] == '\0');
    if (is_tag && !creating) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_GIT_DETAIL_REF_NAMESPACE);
    }
    if (!creating && !gitw_oid_text_valid(expected_old)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    if (!gitw_require_repo(repo_path, out_diag)) {
        return out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
    }
    err = gitw_resolve(repo_path, new_commit, &new_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    if (is_tag) {
        if (gitw_ref_exists(repo_path, ref)) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                        LVMPS_GIT_DETAIL_TAG_EXISTS);
        }
        err = gitw_update_ref_cas(repo_path, ref, &new_oid, NULL, out_diag);
        if (err != LV_OK) {
            if (out_diag != NULL) {
                out_diag->status = LV_E_OUT_OF_SCOPE;
                out_diag->reason = LV_REASON_OUT_OF_SCOPE;
                out_diag->detail = LVMPS_GIT_DETAIL_TAG_EXISTS;
            }
            return err;
        }
        memset(out_old, 0, sizeof(*out_old));
        return LV_OK;
    }
    if (creating) {
        err = gitw_update_ref_cas(repo_path, ref, &new_oid, NULL, out_diag);
        if (err != LV_OK) {
            return err;
        }
        memset(out_old, 0, sizeof(*out_old));
        return LV_OK;
    }
    err = gitw_resolve(repo_path, expected_old, &expected_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_git_is_ancestor(repo_path, expected_oid.hex, new_oid.hex,
                                &is_anc, out_diag);
    if (err != LV_OK) {
        return err;
    }
    if (!is_anc) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_GIT_DETAIL_NOT_FAST_FORWARD);
    }
    err = gitw_update_ref_cas(repo_path, ref, &new_oid, &expected_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    *out_old = expected_oid;
    return LV_OK;
}

lv_err lvmps_git_create_tag(const char *repo_path, const char *tag_name,
                            const char *commit, const lv_git_identity *tagger,
                            const char *message, lv_git_oid *out_tag,
                            lv_diag *out_diag)
{
    char ref[LVMPS_GIT_REF_MAX + 32u];
    char date[40];
    char header[1024];
    lv_git_oid commit_oid;
    lv_git_oid tag_oid;
    gitw_buf body;
    gitw_buf cap;
    const char *mktag_args[] = {"mktag", NULL};
    int exit_code = 0;
    int n;
    lv_err err;
    size_t msg_len = message != NULL ? strlen(message) : 0u;

    if (out_tag != NULL) {
        memset(out_tag, 0, sizeof(*out_tag));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (repo_path == NULL || repo_path[0] == '\0' || tag_name == NULL ||
        !gitw_tagger_name_valid(tag_name) || commit == NULL || commit[0] == '\0' ||
        tagger == NULL || !gitw_identity_valid(tagger) || out_tag == NULL ||
        msg_len > LVMPS_GIT_MESSAGE_MAX) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    n = snprintf(ref, sizeof(ref), "refs/tags/%s", tag_name);
    if (n <= 0 || (size_t)n >= sizeof(ref)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    if (!gitw_require_repo(repo_path, out_diag)) {
        return out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
    }
    err = gitw_resolve(repo_path, commit, &commit_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    if (gitw_ref_exists(repo_path, ref)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_GIT_DETAIL_TAG_EXISTS);
    }
    gitw_format_date(tagger->when_seconds, tagger->tz_offset_minutes, date);
    {
        /* date is "@<secs> <tz>"; the tagger header wants "<secs> <tz>". */
        const char *d = date[0] == '@' ? date + 1 : date;
        n = snprintf(header, sizeof(header),
                     "object %s\ntype commit\ntag %s\ntagger %s <%s> %s\n\n",
                     commit_oid.hex, tag_name, tagger->name, tagger->email, d);
    }
    if (n <= 0 || (size_t)n >= sizeof(header)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    memset(&body, 0, sizeof(body));
    if (!gitw_buf_append(&body, header, (size_t)n) ||
        (msg_len > 0u && !gitw_buf_append(&body, message, msg_len)) ||
        (msg_len > 0u && message[msg_len - 1u] != '\n' &&
         !gitw_buf_append(&body, "\n", 1u))) {
        gitw_buf_free(&body);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    memset(&cap, 0, sizeof(cap));
    err = gitw_run(repo_path, mktag_args, body.data, body.len, NULL, 0u,
                   &cap, &exit_code, out_diag);
    gitw_buf_free(&body);
    if (err != LV_OK) {
        gitw_buf_free(&cap);
        return err;
    }
    (void)gitw_trim_tail(&cap);
    if (exit_code != 0 || !gitw_buf_append(&cap, "", 1u) ||
        !gitw_oid_text_valid((const char *)cap.data)) {
        gitw_buf_free(&cap);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_GIT_DETAIL_IO);
    }
    memcpy(tag_oid.hex, cap.data, strlen((const char *)cap.data) + 1u);
    gitw_buf_free(&cap);
    err = gitw_update_ref_cas(repo_path, ref, &tag_oid, NULL, out_diag);
    if (err != LV_OK) {
        if (out_diag != NULL) {
            out_diag->status = LV_E_OUT_OF_SCOPE;
            out_diag->reason = LV_REASON_OUT_OF_SCOPE;
            out_diag->detail = LVMPS_GIT_DETAIL_TAG_EXISTS;
        }
        return err;
    }
    *out_tag = tag_oid;
    return LV_OK;
}

/* --------------------------------------------------------- ancestry */

static lv_err gitw_is_ancestor(const char *repo, const char *ancestor_hex,
                               const char *descendant_hex, bool *out_is,
                               lv_diag *out_diag)
{
    const char *args[6];
    gitw_buf out;
    int exit_code = 0;
    lv_err err;

    args[0] = "merge-base";
    args[1] = "--is-ancestor";
    args[2] = ancestor_hex;
    args[3] = descendant_hex;
    args[4] = NULL;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo, args, &out, &exit_code, out_diag);
    gitw_buf_free(&out);
    if (err != LV_OK) {
        return err;
    }
    if (exit_code == 0) {
        *out_is = true;
        if (out_diag != NULL) {
            lvmps_diag_clear(out_diag);
        }
        return LV_OK;
    }
    if (exit_code == 1) {
        *out_is = false;
        if (out_diag != NULL) {
            lvmps_diag_clear(out_diag);
        }
        return LV_OK;
    }
    return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
}

lv_err lvmps_git_is_ancestor(const char *repo_path, const char *ancestor,
                             const char *descendant, bool *out_is_ancestor,
                             lv_diag *out_diag)
{
    lv_git_oid anc_oid;
    lv_git_oid desc_oid;
    lv_err err;

    if (out_is_ancestor != NULL) {
        *out_is_ancestor = false;
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (repo_path == NULL || repo_path[0] == '\0' || ancestor == NULL ||
        ancestor[0] == '\0' || descendant == NULL || descendant[0] == '\0' ||
        out_is_ancestor == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    if (!gitw_require_repo(repo_path, out_diag)) {
        return out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
    }
    err = gitw_resolve(repo_path, ancestor, &anc_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    err = gitw_resolve(repo_path, descendant, &desc_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    return gitw_is_ancestor(repo_path, anc_oid.hex, desc_oid.hex,
                            out_is_ancestor, out_diag);
}

/* ----------------------------------------------------------- rollback */

/* Resolve <commit>^{tree}. */
static lv_err gitw_resolve_tree(const char *repo, const char *commit_hex,
                                lv_git_oid *out_tree, lv_diag *out_diag)
{
    char spec[LVMPS_GIT_OID_HEX_MAX + 16u];
    const char *args[8];
    gitw_buf out;
    int exit_code = 0;
    lv_err err;

    (void)snprintf(spec, sizeof(spec), "%s^{tree}", commit_hex);
    args[0] = "rev-parse";
    args[1] = "--verify";
    args[2] = "--quiet";
    args[3] = "--end-of-options";
    args[4] = spec;
    args[5] = NULL;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo, args, &out, &exit_code, out_diag);
    if (err != LV_OK) {
        gitw_buf_free(&out);
        return err;
    }
    (void)gitw_trim_tail(&out);
    if (exit_code != 0 || !gitw_buf_append(&out, "", 1u) ||
        !gitw_oid_text_valid((const char *)out.data)) {
        gitw_buf_free(&out);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
    }
    memcpy(out_tree->hex, out.data, strlen((const char *)out.data) + 1u);
    gitw_buf_free(&out);
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

lv_err lvmps_git_rollback(const char *repo_path,
                          const lv_git_rollback_request *request,
                          lv_git_rollback_result *out, lv_diag *out_diag)
{
    lv_git_oid current_oid;
    lv_git_oid target_oid;
    lv_git_oid target_tree;
    lv_git_oid current_tree;
    lv_git_oid new_oid;
    char tmpdir[GITW_TMP_MAX];
    char msg_path[GITW_TMP_MAX];
    bool tmp_ready = false;
    gitw_env envs[6];
    char dates[2][40];
    size_t env_count;
    lv_err err = LV_OK;
    int exit_code = 0;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (request == NULL || request->struct_size != sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u || request->reserved2 != 0u ||
        request->repo_path == NULL || request->repo_path[0] == '\0' ||
        request->ref == NULL || strncmp(request->ref, "refs/heads/", 11u) != 0 ||
        !gitw_ref_and_name_valid(request->ref, false, NULL) ||
        request->target_commit == NULL || request->target_commit[0] == '\0' ||
        request->expected_current == NULL ||
        !gitw_oid_text_valid(request->expected_current) ||
        request->message == NULL || request->message[0] == '\0' ||
        strlen(request->message) > LVMPS_GIT_MESSAGE_MAX || out == NULL ||
        !gitw_identity_valid(&request->author) ||
        !gitw_identity_valid(&request->committer)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    repo_path = request->repo_path;
    if (!gitw_require_repo(repo_path, out_diag)) {
        return out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
    }
    err = gitw_resolve(repo_path, request->ref, &current_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    if (strcmp(current_oid.hex, request->expected_current) != 0) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_REF_STALE);
    }
    err = gitw_resolve(repo_path, request->target_commit, &target_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    err = gitw_resolve_tree(repo_path, target_oid.hex, &target_tree, out_diag);
    if (err != LV_OK) {
        return err;
    }
    err = gitw_resolve_tree(repo_path, current_oid.hex, &current_tree, out_diag);
    if (err != LV_OK) {
        return err;
    }
    if (strcmp(target_tree.hex, current_tree.hex) == 0) {
        /* Lead L0-M6b-01 ruling: unchanged tree -> E_TYPE_MISMATCH/TYPE_MISMATCH
         * with detail git.no_change (never a misleading empty commit). */
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_GIT_DETAIL_NO_CHANGE);
    }
    if (!gitw_make_tmpdir(tmpdir)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_GIT_DETAIL_IO);
    }
    tmp_ready = true;
    if (snprintf(msg_path, sizeof(msg_path), "%s/msg", tmpdir) >=
        (int)sizeof(msg_path)) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_GIT_DETAIL_ARGS);
        goto cleanup;
    }
    {
        int fd = open(msg_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        size_t len = strlen(request->message);
        size_t off = 0u;
        bool ok = fd >= 0;
        while (ok && off < len) {
            ssize_t n = write(fd, request->message + off, len - off);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                ok = false;
                break;
            }
            off += (size_t)n;
        }
        if (fd >= 0 && close(fd) != 0) {
            ok = false;
        }
        if (!ok) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_GIT_DETAIL_IO);
            goto cleanup;
        }
    }
    env_count = gitw_identity_env(&request->author, &request->committer,
                                  envs, dates);
    {
        const char *ct_args[8];
        gitw_buf cap_ct;
        size_t argc = 0u;
        ct_args[argc++] = "commit-tree";
        ct_args[argc++] = target_tree.hex;
        ct_args[argc++] = "-p";
        ct_args[argc++] = current_oid.hex;
        ct_args[argc++] = "-F";
        ct_args[argc++] = msg_path;
        ct_args[argc] = NULL;
        memset(&cap_ct, 0, sizeof(cap_ct));
        err = gitw_run(repo_path, ct_args, NULL, 0u, envs, env_count,
                       &cap_ct, &exit_code, out_diag);
        if (err != LV_OK) {
            gitw_buf_free(&cap_ct);
            goto cleanup;
        }
        (void)gitw_trim_tail(&cap_ct);
        if (exit_code != 0 || !gitw_buf_append(&cap_ct, "", 1u) ||
            !gitw_oid_text_valid((const char *)cap_ct.data)) {
            gitw_buf_free(&cap_ct);
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_GIT_DETAIL_IO);
            goto cleanup;
        }
        memcpy(new_oid.hex, cap_ct.data, strlen((const char *)cap_ct.data) + 1u);
        gitw_buf_free(&cap_ct);
    }
    err = gitw_update_ref_cas(repo_path, request->ref, &new_oid, &current_oid,
                              out_diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->commit = new_oid;
    out->parent = current_oid;
    out->target = target_oid;
    out->old_ref = current_oid;
    err = LV_OK;

cleanup:
    if (tmp_ready) {
        gitw_rm_rf_tmp(tmpdir);
    }
    return err;
}

/* --------------------------------------------------- segment archive */

static lv_err gitw_abs_path(const char *path, char out[4096], lv_diag *out_diag)
{
    char *res;

    if (path == NULL || path[0] == '\0') {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    res = realpath(path, out);
    if (res == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_GIT_DETAIL_IO);
    }
    return LV_OK;
}

static lv_err gitw_rev_list_count(const char *repo, const char *tip_hex,
                                  uint64_t *out_count, lv_diag *out_diag)
{
    const char *args[6];
    gitw_buf out;
    int exit_code = 0;
    lv_err err;
    size_t i;
    uint64_t value = 0u;

    args[0] = "rev-list";
    args[1] = "--count";
    args[2] = tip_hex;
    args[3] = NULL;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo, args, &out, &exit_code, out_diag);
    if (err != LV_OK) {
        gitw_buf_free(&out);
        return err;
    }
    (void)gitw_trim_tail(&out);
    if (exit_code != 0 || out.len == 0u || out.len > 20u) {
        gitw_buf_free(&out);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
    }
    for (i = 0u; i < out.len; ++i) {
        if (out.data[i] < (uint8_t)'0' || out.data[i] > (uint8_t)'9') {
            gitw_buf_free(&out);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_NOT_READY, LV_REASON_NOT_READY,
                                        LVMPS_GIT_DETAIL_IO);
        }
        value = value * 10u + (uint64_t)(out.data[i] - (uint8_t)'0');
    }
    gitw_buf_free(&out);
    *out_count = value;
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

/* Resolve the unique root commit reachable from tip. */
static lv_err gitw_unique_root(const char *repo, const char *tip_hex,
                               lv_git_oid *out_root, lv_diag *out_diag)
{
    const char *args[6];
    gitw_buf out;
    int exit_code = 0;
    lv_err err;
    size_t lines = 0u;

    args[0] = "rev-list";
    args[1] = "--max-parents=0";
    args[2] = tip_hex;
    args[3] = NULL;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo, args, &out, &exit_code, out_diag);
    if (err != LV_OK) {
        gitw_buf_free(&out);
        return err;
    }
    if (exit_code != 0) {
        gitw_buf_free(&out);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
    }
    /* Count non-empty lines; exactly one root is required. */
    {
        size_t off = 0u;
        while (off < out.len) {
            size_t start = off;
            while (off < out.len && out.data[off] != (uint8_t)'\n') {
                off += 1u;
            }
            if (off > start) {
                lines += 1u;
                if (lines == 1u) {
                    size_t len = off - start;
                    if (len != 40u && len != 64u) {
                        gitw_buf_free(&out);
                        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                                    LVMPS_GIT_DETAIL_IO);
                    }
                    memcpy(out_root->hex, out.data + start, len);
                    out_root->hex[len] = '\0';
                }
            }
            if (off < out.len && out.data[off] == (uint8_t)'\n') {
                off += 1u;
            }
        }
    }
    gitw_buf_free(&out);
    if (lines != 1u || !gitw_oid_text_valid(out_root->hex)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_GIT_DETAIL_SEGMENT_GAP);
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

lv_err lvmps_git_archive_segment(const char *repo_path,
                                 const lv_git_archive_segment_request *request,
                                 lv_git_archive_segment_result *out,
                                 lv_diag *out_diag)
{
    lv_git_oid tail_oid;
    lv_git_oid first_oid;
    lv_git_oid resolved_first;
    char src_abs[4096];
    char root_abs[4096];
    char arch_path[4096 + 256];
    struct stat st;
    bool created = false;
    uint64_t commit_count = 0u;
    lv_err err = LV_OK;
    bool is_anc = false;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (request == NULL || request->struct_size != sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u || request->reserved2 != 0u ||
        request->repo_path == NULL || request->repo_path[0] == '\0' ||
        request->segment_name == NULL || !gitw_segment_name_valid(request->segment_name) ||
        request->archive_root == NULL || request->archive_root[0] == '\0' ||
        request->tail_commit == NULL || request->tail_commit[0] == '\0' || out == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    if (!gitw_require_repo(request->repo_path, out_diag)) {
        return out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
    }
    err = gitw_resolve(request->repo_path, request->tail_commit, &tail_oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    if (request->first_commit != NULL && request->first_commit[0] != '\0') {
        err = gitw_resolve(request->repo_path, request->first_commit, &first_oid,
                           out_diag);
        if (err != LV_OK) {
            return err;
        }
        err = gitw_is_ancestor(request->repo_path, first_oid.hex, tail_oid.hex,
                               &is_anc, out_diag);
        if (err != LV_OK) {
            return err;
        }
        if (!is_anc) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_GIT_DETAIL_SEGMENT_GAP);
        }
    } else {
        err = gitw_unique_root(request->repo_path, tail_oid.hex, &first_oid, out_diag);
        if (err != LV_OK) {
            return err;
        }
    }
    err = gitw_abs_path(request->repo_path, src_abs, out_diag);
    if (err != LV_OK) {
        return err;
    }
    err = gitw_mkdir_p(request->archive_root, out_diag);
    if (err != LV_OK) {
        return err;
    }
    err = gitw_abs_path(request->archive_root, root_abs, out_diag);
    if (err != LV_OK) {
        return err;
    }
    if (snprintf(arch_path, sizeof(arch_path), "%s/%s.git", root_abs,
                 request->segment_name) >= (int)sizeof(arch_path)) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    if (stat(arch_path, &st) == 0) {
        /* Existing archive: verify the same recorded tail/first/chain or reject. */
        lv_git_oid recorded_tail;
        lv_git_oid recorded_root;
        if (!S_ISDIR(st.st_mode) || !gitw_require_repo(arch_path, NULL)) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_GIT_DETAIL_ARCHIVE_CONFLICT);
        }
        err = gitw_resolve(arch_path, "refs/heads/archive", &recorded_tail, NULL);
        if (err != LV_OK || strcmp(recorded_tail.hex, tail_oid.hex) != 0) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_GIT_DETAIL_ARCHIVE_CONFLICT);
        }
        err = gitw_unique_root(arch_path, tail_oid.hex, &recorded_root, NULL);
        if (err != LV_OK || strcmp(recorded_root.hex, first_oid.hex) != 0) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_GIT_DETAIL_ARCHIVE_CONFLICT);
        }
        err = gitw_resolve(arch_path, first_oid.hex, &resolved_first, NULL);
        if (err != LV_OK || strcmp(resolved_first.hex, first_oid.hex) != 0) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_GIT_DETAIL_ARCHIVE_CONFLICT);
        }
        err = gitw_is_ancestor(arch_path, first_oid.hex, tail_oid.hex, &is_anc, NULL);
        if (err != LV_OK || !is_anc) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_GIT_DETAIL_ARCHIVE_CONFLICT);
        }
        err = gitw_rev_list_count(arch_path, tail_oid.hex, &commit_count, NULL);
        if (err != LV_OK) {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_GIT_DETAIL_ARCHIVE_CONFLICT);
        }
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        out->flags = LV_GIT_ARCHIVE_RESULT_FLAG_ALREADY_PRESENT;
        out->first_commit = first_oid;
        out->tail_commit = tail_oid;
        out->commit_count = (uint32_t)commit_count;
        if (out_diag != NULL) {
            lvmps_diag_clear(out_diag);
        }
        return LV_OK;
    } else if (errno != ENOENT) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_GIT_DETAIL_IO);
    }

    /* Create a new standard bare repository and fetch the reachable prefix so
     * original commit ids are preserved. On any failure the newly created
     * directory is removed (it was never a valid archive). */
    if (mkdir(arch_path, 0755) != 0 && errno != EEXIST) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_GIT_DETAIL_IO);
    }
    created = true;
    {
        static const char *const init_args[] = {"init", "--quiet", "--bare", NULL};
        gitw_buf cap;
        int exit_code = 0;
        memset(&cap, 0, sizeof(cap));
        err = gitw_run_simple(arch_path, init_args, &cap, &exit_code, out_diag);
        gitw_buf_free(&cap);
        if (err != LV_OK || exit_code != 0) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_GIT_DETAIL_IO);
            goto fail_cleanup;
        }
    }
    {
        const char *fetch_args[] = {"fetch", "--quiet", "--no-tags", src_abs,
                                    tail_oid.hex, NULL};
        gitw_buf cap;
        int exit_code = 0;
        memset(&cap, 0, sizeof(cap));
        err = gitw_run_simple(arch_path, fetch_args, &cap, &exit_code, out_diag);
        gitw_buf_free(&cap);
        if (err != LV_OK || exit_code != 0) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_GIT_DETAIL_IO);
            goto fail_cleanup;
        }
    }
    err = gitw_resolve(arch_path, tail_oid.hex, &resolved_first, out_diag);
    if (err != LV_OK) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_GIT_DETAIL_IO);
        goto fail_cleanup;
    }
    {
        lv_git_oid archive_ref;
        err = gitw_update_ref_cas(arch_path, "refs/heads/archive", &resolved_first,
                                  NULL, out_diag);
        if (err != LV_OK) {
            goto fail_cleanup;
        }
        memset(&archive_ref, 0, sizeof(archive_ref));
        (void)archive_ref;
    }
    err = gitw_rev_list_count(arch_path, tail_oid.hex, &commit_count, out_diag);
    if (err != LV_OK) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_GIT_DETAIL_IO);
        goto fail_cleanup;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->flags = LV_GIT_ARCHIVE_RESULT_FLAG_CREATED;
    out->first_commit = first_oid;
    out->tail_commit = tail_oid;
    out->commit_count = (uint32_t)commit_count;
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;

fail_cleanup:
    if (created) {
        gitw_rm_rf_tmp(arch_path);
    }
    return err;
}

/* ------------------------------------------ segment-chain verification */

typedef struct gitw_chain_commit {
    char oid[LVMPS_GIT_OID_HEX_MAX + 1u];
    char parent[LVMPS_GIT_OID_HEX_MAX + 1u];
    uint32_t parent_count;
} gitw_chain_commit;

static lv_err gitw_read_commit_raw(const char *repo, const char *oid_hex,
                                   gitw_buf *out, lv_diag *out_diag)
{
    const char *args[6];
    int exit_code = 0;
    lv_err err;

    args[0] = "cat-file";
    args[1] = "commit";
    args[2] = oid_hex;
    args[3] = NULL;
    memset(out, 0, sizeof(*out));
    err = gitw_run_simple(repo, args, out, &exit_code, out_diag);
    if (err != LV_OK) {
        gitw_buf_free(out);
        return err;
    }
    if (exit_code != 0 || out->len == 0u) {
        gitw_buf_free(out);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
    }
    return LV_OK;
}

/* Parse commit header: parent count and body message span. */
static bool gitw_commit_parse(const gitw_buf *raw, uint32_t *out_parents,
                              const uint8_t **out_msg, size_t *out_msg_len)
{
    size_t off = 0u;
    uint32_t parents = 0u;

    *out_parents = 0u;
    *out_msg = NULL;
    *out_msg_len = 0u;
    while (off < raw->len) {
        size_t start = off;
        while (off < raw->len && raw->data[off] != (uint8_t)'\n') {
            off += 1u;
        }
        {
            size_t line_len = off - start;
            if (line_len == 0u) {
                size_t body = off < raw->len ? off + 1u : raw->len;
                *out_parents = parents;
                *out_msg = raw->data + body;
                *out_msg_len = raw->len - body;
                return true;
            }
            if (line_len > 7u && memcmp(raw->data + start, "parent ", 7u) == 0) {
                parents += 1u;
            }
        }
        if (off < raw->len) {
            off += 1u;
        }
    }
    return false;
}

/* Scan a commit message for Continues-From trailers. Returns the total number
 * of Continues-From lines; when exactly one (or any) appears in the final
 * trailer block its value is copied to out_val. */
static uint32_t gitw_trailer_scan(const uint8_t *msg, size_t len,
                                  bool *out_in_block, char *out_val,
                                  size_t val_cap)
{
    size_t off = 0u;
    size_t trailer_start = 0u;
    uint32_t total = 0u;
    bool in_block = false;
    bool have_val = false;

    *out_in_block = false;
    if (out_val != NULL && val_cap > 0u) {
        out_val[0] = '\0';
    }
    while (off < len) {
        size_t start = off;
        size_t line_len;
        while (off < len && msg[off] != (uint8_t)'\n') {
            off += 1u;
        }
        line_len = off - start;
        if (line_len > 0u && msg[start + line_len - 1u] == (uint8_t)'\r') {
            line_len -= 1u;
        }
        if (line_len == 0u) {
            trailer_start = off < len ? off + 1u : len;
        }
        if (off < len && msg[off] == (uint8_t)'\n') {
            off += 1u;
        }
    }
    off = 0u;
    while (off < len) {
        size_t start = off;
        size_t line_len;
        while (off < len && msg[off] != (uint8_t)'\n') {
            off += 1u;
        }
        line_len = off - start;
        if (line_len > 0u && msg[start + line_len - 1u] == (uint8_t)'\r') {
            line_len -= 1u;
        }
        if (line_len >= 15u && memcmp(msg + start, "Continues-From:", 15u) == 0) {
            size_t vstart = start + 15u;
            size_t vend = start + line_len;
            total += 1u;
            while (vstart < vend && (msg[vstart] == (uint8_t)' ' || msg[vstart] == (uint8_t)'\t')) {
                vstart += 1u;
            }
            while (vend > vstart && (msg[vend - 1u] == (uint8_t)' ' ||
                                     msg[vend - 1u] == (uint8_t)'\t')) {
                vend -= 1u;
            }
            if (start >= trailer_start && !have_val) {
                size_t vlen = vend - vstart;
                in_block = true;
                have_val = true;
                if (out_val != NULL && val_cap > 0u) {
                    size_t copy = vlen < val_cap - 1u ? vlen : val_cap - 1u;
                    memcpy(out_val, msg + vstart, copy);
                    out_val[copy] = '\0';
                }
                if (out_in_block != NULL) {
                    *out_in_block = true;
                }
            }
        }
        if (off < len && msg[off] == (uint8_t)'\n') {
            off += 1u;
        }
    }
    if (out_in_block != NULL && !in_block) {
        *out_in_block = false;
    }
    return total;
}

static lv_err gitw_rev_list_chain(const char *repo, const char *tip_hex,
                                  gitw_chain_commit **out_list, size_t *out_count,
                                  lv_diag *out_diag)
{
    const char *args[6];
    gitw_buf out;
    int exit_code = 0;
    lv_err err;
    size_t cap = 16u;
    size_t count = 0u;
    gitw_chain_commit *list = NULL;
    size_t off = 0u;

    args[0] = "rev-list";
    args[1] = "--reverse";
    args[2] = "--parents";
    args[3] = tip_hex;
    args[4] = NULL;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo, args, &out, &exit_code, out_diag);
    if (err != LV_OK) {
        gitw_buf_free(&out);
        return err;
    }
    if (exit_code != 0) {
        gitw_buf_free(&out);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
    }
    list = (gitw_chain_commit *)calloc(cap, sizeof(*list));
    if (list == NULL) {
        gitw_buf_free(&out);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    while (off < out.len) {
        size_t line_start = off;
        size_t line_end;
        size_t i;
        uint32_t parents = 0u;
        gitw_chain_commit *entry;

        while (off < out.len && out.data[off] != (uint8_t)'\n') {
            off += 1u;
        }
        line_end = off;
        if (off < out.len) {
            off += 1u;
        }
        if (line_end == line_start) {
            continue;
        }
        if (count == cap) {
            size_t new_cap = cap * 2u;
            gitw_chain_commit *grown = (gitw_chain_commit *)realloc(list, new_cap * sizeof(*list));
            if (grown == NULL) {
                free(list);
                gitw_buf_free(&out);
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_INTERNAL, LV_REASON_INTERNAL,
                                            LVMPS_GIT_DETAIL_ARGS);
            }
            list = grown;
            memset(list + cap, 0, (new_cap - cap) * sizeof(*list));
            cap = new_cap;
        }
        entry = &list[count];
        memset(entry, 0, sizeof(*entry));
        i = line_start;
        {
            size_t tok_start = i;
            while (i < line_end && out.data[i] != (uint8_t)' ') {
                i += 1u;
            }
            if (i - tok_start != 40u && i - tok_start != 64u) {
                free(list);
                gitw_buf_free(&out);
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_NOT_READY, LV_REASON_NOT_READY,
                                            LVMPS_GIT_DETAIL_IO);
            }
            memcpy(entry->oid, out.data + tok_start, i - tok_start);
            entry->oid[i - tok_start] = '\0';
        }
        while (i < line_end) {
            size_t tok_start;
            while (i < line_end && out.data[i] == (uint8_t)' ') {
                i += 1u;
            }
            if (i >= line_end) {
                break;
            }
            tok_start = i;
            while (i < line_end && out.data[i] != (uint8_t)' ') {
                i += 1u;
            }
            if (i - tok_start != 40u && i - tok_start != 64u) {
                free(list);
                gitw_buf_free(&out);
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_NOT_READY, LV_REASON_NOT_READY,
                                            LVMPS_GIT_DETAIL_IO);
            }
            if (parents == 0u) {
                memcpy(entry->parent, out.data + tok_start, i - tok_start);
                entry->parent[i - tok_start] = '\0';
            }
            parents += 1u;
        }
        entry->parent_count = parents;
        count += 1u;
    }
    gitw_buf_free(&out);
    if (count == 0u) {
        free(list);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                                    LVMPS_GIT_DETAIL_SEGMENT_TIP);
    }
    *out_list = list;
    *out_count = count;
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

lv_err lvmps_git_verify_segment_chain(const char *repo_path,
                                      const lv_git_segment_verify_request *request,
                                      lv_git_segment_verify_result *out,
                                      lv_diag *out_diag)
{
    uint32_t n;
    uint32_t i;
    uint32_t j;
    lv_err err = LV_OK;
    lv_git_oid *firsts = NULL;
    lv_git_oid *tails = NULL;
    uint32_t *idx_first = NULL;
    uint32_t *idx_tail = NULL;
    gitw_chain_commit *chain = NULL;
    size_t chain_len = 0u;
    lv_git_oid root_oid;
    lv_git_oid tip_oid;
    lv_git_oid last_tail_oid;
    bool is_anc = false;
    size_t pos = 0u;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (repo_path == NULL || repo_path[0] == '\0' || request == NULL ||
        request->struct_size != sizeof(*request) || request->flags != 0u ||
        request->reserved != 0u || request->reserved2 != 0u ||
        request->anchors == NULL || request->anchor_count == 0u || out == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    n = request->anchor_count;
    for (i = 0u; i < n; ++i) {
        const lv_git_segment_anchor *a = &request->anchors[i];
        if (a->struct_size != sizeof(*a) || a->flags != 0u || a->reserved != 0u ||
            a->reserved2 != 0u || a->segment_name == NULL ||
            !gitw_segment_name_valid(a->segment_name) ||
            a->first_commit == NULL || a->first_commit[0] == '\0' ||
            a->tail_commit == NULL || a->tail_commit[0] == '\0') {
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_GIT_DETAIL_SEGMENT_ANCHOR);
        }
        if (i == 0u) {
            if ((a->continues_from_segment != NULL && a->continues_from_segment[0] != '\0') ||
                (a->continues_from_commit != NULL && a->continues_from_commit[0] != '\0')) {
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                            LVMPS_GIT_DETAIL_SEGMENT_ANCHOR);
            }
        } else {
            const lv_git_segment_anchor *p = &request->anchors[i - 1u];
            if (a->continues_from_segment == NULL || a->continues_from_commit == NULL ||
                strcmp(a->continues_from_segment, p->segment_name) != 0 ||
                strcmp(a->continues_from_commit, p->tail_commit) != 0) {
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                            LVMPS_GIT_DETAIL_SEGMENT_ANCHOR);
            }
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(request->anchors[j].segment_name, a->segment_name) == 0) {
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                            LVMPS_GIT_DETAIL_SEGMENT_ANCHOR);
            }
        }
    }
    if (!gitw_require_repo(repo_path, out_diag)) {
        return out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
    }
    firsts = (lv_git_oid *)calloc(n, sizeof(*firsts));
    tails = (lv_git_oid *)calloc(n, sizeof(*tails));
    idx_first = (uint32_t *)calloc(n, sizeof(*idx_first));
    idx_tail = (uint32_t *)calloc(n, sizeof(*idx_tail));
    if (firsts == NULL || tails == NULL || idx_first == NULL || idx_tail == NULL) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_GIT_DETAIL_ARGS);
        goto cleanup;
    }
    for (i = 0u; i < n; ++i) {
        err = gitw_resolve(repo_path, request->anchors[i].first_commit, &firsts[i], out_diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        err = gitw_resolve(repo_path, request->anchors[i].tail_commit, &tails[i], out_diag);
        if (err != LV_OK) {
            goto cleanup;
        }
    }
    root_oid = firsts[0];
    last_tail_oid = tails[n - 1u];
    if (request->tip_commit != NULL && request->tip_commit[0] != '\0') {
        err = gitw_resolve(repo_path, request->tip_commit, &tip_oid, out_diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        if (strcmp(tip_oid.hex, last_tail_oid.hex) != 0) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                                       LVMPS_GIT_DETAIL_SEGMENT_TIP);
            goto cleanup;
        }
    } else {
        tip_oid = last_tail_oid;
    }
    err = gitw_is_ancestor(repo_path, root_oid.hex, last_tail_oid.hex, &is_anc, out_diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    if (!is_anc) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_GIT_DETAIL_SEGMENT_GAP);
        goto cleanup;
    }
    err = gitw_rev_list_chain(repo_path, last_tail_oid.hex, &chain, &chain_len, out_diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    if (chain_len == 0u || strcmp(chain[0].oid, root_oid.hex) != 0) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_GIT_DETAIL_SEGMENT_GAP);
        goto cleanup;
    }
    for (j = 1u; j < chain_len; ++j) {
        if (chain[j].parent_count > 1u) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_SEGMENT_LINEAR);
            goto cleanup;
        }
        if (chain[j].parent_count != 1u ||
            strcmp(chain[j].parent, chain[j - 1u].oid) != 0) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_SEGMENT_GAP);
            goto cleanup;
        }
    }
    if (chain[0].parent_count != 0u) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_GIT_DETAIL_SEGMENT_GAP);
        goto cleanup;
    }
    /* Map anchors onto the linear chain; every commit must be covered in order. */
    for (i = 0u; i < n; ++i) {
        size_t found = (size_t)-1;
        for (j = (uint32_t)pos; j < chain_len; ++j) {
            if (strcmp(chain[j].oid, firsts[i].hex) == 0) {
                found = j;
                break;
            }
        }
        if (found != pos) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_SEGMENT_GAP);
            goto cleanup;
        }
        idx_first[i] = (uint32_t)found;
        found = (size_t)-1;
        for (j = (uint32_t)pos; j < chain_len; ++j) {
            if (strcmp(chain[j].oid, tails[i].hex) == 0) {
                found = j;
                break;
            }
        }
        if (found == (size_t)-1 || found < (size_t)pos) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_SEGMENT_GAP);
            goto cleanup;
        }
        idx_tail[i] = (uint32_t)found;
        pos = found + 1u;
    }
    if (pos != chain_len) {
        err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                   LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_GIT_DETAIL_SEGMENT_GAP);
        goto cleanup;
    }

    /* Trailer and parent checks for every commit in the chain. */
    for (j = 0u; j < chain_len; ++j) {
        gitw_buf raw;
        uint32_t raw_parents = 0u;
        const uint8_t *msg = NULL;
        size_t msg_len = 0u;
        bool in_block = false;
        char val[512];
        uint32_t total;
        int seg = -1;

        err = gitw_read_commit_raw(repo_path, chain[j].oid, &raw, out_diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        if (!gitw_commit_parse(&raw, &raw_parents, &msg, &msg_len)) {
            gitw_buf_free(&raw);
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_SEGMENT_ANCHOR);
            goto cleanup;
        }
        total = gitw_trailer_scan(msg, msg_len, &in_block, val, sizeof(val));
        for (i = 0u; i < n; ++i) {
            if (idx_first[i] == (uint32_t)j) {
                seg = (int)i;
                break;
            }
        }
        if (seg < 0) {
            if (total != 0u) {
                gitw_buf_free(&raw);
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                           LVMPS_GIT_DETAIL_SEGMENT_TRAILER);
                goto cleanup;
            }
        } else if (seg == 0) {
            if (total != 0u || raw_parents != 0u) {
                gitw_buf_free(&raw);
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                           total != 0u ? LVMPS_GIT_DETAIL_SEGMENT_TRAILER
                                                       : LVMPS_GIT_DETAIL_SEGMENT_GAP);
                goto cleanup;
            }
        } else {
            char expect[512];
            int nw;
            nw = snprintf(expect, sizeof(expect), "%s#%s",
                          request->anchors[seg - 1].segment_name,
                          request->anchors[seg - 1].tail_commit);
            if (nw <= 0 || (size_t)nw >= sizeof(expect)) {
                gitw_buf_free(&raw);
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_INTERNAL, LV_REASON_INTERNAL,
                                           LVMPS_GIT_DETAIL_ARGS);
                goto cleanup;
            }
            if (total != 1u || !in_block || strcmp(val, expect) != 0) {
                gitw_buf_free(&raw);
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                           LVMPS_GIT_DETAIL_SEGMENT_TRAILER);
                goto cleanup;
            }
            if (raw_parents != 1u ||
                strcmp(chain[j].parent, tails[seg - 1].hex) != 0) {
                gitw_buf_free(&raw);
                err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                           LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                           LVMPS_GIT_DETAIL_SEGMENT_GAP);
                goto cleanup;
            }
        }
        gitw_buf_free(&raw);
    }

    /* Verify archive copies when recorded. */
    for (i = 0u; i < n; ++i) {
        const lv_git_segment_anchor *a = &request->anchors[i];
        char arch_hex[LVMPS_GIT_OID_HEX_MAX + 1u];
        lv_git_oid arch_first;
        lv_git_oid arch_tail;
        uint64_t arch_count = 0u;

        if (a->archive_ref == NULL || a->archive_ref[0] == '\0') {
            continue;
        }
        if (!gitw_require_repo(a->archive_ref, NULL)) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                       LVMPS_GIT_DETAIL_ARCHIVE_MISSING);
            goto cleanup;
        }
        err = gitw_resolve(a->archive_ref, tails[i].hex, &arch_tail, NULL);
        if (err != LV_OK || strcmp(arch_tail.hex, tails[i].hex) != 0) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_ARCHIVE_MISMATCH);
            goto cleanup;
        }
        err = gitw_resolve(a->archive_ref, firsts[i].hex, &arch_first, NULL);
        if (err != LV_OK || strcmp(arch_first.hex, firsts[i].hex) != 0) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_ARCHIVE_MISMATCH);
            goto cleanup;
        }
        err = gitw_is_ancestor(a->archive_ref, firsts[i].hex, tails[i].hex, &is_anc, NULL);
        if (err != LV_OK || !is_anc) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_ARCHIVE_MISMATCH);
            goto cleanup;
        }
        err = gitw_rev_list_count(a->archive_ref, tails[i].hex, &arch_count, NULL);
        if (err != LV_OK || arch_count != (uint64_t)idx_tail[i] + 1u) {
            err = lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                       LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                       LVMPS_GIT_DETAIL_ARCHIVE_MISMATCH);
            goto cleanup;
        }
        (void)arch_hex;
    }

    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->segments_verified = n;
    out->commits_verified = (uint32_t)chain_len;
    out->root_commit = root_oid;
    out->tip_commit = tip_oid;
    err = LV_OK;

cleanup:
    free(firsts);
    free(tails);
    free(idx_first);
    free(idx_tail);
    free(chain);
    return err;
}

/* --------------------------------------- internal store-lane helpers */

lv_err lvmps_git_internal_list_paths(const char *repo_path, const char *commit,
                                     const char *prefix, char ***out_paths,
                                     size_t *out_count, lv_diag *out_diag)
{
    lv_git_oid oid;
    const char *args[6];
    gitw_buf out;
    int exit_code = 0;
    lv_err err;
    char **paths = NULL;
    size_t count = 0u;
    size_t cap = 0u;
    size_t off = 0u;
    size_t prefix_len = prefix != NULL ? strlen(prefix) : 0u;
    size_t k;

    if (out_paths != NULL) {
        *out_paths = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (repo_path == NULL || repo_path[0] == '\0' || commit == NULL ||
        commit[0] == '\0' || out_paths == NULL || out_count == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    if (!gitw_require_repo(repo_path, out_diag)) {
        return out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
    }
    err = gitw_resolve(repo_path, commit, &oid, out_diag);
    if (err != LV_OK) {
        return err;
    }
    args[0] = "ls-tree";
    args[1] = "-r";
    args[2] = "-z";
    args[3] = "--name-only";
    args[4] = oid.hex;
    args[5] = NULL;
    memset(&out, 0, sizeof(out));
    err = gitw_run_simple(repo_path, args, &out, &exit_code, out_diag);
    if (err != LV_OK) {
        gitw_buf_free(&out);
        return err;
    }
    if (exit_code != 0) {
        gitw_buf_free(&out);
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
    }
    while (off < out.len) {
        const uint8_t *entry = out.data + off;
        size_t elen = 0u;
        bool match = true;
        while (off + elen < out.len && entry[elen] != 0u) {
            elen += 1u;
        }
        off += elen + 1u;
        if (prefix_len > 0u) {
            match = (elen >= prefix_len &&
                     memcmp(entry, prefix, prefix_len) == 0 &&
                     (elen == prefix_len || entry[prefix_len] == '/'));
        }
        if (!match || elen == 0u) {
            continue;
        }
        if (count == cap) {
            size_t new_cap = cap != 0u ? cap * 2u : 16u;
            char **grown = (char **)realloc(paths, new_cap * sizeof(char *));
            if (grown == NULL) {
                for (k = 0u; k < count; ++k) {
                    free(paths[k]);
                }
                free(paths);
                gitw_buf_free(&out);
                return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                            LV_E_INTERNAL, LV_REASON_INTERNAL,
                                            LVMPS_GIT_DETAIL_ARGS);
            }
            paths = grown;
            cap = new_cap;
        }
        paths[count] = (char *)malloc(elen + 1u);
        if (paths[count] == NULL) {
            for (k = 0u; k < count; ++k) {
                free(paths[k]);
            }
            free(paths);
            gitw_buf_free(&out);
            return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                        LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_GIT_DETAIL_ARGS);
        }
        memcpy(paths[count], entry, elen);
        paths[count][elen] = '\0';
        count += 1u;
    }
    gitw_buf_free(&out);
    if (count > 1u) {
        /* Insertion sort: store trees are small and deterministic. */
        for (k = 1u; k < count; ++k) {
            char *key = paths[k];
            size_t m = k;
            while (m > 0u && strcmp(paths[m - 1u], key) > 0) {
                paths[m] = paths[m - 1u];
                m -= 1u;
            }
            paths[m] = key;
        }
    }
    *out_paths = paths;
    *out_count = count;
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    return LV_OK;
}

void lvmps_git_internal_free_paths(char **paths, size_t count)
{
    size_t i;
    if (paths == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        free(paths[i]);
    }
    free(paths);
}

lv_err lvmps_git_internal_resolve_ref(const char *repo_path, const char *ref,
                                      lv_git_oid *out_oid, lv_diag *out_diag)
{
    lv_err err;

    if (out_oid != NULL) {
        memset(out_oid, 0, sizeof(*out_oid));
    }
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (repo_path == NULL || repo_path[0] == '\0' || ref == NULL ||
        ref[0] == '\0' || out_oid == NULL) {
        return lvmps_boot_diag_fail(out_diag, LVMPS_BOOT_COMPONENT_GIT,
                                    LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_GIT_DETAIL_ARGS);
    }
    if (!gitw_require_repo(repo_path, out_diag)) {
        return out_diag != NULL ? out_diag->status : LV_E_STALE_HANDLE;
    }
    err = gitw_resolve(repo_path, ref, out_oid, out_diag);
    if (err != LV_OK && out_diag != NULL &&
        out_diag->reason == LV_REASON_HANDLE_STALE) {
        out_diag->detail = LVMPS_GIT_DETAIL_UNKNOWN_COMMIT;
    }
    return err;
}
