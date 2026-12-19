/* lv-MPS v1.11 derived cache plane: rebuildable, deletable, never authority.
 *
 * Entries are immutable per key (equal payload idempotent, different payload
 * conflict); the key carries type_id/type_version/content_hash/cache_digest
 * (FNV-1a 64 of the payload)/created_by/representation_version. cache_get
 * never recomputes a missing entry to impersonate the original version; a
 * corrupt entry is reported as cache.corrupt. Only cache entries may be
 * evicted; no authority-plane record is reachable from this module.
 */
#include <lvmps/kernel/store.h>

#include "../../internal/store/store_internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CE_HEADER LVMPS_STORE_CACHE_HEADER_BYTES

static uint32_t ce_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t ce_rd_u64(const uint8_t *p)
{
    return (uint64_t)ce_rd_u32(p) | ((uint64_t)ce_rd_u32(p + 4) << 32);
}

static void ce_wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void ce_wr_u64(uint8_t *p, uint64_t v)
{
    ce_wr_u32(p, (uint32_t)(v & 0xffffffffu));
    ce_wr_u32(p + 4, (uint32_t)(v >> 32));
}

static lv_err cache_key_check(const lv_cache_key *key, lv_diag *diag)
{
    if (key == NULL || key->struct_size != sizeof(*key) || key->flags != 0u ||
        key->reserved != 0u || key->representation_version != LVMPS_CACHE_REPRESENTATION_V1 ||
        key->type_id == 0u || key->type_version == 0u || key->created_by == 0u) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    return LV_OK;
}

static bool cache_rel_path(const lv_cache_key *key, char out[256])
{
    int n = snprintf(out, 256u,
                     LVMPS_STORE_REL_CACHE "/%08x-%016llx-%016llx-%016llx-%016llx-%016llx.entry",
                     (unsigned)key->representation_version,
                     (unsigned long long)key->type_id,
                     (unsigned long long)key->type_version,
                     (unsigned long long)key->content_hash,
                     (unsigned long long)key->cache_digest,
                     (unsigned long long)key->created_by);
    return n > 0 && n < 256;
}

static bool cache_key_equal(const lv_cache_key *a, const lv_cache_key *b)
{
    return a->representation_version == b->representation_version &&
           a->type_id == b->type_id && a->type_version == b->type_version &&
           a->content_hash == b->content_hash &&
           a->cache_digest == b->cache_digest && a->created_by == b->created_by;
}

static bool cache_key_less(const lv_cache_key *a, const lv_cache_key *b)
{
    if (a->type_id != b->type_id) {
        return a->type_id < b->type_id;
    }
    if (a->type_version != b->type_version) {
        return a->type_version < b->type_version;
    }
    if (a->content_hash != b->content_hash) {
        return a->content_hash < b->content_hash;
    }
    if (a->cache_digest != b->cache_digest) {
        return a->cache_digest < b->cache_digest;
    }
    if (a->created_by != b->created_by) {
        return a->created_by < b->created_by;
    }
    return a->representation_version < b->representation_version;
}

static uint8_t *cache_entry_build(const lv_cache_key *key, const uint8_t *payload,
                                  size_t plen, size_t *out_len)
{
    uint8_t *env = (uint8_t *)calloc(1u, CE_HEADER + plen);
    lv_digest sha;

    if (env == NULL) {
        return NULL;
    }
    memcpy(env, LVMPS_STORE_CACHE_MAGIC, 8u);
    ce_wr_u32(env + 8, 1u);
    ce_wr_u64(env + 16, key->type_id);
    ce_wr_u64(env + 24, key->type_version);
    ce_wr_u64(env + 32, key->content_hash);
    ce_wr_u64(env + 40, key->cache_digest);
    ce_wr_u64(env + 48, key->created_by);
    ce_wr_u64(env + 56, (uint64_t)plen);
    ce_wr_u32(env + 64, key->representation_version);
    lvmps_sha256(payload, plen, sha.bytes);
    memcpy(env + 72, sha.bytes, 32u);
    if (plen > 0u) {
        memcpy(env + CE_HEADER, payload, plen);
    }
    *out_len = CE_HEADER + plen;
    return env;
}

/* Validate an entry buffer and return payload view + info. On corruption
 * returns LV_E_TYPE_MISMATCH with cache.corrupt. */
static lv_err cache_entry_check(const uint8_t *env, size_t len,
                                lv_cache_info *info, const uint8_t **out_payload,
                                size_t *out_plen, lv_diag *diag)
{
    uint64_t plen;
    lv_cache_key key;
    uint8_t sha[32];

    if (env == NULL || len < CE_HEADER ||
        memcmp(env, LVMPS_STORE_CACHE_MAGIC, 8u) != 0 || ce_rd_u32(env + 8) != 1u ||
        ce_rd_u32(env + 12) != 0u) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    plen = ce_rd_u64(env + 56);
    if (plen > LVMPS_STORE_CACHE_PAYLOAD_MAX || len != CE_HEADER + (size_t)plen ||
        ce_rd_u32(env + 68) != 0u) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = sizeof(key);
    key.representation_version = ce_rd_u32(env + 64);
    key.type_id = ce_rd_u64(env + 16);
    key.type_version = ce_rd_u64(env + 24);
    key.content_hash = ce_rd_u64(env + 32);
    key.cache_digest = ce_rd_u64(env + 40);
    key.created_by = ce_rd_u64(env + 48);
    if (key.representation_version != LVMPS_CACHE_REPRESENTATION_V1 ||
        key.type_id == 0u || key.type_version == 0u || key.created_by == 0u) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    if (lvmps_fnv1a64(env + CE_HEADER, (size_t)plen) != key.cache_digest) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    lvmps_sha256(env + CE_HEADER, (size_t)plen, sha);
    if (memcmp(sha, env + 72, 32u) != 0) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
        info->struct_size = sizeof(*info);
        info->key = key;
        info->payload_len = plen;
        memcpy(info->payload_sha256.bytes, sha, 32u);
        info->payload_sha256.algorithm = LVMPS_DIGEST_SHA256;
    }
    if (out_payload != NULL) {
        *out_payload = env + CE_HEADER;
    }
    if (out_plen != NULL) {
        *out_plen = (size_t)plen;
    }
    return LV_OK;
}

lv_err lvmps_store_cache_put(lv_store *store, const lv_store_cache_put *spec,
                             lv_store_write_result *out, lv_diag *diag)
{
    lv_err err;
    uint8_t *env = NULL;
    size_t env_len = 0u;
    lv_digest digest;
    uint32_t achieved;
    char rel[256];
    char *abs = NULL;
    uint8_t *existing = NULL;
    size_t existing_len = 0u;
    bool existed = false;
    lv_err rerr;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || out == NULL ||
        (spec->payload.ptr == NULL && spec->payload.len != 0u) ||
        spec->payload.len > LVMPS_STORE_CACHE_PAYLOAD_MAX) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = cache_key_check(&spec->key, diag);
    if (err != LV_OK) {
        return err;
    }
    if (store->read_only) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_READ_ONLY);
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_require_durability(store, spec->required_durability, &achieved,
                                         diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    if (lvmps_fnv1a64(spec->payload.ptr, spec->payload.len) != spec->key.cache_digest) {
        err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                               LVMPS_STORE_DETAIL_CACHE_CORRUPT);
        goto cleanup;
    }
    if (!cache_rel_path(&spec->key, rel)) {
        err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
        goto cleanup;
    }
    env = cache_entry_build(&spec->key, spec->payload.ptr, spec->payload.len,
                            &env_len);
    if (env == NULL) {
        err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
        goto cleanup;
    }
    memset(&digest, 0, sizeof(digest));
    digest.algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(spec->payload.ptr, spec->payload.len, digest.bytes);
    abs = lvmps_store_join(store, rel);
    if (abs == NULL) {
        err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
        goto cleanup;
    }
    rerr = lvmps_store_read_file(abs, &existing, &existing_len,
                                 CE_HEADER + (size_t)LVMPS_STORE_CACHE_PAYLOAD_MAX);
    free(abs);
    abs = NULL;
    if (rerr == LV_OK) {
        lv_cache_info old_info;
        const uint8_t *old_payload = NULL;
        size_t old_plen = 0u;
        lv_err cerr = cache_entry_check(existing, existing_len, &old_info,
                                        &old_payload, &old_plen, NULL);
        bool equal = false;
        if (cerr == LV_OK && cache_key_equal(&old_info.key, &spec->key) &&
            old_plen == spec->payload.len &&
            (old_plen == 0u || memcmp(old_payload, spec->payload.ptr, old_plen) == 0)) {
            equal = true;
        }
        free(existing);
        existing = NULL;
        if (cerr != LV_OK) {
            err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_CACHE_CORRUPT);
            goto cleanup;
        }
        if (!equal) {
            err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_CACHE_CONFLICT);
            goto cleanup;
        }
        lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, achieved,
                                spec->payload.len, &digest, NULL, 0u);
        out->persisted = achieved >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
        err = LV_OK;
        goto cleanup;
    }
    if (rerr != LV_E_STALE_HANDLE) {
        err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               LVMPS_STORE_DETAIL_IO);
        goto cleanup;
    }
    err = lvmps_store_publish_file(store, rel, env, env_len, achieved, false, out,
                                   &existed, diag);
    if (err == LV_OK && existed) {
        char *abs2 = lvmps_store_join(store, rel);
        bool equal = false;
        if (abs2 != NULL) {
            rerr = lvmps_store_read_file(abs2, &existing, &existing_len,
                                         CE_HEADER + (size_t)LVMPS_STORE_CACHE_PAYLOAD_MAX);
            free(abs2);
            if (rerr == LV_OK) {
                lv_cache_info old_info;
                const uint8_t *old_payload = NULL;
                size_t old_plen = 0u;
                if (cache_entry_check(existing, existing_len, &old_info,
                                      &old_payload, &old_plen, NULL) == LV_OK &&
                    cache_key_equal(&old_info.key, &spec->key) &&
                    old_plen == spec->payload.len &&
                    (old_plen == 0u ||
                     memcmp(old_payload, spec->payload.ptr, old_plen) == 0)) {
                    equal = true;
                }
                free(existing);
                existing = NULL;
            }
        }
        if (equal) {
            lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, achieved,
                                    spec->payload.len, &digest, NULL, 0u);
            out->persisted = achieved >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
            err = LV_OK;
        } else {
            err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_CACHE_CONFLICT);
        }
        goto cleanup;
    }
    if (err == LV_OK) {
        /* publish_file filled size/digest of the entry bytes; report the payload
         * identity for cache entries. */
        out->size = spec->payload.len;
        out->digest = digest;
    }

cleanup:
    free(env);
    free(abs);
    free(existing);
    lvmps_store_unlock(store);
    return err;
}

lv_err lvmps_store_cache_get(lv_store *store, const lv_cache_key *key,
                             lv_bytes_out *out, lv_cache_info *info, lv_diag *diag)
{
    lv_err err;
    char rel[256];
    char *abs = NULL;
    uint8_t *env = NULL;
    size_t env_len = 0u;
    lv_cache_info local_info;
    const uint8_t *payload = NULL;
    size_t plen = 0u;
    lv_err rerr;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
    }
    if (out != NULL) {
        out->len = 0u;
        if (out->buf == NULL && out->cap != 0u) {
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
    }
    if (store == NULL || out == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = cache_key_check(key, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    if (!cache_rel_path(key, rel)) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    abs = lvmps_store_join(store, rel);
    if (abs == NULL) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    rerr = lvmps_store_read_file(abs, &env, &env_len,
                                 CE_HEADER + (size_t)LVMPS_STORE_CACHE_PAYLOAD_MAX);
    free(abs);
    if (rerr == LV_E_STALE_HANDLE) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_CACHE_MISSING);
    }
    if (rerr != LV_OK) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    err = cache_entry_check(env, env_len, &local_info, &payload, &plen, diag);
    if (err != LV_OK) {
        free(env);
        lvmps_store_unlock(store);
        return err;
    }
    if (!cache_key_equal(&local_info.key, key) ||
        local_info.key.cache_digest != key->cache_digest) {
        free(env);
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    local_info.durability = store->effective_durability >= LV_AT1_ATOMIC_REPLACE
                                ? LV_AT1_ATOMIC_REPLACE
                                : LV_AT0_CONTEXT;
    if (info != NULL) {
        *info = local_info;
    }
    if (out->cap < plen) {
        out->len = plen;
        free(env);
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_STORE_DETAIL_SIZE);
    }
    if (plen > 0u) {
        memcpy(out->buf, payload, plen);
    }
    out->len = plen;
    free(env);
    lvmps_store_unlock(store);
    lvmps_diag_clear(diag);
    return LV_OK;
}

lv_err lvmps_store_cache_verify(lv_store *store, const lv_cache_key *key,
                                lv_cache_info *info, lv_diag *diag)
{
    lv_err err;
    char rel[256];
    char *abs = NULL;
    uint8_t *env = NULL;
    size_t env_len = 0u;
    lv_cache_info local_info;
    lv_err rerr;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
    }
    if (store == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = cache_key_check(key, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    if (!cache_rel_path(key, rel)) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    abs = lvmps_store_join(store, rel);
    if (abs == NULL) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    rerr = lvmps_store_read_file(abs, &env, &env_len,
                                 CE_HEADER + (size_t)LVMPS_STORE_CACHE_PAYLOAD_MAX);
    free(abs);
    if (rerr == LV_E_STALE_HANDLE) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_CACHE_MISSING);
    }
    if (rerr != LV_OK) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    err = cache_entry_check(env, env_len, &local_info, NULL, NULL, diag);
    free(env);
    if (err != LV_OK) {
        lvmps_store_unlock(store);
        return err;
    }
    if (!cache_key_equal(&local_info.key, key)) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CACHE_CORRUPT);
    }
    local_info.durability = store->effective_durability >= LV_AT1_ATOMIC_REPLACE
                                ? LV_AT1_ATOMIC_REPLACE
                                : LV_AT0_CONTEXT;
    if (info != NULL) {
        *info = local_info;
    }
    lvmps_store_unlock(store);
    lvmps_diag_clear(diag);
    return LV_OK;
}

typedef struct cache_list_entry {
    lv_cache_info info;
} cache_list_entry;

static int cache_info_cmp(const void *a, const void *b)
{
    const cache_list_entry *x = (const cache_list_entry *)a;
    const cache_list_entry *y = (const cache_list_entry *)b;
    if (cache_key_less(&x->info.key, &y->info.key)) {
        return -1;
    }
    if (cache_key_less(&y->info.key, &x->info.key)) {
        return 1;
    }
    return 0;
}

lv_err lvmps_store_cache_list(lv_store *store, lv_cache_info *out, uint32_t cap,
                              uint32_t *out_count, lv_diag *diag)
{
    char *dir;
    DIR *d;
    struct dirent *ent;
    cache_list_entry *entries = NULL;
    size_t count = 0u;
    size_t ecap = 0u;
    lv_err err = LV_OK;
    size_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (store == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    dir = lvmps_store_join(store, LVMPS_STORE_REL_CACHE);
    if (dir == NULL) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    d = opendir(dir);
    if (d == NULL) {
        int e = errno;
        free(dir);
        lvmps_store_unlock(store);
        if (e == ENOENT) {
            return LV_OK;
        }
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    while ((ent = readdir(d)) != NULL) {
        size_t nlen = strlen(ent->d_name);
        char path[4096];
        uint8_t *env = NULL;
        size_t env_len = 0u;
        lv_cache_info info;
        if (nlen <= 6u || strcmp(ent->d_name + nlen - 6u, ".entry") != 0) {
            continue;
        }
        if (snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name) >=
            (int)sizeof(path)) {
            continue;
        }
        if (lvmps_store_read_file(path, &env, &env_len,
                                  CE_HEADER + (size_t)LVMPS_STORE_CACHE_PAYLOAD_MAX) !=
            LV_OK) {
            closedir(d);
            free(dir);
            free(entries);
            lvmps_store_unlock(store);
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_CACHE_CORRUPT);
        }
        if (cache_entry_check(env, env_len, &info, NULL, NULL, diag) != LV_OK) {
            free(env);
            closedir(d);
            free(dir);
            free(entries);
            lvmps_store_unlock(store);
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_CACHE_CORRUPT);
        }
        free(env);
        if (count == ecap) {
            size_t ncap = ecap != 0u ? ecap * 2u : 16u;
            cache_list_entry *grown =
                (cache_list_entry *)realloc(entries, ncap * sizeof(*entries));
            if (grown == NULL) {
                closedir(d);
                free(dir);
                free(entries);
                lvmps_store_unlock(store);
                return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_STORE_DETAIL_ARGS);
            }
            entries = grown;
            ecap = ncap;
        }
        info.durability = store->effective_durability >= LV_AT1_ATOMIC_REPLACE
                              ? LV_AT1_ATOMIC_REPLACE
                              : LV_AT0_CONTEXT;
        entries[count].info = info;
        count += 1u;
    }
    closedir(d);
    free(dir);
    lvmps_store_unlock(store);
    if (count > 1u) {
        qsort(entries, count, sizeof(*entries), cache_info_cmp);
    }
    *out_count = (uint32_t)count;
    for (i = 0u; i < count && i < (size_t)cap; ++i) {
        out[i] = entries[i].info;
    }
    free(entries);
    if (cap < (uint32_t)count) {
        return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_STORE_DETAIL_SIZE);
    }
    lvmps_diag_clear(diag);
    return LV_OK;
}

lv_err lvmps_store_cache_evict(lv_store *store,
                               const lv_store_cache_evict *spec,
                               lv_store_write_result *out, lv_diag *diag)
{
    lv_err err;
    char rel[256];
    char *abs = NULL;
    uint32_t achieved;
    uint32_t removed = 0u;
    lv_digest zero;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u || out == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = cache_key_check(&spec->key, diag);
    if (err != LV_OK) {
        return err;
    }
    if (store->read_only) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_READ_ONLY);
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    if (!cache_rel_path(&spec->key, rel)) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    abs = lvmps_store_join(store, rel);
    if (abs == NULL) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (unlink(abs) == 0) {
        removed = 1u;
    } else if (errno != ENOENT) {
        free(abs);
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    {
        char *dir = strdup(abs);
        free(abs);
        if (dir == NULL) {
            lvmps_store_unlock(store);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        {
            char *slash = strrchr(dir, '/');
            if (slash != NULL) {
                *slash = '\0';
                if (removed != 0u &&
                    store->effective_durability >= LV_AT1_ATOMIC_REPLACE &&
                    lvmps_store_fsync_dir_path(store, dir) != 0) {
                    free(dir);
                    lvmps_store_unlock(store);
                    memset(&zero, 0, sizeof(zero));
                    lvmps_store_fill_result(out, LV_STORE_OUTCOME_UNKNOWN,
                                            LV_AT0_CONTEXT, 0u, &zero, NULL, removed);
                    out->persisted = 0u;
                    return lvmps_store_diag(diag, LV_E_NOT_READY,
                                            LV_REASON_UNKNOWN_OUTCOME,
                                            LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
                }
            }
        }
        free(dir);
    }
    achieved = store->effective_durability >= LV_AT1_ATOMIC_REPLACE
                   ? (spec->key.representation_version != 0u ? LV_AT1_ATOMIC_REPLACE
                                                             : LV_AT0_CONTEXT)
                   : LV_AT0_CONTEXT;
    memset(&zero, 0, sizeof(zero));
    lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, achieved, 0u, &zero,
                            NULL, removed);
    out->persisted = achieved >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
    lvmps_store_unlock(store);
    lvmps_diag_clear(diag);
    return LV_OK;
}
