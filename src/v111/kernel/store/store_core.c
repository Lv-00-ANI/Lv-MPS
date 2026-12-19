/* lv-MPS v1.11 store core: open/close/caps/info, name/path validation,
 * atomic file publish, fsync helpers, fault injection and durability rules.
 *
 * No stub or silent downgrade: a write result is COMPLETED only when the
 * requested durability was actually reached; a published-but-unsynced file is
 * reported PUBLISHED_UNSYNCED with persisted=0, and sync failures return
 * UNKNOWN_OUTCOME with stable detail tokens.
 */
#include <lvmps/kernel/store.h>

#include "../../internal/store/store_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------ diagnostics */

lv_err lvmps_store_diag(lv_diag *diag, lv_err err, lv_reason reason,
                        const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->budget_kind = LV_BUDGET_NONE;
        diag->flags = 0u;
        diag->component_version = LVMPS_STORE_COMPONENT_VERSION;
        diag->component = LVMPS_STORE_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    return err;
}

lv_err lvmps_store_lock(lv_store *store, lv_diag *diag)
{
    if (store == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&store->lock) != 0) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    return LV_OK;
}

void lvmps_store_unlock(lv_store *store)
{
    if (store != NULL) {
        (void)pthread_mutex_unlock(&store->lock);
    }
}

/* ------------------------------------------------------------ path utils */

char *lvmps_store_join_root(const char *root, const char *rel)
{
    size_t rlen;
    size_t nlen;
    char *out;

    if (root == NULL || rel == NULL) {
        return NULL;
    }
    rlen = strlen(root);
    nlen = strlen(rel);
    while (rlen > 0u && root[rlen - 1u] == '/') {
        rlen -= 1u;
    }
    out = (char *)malloc(rlen + 1u + nlen + 1u);
    if (out == NULL) {
        return NULL;
    }
    memcpy(out, root, rlen);
    out[rlen] = '/';
    memcpy(out + rlen + 1u, rel, nlen + 1u);
    return out;
}

char *lvmps_store_join(const lv_store *store, const char *rel)
{
    if (store == NULL) {
        return NULL;
    }
    return lvmps_store_join_root(store->root_path, rel);
}

bool lvmps_store_path_exists(const char *path)
{
    struct stat st;
    return path != NULL && stat(path, &st) == 0;
}

lv_err lvmps_store_mkdir_p(const char *path)
{
    char tmp[4096];
    size_t len;
    size_t i;

    if (path == NULL || path[0] == '\0') {
        return LV_E_INTERNAL;
    }
    len = strlen(path);
    if (len >= sizeof(tmp)) {
        return LV_E_INTERNAL;
    }
    memcpy(tmp, path, len + 1u);
    while (len > 1u && tmp[len - 1u] == '/') {
        tmp[--len] = '\0';
    }
    for (i = 1u; i < len; ++i) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                return LV_E_NOT_READY;
            }
            tmp[i] = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        return LV_E_NOT_READY;
    }
    return LV_OK;
}

lv_err lvmps_store_validate_name(const char *name, bool allow_slash,
                                 lv_diag *diag)
{
    size_t len;
    size_t i;
    size_t comp_len = 0u;

    if (name == NULL || name[0] == '\0') {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_NAME);
    }
    len = strlen(name);
    if (len > LVMPS_STORE_NAME_MAX) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_NAME);
    }
    if (name[0] == '/') {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_STORE_DETAIL_NAME);
    }
    for (i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == 0x7fu) {
            return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_OUT_OF_SCOPE,
                                    LVMPS_STORE_DETAIL_NAME);
        }
        if (c == '/') {
            if (!allow_slash) {
                return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_STORE_DETAIL_NAME);
            }
            if (comp_len == 0u ||
                (comp_len == 1u && name[i - 1u] == '.') ||
                (comp_len == 2u && name[i - 2u] == '.' && name[i - 1u] == '.')) {
                return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE,
                                        LV_REASON_OUT_OF_SCOPE,
                                        LVMPS_STORE_DETAIL_NAME);
            }
            comp_len = 0u;
        } else {
            comp_len += 1u;
        }
    }
    if (comp_len == 0u ||
        (comp_len == 1u && name[len - 1u] == '.') ||
        (comp_len == 2u && name[len - 2u] == '.' && name[len - 1u] == '.')) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_STORE_DETAIL_NAME);
    }
    return LV_OK;
}

lv_err lvmps_store_validate_namespace(const char *ns, lv_diag *diag)
{
    if (ns == NULL || ns[0] == '\0') {
        return LV_OK;
    }
    return lvmps_store_validate_name(ns, false, diag);
}

char *lvmps_store_structure_rel(const char *ns, const char *name)
{
    size_t nlen = strlen(name);
    size_t nslen = (ns != NULL && ns[0] != '\0') ? strlen(ns) : 0u;
    char *out;

    out = (char *)malloc(nslen + 1u + nlen + 1u);
    if (out == NULL) {
        return NULL;
    }
    if (nslen > 0u) {
        memcpy(out, ns, nslen);
        out[nslen] = '/';
        memcpy(out + nslen + 1u, name, nlen + 1u);
    } else {
        memcpy(out, name, nlen + 1u);
    }
    return out;
}

char *lvmps_store_object_abs(const lv_store *store, uint32_t area,
                             const char *ns, const char *name)
{
    const char *base;
    char *rel;
    char *out;
    size_t nslen = (ns != NULL && ns[0] != '\0') ? strlen(ns) : 0u;
    size_t nlen = strlen(name);
    size_t blen;

    if (area == LV_STORE_AREA_ARTIFACT_DEV) {
        base = LVMPS_STORE_REL_ARTIFACT_DEV;
    } else if (area == LV_STORE_AREA_ARTIFACT_RELEASE) {
        base = LVMPS_STORE_REL_ARTIFACT_RELEASE;
    } else {
        return NULL;
    }
    blen = strlen(base);
    rel = (char *)malloc(blen + 1u + nslen + (nslen > 0u ? 1u : 0u) + nlen + 1u);
    if (rel == NULL) {
        return NULL;
    }
    memcpy(rel, base, blen);
    rel[blen] = '/';
    if (nslen > 0u) {
        memcpy(rel + blen + 1u, ns, nslen);
        rel[blen + 1u + nslen] = '/';
        memcpy(rel + blen + 2u + nslen, name, nlen + 1u);
    } else {
        memcpy(rel + blen + 1u, name, nlen + 1u);
    }
    out = lvmps_store_join(store, rel);
    free(rel);
    return out;
}

/* --------------------------------------------------------- file reading */

lv_err lvmps_store_read_file(const char *path, uint8_t **out, size_t *out_len,
                             size_t max_bytes)
{
    int fd;
    struct stat st;
    uint8_t *buf = NULL;
    size_t size;
    size_t off = 0u;

    if (out != NULL) {
        *out = NULL;
    }
    if (out_len != NULL) {
        *out_len = 0u;
    }
    if (path == NULL || out == NULL || out_len == NULL) {
        return LV_E_INTERNAL;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return errno == ENOENT ? LV_E_STALE_HANDLE : LV_E_NOT_READY;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return LV_E_STALE_HANDLE;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > (uint64_t)max_bytes) {
        close(fd);
        return LV_E_ARENA_FULL;
    }
    size = (size_t)st.st_size;
    buf = (uint8_t *)malloc(size > 0u ? size : 1u);
    if (buf == NULL) {
        close(fd);
        return LV_E_INTERNAL;
    }
    while (off < size) {
        ssize_t n = read(fd, buf + off, size - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            close(fd);
            return LV_E_NOT_READY;
        }
        if (n == 0) {
            break;
        }
        off += (size_t)n;
    }
    close(fd);
    if (off != size) {
        free(buf);
        return LV_E_NOT_READY;
    }
    *out = buf;
    *out_len = size;
    return LV_OK;
}

/* -------------------------------------------------------- write / fsync */

int lvmps_store_write_all(const lv_store *store, int fd, const uint8_t *data,
                          size_t len, size_t *out_written)
{
    size_t off = 0u;
    bool short_done = false;

    if (out_written != NULL) {
        *out_written = 0u;
    }
    if (lvmps_store_has_fault(store, LVMPS_STORE_FAULT_WRITE)) {
        return EIO;
    }
    if (lvmps_store_has_fault(store, LVMPS_STORE_FAULT_ENOSPC)) {
        return ENOSPC;
    }
    while (off < len) {
        size_t chunk = len - off;
        ssize_t n;
        if (lvmps_store_has_fault(store, LVMPS_STORE_FAULT_SHORT_WRITE) &&
            !short_done && chunk > 1u) {
            chunk = chunk / 2u;
            short_done = true;
        }
        n = write(fd, data + off, chunk);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (out_written != NULL) {
                *out_written = off;
            }
            return errno;
        }
        if (n == 0) {
            if (out_written != NULL) {
                *out_written = off;
            }
            return EIO;
        }
        off += (size_t)n;
    }
    if (out_written != NULL) {
        *out_written = off;
    }
    return 0;
}

int lvmps_store_fsync_file_fd(const lv_store *store, int fd)
{
    if (fsync(fd) != 0 && errno != EINVAL) {
        return errno != 0 ? errno : EIO;
    }
    if (lvmps_store_has_fault(store, LVMPS_STORE_FAULT_FSYNC_FILE)) {
        return EIO;
    }
    return 0;
}

int lvmps_store_fsync_file_path(const lv_store *store, const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    int rc;

    if (fd < 0) {
        return errno != 0 ? errno : EIO;
    }
    rc = lvmps_store_fsync_file_fd(store, fd);
    close(fd);
    return rc;
}

int lvmps_store_fsync_dir_path(const lv_store *store, const char *dir)
{
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int rc;

    if (fd < 0) {
        return errno != 0 ? errno : EIO;
    }
    if (fsync(fd) != 0 && errno != EINVAL) {
        rc = errno != 0 ? errno : EIO;
        close(fd);
        return rc;
    }
    close(fd);
    if (lvmps_store_has_fault(store, LVMPS_STORE_FAULT_FSYNC_DIR)) {
        return EIO;
    }
    return 0;
}

/* Recursively remove a directory tree created by the store (volatile close,
 * stale staging cleanup, failed archive unit). Never follows symlinks. */
void lvmps_store_rm_rf(const char *path)
{
    struct stat st;

    if (path == NULL || lstat(path, &st) != 0) {
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *dir = opendir(path);
        struct dirent *ent;
        if (dir != NULL) {
            while ((ent = readdir(dir)) != NULL) {
                char child[4096];
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                    continue;
                }
                if (snprintf(child, sizeof(child), "%s/%s", path, ent->d_name) <
                    (int)sizeof(child)) {
                    lvmps_store_rm_rf(child);
                }
            }
            closedir(dir);
        }
        (void)rmdir(path);
    } else {
        (void)unlink(path);
    }
}

bool lvmps_store_digest_is_zero(const lv_digest *digest)
{
    size_t i;
    if (digest == NULL) {
        return true;
    }
    for (i = 0u; i < LVMPS_DIGEST_BYTES; ++i) {
        if (digest->bytes[i] != 0u) {
            return false;
        }
    }
    return true;
}

void lvmps_store_fill_result(lv_store_write_result *out, uint32_t outcome,
                             uint32_t achieved, uint64_t size,
                             const lv_digest *digest,
                             const lv_git_oid *commit, uint64_t revision)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->outcome = outcome;
    out->achieved_durability = achieved;
    out->persisted = (outcome == LV_STORE_OUTCOME_COMPLETED &&
                      achieved >= LV_AT1_ATOMIC_REPLACE) ? 1u : 0u;
    out->size = size;
    if (digest != NULL) {
        out->digest = *digest;
    }
    if (commit != NULL) {
        out->commit = *commit;
    }
    out->revision = revision;
}

void lvmps_store_fill_unsynced(lv_store_write_result *out, uint32_t outcome,
                               uint64_t size, const lv_digest *digest)
{
    lv_git_oid zero;

    memset(&zero, 0, sizeof(zero));
    lvmps_store_fill_result(out, outcome, LV_AT0_CONTEXT, size, digest, &zero, 0u);
    if (out != NULL) {
        out->persisted = 0u;
    }
}

/* --------------------------------------------------------- publish file */

lv_err lvmps_store_publish_file(lv_store *store, const char *rel_path,
                                const uint8_t *data, size_t len,
                                uint32_t sync_level, bool replace,
                                lv_store_write_result *out, bool *out_existed,
                                lv_diag *diag)
{
    char *abs = NULL;
    char *dir = NULL;
    char *staging = NULL;
    char *slash;
    int fd = -1;
    size_t written = 0u;
    int wrc;
    int frc;
    lv_digest digest;
    uint64_t counter;
    uint32_t i;

    if (out_existed != NULL) {
        *out_existed = false;
    }
    if (store == NULL || rel_path == NULL || (data == NULL && len > 0u) ||
        diag == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    abs = lvmps_store_join(store, rel_path);
    if (abs == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    dir = strdup(abs);
    if (dir == NULL) {
        free(abs);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    slash = strrchr(dir, '/');
    if (slash == NULL) {
        free(abs);
        free(dir);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    *slash = '\0';
    if (lvmps_store_mkdir_p(dir) != LV_OK) {
        free(abs);
        free(dir);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    counter = store->staging_counter;
    store->staging_counter += 1u;
    for (i = 0u; i < 16u; ++i) {
        int n;
        staging = (char *)malloc(strlen(dir) + 128u);
        if (staging == NULL) {
            free(abs);
            free(dir);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        n = snprintf(staging, 4096u, "%s/.lvmps-tmp-%ld-%llu-%u", dir,
                     (long)getpid(), (unsigned long long)(counter + i),
                     (unsigned)i);
        (void)n;
        fd = open(staging, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0) {
            break;
        }
        free(staging);
        staging = NULL;
        if (errno != EEXIST) {
            free(abs);
            free(dir);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
    }
    if (fd < 0 || staging == NULL) {
        free(abs);
        free(dir);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    wrc = lvmps_store_write_all(store, fd, data, len, &written);
    if (wrc != 0) {
        close(fd);
        (void)unlink(staging);
        free(staging);
        free(abs);
        free(dir);
        if (wrc == ENOSPC) {
            lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_NOT_PUBLISHED, 0u, NULL);
            return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                    LVMPS_STORE_DETAIL_NO_SPACE);
        }
        lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_NOT_PUBLISHED, 0u, NULL);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    if (sync_level >= LV_AT1_ATOMIC_REPLACE) {
        frc = lvmps_store_fsync_file_fd(store, fd);
        if (frc != 0) {
            close(fd);
            (void)unlink(staging);
            free(staging);
            free(abs);
            free(dir);
            lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_NOT_PUBLISHED, len, NULL);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                    LVMPS_STORE_DETAIL_SYNC_FAILED);
        }
    }
    if (close(fd) != 0) {
        (void)unlink(staging);
        free(staging);
        free(abs);
        free(dir);
        lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_NOT_PUBLISHED, len, NULL);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    fd = -1;
    lvmps_sha256(data, len, digest.bytes);
    digest.algorithm = LVMPS_DIGEST_SHA256;
    digest.reserved = 0u;

    if (lvmps_store_has_fault(store, LVMPS_STORE_FAULT_RENAME)) {
        (void)unlink(staging);
        free(staging);
        free(abs);
        free(dir);
        lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_NOT_PUBLISHED, len, &digest);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    if (replace) {
        if (rename(staging, abs) != 0) {
            (void)unlink(staging);
            free(staging);
            free(abs);
            free(dir);
            lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_NOT_PUBLISHED, len, &digest);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        free(staging);
        staging = NULL;
    } else {
        if (link(staging, abs) != 0) {
            int saved = errno;
            (void)unlink(staging);
            free(staging);
            free(abs);
            free(dir);
            if (saved == EEXIST && out_existed != NULL) {
                *out_existed = true;
                return LV_OK;
            }
            lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_NOT_PUBLISHED, len, &digest);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        (void)unlink(staging);
        free(staging);
        staging = NULL;
    }
    if (sync_level >= LV_AT1_ATOMIC_REPLACE) {
        frc = lvmps_store_fsync_dir_path(store, dir);
        if (frc != 0) {
            free(abs);
            free(dir);
            lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_PUBLISHED_UNSYNCED,
                                      len, &digest);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                    LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
        }
    }
    free(abs);
    free(dir);
    lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, sync_level, len,
                            &digest, NULL, 0u);
    lvmps_diag_clear(diag);
    return LV_OK;
}

/* ------------------------------------------------------------ durability */

lv_err lvmps_store_require_durability(const lv_store *store, uint32_t required,
                                      uint32_t *out_achieved, lv_diag *diag)
{
    uint32_t achieved;

    if (store == NULL || required > (uint32_t)LVMPS_AT_LEVEL_MAX) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (required > LV_AT2_MULTI_FILE) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY);
    }
    if (required > store->effective_durability) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY);
    }
    if (store->effective_durability == LV_AT0_CONTEXT) {
        achieved = LV_AT0_CONTEXT;
    } else if (required >= LV_AT2_MULTI_FILE) {
        achieved = LV_AT2_MULTI_FILE;
    } else {
        achieved = LV_AT1_ATOMIC_REPLACE;
    }
    if (out_achieved != NULL) {
        *out_achieved = achieved;
    }
    return LV_OK;
}

/* ---------------------------------------------------------- capabilities */

static void backend_declaration(bool volatile_only, uint32_t *out_caps_mask,
                                uint32_t *out_backend_flags,
                                uint32_t *out_max_durability,
                                const char **out_id)
{
    if (volatile_only) {
        *out_caps_mask = 0u;
        *out_backend_flags = LV_STORE_CAPS_FLAG_VOLATILE_ONLY |
                             LV_STORE_CAPS_FLAG_POWERLOSS_UNVERIFIED;
        *out_max_durability = LV_AT0_CONTEXT;
        *out_id = LVMPS_STORE_BACKEND_VOLATILE;
    } else {
        *out_caps_mask = LVMPS_STORE_CAPS_AT3 | LV_STORE_CAP_MULTI_FILE_TXN |
                         LV_STORE_CAP_APPEND_ONLY;
        *out_backend_flags = LV_STORE_CAPS_FLAG_POWERLOSS_UNVERIFIED;
        *out_max_durability = LV_AT3_REPO_COMMIT;
        *out_id = LVMPS_STORE_BACKEND_POSIX;
    }
}

/* Highest durability level fully backed by the declared capability mask. */
static uint32_t capability_derived_max(uint64_t mask, uint32_t backend_flags)
{
    if ((backend_flags & LV_STORE_CAPS_FLAG_VOLATILE_ONLY) != 0u) {
        return LV_AT0_CONTEXT;
    }
    if ((mask & LVMPS_STORE_CAPS_AT4) == LVMPS_STORE_CAPS_AT4) {
        return LV_AT4_CROSS_REPO;
    }
    if ((mask & LVMPS_STORE_CAPS_AT3) == LVMPS_STORE_CAPS_AT3) {
        return LV_AT3_REPO_COMMIT;
    }
    if ((mask & LVMPS_STORE_CAPS_AT2) == LVMPS_STORE_CAPS_AT2) {
        return LV_AT2_MULTI_FILE;
    }
    if ((mask & LVMPS_STORE_CAPS_AT1) == LVMPS_STORE_CAPS_AT1) {
        return LV_AT1_ATOMIC_REPLACE;
    }
    return LV_AT0_CONTEXT;
}

static lv_err parse_fault_env(const char *value, uint32_t *out_mask, lv_diag *diag)
{
    uint32_t mask = 0u;
    const char *p = value;

    while (p != NULL && *p != '\0') {
        const char *comma = strchr(p, ',');
        size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
        char token[64];
        if (len > 0u && len < sizeof(token)) {
            memcpy(token, p, len);
            token[len] = '\0';
            if (strcmp(token, "fsync_file_fail") == 0) {
                mask |= LVMPS_STORE_FAULT_FSYNC_FILE;
            } else if (strcmp(token, "fsync_dir_fail") == 0) {
                mask |= LVMPS_STORE_FAULT_FSYNC_DIR;
            } else if (strcmp(token, "rename_fail") == 0) {
                mask |= LVMPS_STORE_FAULT_RENAME;
            } else if (strcmp(token, "write_fail") == 0) {
                mask |= LVMPS_STORE_FAULT_WRITE;
            } else if (strcmp(token, "enospc") == 0) {
                mask |= LVMPS_STORE_FAULT_ENOSPC;
            } else if (strcmp(token, "short_write") == 0) {
                mask |= LVMPS_STORE_FAULT_SHORT_WRITE;
            } else if (strcmp(token, "commit_fail") == 0) {
                mask |= LVMPS_STORE_FAULT_COMMIT;
            } else if (strcmp(token, "commit_unknown") == 0) {
                mask |= LVMPS_STORE_FAULT_COMMIT_UNKNOWN;
            } else {
                return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_STORE_DETAIL_ARGS);
            }
        } else if (len == 0u) {
            /* tolerate an empty element */
        } else {
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        if (comma == NULL) {
            break;
        }
        p = comma + 1;
    }
    *out_mask = mask;
    return LV_OK;
}

/* Remove stale staging files left by a crash (open with RECOVER). */
static void reclaim_staging(const char *path)
{
    struct stat st;

    if (path == NULL || lstat(path, &st) != 0) {
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *dir = opendir(path);
        struct dirent *ent;
        if (dir != NULL) {
            while ((ent = readdir(dir)) != NULL) {
                char child[4096];
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                    continue;
                }
                if (snprintf(child, sizeof(child), "%s/%s", path, ent->d_name) <
                    (int)sizeof(child)) {
                    reclaim_staging(child);
                }
            }
            closedir(dir);
        }
    } else if (strncmp(strrchr(path, '/') != NULL ? strrchr(path, '/') + 1 : path,
                       ".lvmps-tmp-", 11u) == 0) {
        (void)unlink(path);
    }
}

/* -------------------------------------------------------------- open etc */

static lv_err store_open_posix(const lv_store_open_config *cfg,
                               bool volatile_backend, lv_store **out,
                               lv_diag *diag)
{
    lv_store *store;
    uint32_t caps_mask;
    uint32_t backend_flags;
    uint32_t max_dur;
    const char *backend_id;
    uint32_t effective;
    uint32_t derived;
    bool volatile_flag;
    bool read_only;
    bool recover;
    uint32_t fault_mask = 0u;
    const char *fault_env;

    if ((cfg->flags & LV_STORE_OPEN_FLAG_RESERVED_MASK) != 0u ||
        cfg->required_durability > (uint32_t)LVMPS_AT_LEVEL_MAX) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    volatile_flag = (cfg->flags & LV_STORE_OPEN_FLAG_VOLATILE) != 0u;
    read_only = (cfg->flags & LV_STORE_OPEN_FLAG_READ_ONLY) != 0u;
    recover = (cfg->flags & LV_STORE_OPEN_FLAG_RECOVER) != 0u;
    if (read_only && recover) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    backend_declaration(volatile_backend, &caps_mask, &backend_flags, &max_dur,
                        &backend_id);
    derived = capability_derived_max(caps_mask, backend_flags);
    if (max_dur > derived) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_CAPABILITY);
    }
    if (volatile_backend && !volatile_flag) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_VOLATILE_NOT_EXPLICIT);
    }
    if (volatile_flag || volatile_backend) {
        effective = LV_AT0_CONTEXT;
    } else {
        effective = max_dur < derived ? max_dur : derived;
        if (effective == LV_AT0_CONTEXT) {
            /* A persistent backend with no effective durability requires the
             * explicit volatile request (never a silent downgrade). */
            return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_MISSING_COVERAGE,
                                    LVMPS_STORE_DETAIL_VOLATILE_NOT_EXPLICIT);
        }
    }
    if (cfg->required_durability > effective) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY);
    }
    if (!volatile_flag && !volatile_backend) {
        if (cfg->root_path == NULL || cfg->root_path[0] == '\0') {
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
    }
    fault_env = getenv("LVMPS_STORE_FAULT");
    if (fault_env != NULL && fault_env[0] != '\0') {
        lv_err ferr = parse_fault_env(fault_env, &fault_mask, diag);
        if (ferr != LV_OK) {
            return ferr;
        }
    }
    store = (lv_store *)calloc(1u, sizeof(*store));
    if (store == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    {
        pthread_mutexattr_t attr;
        int mrc;
        if (pthread_mutexattr_init(&attr) != 0) {
            free(store);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        (void)pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        mrc = pthread_mutex_init(&store->lock, &attr);
        pthread_mutexattr_destroy(&attr);
        if (mrc != 0) {
            free(store);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
    }
    store->backend_id = backend_id;
    store->open_flags = cfg->flags;
    store->effective_durability = effective;
    store->backend_max_durability = max_dur;
    store->backend_flags = backend_flags;
    store->capability_mask = (uint64_t)caps_mask;
    store->fault_mask = fault_mask;
    store->volatile_mode = volatile_flag || volatile_backend;
    store->read_only = read_only;
    store->recover_mode = recover;
    store->backend_volatile_only = volatile_backend;
    if (cfg->root_path != NULL && cfg->root_path[0] != '\0') {
        store->requested_root = strdup(cfg->root_path);
        if (store->requested_root == NULL) {
            pthread_mutex_destroy(&store->lock);
            free(store);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
    }
    if (store->volatile_mode) {
        const char *tmp_base = getenv("TMPDIR");
        char tmpl[512];
        if (tmp_base == NULL || tmp_base[0] == '\0') {
            tmp_base = "/tmp";
        }
        if (snprintf(tmpl, sizeof(tmpl), "%s/lvmps-store-vol-XXXXXX", tmp_base) >=
            (int)sizeof(tmpl) || mkdtemp(tmpl) == NULL) {
            free(store->requested_root);
            pthread_mutex_destroy(&store->lock);
            free(store);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        store->root_path = strdup(tmpl);
    } else {
        struct stat st;
        store->root_path = strdup(cfg->root_path);
        if (store->root_path != NULL &&
            lvmps_store_mkdir_p(store->root_path) != LV_OK) {
            lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_STORE_DETAIL_IO);
            goto fail;
        }
        if (store->root_path == NULL || stat(store->root_path, &st) != 0 ||
            !S_ISDIR(st.st_mode)) {
            lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             LVMPS_STORE_DETAIL_IO);
            goto fail;
        }
    }
    if (store->root_path == NULL) {
        lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         LVMPS_STORE_DETAIL_ARGS);
        goto fail;
    }
    if (recover) {
        lv_err rerr;
        reclaim_staging(store->root_path);
        rerr = lvmps_store_journal_recover(store, diag);
        if (rerr != LV_OK) {
            goto fail;
        }
    }
    *out = store;
    lvmps_diag_clear(diag);
    return LV_OK;

fail:
    if (store->volatile_mode && store->root_path != NULL) {
        lvmps_store_rm_rf(store->root_path);
    }
    free(store->root_path);
    free(store->requested_root);
    pthread_mutex_destroy(&store->lock);
    free(store);
    return diag != NULL ? diag->status : LV_E_NOT_READY;
}

lv_err lvmps_store_open(const lv_store_open_config *cfg, lv_store **out,
                        lv_diag *diag)
{
    bool volatile_backend = false;

    if (out != NULL) {
        *out = NULL;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (cfg == NULL || cfg->struct_size != sizeof(*cfg) || out == NULL ||
        cfg->reserved != 0u) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (cfg->backend_id == NULL || cfg->backend_id[0] == '\0' ||
        strcmp(cfg->backend_id, LVMPS_STORE_BACKEND_POSIX) == 0) {
        volatile_backend = false;
    } else if (strcmp(cfg->backend_id, LVMPS_STORE_BACKEND_VOLATILE) == 0) {
        volatile_backend = true;
    } else {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_UNAVAILABLE);
    }
    return store_open_posix(cfg, volatile_backend, out, diag);
}

lv_err lvmps_store_close(lv_store *store, lv_diag *diag)
{
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (store == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    for (i = 0u; i < store->binding_buf_count; ++i) {
        free(store->binding_bufs[i]);
    }
    free(store->binding_bufs);
    if (store->volatile_mode && store->root_path != NULL) {
        lvmps_store_rm_rf(store->root_path);
    }
    free(store->root_path);
    free(store->requested_root);
    pthread_mutex_destroy(&store->lock);
    free(store);
    return LV_OK;
}

lv_err lvmps_store_caps(lv_store *store, const char *backend_id,
                        const char *root_path, lv_store_caps *out,
                        lv_diag *diag)
{
    bool volatile_backend = false;
    uint32_t caps_mask;
    uint32_t backend_flags;
    uint32_t max_dur;
    const char *id;

    (void)root_path;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out == NULL || out->struct_size != sizeof(*out)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (store != NULL) {
        out->flags = store->backend_flags;
        out->capability_mask = store->capability_mask;
        out->max_durability = store->backend_max_durability;
        out->backend_id = store->backend_id;
        out->max_object_bytes = LVMPS_STORE_MAX_OBJECT_BYTES;
        out->max_segment_bytes = LVMPS_STORE_MAX_SEGMENT_BYTES;
        return LV_OK;
    }
    if (backend_id != NULL && backend_id[0] != '\0') {
        if (strcmp(backend_id, LVMPS_STORE_BACKEND_POSIX) == 0) {
            volatile_backend = false;
        } else if (strcmp(backend_id, LVMPS_STORE_BACKEND_VOLATILE) == 0) {
            volatile_backend = true;
        } else {
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_UNAVAILABLE);
        }
    }
    backend_declaration(volatile_backend, &caps_mask, &backend_flags, &max_dur,
                        &id);
    out->flags = backend_flags;
    out->capability_mask = (uint64_t)caps_mask;
    out->max_durability = max_dur;
    out->backend_id = id;
    out->max_object_bytes = LVMPS_STORE_MAX_OBJECT_BYTES;
    out->max_segment_bytes = LVMPS_STORE_MAX_SEGMENT_BYTES;
    return LV_OK;
}

lv_err lvmps_store_info(lv_store *store, lv_store_info *out, lv_diag *diag)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (store == NULL || out == NULL || out->struct_size != sizeof(*out)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    out->flags = 0u;
    if (store->volatile_mode) {
        out->flags |= LV_STORE_INFO_FLAG_VOLATILE;
    }
    if (store->read_only) {
        out->flags |= LV_STORE_INFO_FLAG_READ_ONLY;
    }
    if ((store->backend_flags & LV_STORE_CAPS_FLAG_POWERLOSS_UNVERIFIED) != 0u) {
        out->flags |= LV_STORE_INFO_FLAG_POWERLOSS_UNVERIFIED;
    }
    if (store->recover_mode) {
        out->flags |= LV_STORE_INFO_FLAG_RECOVERY_SCAN;
    }
    out->effective_durability = store->effective_durability;
    out->backend_max_durability = store->backend_max_durability;
    out->capability_mask = store->capability_mask;
    out->backend_id = store->backend_id;
    out->root_path = store->root_path;
    return LV_OK;
}

/* --------------------------------------------- recovery-lane repo helper */

lv_err lvmps_store_structure_repo_path(const lv_store *store, char *buf,
                                       size_t cap)
{
    int n;
    if (store == NULL || buf == NULL || store->root_path == NULL) {
        return LV_E_INTERNAL;
    }
    n = snprintf(buf, cap, "%s/%s", store->root_path, LVMPS_STORE_REL_STRUCTURE);
    if (n <= 0 || (size_t)n >= cap) {
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

lv_err lvmps_store_internal_structure_repo(const lv_store_ops *ops,
                                           lv_store *store, char *buf,
                                           size_t cap, lv_diag *diag)
{
    lv_err err;

    (void)ops;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (store == NULL || buf == NULL || cap == 0u) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_structure_repo_path(store, buf, cap);
    if (err == LV_E_ARENA_FULL) {
        return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_STORE_DETAIL_SIZE);
    }
    if (err != LV_OK) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    return LV_OK;
}
