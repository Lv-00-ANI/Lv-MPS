/* lv-MPS v1.11 artifact area: dev/release zones, put/verify/locate and
 * ProgramImage artifact verification.
 *
 * DEV_LOCAL objects are forced unsigned local cache files (no guarantee);
 * RELEASE objects are immutable, content-addressed by SHA-256 under
 * release/objects/ with a release/names/ index. Existing names are verified:
 * equal content is idempotent, different content is a conflict and never
 * overwrites. Nothing here verifies signatures.
 */
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/image.h>

#include "../../internal/artifact/artifact_internal.h"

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

lv_err lvmps_artifact_diag(lv_diag *diag, lv_err err, lv_reason reason,
                           const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->budget_kind = LV_BUDGET_NONE;
        diag->component_version = LVMPS_ARTIFACT_COMPONENT_VERSION;
        diag->component = LVMPS_ARTIFACT_COMPONENT;
        diag->detail = detail;
    }
    return err;
}

lv_err lvmps_artifact_lock(struct lv_artifact_ctx *ctx, lv_diag *diag)
{
    if (ctx == NULL || pthread_mutex_lock(&ctx->lock) != 0) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    return LV_OK;
}

void lvmps_artifact_unlock(struct lv_artifact_ctx *ctx)
{
    if (ctx != NULL) {
        (void)pthread_mutex_unlock(&ctx->lock);
    }
}

static bool ctx_fault(const struct lv_artifact_ctx *ctx, uint32_t flag)
{
    return ctx != NULL && (ctx->fault_mask & flag) != 0u;
}

lv_err lvmps_artifact_validate_name(const char *name, lv_diag *diag)
{
    size_t len;
    size_t i;
    size_t comp = 0u;

    if (name == NULL || name[0] == '\0') {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_NAME);
    }
    len = strlen(name);
    if (len > LVMPS_ARTIFACT_PATH_MAX - 1u) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_NAME);
    }
    if (name[0] == '/') {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_ARTIFACT_DETAIL_NAME);
    }
    for (i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == 0x7fu) {
            return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_OUT_OF_SCOPE,
                                       LVMPS_ARTIFACT_DETAIL_NAME);
        }
        if (c == '/') {
            if (comp == 0u || (comp == 1u && name[i - 1u] == '.') ||
                (comp == 2u && name[i - 2u] == '.' && name[i - 1u] == '.')) {
                return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                           LV_REASON_OUT_OF_SCOPE,
                                           LVMPS_ARTIFACT_DETAIL_NAME);
            }
            comp = 0u;
        } else {
            comp += 1u;
        }
    }
    if (comp == 0u || (comp == 1u && name[len - 1u] == '.') ||
        (comp == 2u && name[len - 2u] == '.' && name[len - 1u] == '.')) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_ARTIFACT_DETAIL_NAME);
    }
    return LV_OK;
}

bool lvmps_artifact_digest_ok(const lv_digest *d, bool require_nonzero)
{
    size_t i;
    bool nonzero = false;
    if (d == NULL || d->algorithm != LVMPS_DIGEST_SHA256 || d->reserved != 0u) {
        return false;
    }
    for (i = 0u; i < 32u; ++i) {
        if (d->bytes[i] != 0u) {
            nonzero = true;
        }
    }
    return nonzero || !require_nonzero;
}

bool lvmps_artifact_commit_ok(const char *commit)
{
    size_t len;
    size_t i;
    if (commit == NULL) {
        return false;
    }
    len = strlen(commit);
    if (len != 40u && len != 64u) {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        if (!((commit[i] >= '0' && commit[i] <= '9') ||
              (commit[i] >= 'a' && commit[i] <= 'f'))) {
            return false;
        }
    }
    return true;
}

void lvmps_artifact_hex(const uint8_t d[32], char out[65])
{
    lvmps_sha256_hex(d, out);
}

char *lvmps_artifact_abs(struct lv_artifact_ctx *ctx, const char *rel)
{
    size_t rlen;
    size_t nlen;
    char *out;
    if (ctx == NULL || ctx->root_path == NULL || rel == NULL) {
        return NULL;
    }
    rlen = strlen(ctx->root_path);
    while (rlen > 0u && ctx->root_path[rlen - 1u] == '/') {
        rlen -= 1u;
    }
    nlen = strlen(rel);
    out = (char *)malloc(rlen + 1u + nlen + 1u);
    if (out == NULL) {
        return NULL;
    }
    memcpy(out, ctx->root_path, rlen);
    out[rlen] = '/';
    memcpy(out + rlen + 1u, rel, nlen + 1u);
    return out;
}

static lv_err mkdir_p(const char *path)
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

lv_err lvmps_artifact_read_alloc(const char *abs, uint8_t **out, size_t *len,
                                 size_t max_bytes)
{
    int fd;
    struct stat st;
    uint8_t *buf;
    size_t size;
    size_t off = 0u;

    *out = NULL;
    *len = 0u;
    if (abs == NULL) {
        return LV_E_INTERNAL;
    }
    fd = open(abs, O_RDONLY | O_CLOEXEC);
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
    *len = size;
    return LV_OK;
}

static int write_all(const struct lv_artifact_ctx *ctx, int fd,
                     const uint8_t *data, size_t len)
{
    size_t off = 0u;
    if (ctx_fault(ctx, LVMPS_ARTIFACT_FAULT_WRITE)) {
        return EIO;
    }
    if (ctx_fault(ctx, LVMPS_ARTIFACT_FAULT_ENOSPC)) {
        return ENOSPC;
    }
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errno != 0 ? errno : EIO;
        }
        if (n == 0) {
            return EIO;
        }
        off += (size_t)n;
    }
    return 0;
}

static int fsync_file_fd(const struct lv_artifact_ctx *ctx, int fd)
{
    if (fsync(fd) != 0 && errno != EINVAL) {
        return errno != 0 ? errno : EIO;
    }
    if (ctx_fault(ctx, LVMPS_ARTIFACT_FAULT_FSYNC_FILE)) {
        return EIO;
    }
    return 0;
}

static int fsync_dir_path(const struct lv_artifact_ctx *ctx, const char *dir)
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
    if (ctx_fault(ctx, LVMPS_ARTIFACT_FAULT_FSYNC_DIR)) {
        return EIO;
    }
    return 0;
}

lv_err lvmps_artifact_publish(struct lv_artifact_ctx *ctx, const char *rel,
                              const uint8_t *data, size_t len,
                              uint32_t sync_level, lv_store_write_result *out,
                              bool *out_existed, bool *out_unsynced,
                              lv_diag *diag)
{
    char *abs = NULL;
    char *dir = NULL;
    char *slash;
    char *staging = NULL;
    int fd = -1;
    int wrc;
    int frc;
    uint64_t counter;
    unsigned attempt;
    lv_digest digest;

    if (out_existed != NULL) {
        *out_existed = false;
    }
    if (out_unsynced != NULL) {
        *out_unsynced = false;
    }
    if (ctx == NULL || rel == NULL || (data == NULL && len > 0u)) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    abs = lvmps_artifact_abs(ctx, rel);
    if (abs == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    dir = strdup(abs);
    if (dir == NULL) {
        free(abs);
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    slash = strrchr(dir, '/');
    if (slash == NULL) {
        free(abs);
        free(dir);
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    *slash = '\0';
    if (mkdir_p(dir) != LV_OK) {
        free(abs);
        free(dir);
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    counter = ctx->staging_counter++;
    for (attempt = 0u; attempt < 16u; ++attempt) {
        size_t nlen = strlen(dir) + 96u;
        staging = (char *)malloc(nlen);
        if (staging == NULL) {
            free(abs);
            free(dir);
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
        (void)snprintf(staging, nlen, "%s/.lvmps-tmp-%ld-%llu-%u", dir,
                       (long)getpid(), (unsigned long long)(counter + attempt),
                       attempt);
        fd = open(staging, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0) {
            break;
        }
        free(staging);
        staging = NULL;
        if (errno != EEXIST) {
            free(abs);
            free(dir);
            return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_ARTIFACT_DETAIL_IO);
        }
    }
    if (fd < 0 || staging == NULL) {
        free(abs);
        free(dir);
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    wrc = write_all(ctx, fd, data, len);
    if (wrc != 0) {
        close(fd);
        (void)unlink(staging);
        free(staging);
        free(abs);
        free(dir);
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
            out->struct_size = sizeof(*out);
            out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
        }
        if (wrc == ENOSPC) {
            return lvmps_artifact_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                       LVMPS_STORE_DETAIL_NO_SPACE);
        }
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    if (sync_level >= LV_AT1_ATOMIC_REPLACE) {
        frc = fsync_file_fd(ctx, fd);
        if (frc != 0) {
            close(fd);
            (void)unlink(staging);
            free(staging);
            free(abs);
            free(dir);
            if (out != NULL) {
                memset(out, 0, sizeof(*out));
                out->struct_size = sizeof(*out);
                out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
            }
            return lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                       LV_REASON_UNKNOWN_OUTCOME,
                                       LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN);
        }
    }
    if (close(fd) != 0) {
        (void)unlink(staging);
        free(staging);
        free(abs);
        free(dir);
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    fd = -1;
    memset(&digest, 0, sizeof(digest));
    digest.algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(data, len, digest.bytes);
    if (ctx_fault(ctx, LVMPS_ARTIFACT_FAULT_RENAME)) {
        (void)unlink(staging);
        free(staging);
        free(abs);
        free(dir);
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
            out->struct_size = sizeof(*out);
            out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
        }
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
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
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
            out->struct_size = sizeof(*out);
            out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
        }
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    (void)unlink(staging);
    free(staging);
    if (sync_level >= LV_AT1_ATOMIC_REPLACE) {
        if (fsync_dir_path(ctx, dir) != 0) {
            free(abs);
            free(dir);
            if (out_unsynced != NULL) {
                *out_unsynced = true;
            }
            if (out != NULL) {
                memset(out, 0, sizeof(*out));
                out->struct_size = sizeof(*out);
                out->outcome = LV_STORE_OUTCOME_PUBLISHED_UNSYNCED;
                out->size = len;
                out->digest = digest;
                out->achieved_durability = LV_AT0_CONTEXT;
                out->persisted = 0u;
            }
            return lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                       LV_REASON_UNKNOWN_OUTCOME,
                                       LVMPS_ARTIFACT_DETAIL_STORE_SYNC_UNKNOWN);
        }
    }
    free(abs);
    free(dir);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        out->outcome = LV_STORE_OUTCOME_COMPLETED;
        out->achieved_durability = sync_level;
        out->persisted = sync_level >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
        out->size = len;
        out->digest = digest;
    }
    return LV_OK;
}

/* ------------------------------------------------------------- helpers */

static void fill_record(lv_artifact_record *out, uint32_t zone, uint32_t kind,
                        const char *name, const lv_digest *digest, uint64_t size,
                        uint32_t durability)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->zone = zone;
    out->kind = kind;
    out->flags = zone == LV_ARTIFACT_ZONE_DEV_LOCAL
                     ? LV_ARTIFACT_RECORD_FLAG_DEV_UNSIGNED
                     : LV_ARTIFACT_RECORD_FLAG_RELEASE;
    out->name = name;
    out->digest = *digest;
    out->size = size;
    out->durability = durability;
    out->persisted = durability >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
}

static lv_err read_release_name(struct lv_artifact_ctx *ctx, const char *name,
                                lv_digest *out_digest, bool *out_found,
                                lv_diag *diag)
{
    char rel[1024];
    char *abs;
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_err err;

    *out_found = false;
    if (snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_NAMES "/%s", name) >=
        (int)sizeof(rel)) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    abs = lvmps_artifact_abs(ctx, rel);
    if (abs == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    err = lvmps_artifact_read_alloc(abs, &buf, &len, 256u);
    free(abs);
    if (err == LV_E_STALE_HANDLE) {
        return LV_OK;
    }
    if (err != LV_OK) {
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    if (len != 65u || buf[64] != (uint8_t)'\n' ||
        !lvmps_hex_decode((const char *)buf, 64u, out_digest->bytes, 32u)) {
        free(buf);
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_DIGEST);
    }
    free(buf);
    out_digest->algorithm = LVMPS_DIGEST_SHA256;
    out_digest->reserved = 0u;
    *out_found = true;
    return LV_OK;
}

static lv_err verify_named_in_zone(struct lv_artifact_ctx *ctx, uint32_t zone,
                                   const char *name, const lv_digest *expected,
                                   uint64_t expected_size, bool check_size,
                                   lv_digest *out_actual, uint64_t *out_size,
                                   int *out_failure, lv_diag *diag)
{
    char rel[1024];
    char *abs;
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_digest actual;
    lv_err err;

    *out_failure = 0; /* 0 ok, 1 missing, 2 digest, 3 size */
    memset(out_actual, 0, sizeof(*out_actual));
    *out_size = 0u;
    if (zone == LV_ARTIFACT_ZONE_RELEASE) {
        lv_digest named;
        bool found = false;
        if (name != NULL && name[0] != '\0') {
            err = read_release_name(ctx, name, &named, &found, diag);
            if (err != LV_OK) {
                return err;
            }
            if (!found) {
                *out_failure = 1;
                return LV_OK;
            }
            if (memcmp(named.bytes, expected->bytes, 32u) != 0) {
                *out_failure = 2;
                *out_actual = named;
                return LV_OK;
            }
        }
        {
            char hex[65];
            lvmps_artifact_hex(expected->bytes, hex);
            snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_OBJECTS "/%s", hex);
        }
    } else {
        snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_DEV "/%s", name);
    }
    abs = lvmps_artifact_abs(ctx, rel);
    if (abs == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    err = lvmps_artifact_read_alloc(abs, &buf, &len,
                                    (size_t)LVMPS_ARTIFACT_MAX_BYTES);
    free(abs);
    if (err == LV_E_STALE_HANDLE) {
        *out_failure = 1;
        return LV_OK;
    }
    if (err != LV_OK) {
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    actual.algorithm = LVMPS_DIGEST_SHA256;
    actual.reserved = 0u;
    lvmps_sha256(buf, len, actual.bytes);
    free(buf);
    *out_actual = actual;
    *out_size = (uint64_t)len;
    if (memcmp(actual.bytes, expected->bytes, 32u) != 0) {
        *out_failure = 2;
        return LV_OK;
    }
    if (check_size && expected_size != 0u && expected_size != (uint64_t)len) {
        *out_failure = 3;
        return LV_OK;
    }
    return LV_OK;
}

/* ------------------------------------------------------------- put */

lv_err lvmps_artifact_put(void *ctxp, const lv_artifact_put *spec,
                          lv_artifact_record *out, lv_diag *diag)
{
    struct lv_artifact_ctx *ctx = (struct lv_artifact_ctx *)ctxp;
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_digest digest;
    lv_err err;
    bool has_source;
    bool has_data;
    uint32_t achieved;
    uint32_t zone;
    uint32_t kind;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (ctx == NULL || spec == NULL || out == NULL ||
        spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u ||
        (spec->zone != LV_ARTIFACT_ZONE_DEV_LOCAL &&
         spec->zone != LV_ARTIFACT_ZONE_RELEASE) ||
        spec->kind > LV_ARTIFACT_KIND_MANIFEST) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    err = lvmps_artifact_validate_name(spec->name, diag);
    if (err != LV_OK) {
        return err;
    }
    has_source = spec->source_path != NULL && spec->source_path[0] != '\0';
    has_data = spec->data.len != 0u || spec->data.ptr != NULL;
    if (has_source == has_data ||
        (!has_source && spec->data.ptr == NULL && spec->data.len != 0u) ||
        spec->data.len > (size_t)LVMPS_ARTIFACT_MAX_BYTES) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    zone = spec->zone;
    kind = spec->kind;
    if (spec->required_durability > ctx->effective_durability ||
        spec->required_durability > LV_AT2_MULTI_FILE) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_ARTIFACT_DETAIL_STORE_DURABILITY);
    }
    if (zone == LV_ARTIFACT_ZONE_RELEASE &&
        spec->required_durability < LV_AT1_ATOMIC_REPLACE) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_ARTIFACT_DETAIL_STORE_DURABILITY);
    }
    err = lvmps_artifact_lock(ctx, diag);
    if (err != LV_OK) {
        return err;
    }
    if (has_source) {
        err = lvmps_artifact_read_alloc(spec->source_path, &buf, &len,
                                        (size_t)LVMPS_ARTIFACT_MAX_BYTES);
        if (err != LV_OK) {
            lvmps_artifact_unlock(ctx);
            return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       err == LV_E_ARENA_FULL
                                           ? LVMPS_STORE_DETAIL_CAPACITY
                                           : LVMPS_ARTIFACT_DETAIL_IO);
        }
    } else {
        buf = (uint8_t *)malloc(spec->data.len > 0u ? spec->data.len : 1u);
        if (buf == NULL) {
            lvmps_artifact_unlock(ctx);
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
        if (spec->data.len > 0u) {
            memcpy(buf, spec->data.ptr, spec->data.len);
        }
        len = spec->data.len;
    }
    memset(&digest, 0, sizeof(digest));
    digest.algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(buf, len, digest.bytes);
    if (zone == LV_ARTIFACT_ZONE_DEV_LOCAL) {
        achieved = spec->required_durability >= LV_AT2_MULTI_FILE
                       ? LV_AT2_MULTI_FILE
                       : LV_AT1_ATOMIC_REPLACE;
        if (achieved > ctx->effective_durability) {
            free(buf);
            lvmps_artifact_unlock(ctx);
            return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_MISSING_COVERAGE,
                                       LVMPS_ARTIFACT_DETAIL_STORE_DURABILITY);
        }
    } else {
        achieved = spec->required_durability;
    }
    {
        char rel[1024];
        int n;
        if (zone == LV_ARTIFACT_ZONE_DEV_LOCAL) {
            n = snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_DEV "/%s", spec->name);
        } else {
            char hex[65];
            lvmps_artifact_hex(digest.bytes, hex);
            n = snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_OBJECTS "/%s", hex);
        }
        if (n <= 0 || (size_t)n >= sizeof(rel)) {
            free(buf);
            lvmps_artifact_unlock(ctx);
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
        {
            bool existed = false;
            lv_store_write_result wres;
            memset(&wres, 0, sizeof(wres));
            err = lvmps_artifact_publish(ctx, rel, buf, len, achieved, &wres,
                                         &existed, NULL, diag);
            if (err != LV_OK) {
                free(buf);
                lvmps_artifact_unlock(ctx);
                return err;
            }
            if (existed) {
                char *abs = lvmps_artifact_abs(ctx, rel);
                uint8_t *old = NULL;
                size_t old_len = 0u;
                lv_err rerr = abs != NULL
                                  ? lvmps_artifact_read_alloc(abs, &old, &old_len,
                                                              (size_t)LVMPS_ARTIFACT_MAX_BYTES)
                                  : LV_E_NOT_READY;
                free(abs);
                if (rerr != LV_OK) {
                    free(buf);
                    lvmps_artifact_unlock(ctx);
                    return lvmps_artifact_diag(diag, LV_E_NOT_READY,
                                               LV_REASON_NOT_READY,
                                               LVMPS_ARTIFACT_DETAIL_IO);
                }
                if (old_len != len || memcmp(old, buf, len) != 0) {
                    free(old);
                    free(buf);
                    lvmps_artifact_unlock(ctx);
                    return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                               LV_REASON_TYPE_MISMATCH,
                                               LVMPS_ARTIFACT_DETAIL_CONFLICT);
                }
                free(old);
            }
        }
        if (zone == LV_ARTIFACT_ZONE_RELEASE) {
            char hex[65];
            char irel[1024];
            uint8_t idx[66];
            bool existed = false;
            lv_store_write_result wres;
            int m;
            lvmps_artifact_hex(digest.bytes, hex);
            m = snprintf(irel, sizeof(irel), LVMPS_ARTIFACT_REL_NAMES "/%s",
                         spec->name);
            if (m <= 0 || (size_t)m >= sizeof(irel)) {
                free(buf);
                lvmps_artifact_unlock(ctx);
                return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                           LVMPS_ARTIFACT_DETAIL_ARGS);
            }
            memcpy(idx, hex, 64u);
            idx[64] = (uint8_t)'\n';
            idx[65] = 0u;
            memset(&wres, 0, sizeof(wres));
            err = lvmps_artifact_publish(ctx, irel, idx, 65u, achieved, &wres,
                                         &existed, NULL, diag);
            if (err != LV_OK) {
                free(buf);
                lvmps_artifact_unlock(ctx);
                return err;
            }
            if (existed) {
                char *abs = lvmps_artifact_abs(ctx, irel);
                uint8_t *old = NULL;
                size_t old_len = 0u;
                lv_err rerr = abs != NULL
                                  ? lvmps_artifact_read_alloc(abs, &old, &old_len, 256u)
                                  : LV_E_NOT_READY;
                free(abs);
                if (rerr != LV_OK || old_len != 65u ||
                    memcmp(old, idx, 65u) != 0) {
                    free(old);
                    free(buf);
                    lvmps_artifact_unlock(ctx);
                    return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                               LV_REASON_TYPE_MISMATCH,
                                               LVMPS_ARTIFACT_DETAIL_CONFLICT);
                }
                free(old);
            }
        }
    }
    fill_record(out, zone, kind, spec->name, &digest, (uint64_t)len, achieved);
    free(buf);
    lvmps_artifact_unlock(ctx);
    return LV_OK;
}

/* ------------------------------------------------------------- verify */

lv_err lvmps_artifact_verify(void *ctxp, const lv_artifact_verify_request *spec,
                             lv_artifact_verify_result *out, lv_diag *diag)
{
    struct lv_artifact_ctx *ctx = (struct lv_artifact_ctx *)ctxp;
    lv_digest actual;
    uint64_t size = 0u;
    int failure = 0;
    bool use_path;
    lv_err err;
    uint8_t *buf = NULL;
    size_t len = 0u;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
    }
    if (ctx == NULL || spec == NULL || out == NULL ||
        spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u ||
        (spec->zone != LV_ARTIFACT_ZONE_DEV_LOCAL &&
         spec->zone != LV_ARTIFACT_ZONE_RELEASE) ||
        !lvmps_artifact_digest_ok(&spec->expected_digest, true)) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    use_path = spec->path != NULL && spec->path[0] != '\0';
    if (!use_path) {
        if (spec->name == NULL || spec->name[0] == '\0') {
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
        err = lvmps_artifact_validate_name(spec->name, diag);
        if (err != LV_OK) {
            return err;
        }
    }
    err = lvmps_artifact_lock(ctx, diag);
    if (err != LV_OK) {
        return err;
    }
    if (use_path) {
        uint8_t *b = NULL;
        size_t l = 0u;
        lv_err rerr = lvmps_artifact_read_alloc(spec->path, &b, &l,
                                                (size_t)LVMPS_ARTIFACT_MAX_BYTES);
        if (rerr != LV_OK) {
            lvmps_artifact_unlock(ctx);
            if (rerr == LV_E_STALE_HANDLE) {
                out->matched = 0u;
                return lvmps_artifact_diag(diag, LV_E_STALE_HANDLE,
                                           LV_REASON_HANDLE_STALE,
                                           LVMPS_ARTIFACT_DETAIL_MISSING);
            }
            return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_ARTIFACT_DETAIL_IO);
        }
        actual.algorithm = LVMPS_DIGEST_SHA256;
        actual.reserved = 0u;
        lvmps_sha256(b, l, actual.bytes);
        size = (uint64_t)l;
        free(b);
    } else {
        err = verify_named_in_zone(ctx, spec->zone, spec->name,
                                   &spec->expected_digest, spec->expected_size,
                                   spec->expected_size != 0u, &actual, &size,
                                   &failure, diag);
        if (err != LV_OK) {
            lvmps_artifact_unlock(ctx);
            return err;
        }
    }
    (void)buf;
    (void)len;
    lvmps_artifact_unlock(ctx);
    out->actual_digest = actual;
    out->actual_size = size;
    if (failure == 1) {
        out->matched = 0u;
        return lvmps_artifact_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                   LVMPS_ARTIFACT_DETAIL_MISSING);
    }
    if (failure == 2 ||
        (use_path &&
         memcmp(actual.bytes, spec->expected_digest.bytes, 32u) != 0)) {
        out->matched = 0u;
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_DIGEST);
    }
    if (failure == 3 ||
        (use_path && spec->expected_size != 0u && spec->expected_size != size)) {
        out->matched = 0u;
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_SIZE);
    }
    out->matched = 1u;
    lvmps_diag_clear(diag);
    return LV_OK;
}

/* ------------------------------------------------------------- locate */

lv_err lvmps_artifact_locate(void *ctxp, const lv_artifact_locate_request *spec,
                             lv_bytes_out *out_path, lv_artifact_record *out,
                             lv_diag *diag)
{
    struct lv_artifact_ctx *ctx = (struct lv_artifact_ctx *)ctxp;
    char rel[1024];
    char hex[65];
    char *abs = NULL;
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_digest actual;
    lv_err err;
    bool release;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out_path != NULL) {
        out_path->len = 0u;
        if (out_path->buf == NULL && out_path->cap != 0u) {
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (ctx == NULL || spec == NULL || out_path == NULL || out == NULL ||
        spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u ||
        (spec->zone != LV_ARTIFACT_ZONE_DEV_LOCAL &&
         spec->zone != LV_ARTIFACT_ZONE_RELEASE) ||
        !lvmps_artifact_digest_ok(&spec->digest, true)) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    release = spec->zone == LV_ARTIFACT_ZONE_RELEASE;
    if (!release && (spec->name == NULL || spec->name[0] == '\0')) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    if (spec->name != NULL && spec->name[0] != '\0') {
        err = lvmps_artifact_validate_name(spec->name, diag);
        if (err != LV_OK) {
            return err;
        }
    }
    lvmps_artifact_hex(spec->digest.bytes, hex);
    if (release) {
        (void)snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_OBJECTS "/%s", hex);
    } else {
        (void)snprintf(rel, sizeof(rel), LVMPS_ARTIFACT_REL_DEV "/%s", spec->name);
    }
    err = lvmps_artifact_lock(ctx, diag);
    if (err != LV_OK) {
        return err;
    }
    if (release && spec->name != NULL && spec->name[0] != '\0') {
        lv_digest named;
        bool found = false;
        err = read_release_name(ctx, spec->name, &named, &found, diag);
        if (err != LV_OK) {
            lvmps_artifact_unlock(ctx);
            return err;
        }
        if (!found) {
            lvmps_artifact_unlock(ctx);
            return lvmps_artifact_diag(diag, LV_E_STALE_HANDLE,
                                       LV_REASON_HANDLE_STALE,
                                       LVMPS_ARTIFACT_DETAIL_MISSING);
        }
        if (memcmp(named.bytes, spec->digest.bytes, 32u) != 0) {
            lvmps_artifact_unlock(ctx);
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_DIGEST);
        }
    }
    abs = lvmps_artifact_abs(ctx, rel);
    if (abs == NULL) {
        lvmps_artifact_unlock(ctx);
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    err = lvmps_artifact_read_alloc(abs, &buf, &len,
                                    (size_t)LVMPS_ARTIFACT_MAX_BYTES);
    if (err == LV_E_STALE_HANDLE) {
        free(abs);
        lvmps_artifact_unlock(ctx);
        return lvmps_artifact_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                   LVMPS_ARTIFACT_DETAIL_MISSING);
    }
    if (err != LV_OK) {
        free(abs);
        lvmps_artifact_unlock(ctx);
        return lvmps_artifact_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_ARTIFACT_DETAIL_IO);
    }
    actual.algorithm = LVMPS_DIGEST_SHA256;
    actual.reserved = 0u;
    lvmps_sha256(buf, len, actual.bytes);
    free(buf);
    lvmps_artifact_unlock(ctx);
    if (memcmp(actual.bytes, spec->digest.bytes, 32u) != 0) {
        free(abs);
        return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_ARTIFACT_DETAIL_DIGEST);
    }
    {
        size_t plen = strlen(abs);
        if (out_path->cap < plen) {
            out_path->len = plen;
            free(abs);
            return lvmps_artifact_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                       LVMPS_ARTIFACT_DETAIL_PATH_SIZE);
        }
        memcpy(out_path->buf, abs, plen);
        out_path->len = plen;
    }
    free(abs);
    fill_record(out, spec->zone, LV_ARTIFACT_KIND_UNSPECIFIED, spec->name,
                &spec->digest, (uint64_t)len, LV_AT0_CONTEXT);
    out->durability = 0u;
    out->persisted = 1u;
    lvmps_diag_clear(diag);
    return LV_OK;
}

/* ----------------------------------------- verify image artifacts */

lv_err lvmps_artifact_verify_image_artifacts(void *ctxp,
                                             const lv_program_image *image,
                                             lv_image_artifact_result *out,
                                             lv_diag *diag)
{
    struct lv_artifact_ctx *ctx = (struct lv_artifact_ctx *)ctxp;
    uint32_t zone;
    uint32_t i;
    lv_err err;
    bool dev;
    bool rel;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
    }
    if (ctx == NULL || image == NULL || out == NULL) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    if ((image->flags & LV_IMAGE_FLAG_RESERVED_MASK) != 0u) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_ARTIFACT_DETAIL_ZONE);
    }
    dev = (image->flags & LV_IMAGE_FLAG_DEV_UNSIGNED) != 0u;
    rel = (image->flags & LV_IMAGE_FLAG_RELEASE_SIGNED) != 0u;
    if (dev == rel ||
        (dev && image->signature_ref != NULL) ||
        (rel && (image->signature_ref == NULL || image->signature_ref[0] == '\0'))) {
        return lvmps_artifact_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_ARTIFACT_DETAIL_ZONE);
    }
    zone = dev ? LV_ARTIFACT_ZONE_DEV_LOCAL : LV_ARTIFACT_ZONE_RELEASE;
    if (image->artifacts == NULL || image->artifact_count == 0u ||
        image->artifact_count > LVMPS_RELEASE_MANIFEST_MAX_ARTIFACTS) {
        return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_ARTIFACT_DETAIL_ARGS);
    }
    for (i = 0u; i < image->artifact_count; ++i) {
        if (image->artifacts[i].name == NULL ||
            lvmps_artifact_validate_name(image->artifacts[i].name, NULL) != LV_OK ||
            !lvmps_artifact_digest_ok(&image->artifacts[i].digest, true)) {
            return lvmps_artifact_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_ARTIFACT_DETAIL_ARGS);
        }
    }
    err = lvmps_artifact_lock(ctx, diag);
    if (err != LV_OK) {
        return err;
    }
    out->artifact_count = image->artifact_count;
    for (i = 0u; i < image->artifact_count; ++i) {
        lv_digest actual;
        uint64_t size = 0u;
        int failure = 0;
        err = verify_named_in_zone(ctx, zone, image->artifacts[i].name,
                                   &image->artifacts[i].digest, 0u, false,
                                   &actual, &size, &failure, diag);
        if (err != LV_OK) {
            lvmps_artifact_unlock(ctx);
            return err;
        }
        if (failure != 0) {
            out->first_failure_name = image->artifacts[i].name;
            out->first_failure_expected = image->artifacts[i].digest;
            out->first_failure_actual = actual;
            if (failure == 1) {
                out->missing = 1u;
                lvmps_artifact_unlock(ctx);
                return lvmps_artifact_diag(diag, LV_E_STALE_HANDLE,
                                           LV_REASON_HANDLE_STALE,
                                           LVMPS_ARTIFACT_DETAIL_MISSING);
            }
            out->mismatched = 1u;
            lvmps_artifact_unlock(ctx);
            return lvmps_artifact_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_ARTIFACT_DETAIL_DIGEST);
        }
        out->matched += 1u;
    }
    lvmps_artifact_unlock(ctx);
    out->flags = LV_IMAGE_ARTIFACT_RESULT_FLAG_VERIFIED;
    lvmps_diag_clear(diag);
    return LV_OK;
}
