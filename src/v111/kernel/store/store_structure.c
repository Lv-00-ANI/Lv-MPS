/* lv-MPS v1.11 structure plane helpers and type-snapshot storage.
 *
 * The structure plane is a standard git repository at <root>/structure. Writes
 * are direct-object commits through the git supply primitive (no working tree,
 * no index, CAS ref update); history is append-only and old records stay in
 * history. Type snapshots are stored as canonical M2 container bytes under
 * .lvmps/snapshots/<generation:016x>.ts and are validated byte-level here (the
 * type system remains the semantic authority).
 */
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/type.h>

#include "../../internal/store/store_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* --------------------------------------------------------- byte helpers */

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rd_u64(const uint8_t *p)
{
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}

/* --------------------------------------------------- structure git access */

static lv_err struct_repo_ensure(lv_store *store, lv_diag *diag)
{
    char repo[4096];
    bool is_repo = false;

    if (store->structure_ready) {
        return LV_OK;
    }
    if (lvmps_store_structure_repo_path(store, repo, sizeof(repo)) != LV_OK) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (lvmps_store_path_exists(repo)) {
        if (lvmps_git_is_repo(repo, &is_repo, diag) != LV_OK) {
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        if (!is_repo) {
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_CORRUPT);
        }
    } else {
        lv_err gerr = lvmps_git_create_repo(repo, "main", 0u, diag);
        if (gerr != LV_OK) {
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
    }
    store->structure_ready = true;
    return LV_OK;
}

lv_err lvmps_store_structure_resolve(lv_store *store, const char *commit,
                                     lv_git_oid *out_oid, bool *out_present,
                                     lv_diag *diag)
{
    char repo[4096];
    bool is_repo = false;
    lv_err err;

    memset(out_oid, 0, sizeof(*out_oid));
    *out_present = false;
    if (lvmps_store_structure_repo_path(store, repo, sizeof(repo)) != LV_OK) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (!lvmps_store_path_exists(repo)) {
        if (commit != NULL && commit[0] != '\0') {
            return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
        }
        return LV_OK;
    }
    if (lvmps_git_is_repo(repo, &is_repo, diag) != LV_OK) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    if (!is_repo) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CORRUPT);
    }
    if (commit == NULL || commit[0] == '\0') {
        err = lvmps_git_internal_resolve_ref(repo, LVMPS_STORE_STRUCTURE_BRANCH,
                                             out_oid, diag);
        if (err != LV_OK) {
            /* A repository without the branch yet has no structure head. */
            *out_present = false;
            return LV_OK;
        }
        *out_present = true;
        return LV_OK;
    }
    err = lvmps_git_internal_resolve_ref(repo, commit, out_oid, diag);
    if (err != LV_OK) {
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_GIT_DETAIL_UNKNOWN_COMMIT);
    }
    *out_present = true;
    return LV_OK;
}

lv_err lvmps_store_structure_read(lv_store *store, const char *commit,
                                  const char *path, uint8_t **out,
                                  size_t *out_len, lv_diag *diag)
{
    char repo[4096];
    lv_git_oid oid;
    bool present = false;
    lv_bytes_out probe;
    uint8_t *buf = NULL;
    lv_err err;

    if (out != NULL) {
        *out = NULL;
    }
    if (out_len != NULL) {
        *out_len = 0u;
    }
    err = lvmps_store_structure_resolve(store, commit, &oid, &present, diag);
    if (err != LV_OK) {
        return err;
    }
    if (!present) {
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_STORE_DETAIL_OBJECT_MISSING);
    }
    if (lvmps_store_structure_repo_path(store, repo, sizeof(repo)) != LV_OK) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    memset(&probe, 0, sizeof(probe));
    err = lvmps_git_read_file(repo, oid.hex, path, &probe, diag);
    if (err == LV_E_STALE_HANDLE) {
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_STORE_DETAIL_OBJECT_MISSING);
    }
    if (err == LV_E_ARENA_FULL) {
        size_t need = probe.len;
        if (need > (size_t)LVMPS_STORE_MAX_OBJECT_BYTES) {
            return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                    LVMPS_STORE_DETAIL_CAPACITY);
        }
        buf = (uint8_t *)malloc(need > 0u ? need : 1u);
        if (buf == NULL) {
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        probe.buf = buf;
        probe.cap = need;
        probe.len = 0u;
        err = lvmps_git_read_file(repo, oid.hex, path, &probe, diag);
        if (err != LV_OK) {
            free(buf);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        *out = buf;
        *out_len = probe.len;
        return LV_OK;
    }
    if (err != LV_OK) {
        return err;
    }
    /* Zero-length file: git_read_file leaves buf NULL with len 0. */
    buf = (uint8_t *)malloc(1u);
    if (buf == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    *out = buf;
    *out_len = 0u;
    return LV_OK;
}

lv_err lvmps_store_structure_list(lv_store *store, const char *commit,
                                  const char *prefix, char ***out_paths,
                                  size_t *out_count, lv_diag *diag)
{
    char repo[4096];
    lv_git_oid oid;
    bool present = false;
    lv_err err;
    char **paths = NULL;
    size_t count = 0u;
    size_t i;
    size_t plen = prefix != NULL ? strlen(prefix) : 0u;
    char **filtered = NULL;
    size_t fcount = 0u;

    *out_paths = NULL;
    *out_count = 0u;
    err = lvmps_store_structure_resolve(store, commit, &oid, &present, diag);
    if (err != LV_OK) {
        return err;
    }
    if (!present) {
        return LV_OK;
    }
    if (lvmps_store_structure_repo_path(store, repo, sizeof(repo)) != LV_OK) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_git_internal_list_paths(repo, oid.hex, NULL, &paths, &count, diag);
    if (err != LV_OK) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CORRUPT);
    }
    for (i = 0u; i < count; ++i) {
        size_t len = strlen(paths[i]);
        bool match = true;
        if (plen > 0u) {
            bool slash_prefix = prefix[plen - 1u] == '/';
            match = (len >= plen && memcmp(paths[i], prefix, plen) == 0 &&
                     (slash_prefix ? len > plen
                                   : (len == plen || paths[i][plen] == '/')));
        }
        if (match) {
            fcount += 1u;
        }
    }
    if (fcount > 0u) {
        filtered = (char **)calloc(fcount, sizeof(char *));
        if (filtered == NULL) {
            lvmps_git_internal_free_paths(paths, count);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
    }
    {
        size_t j = 0u;
        for (i = 0u; i < count; ++i) {
            size_t len = strlen(paths[i]);
            bool match = true;
            if (plen > 0u) {
                bool slash_prefix = prefix[plen - 1u] == '/';
                match = (len >= plen && memcmp(paths[i], prefix, plen) == 0 &&
                         (slash_prefix ? len > plen
                                       : (len == plen || paths[i][plen] == '/')));
            }
            if (match) {
                filtered[j++] = paths[i];
                paths[i] = NULL;
            }
        }
    }
    lvmps_git_internal_free_paths(paths, count);
    *out_paths = filtered;
    *out_count = fcount;
    return LV_OK;
}

/* fsync the structure repository (all files then directories) so a successful
 * AT3 commit is durable on the storage device. */
static int fsync_tree(const lv_store *store, const char *path)
{
    struct stat st;
    int rc = 0;

    if (lstat(path, &st) != 0) {
        return errno != 0 ? errno : EIO;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *dir = opendir(path);
        struct dirent *ent;
        if (dir == NULL) {
            return errno != 0 ? errno : EIO;
        }
        while ((ent = readdir(dir)) != NULL) {
            char child[4096];
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            if (snprintf(child, sizeof(child), "%s/%s", path, ent->d_name) >=
                (int)sizeof(child)) {
                rc = ENAMETOOLONG;
                break;
            }
            rc = fsync_tree(store, child);
            if (rc != 0) {
                break;
            }
        }
        closedir(dir);
        if (rc == 0) {
            rc = lvmps_store_fsync_dir_path(store, path);
        }
    } else if (S_ISREG(st.st_mode)) {
        rc = lvmps_store_fsync_file_path(store, path);
    }
    return rc;
}

lv_err lvmps_store_structure_sync(lv_store *store, lv_diag *diag)
{
    char repo[4096];
    bool is_repo = false;

    if (lvmps_store_structure_repo_path(store, repo, sizeof(repo)) != LV_OK ||
        !lvmps_store_path_exists(repo)) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_UNAVAILABLE);
    }
    if (lvmps_git_is_repo(repo, &is_repo, diag) != LV_OK || !is_repo) {
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_STORE_DETAIL_UNAVAILABLE);
    }
    if (fsync_tree(store, repo) != 0) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                LVMPS_STORE_DETAIL_SYNC_FAILED);
    }
    lvmps_diag_clear(diag);
    return LV_OK;
}

lv_err lvmps_store_structure_commit(lv_store *store, const char *path,
                                    const uint8_t *data, size_t len,
                                    const char *message, lv_git_oid *out_commit,
                                    lv_store_outcome *out_outcome, lv_diag *diag)
{
    char repo[4096];
    lv_git_oid head;
    bool present = false;
    lv_git_commit_request req;
    lv_git_commit_result cr;
    lv_git_file_change change;
    lv_git_identity ident;
    lv_err err;

    if (out_commit != NULL) {
        memset(out_commit, 0, sizeof(*out_commit));
    }
    if (out_outcome != NULL) {
        *out_outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    }
    if (store->read_only) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_READ_ONLY);
    }
    if (store->effective_durability < LV_AT3_REPO_COMMIT) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY);
    }
    if (lvmps_store_has_fault(store, LVMPS_STORE_FAULT_COMMIT)) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    err = struct_repo_ensure(store, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_structure_resolve(store, NULL, &head, &present, diag);
    if (err != LV_OK) {
        return err;
    }
    if (lvmps_store_structure_repo_path(store, repo, sizeof(repo)) != LV_OK) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    memset(&change, 0, sizeof(change));
    change.struct_size = sizeof(change);
    change.flags = LV_GIT_FILE_FLAG_NONE;
    change.path = path;
    change.data.ptr = data;
    change.data.len = len;
    memset(&ident, 0, sizeof(ident));
    ident.name = "lv-mps store";
    ident.email = "store@lvmps.local";
    ident.when_seconds = 0;
    ident.tz_offset_minutes = 0;
    memset(&req, 0, sizeof(req));
    req.struct_size = sizeof(req);
    req.repo_path = repo;
    req.ref = LVMPS_STORE_STRUCTURE_BRANCH;
    req.expected_old = present ? head.hex : NULL;
    req.parent = NULL;
    req.message = (message != NULL && message[0] != '\0') ? message : "store: structure record";
    req.author = ident;
    req.committer = ident;
    req.changes = &change;
    req.change_count = 1u;
    memset(&cr, 0, sizeof(cr));
    err = lvmps_git_commit(repo, &req, &cr, diag);
    if (err != LV_OK) {
        if (diag != NULL && diag->detail != NULL &&
            strcmp(diag->detail, LVMPS_GIT_DETAIL_REF_STALE) == 0) {
            return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                    LVMPS_GIT_DETAIL_REF_STALE);
        }
        if (err == LV_E_INTERNAL) {
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    if (out_commit != NULL) {
        *out_commit = cr.commit;
    }
    if (fsync_tree(store, repo) != 0 ||
        lvmps_store_has_fault(store, LVMPS_STORE_FAULT_COMMIT_UNKNOWN)) {
        if (out_outcome != NULL) {
            *out_outcome = LV_STORE_OUTCOME_UNKNOWN;
        }
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
    }
    if (out_outcome != NULL) {
        *out_outcome = LV_STORE_OUTCOME_COMPLETED;
    }
    lvmps_diag_clear(diag);
    return LV_OK;
}

/* ============================================================ snapshots */

static lv_err snapshot_check(const uint8_t *bytes, size_t len,
                             lv_store_type_snapshot_record *rec,
                             lv_digest *digest, lv_diag *diag)
{
    uint32_t format;
    uint32_t schema;
    uint32_t contract;
    uint32_t flags;
    uint64_t generation;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t snapshot_hash;
    uint64_t calc_payload;
    uint64_t calc_snapshot;

    if (bytes == NULL || len < LVMPS_TYPE_SNAPSHOT_HEADER_BYTES) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MALFORMED);
    }
    if (memcmp(bytes, LVMPS_TYPE_SNAPSHOT_MAGIC, LVMPS_TYPE_SNAPSHOT_MAGIC_LEN) != 0) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MAGIC);
    }
    format = rd_u32(bytes + 8);
    schema = rd_u32(bytes + 12);
    contract = rd_u32(bytes + 16);
    flags = rd_u32(bytes + 20);
    generation = rd_u64(bytes + 24);
    payload_len = rd_u64(bytes + 40);
    payload_hash = rd_u64(bytes + 48);
    snapshot_hash = rd_u64(bytes + 56);
    if (format != LVMPS_TYPE_SNAPSHOT_FORMAT_V1 ||
        schema != LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 ||
        contract != LVMPS_TYPE_CONTRACT_VERSION) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_VERSION);
    }
    if (flags != 0u || payload_len > LVMPS_STORE_SNAPSHOT_MAX_BYTES - 64u ||
        len != LVMPS_TYPE_SNAPSHOT_HEADER_BYTES + (size_t)payload_len) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MALFORMED);
    }
    calc_payload = lvmps_fnv1a64(bytes + 64, (size_t)payload_len);
    if (calc_payload != payload_hash) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_HASH);
    }
    {
        /* snapshot_hash = FNV-1a 64(header[0..55] || payload). */
        uint8_t prefix[56];
        uint64_t h = 14695981039346656037ull;
        size_t i;
        memcpy(prefix, bytes, sizeof(prefix));
        for (i = 0u; i < sizeof(prefix); ++i) {
            h ^= prefix[i];
            h *= 1099511628211ull;
        }
        for (i = 0u; i < (size_t)payload_len; ++i) {
            h ^= bytes[64u + i];
            h *= 1099511628211ull;
        }
        calc_snapshot = h;
    }
    if (calc_snapshot != snapshot_hash) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_HASH);
    }
    if (rec != NULL) {
        memset(rec, 0, sizeof(*rec));
        rec->struct_size = sizeof(*rec);
        rec->flags = 0u;
        rec->format = format;
        rec->schema = schema;
        rec->type_contract = contract;
        rec->generation = generation;
        rec->payload_len = payload_len;
        rec->payload_hash = payload_hash;
        rec->snapshot_hash = snapshot_hash;
    }
    if (digest != NULL) {
        digest->algorithm = LVMPS_DIGEST_SHA256;
        digest->reserved = 0u;
        lvmps_sha256(bytes, len, digest->bytes);
        if (rec != NULL) {
            rec->content_digest = *digest;
        }
    }
    return LV_OK;
}

typedef struct snap_file {
    uint64_t generation;
    char *path;
} snap_file;

static int snap_file_cmp(const void *a, const void *b)
{
    const snap_file *x = (const snap_file *)a;
    const snap_file *y = (const snap_file *)b;
    if (x->generation < y->generation) {
        return -1;
    }
    if (x->generation > y->generation) {
        return 1;
    }
    return 0;
}

static void snap_files_free(snap_file *files, size_t count)
{
    size_t i;
    if (files == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        free(files[i].path);
    }
    free(files);
}

static bool parse_snap_name(const char *path, uint64_t *out_gen)
{
    const char *base = strrchr(path, '/');
    const char *dot;
    size_t len;
    uint8_t raw[8];
    base = base != NULL ? base + 1 : path;
    dot = strstr(base, ".ts");
    if (dot == NULL || dot[3] != '\0') {
        return false;
    }
    len = (size_t)(dot - base);
    if (len != 16u || !lvmps_hex_decode(base, 16u, raw, 8u)) {
        return false;
    }
    /* Snapshot file names are printed most-significant byte first. */
    *out_gen = ((uint64_t)raw[0] << 56) | ((uint64_t)raw[1] << 48) |
               ((uint64_t)raw[2] << 40) | ((uint64_t)raw[3] << 32) |
               ((uint64_t)raw[4] << 24) | ((uint64_t)raw[5] << 16) |
               ((uint64_t)raw[6] << 8) | (uint64_t)raw[7];
    return true;
}

static lv_err snapshot_list_files(lv_store *store, snap_file **out,
                                  size_t *out_count, lv_diag *diag)
{
    char **paths = NULL;
    size_t count = 0u;
    size_t i;
    snap_file *files = NULL;
    size_t fcount = 0u;
    lv_err err;

    *out = NULL;
    *out_count = 0u;
    err = lvmps_store_structure_list(store, NULL, ".lvmps/snapshots", &paths,
                                     &count, diag);
    if (err != LV_OK) {
        return err;
    }
    if (count > 0u) {
        files = (snap_file *)calloc(count, sizeof(*files));
        if (files == NULL) {
            lvmps_git_internal_free_paths(paths, count);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
    }
    for (i = 0u; i < count; ++i) {
        uint64_t gen = 0u;
        if (strncmp(paths[i], ".lvmps/snapshots/", 17u) == 0 &&
            parse_snap_name(paths[i], &gen)) {
            files[fcount].generation = gen;
            files[fcount].path = strdup(paths[i]);
            if (files[fcount].path == NULL) {
                lvmps_git_internal_free_paths(paths, count);
                snap_files_free(files, fcount);
                return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_STORE_DETAIL_ARGS);
            }
            fcount += 1u;
        }
    }
    lvmps_git_internal_free_paths(paths, count);
    if (fcount > 1u) {
        qsort(files, fcount, sizeof(*files), snap_file_cmp);
    }
    *out = files;
    *out_count = fcount;
    return LV_OK;
}

static void fill_snapshot_record(lv_store_type_snapshot_record *dst,
                                 const lv_store_type_snapshot_record *src,
                                 const lv_git_oid *head, bool present)
{
    *dst = *src;
    dst->struct_size = sizeof(*dst);
    if (present && head != NULL) {
        dst->commit = *head;
    }
}

lv_err lvmps_store_put_type_snapshot(lv_store *store,
                                     const lv_store_type_snapshot_put *spec,
                                     lv_store_write_result *out, lv_diag *diag)
{
    lv_store_type_snapshot_record rec;
    lv_digest digest;
    snap_file *files = NULL;
    size_t count = 0u;
    size_t i;
    uint64_t max_gen = 0u;
    bool found = false;
    size_t found_idx = 0u;
    lv_err err;
    char *rel = NULL;
    lv_git_oid head;
    bool head_present = false;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || (spec->bytes.ptr == NULL && spec->bytes.len > 0u) ||
        spec->bytes.len == 0u || spec->bytes.len > LVMPS_STORE_SNAPSHOT_MAX_BYTES ||
        out == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (store->read_only) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_READ_ONLY);
    }
    if (spec->required_durability != LV_AT3_REPO_COMMIT ||
        store->effective_durability < LV_AT3_REPO_COMMIT) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY);
    }
    memset(&rec, 0, sizeof(rec));
    memset(&digest, 0, sizeof(digest));
    err = snapshot_check(spec->bytes.ptr, spec->bytes.len, &rec, &digest, diag);
    if (err != LV_OK) {
        return err;
    }
    if (rec.generation == 0u) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MALFORMED);
    }
    err = snapshot_list_files(store, &files, &count, diag);
    if (err != LV_OK) {
        return err;
    }
    for (i = 0u; i < count; ++i) {
        if (files[i].generation > max_gen) {
            max_gen = files[i].generation;
        }
        if (files[i].generation == rec.generation) {
            found = true;
            found_idx = i;
        }
    }
    /* Resolve head for the record commit. */
    err = lvmps_store_structure_resolve(store, NULL, &head, &head_present, diag);
    if (err != LV_OK) {
        snap_files_free(files, count);
        return err;
    }
    if (found) {
        uint8_t *existing = NULL;
        size_t existing_len = 0u;
        err = lvmps_store_structure_read(store, NULL, files[found_idx].path,
                                         &existing, &existing_len, diag);
        if (err != LV_OK) {
            snap_files_free(files, count);
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_CORRUPT);
        }
        if (existing_len == spec->bytes.len &&
            memcmp(existing, spec->bytes.ptr, existing_len) == 0) {
            free(existing);
            fill_snapshot_record(&rec, &rec, &head, head_present);
            lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED,
                                    LV_AT3_REPO_COMMIT, spec->bytes.len, &digest,
                                    head_present ? &head : NULL, rec.generation);
            snap_files_free(files, count);
            lvmps_diag_clear(diag);
            return LV_OK;
        }
        free(existing);
        snap_files_free(files, count);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_CONFLICT);
    }
    if (rec.generation < max_gen) {
        snap_files_free(files, count);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_REGRESSION);
    }
    {
        char relbuf[128];
        lv_git_oid commit;
        lv_store_outcome outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
        (void)snprintf(relbuf, sizeof(relbuf), ".lvmps/snapshots/%016llx.ts",
                       (unsigned long long)rec.generation);
        rel = strdup(relbuf);
        if (rel == NULL) {
            snap_files_free(files, count);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        err = lvmps_store_structure_commit(store, rel, spec->bytes.ptr,
                                           spec->bytes.len, "store: type snapshot",
                                           &commit, &outcome, diag);
        free(rel);
        snap_files_free(files, count);
        if (outcome == LV_STORE_OUTCOME_UNKNOWN) {
            lvmps_store_fill_result(out, LV_STORE_OUTCOME_UNKNOWN,
                                    LV_AT3_REPO_COMMIT, spec->bytes.len, &digest,
                                    &commit, rec.generation);
            out->persisted = 0u;
            return err != LV_OK ? err
                                : lvmps_store_diag(diag, LV_E_NOT_READY,
                                                   LV_REASON_UNKNOWN_OUTCOME,
                                                   LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
        }
        if (err != LV_OK) {
            return err;
        }
        fill_snapshot_record(&rec, &rec, &commit, true);
        lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED,
                                LV_AT3_REPO_COMMIT, spec->bytes.len, &digest,
                                &commit, rec.generation);
        lvmps_diag_clear(diag);
        return LV_OK;
    }
}

lv_err lvmps_store_get_type_snapshot(lv_store *store,
                                     const lv_store_type_snapshot_get *spec,
                                     lv_bytes_out *out,
                                     lv_store_type_snapshot_record *record,
                                     lv_diag *diag)
{
    snap_file *files = NULL;
    size_t count = 0u;
    size_t i;
    size_t selected = (size_t)-1;
    uint64_t selector_bits;
    lv_err err;
    lv_git_oid head;
    bool head_present = false;
    uint8_t *bytes = NULL;
    size_t bytes_len = 0u;
    lv_store_type_snapshot_record rec;
    lv_digest digest;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        out->len = 0u;
        if (out->buf == NULL && out->cap != 0u) {
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
    }
    if (record != NULL) {
        memset(record, 0, sizeof(*record));
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) || out == NULL ||
        record == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    selector_bits = spec->selector;
    /* RESERVED_MASK is a 32-bit ~7u; complement as 64-bit explicitly (a cast
     * after complement would leave the high 32 bits set). */
    if (selector_bits == 0u || (selector_bits & ~(uint64_t)7u) != 0u) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    {
        uint32_t bits = 0u;
        if ((selector_bits & LV_STORE_SNAPSHOT_SELECT_GENERATION) != 0u) {
            bits += 1u;
            if (spec->generation == 0u) {
                return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_STORE_DETAIL_ARGS);
            }
        }
        if ((selector_bits & LV_STORE_SNAPSHOT_SELECT_HASH) != 0u) {
            bits += 1u;
            if (spec->snapshot_hash == 0u) {
                return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_STORE_DETAIL_ARGS);
            }
        }
        if ((selector_bits & LV_STORE_SNAPSHOT_SELECT_LATEST) != 0u) {
            bits += 1u;
        }
        if (bits != 1u) {
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
    }
    err = snapshot_list_files(store, &files, &count, diag);
    if (err != LV_OK) {
        return err;
    }
    if (count == 0u) {
        snap_files_free(files, count);
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MISSING);
    }
    if ((selector_bits & LV_STORE_SNAPSHOT_SELECT_LATEST) != 0u) {
        selected = count - 1u;
    } else if ((selector_bits & LV_STORE_SNAPSHOT_SELECT_GENERATION) != 0u) {
        for (i = 0u; i < count; ++i) {
            if (files[i].generation == spec->generation) {
                selected = i;
                break;
            }
        }
    } else {
        for (i = 0u; i < count; ++i) {
            lv_store_type_snapshot_record tmp;
            err = lvmps_store_structure_read(store, NULL, files[i].path, &bytes,
                                             &bytes_len, diag);
            if (err != LV_OK) {
                snap_files_free(files, count);
                return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                        LVMPS_STORE_DETAIL_CORRUPT);
            }
            err = snapshot_check(bytes, bytes_len, &tmp, NULL, diag);
            free(bytes);
            bytes = NULL;
            if (err != LV_OK) {
                snap_files_free(files, count);
                return err;
            }
            if (tmp.snapshot_hash == spec->snapshot_hash) {
                selected = i;
                break;
            }
        }
    }
    if (selected == (size_t)-1) {
        snap_files_free(files, count);
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MISSING);
    }
    {
        err = lvmps_store_structure_read(store, NULL, files[selected].path,
                                         &bytes, &bytes_len, diag);
        if (err != LV_OK) {
            snap_files_free(files, count);
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_CORRUPT);
        }
    }
    memset(&rec, 0, sizeof(rec));
    memset(&digest, 0, sizeof(digest));
    err = snapshot_check(bytes, bytes_len, &rec, &digest, diag);
    if (err != LV_OK) {
        free(bytes);
        snap_files_free(files, count);
        return err;
    }
    if (rec.generation != files[selected].generation) {
        free(bytes);
        snap_files_free(files, count);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MALFORMED);
    }
    if ((selector_bits & LV_STORE_SNAPSHOT_SELECT_GENERATION) != 0u &&
        rec.generation != spec->generation) {
        free(bytes);
        snap_files_free(files, count);
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MISSING);
    }
    if ((selector_bits & LV_STORE_SNAPSHOT_SELECT_HASH) != 0u &&
        rec.snapshot_hash != spec->snapshot_hash) {
        free(bytes);
        snap_files_free(files, count);
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_STORE_DETAIL_SNAPSHOT_MISSING);
    }
    snap_files_free(files, count);
    err = lvmps_store_structure_resolve(store, NULL, &head, &head_present, diag);
    if (err != LV_OK) {
        free(bytes);
        return err;
    }
    fill_snapshot_record(&rec, &rec, &head, head_present);
    *record = rec;
    if (out->cap < bytes_len) {
        out->len = bytes_len;
        free(bytes);
        return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_STORE_DETAIL_SIZE);
    }
    if (bytes_len > 0u) {
        memcpy(out->buf, bytes, bytes_len);
    }
    out->len = bytes_len;
    free(bytes);
    lvmps_diag_clear(diag);
    return LV_OK;
}

lv_err lvmps_store_list_type_snapshots(lv_store *store,
                                       lv_store_type_snapshot_record *out,
                                       uint32_t cap, uint32_t *out_count,
                                       lv_diag *diag)
{
    snap_file *files = NULL;
    size_t count = 0u;
    size_t i;
    lv_err err;
    lv_git_oid head;
    bool head_present = false;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_count == NULL || (out == NULL && cap > 0u)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = snapshot_list_files(store, &files, &count, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_structure_resolve(store, NULL, &head, &head_present, diag);
    if (err != LV_OK) {
        snap_files_free(files, count);
        return err;
    }
    *out_count = (uint32_t)count;
    for (i = 0u; i < count; ++i) {
        uint8_t *bytes = NULL;
        size_t bytes_len = 0u;
        lv_store_type_snapshot_record rec;
        lv_digest digest;
        err = lvmps_store_structure_read(store, NULL, files[i].path, &bytes,
                                         &bytes_len, diag);
        if (err != LV_OK) {
            snap_files_free(files, count);
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_CORRUPT);
        }
        memset(&rec, 0, sizeof(rec));
        memset(&digest, 0, sizeof(digest));
        err = snapshot_check(bytes, bytes_len, &rec, &digest, diag);
        free(bytes);
        if (err != LV_OK) {
            snap_files_free(files, count);
            return err;
        }
        if (rec.generation != files[i].generation) {
            snap_files_free(files, count);
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_SNAPSHOT_MALFORMED);
        }
        fill_snapshot_record(&rec, &rec, &head, head_present);
        if (i < (size_t)cap) {
            out[i] = rec;
        }
    }
    snap_files_free(files, count);
    if (cap < (uint32_t)count) {
        return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_STORE_DETAIL_SIZE);
    }
    lvmps_diag_clear(diag);
    return LV_OK;
}
