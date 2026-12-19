/* lv-MPS v1.11 store object areas and explicit sync.
 *
 * STRUCTURE objects are committed into the structure git repository at their
 * relative repo path (namespace prepended); ARTIFACT_DEV / ARTIFACT_RELEASE
 * objects are immutable files under the auxiliary dev/release areas. Existing
 * names are verified (equal idempotent, different conflict) and never
 * overwritten. Write results are COMPLETED/UNKNOWN/PUBLISHED_UNSYNCED/
 * NOT_PUBLISHED per the store contract; sync never claims more than it did.
 */
#include <lvmps/kernel/store.h>

#include "../../internal/store/store_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define DEV_REL_PREFIX "artifacts/dev/"
#define RELEASE_REL_PREFIX "artifacts/release/"

static bool area_is_object(uint32_t area)
{
    return area == LV_STORE_AREA_STRUCTURE || area == LV_STORE_AREA_ARTIFACT_DEV ||
           area == LV_STORE_AREA_ARTIFACT_RELEASE;
}

static bool rel_is_reserved(const char *rel)
{
    return strncmp(rel, LVMPS_STORE_RESERVED_PREFIX, 6u) == 0 &&
           (rel[6] == '\0' || rel[6] == '/');
}

/* Read the object content from exactly one of source_path or inline data. */
static lv_err load_content(const lv_store_object_spec *spec, uint8_t **out,
                           size_t *out_len, lv_diag *diag)
{
    bool has_source = spec->source_path != NULL && spec->source_path[0] != '\0';
    bool has_data = (spec->data.len != 0u) || (spec->data.ptr != NULL);

    *out = NULL;
    *out_len = 0u;
    if (has_source && has_data) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (!has_source && spec->data.ptr == NULL && spec->data.len != 0u) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (spec->data.len > LVMPS_STORE_MAX_OBJECT_BYTES) {
        return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_STORE_DETAIL_CAPACITY);
    }
    if (has_source) {
        lv_err err = lvmps_store_read_file(spec->source_path, out, out_len,
                                           (size_t)LVMPS_STORE_MAX_OBJECT_BYTES);
        if (err == LV_E_STALE_HANDLE) {
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        if (err == LV_E_ARENA_FULL) {
            return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                    LVMPS_STORE_DETAIL_CAPACITY);
        }
        if (err != LV_OK) {
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
    } else {
        uint8_t *buf = (uint8_t *)malloc(spec->data.len > 0u ? spec->data.len : 1u);
        if (buf == NULL) {
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        if (spec->data.len > 0u) {
            memcpy(buf, spec->data.ptr, spec->data.len);
        }
        *out = buf;
        *out_len = spec->data.len;
    }
    return LV_OK;
}

static lv_err check_expected_size(uint64_t expected, size_t actual, lv_diag *diag)
{
    if (expected != 0u && expected != (uint64_t)actual) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                "artifact.size");
    }
    return LV_OK;
}

/* Acquire the per-store lock; every mutating or reading operation is
 * serialized inside one process (cross-process safety comes from atomic
 * publish / git CAS). */
static lv_err store_lock(lv_store *store, lv_diag *diag)
{
    if (pthread_mutex_lock(&store->lock) != 0) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    return LV_OK;
}

static void store_unlock(lv_store *store)
{
    (void)pthread_mutex_unlock(&store->lock);
}

/* --------------------------------------------------------- publish object */

lv_err lvmps_store_publish_object(lv_store *store,
                                  const lv_store_object_spec *spec,
                                  lv_store_write_result *out, lv_diag *diag)
{
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_digest digest;
    lv_err err;
    char *rel = NULL;
    lv_store_outcome outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    lv_git_oid commit;
    uint32_t achieved = LV_AT0_CONTEXT;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) ||
        spec->flags != 0u || spec->reserved != 0u || spec->reserved2 != 0u ||
        !area_is_object(spec->area) || spec->name == NULL || out == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_validate_namespace(spec->namespace, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_validate_name(spec->name, true, diag);
    if (err != LV_OK) {
        return err;
    }
    if (store->read_only) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_READ_ONLY);
    }
    err = store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    rel = lvmps_store_structure_rel(spec->namespace, spec->name);
    if (rel == NULL) {
        err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
        goto cleanup;
    }
    if (spec->area == LV_STORE_AREA_STRUCTURE && rel_is_reserved(rel)) {
        err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                               LVMPS_STORE_DETAIL_NAME);
        goto cleanup;
    }
    if (spec->area != LV_STORE_AREA_STRUCTURE) {
        err = lvmps_store_require_durability(store, spec->required_durability,
                                             &achieved, diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        if (spec->area == LV_STORE_AREA_ARTIFACT_RELEASE &&
            spec->required_durability < LV_AT1_ATOMIC_REPLACE) {
            err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_STORE_DETAIL_DURABILITY);
            goto cleanup;
        }
    } else {
        if (spec->required_durability != LV_AT3_REPO_COMMIT ||
            store->effective_durability < LV_AT3_REPO_COMMIT) {
            err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE,
                                   LV_REASON_MISSING_COVERAGE,
                                   LVMPS_STORE_DETAIL_DURABILITY);
            goto cleanup;
        }
        achieved = LV_AT3_REPO_COMMIT;
    }
    err = load_content(spec, &buf, &len, diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    err = check_expected_size(spec->expected_size, len, diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    memset(&digest, 0, sizeof(digest));
    digest.algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(buf, len, digest.bytes);

    if (spec->area == LV_STORE_AREA_STRUCTURE) {
        uint8_t *existing = NULL;
        size_t existing_len = 0u;
        lv_err rerr = lvmps_store_structure_read(store, NULL, rel, &existing,
                                                 &existing_len, diag);
        if (rerr == LV_OK) {
            bool equal = (existing_len == len &&
                          (len == 0u || memcmp(existing, buf, len) == 0));
            free(existing);
            if (equal) {
                lv_git_oid head;
                bool present = false;
                err = lvmps_store_structure_resolve(store, NULL, &head, &present,
                                                    diag);
                if (err != LV_OK) {
                    goto cleanup;
                }
                if (present) {
                    lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED,
                                            LV_AT3_REPO_COMMIT, len, &digest, &head,
                                            0u);
                } else {
                    lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED,
                                            LV_AT3_REPO_COMMIT, len, &digest, NULL,
                                            0u);
                }
                err = LV_OK;
                goto cleanup;
            }
            err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_OBJECT_CONFLICT);
            goto cleanup;
        }
        if (rerr != LV_E_STALE_HANDLE) {
            err = rerr;
            goto cleanup;
        }
        memset(&commit, 0, sizeof(commit));
        err = lvmps_store_structure_commit(store, rel, buf, len,
                                           "store: publish object", &commit,
                                           &outcome, diag);
        if (outcome == LV_STORE_OUTCOME_UNKNOWN) {
            lvmps_store_fill_result(out, LV_STORE_OUTCOME_UNKNOWN,
                                    LV_AT3_REPO_COMMIT, len, &digest, &commit, 0u);
            out->persisted = 0u;
            if (err == LV_OK) {
                err = lvmps_store_diag(diag, LV_E_NOT_READY,
                                       LV_REASON_UNKNOWN_OUTCOME,
                                       LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
            }
            goto cleanup;
        }
        if (err != LV_OK) {
            goto cleanup;
        }
        lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED,
                                LV_AT3_REPO_COMMIT, len, &digest, &commit, 0u);
        err = LV_OK;
        goto cleanup;
    }

    /* dev / release file object */
    {
        char *abs = lvmps_store_object_abs(store, spec->area, spec->namespace,
                                           spec->name);
        const char *relbase = spec->area == LV_STORE_AREA_ARTIFACT_DEV
                                  ? DEV_REL_PREFIX
                                  : RELEASE_REL_PREFIX;
        size_t nslen = (spec->namespace != NULL && spec->namespace[0] != '\0')
                           ? strlen(spec->namespace)
                           : 0u;
        size_t namelen = strlen(spec->name);
        size_t rlen = strlen(relbase) + nslen + (nslen > 0u ? 1u : 0u) + namelen + 1u;
        bool existed = false;
        uint8_t *existing = NULL;
        size_t existing_len = 0u;
        lv_err rerr;

        if (abs == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        rerr = lvmps_store_read_file(abs, &existing, &existing_len,
                                     (size_t)LVMPS_STORE_MAX_OBJECT_BYTES);
        free(abs);
        if (rerr == LV_OK) {
            bool equal = (existing_len == len &&
                          (len == 0u || memcmp(existing, buf, len) == 0));
            free(existing);
            if (equal) {
                lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, achieved,
                                        len, &digest, NULL, 0u);
                out->persisted = achieved >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
                err = LV_OK;
                goto cleanup;
            }
            err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_OBJECT_CONFLICT);
            goto cleanup;
        }
        if (rerr != LV_E_STALE_HANDLE) {
            err = rerr == LV_E_ARENA_FULL
                      ? lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                         LVMPS_STORE_DETAIL_CAPACITY)
                      : lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                         LVMPS_STORE_DETAIL_IO);
            goto cleanup;
        }
        free(rel);
        rel = (char *)malloc(rlen);
        if (rel == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        memcpy(rel, relbase, strlen(relbase));
        {
            size_t off = strlen(relbase);
            if (nslen > 0u) {
                memcpy(rel + off, spec->namespace, nslen);
                off += nslen;
                rel[off++] = '/';
            }
            memcpy(rel + off, spec->name, namelen + 1u);
        }
        {
            uint32_t sync_level = achieved;
            lv_err perr = lvmps_store_publish_file(store, rel, buf, len,
                                                   sync_level, false, out,
                                                   &existed, diag);
            if (perr == LV_OK && existed) {
                char *abs2 = lvmps_store_object_abs(store, spec->area,
                                                       spec->namespace,
                                                       spec->name);
                bool equal = false;
                if (abs2 != NULL) {
                    rerr = lvmps_store_read_file(abs2, &existing, &existing_len,
                                                 (size_t)LVMPS_STORE_MAX_OBJECT_BYTES);
                    if (rerr == LV_OK) {
                        equal = (existing_len == len &&
                                 (len == 0u || memcmp(existing, buf, len) == 0));
                        free(existing);
                    }
                    free(abs2);
                }
                if (equal) {
                    lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED,
                                            achieved, len, &digest, NULL, 0u);
                    out->persisted = achieved >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
                    err = LV_OK;
                } else {
                    err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                           LV_REASON_TYPE_MISMATCH,
                                           LVMPS_STORE_DETAIL_OBJECT_CONFLICT);
                }
                goto cleanup;
            }
            err = perr;
            goto cleanup;
        }
    }

cleanup:
    free(buf);
    free(rel);
    store_unlock(store);
    return err;
}

/* ------------------------------------------------------------ read object */

lv_err lvmps_store_read_object(lv_store *store,
                               const lv_store_object_read *spec,
                               lv_bytes_out *out, lv_store_object_info *info,
                               lv_diag *diag)
{
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_digest digest;
    lv_err err;
    char *rel = NULL;
    lv_git_oid commit;
    bool head_present = false;
    uint32_t durability = LV_AT0_CONTEXT;

    if (out != NULL) {
        out->len = 0u;
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) ||
        spec->flags != 0u || spec->reserved != 0u ||
        spec->reserved2 != 0u || spec->reserved3 != 0u ||
        !area_is_object(spec->area) || spec->name == NULL || out == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (out->buf == NULL && out->cap != 0u) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_validate_namespace(spec->namespace, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_validate_name(spec->name, true, diag);
    if (err != LV_OK) {
        return err;
    }
    if (spec->area != LV_STORE_AREA_STRUCTURE &&
        spec->revision != NULL && spec->revision[0] != '\0') {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    if (spec->area == LV_STORE_AREA_STRUCTURE) {
        rel = lvmps_store_structure_rel(spec->namespace, spec->name);
        if (rel == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        err = lvmps_store_structure_read(store, spec->revision, rel, &buf, &len,
                                         diag);
        if (err != LV_OK) {
            if (err == LV_E_STALE_HANDLE) {
                err = lvmps_store_diag(diag, LV_E_STALE_HANDLE,
                                       LV_REASON_HANDLE_STALE,
                                       LVMPS_STORE_DETAIL_OBJECT_MISSING);
            }
            goto cleanup;
        }
        err = lvmps_store_structure_resolve(
            store, (spec->revision != NULL && spec->revision[0] != '\0')
                       ? spec->revision
                       : NULL,
            &commit, &head_present, diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        durability = LV_AT3_REPO_COMMIT;
    } else {
        char *abs = lvmps_store_object_abs(store, spec->area, spec->namespace,
                                           spec->name);
        lv_err rerr;
        if (abs == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        rerr = lvmps_store_read_file(abs, &buf, &len,
                                     (size_t)LVMPS_STORE_MAX_OBJECT_BYTES);
        free(abs);
        if (rerr == LV_E_STALE_HANDLE) {
            err = lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                   LVMPS_STORE_DETAIL_OBJECT_MISSING);
            goto cleanup;
        }
        if (rerr == LV_E_ARENA_FULL) {
            err = lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                   LVMPS_STORE_DETAIL_CAPACITY);
            goto cleanup;
        }
        if (rerr != LV_OK) {
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_STORE_DETAIL_IO);
            goto cleanup;
        }
        durability = store->effective_durability >= LV_AT1_ATOMIC_REPLACE
                         ? LV_AT1_ATOMIC_REPLACE
                         : LV_AT0_CONTEXT;
        memset(&commit, 0, sizeof(commit));
    }
    memset(&digest, 0, sizeof(digest));
    digest.algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(buf, len, digest.bytes);
    if (!lvmps_store_digest_is_zero(&spec->expected_digest) &&
        (spec->expected_digest.algorithm != LVMPS_DIGEST_SHA256 ||
         spec->expected_digest.reserved != 0u ||
         memcmp(spec->expected_digest.bytes, digest.bytes, 32u) != 0)) {
        err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                               LVMPS_STORE_DETAIL_CORRUPT);
        goto cleanup;
    }
    if (info != NULL) {
        info->struct_size = sizeof(*info);
        info->area = spec->area;
        info->flags = 0u;
        info->durability = durability;
        info->size = (uint64_t)len;
        info->digest = digest;
        if (spec->area == LV_STORE_AREA_STRUCTURE) {
            info->commit = commit;
        }
        info->persisted = durability >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
    }
    if (out->cap < len) {
        out->len = len;
        err = lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               LVMPS_STORE_DETAIL_SIZE);
        goto cleanup;
    }
    if (len > 0u) {
        memcpy(out->buf, buf, len);
    }
    out->len = len;
    err = LV_OK;

cleanup:
    free(buf);
    free(rel);
    store_unlock(store);
    return err;
}

/* ------------------------------------------------------------------ sync */

lv_err lvmps_store_sync(lv_store *store, uint32_t area, const char *ns,
                        const char *name, uint32_t target,
                        uint32_t required_durability,
                        lv_store_write_result *out, lv_diag *diag)
{
    lv_err err;
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_digest digest;
    lv_git_oid commit;
    bool head_present = false;
    uint32_t sync_level;
    char *rel = NULL;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (store == NULL || !area_is_object(area) || name == NULL ||
        (target != LV_STORE_SYNC_FILE && target != LV_STORE_SYNC_DIR &&
         target != LV_STORE_SYNC_ALL) ||
        required_durability > (uint32_t)LVMPS_AT_LEVEL_MAX || out == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_validate_namespace(ns, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_validate_name(name, true, diag);
    if (err != LV_OK) {
        return err;
    }
    err = store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    if (required_durability > store->effective_durability) {
        err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                               LVMPS_STORE_DETAIL_DURABILITY);
        goto cleanup;
    }
    if (area != LV_STORE_AREA_STRUCTURE &&
        required_durability > LV_AT2_MULTI_FILE) {
        err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                               LVMPS_STORE_DETAIL_DURABILITY);
        goto cleanup;
    }
    if (area == LV_STORE_AREA_STRUCTURE &&
        required_durability > LV_AT3_REPO_COMMIT) {
        err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                               LVMPS_STORE_DETAIL_DURABILITY);
        goto cleanup;
    }
    /* Verify the object exists and compute its digest/size. */
    if (area == LV_STORE_AREA_STRUCTURE) {
        rel = lvmps_store_structure_rel(ns, name);
        if (rel == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        err = lvmps_store_structure_read(store, NULL, rel, &buf, &len, diag);
        if (err != LV_OK) {
            err = lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                   LVMPS_STORE_DETAIL_OBJECT_MISSING);
            goto cleanup;
        }
        err = lvmps_store_structure_resolve(store, NULL, &commit, &head_present,
                                            diag);
        if (err != LV_OK) {
            goto cleanup;
        }
    } else {
        char *abs = lvmps_store_object_abs(store, area, ns, name);
        lv_err rerr;
        if (abs == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        rerr = lvmps_store_read_file(abs, &buf, &len,
                                     (size_t)LVMPS_STORE_MAX_OBJECT_BYTES);
        free(abs);
        if (rerr == LV_E_STALE_HANDLE) {
            err = lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                   LVMPS_STORE_DETAIL_OBJECT_MISSING);
            goto cleanup;
        }
        if (rerr != LV_OK) {
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_STORE_DETAIL_IO);
            goto cleanup;
        }
        memset(&commit, 0, sizeof(commit));
    }
    memset(&digest, 0, sizeof(digest));
    digest.algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(buf, len, digest.bytes);

    if (required_durability == LV_AT0_CONTEXT) {
        /* Syncing at AT0 is a no-op: nothing is claimed durable. */
        lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, LV_AT0_CONTEXT,
                                len, &digest,
                                area == LV_STORE_AREA_STRUCTURE ? &commit : NULL, 0u);
        out->persisted = 0u;
        err = LV_OK;
        goto cleanup;
    }
    sync_level = required_durability;
    if (sync_level > LV_AT3_REPO_COMMIT) {
        sync_level = LV_AT3_REPO_COMMIT;
    }
    if (area == LV_STORE_AREA_STRUCTURE) {
        err = lvmps_store_structure_sync(store, diag);
        if (err != LV_OK) {
            lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_UNKNOWN, len, &digest);
            if (diag != NULL) {
                diag->detail = LVMPS_STORE_DETAIL_SYNC_FAILED;
            }
            goto cleanup;
        }
        lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, sync_level, len,
                                &digest, &commit, 0u);
        out->persisted = 1u;
        err = LV_OK;
        goto cleanup;
    }
    {
        char *abs = lvmps_store_object_abs(store, area, ns, name);
        char *dir = NULL;
        int frc = 0;
        int drc = 0;
        if (abs == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        dir = strdup(abs);
        if (dir == NULL) {
            free(abs);
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        {
            char *slash = strrchr(dir, '/');
            if (slash == NULL) {
                free(abs);
                free(dir);
                err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                       LVMPS_STORE_DETAIL_ARGS);
                goto cleanup;
            }
            *slash = '\0';
        }
        if (target == LV_STORE_SYNC_FILE || target == LV_STORE_SYNC_ALL) {
            frc = lvmps_store_fsync_file_path(store, abs);
        }
        if (frc == 0 && (target == LV_STORE_SYNC_DIR || target == LV_STORE_SYNC_ALL)) {
            drc = lvmps_store_fsync_dir_path(store, dir);
        }
        free(abs);
        free(dir);
        if (frc != 0) {
            lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_UNKNOWN, len, &digest);
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_STORE_DETAIL_SYNC_FAILED);
            goto cleanup;
        }
        if (drc != 0) {
            lvmps_store_fill_unsynced(out, LV_STORE_OUTCOME_UNKNOWN, len, &digest);
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
            goto cleanup;
        }
        lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, sync_level, len,
                                &digest, NULL, 0u);
        out->persisted = 1u;
        err = LV_OK;
    }

cleanup:
    free(buf);
    free(rel);
    store_unlock(store);
    return err;
}
