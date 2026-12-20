/* lv-MPS v1.11 key-binding persistence on the structure plane.
 *
 * Binding logical records/canonical bytes belong to kernel/binding.h; the store
 * adds the LVMPS-BR envelope (64-byte header + canonical payload), keying,
 * append-only generation history and anchored lookup. One logical key
 * (kind, key) is stored as .lvmps/bindings/<kind:08x>-<keyhex>/<gen:016x>.br;
 * old generations remain in git history and the current record is the highest
 * generation present at the selected commit.
 */
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/binding.h>

#include "../../internal/store/store_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BR_HEADER 64u
#define BR_MAX_PAYLOAD (LVMPS_BINDING_STORE_MAX_BYTES - BR_HEADER)

static uint32_t br_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t br_rd_u64(const uint8_t *p)
{
    return (uint64_t)br_rd_u32(p) | ((uint64_t)br_rd_u32(p + 4) << 32);
}

static void br_wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void br_wr_u64(uint8_t *p, uint64_t v)
{
    br_wr_u32(p, (uint32_t)(v & 0xffffffffu));
    br_wr_u32(p + 4, (uint32_t)(v >> 32));
}

static bool kind_valid(uint32_t kind)
{
    return kind == LV_BINDING_KIND_AUTH_BINDING ||
           kind == LV_BINDING_KIND_DISPOSAL_BINDING ||
           kind == LV_BINDING_KIND_MODE_GRANT ||
           kind == LV_BINDING_KIND_TYPE_BINDING;
}

static bool key_equal(const lv_binding_key *a, const lv_binding_key *b)
{
    return a->scope == b->scope && a->realm == b->realm && a->domain == b->domain &&
           a->cell.realm == b->cell.realm && a->cell.instance == b->cell.instance &&
           a->cell.generation == b->cell.generation && a->instance == b->instance &&
           a->component_id_hash == b->component_id_hash &&
           a->component_version == b->component_version;
}

/* Canonical key bytes (LE, 64 bytes) used for the on-disk key directory. */
static void key_bytes(const lv_binding_key *key, uint8_t out[64])
{
    /* Dense 64-byte canonical key: scope(4) realm(8) domain(8) cell(24)
     * instance(8) component_id_hash(8) component_version(4). */
    memset(out, 0, 64u);
    br_wr_u32(out + 0, key->scope);
    br_wr_u64(out + 4, key->realm);
    br_wr_u64(out + 12, key->domain);
    br_wr_u64(out + 20, key->cell.realm);
    br_wr_u64(out + 28, key->cell.instance);
    br_wr_u64(out + 36, key->cell.generation);
    br_wr_u64(out + 44, key->instance);
    br_wr_u64(out + 52, key->component_id_hash);
    br_wr_u32(out + 60, key->component_version);
}

static bool binding_dir_path(uint32_t kind, const lv_binding_key *key,
                             char out[256])
{
    uint8_t raw[64];
    char hex[129];
    int n;

    key_bytes(key, raw);
    lvmps_hex_encode(raw, 64u, hex);
    n = snprintf(out, 256u, ".lvmps/bindings/%08x-%s", (unsigned)kind, hex);
    return n > 0 && n < 256;
}

static bool parse_gen_file(const char *path, const char *dir, uint64_t *out_gen)
{
    size_t dlen = strlen(dir);
    const char *base;
    uint8_t raw[8];
    size_t len;
    size_t i;

    if (strncmp(path, dir, dlen) != 0 || path[dlen] != '/') {
        return false;
    }
    base = path + dlen + 1u;
    if (strchr(base, '/') != NULL) {
        return false;
    }
    len = strlen(base);
    if (len != 16u + 3u || strcmp(base + 16u, ".br") != 0) {
        return false;
    }
    if (!lvmps_hex_decode(base, 16u, raw, 8u)) {
        return false;
    }
    /* Generation file names are printed most-significant byte first. */
    *out_gen = 0u;
    for (i = 0u; i < 8u; ++i) {
        *out_gen = (*out_gen << 8) | (uint64_t)raw[i];
    }
    return true;
}

static uint8_t *envelope_build(const uint8_t *payload, size_t payload_len,
                               size_t *out_len)
{
    uint8_t *env = (uint8_t *)calloc(1u, BR_HEADER + payload_len);
    uint64_t ph;
    uint64_t h;
    size_t i;

    if (env == NULL) {
        return NULL;
    }
    memcpy(env, LVMPS_BINDING_STORE_MAGIC, 8u);
    br_wr_u32(env + 8, LVMPS_BINDING_STORE_FORMAT_V1);
    br_wr_u64(env + 16, (uint64_t)payload_len);
    ph = lvmps_fnv1a64(payload, payload_len);
    br_wr_u64(env + 24, ph);
    h = 14695981039346656037ull;
    for (i = 0u; i < 32u; ++i) {
        h ^= env[i];
        h *= 1099511628211ull;
    }
    for (i = 0u; i < payload_len; ++i) {
        h ^= payload[i];
        h *= 1099511628211ull;
    }
    br_wr_u64(env + 32, h);
    memcpy(env + BR_HEADER, payload, payload_len);
    *out_len = BR_HEADER + payload_len;
    return env;
}

static lv_err envelope_parse(const uint8_t *env, size_t len,
                             const uint8_t **out_payload, size_t *out_plen,
                             lv_diag *diag)
{
    uint64_t plen;
    uint64_t ph;
    uint64_t rh;
    uint64_t calc;
    uint64_t h;
    size_t i;

    *out_payload = NULL;
    *out_plen = 0u;
    if (env == NULL || len < BR_HEADER ||
        memcmp(env, LVMPS_BINDING_STORE_MAGIC, LVMPS_BINDING_STORE_MAGIC_LEN) != 0 ||
        br_rd_u32(env + 8) != LVMPS_BINDING_STORE_FORMAT_V1 ||
        br_rd_u32(env + 12) != 0u) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    plen = br_rd_u64(env + 16);
    if (plen > BR_MAX_PAYLOAD || len != BR_HEADER + (size_t)plen) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    for (i = 40u; i < BR_HEADER; ++i) {
        if (env[i] != 0u) {
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_BINDING_CORRUPT);
        }
    }
    ph = br_rd_u64(env + 24);
    if (ph != lvmps_fnv1a64(env + BR_HEADER, (size_t)plen)) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    h = 14695981039346656037ull;
    for (i = 0u; i < 32u; ++i) {
        h ^= env[i];
        h *= 1099511628211ull;
    }
    for (i = 0u; i < (size_t)plen; ++i) {
        h ^= env[BR_HEADER + i];
        h *= 1099511628211ull;
    }
    calc = h;
    rh = br_rd_u64(env + 32);
    if (calc != rh) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    *out_payload = env + BR_HEADER;
    *out_plen = (size_t)plen;
    return LV_OK;
}

/* ---------------------------------------------------- borrowed record store */
/* Record storage is append-only per store handle and freed only by
 * lvmps_store_close(): a payload buffer returned by get_binding/list_bindings
 * stays valid until close, even while other threads keep reading or appending.
 * All binding operations hold the per-store recursive mutex, so this array and
 * the rest of the store state are never mutated concurrently. */

static lv_err binding_bufs_add(lv_store *store, uint8_t *buf)
{
    uint8_t **grown = (uint8_t **)realloc(
        store->binding_bufs, (store->binding_buf_count + 1u) * sizeof(uint8_t *));
    if (grown == NULL) {
        return LV_E_INTERNAL;
    }
    store->binding_bufs = grown;
    store->binding_bufs[store->binding_buf_count] = buf;
    store->binding_buf_count += 1u;
    return LV_OK;
}

static lv_err map_codec_failure(lv_diag *diag, const lv_diag *codec_diag,
                                lv_err err)
{
    lv_reason reason = codec_diag->reason != LV_REASON_NONE ? codec_diag->reason
                                                          : LV_REASON_TYPE_MISMATCH;
    const char *detail = codec_diag->detail != NULL ? codec_diag->detail
                                                   : LVMPS_STORE_DETAIL_BINDING_CORRUPT;
    if (err == LV_E_INTERNAL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    return lvmps_store_diag(diag, err, reason, detail);
}

/* Decode/validate one envelope into a record whose strings borrow from a newly
 * allocated payload buffer (kept in store->binding_bufs). now == NULL means
 * structural validation without expiry evaluation (synthetic clock ns=0 with
 * the record's own boot generation). */
static lv_err binding_load_envelope(lv_store *store, const uint8_t *env,
                                    size_t env_len, uint32_t kind,
                                    const lv_binding_key *key,
                                    const lv_mono_time *now,
                                    lv_binding_record *out_rec,
                                    lv_binding_state *out_state,
                                    lv_diag *diag)
{
    const uint8_t *payload = NULL;
    size_t plen = 0u;
    uint8_t *payload_copy;
    lv_binding_record rec;
    lv_binding_validation val;
    lv_diag cdiag;
    lv_mono_time synth;
    const lv_mono_time *clock = now;
    lv_err err;

    memset(&rec, 0, sizeof(rec));
    memset(&val, 0, sizeof(val));
    memset(&cdiag, 0, sizeof(cdiag));
    err = envelope_parse(env, env_len, &payload, &plen, diag);
    if (err != LV_OK) {
        return err;
    }
    payload_copy = (uint8_t *)malloc(plen > 0u ? plen : 1u);
    if (payload_copy == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (plen > 0u) {
        memcpy(payload_copy, payload, plen);
    }
    err = lvmps_binding_decode((lv_bytes_in){payload_copy, plen}, &rec, &cdiag);
    if (err != LV_OK) {
        free(payload_copy);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    if (rec.kind != kind || !key_equal(&rec.key, key)) {
        free(payload_copy);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    if (clock == NULL) {
        synth.ns = 0u;
        synth.boot_generation = rec.boot_generation;
        clock = &synth;
    }
    val.struct_size = sizeof(val);
    err = lvmps_binding_validate(&rec, clock, &val, &cdiag);
    if (err != LV_OK) {
        free(payload_copy);
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    err = binding_bufs_add(store, payload_copy);
    if (err != LV_OK) {
        free(payload_copy);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (out_rec != NULL) {
        *out_rec = rec;
    }
    if (out_state != NULL) {
        *out_state = (lv_binding_state)val.state;
    }
    return LV_OK;
}

/* ------------------------------------------------------------- put */

static lv_err binding_put_unlocked(lv_store *store, const lv_binding_record *record,
                               uint32_t required_durability,
                               lv_store_write_result *out, lv_diag *diag)
{
    lv_bytes_out probe;
    lv_diag cdiag;
    uint8_t *payload = NULL;
    uint8_t *env = NULL;
    size_t env_len = 0u;
    lv_digest digest;
    lv_git_oid head;
    bool head_present = false;
    lv_err err;
    char dir[256];
    char prefix[260];
    char **paths = NULL;
    size_t count = 0u;
    size_t i;
    uint64_t max_gen = 0u;
    bool have_max = false;
    char *max_path = NULL;
    uint64_t gen;
    lv_store_outcome outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    lv_git_oid commit;
    char rel[320];

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (record == NULL || out == NULL || !kind_valid(record->kind)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (store->read_only) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_READ_ONLY);
    }
    if (required_durability != LV_AT3_REPO_COMMIT ||
        store->effective_durability < LV_AT3_REPO_COMMIT) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY);
    }
    memset(&cdiag, 0, sizeof(cdiag));
    memset(&probe, 0, sizeof(probe));
    err = lvmps_binding_encode(record, &probe, &cdiag);
    if (err == LV_OK) {
        /* encode succeeded only if probe.len fits 0 bytes; treat as corrupt */
        err = LV_E_TYPE_MISMATCH;
    }
    if (err != LV_E_ARENA_FULL) {
        return map_codec_failure(diag, &cdiag, err);
    }
    if (probe.len == 0u || probe.len > BR_MAX_PAYLOAD) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    payload = (uint8_t *)malloc(probe.len);
    if (payload == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    probe.buf = payload;
    probe.cap = probe.len;
    probe.len = 0u;
    memset(&cdiag, 0, sizeof(cdiag));
    err = lvmps_binding_encode(record, &probe, &cdiag);
    if (err != LV_OK) {
        free(payload);
        return map_codec_failure(diag, &cdiag, err);
    }
    env = envelope_build(payload, probe.len, &env_len);
    free(payload);
    if (env == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    gen = record->record_generation;
    if (!binding_dir_path(record->kind, &record->key, dir)) {
        free(env);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    (void)snprintf(prefix, sizeof(prefix), "%s/", dir);
    err = lvmps_store_structure_list(store, NULL, prefix, &paths, &count, diag);
    if (err != LV_OK) {
        free(env);
        return err;
    }
    for (i = 0u; i < count; ++i) {
        uint64_t g = 0u;
        if (parse_gen_file(paths[i], dir, &g)) {
            if (!have_max || g > max_gen) {
                max_gen = g;
                have_max = true;
                free(max_path);
                max_path = strdup(paths[i]);
                if (max_path == NULL) {
                    lvmps_git_internal_free_paths(paths, count);
                    free(env);
                    return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                            LVMPS_STORE_DETAIL_ARGS);
                }
            }
        }
    }
    if (have_max && gen <= max_gen) {
        bool idempotent = false;
        if (gen == max_gen && max_path != NULL) {
            uint8_t *existing = NULL;
            size_t existing_len = 0u;
            err = lvmps_store_structure_read(store, NULL, max_path, &existing,
                                             &existing_len, diag);
            if (err != LV_OK) {
                lvmps_git_internal_free_paths(paths, count);
                free(max_path);
                free(env);
                return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_TYPE_MISMATCH,
                                        LVMPS_STORE_DETAIL_BINDING_CORRUPT);
            }
            if (existing_len == env_len && memcmp(existing, env, env_len) == 0) {
                idempotent = true;
            }
            free(existing);
        }
        lvmps_git_internal_free_paths(paths, count);
        free(max_path);
        if (!idempotent) {
            free(env);
            return lvmps_store_diag(diag, LV_E_CONSTRAINT_CHANGED,
                                    LV_REASON_BINDING_STALE,
                                    LVMPS_STORE_DETAIL_BINDING_GENERATION);
        }
        err = lvmps_store_structure_resolve(store, NULL, &head, &head_present, diag);
        if (err != LV_OK) {
            free(env);
            return err;
        }
        memset(&digest, 0, sizeof(digest));
        digest.algorithm = LVMPS_DIGEST_SHA256;
        lvmps_sha256(env, env_len, digest.bytes);
        if (head_present) {
            lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED,
                                    LV_AT3_REPO_COMMIT, env_len, &digest, &head, gen);
        } else {
            lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED,
                                    LV_AT3_REPO_COMMIT, env_len, &digest, NULL, gen);
        }
        free(env);
        lvmps_diag_clear(diag);
        return LV_OK;
    }
    lvmps_git_internal_free_paths(paths, count);
    free(max_path);
    if (snprintf(rel, sizeof(rel), "%s/%016llx.br", dir, (unsigned long long)gen) >=
        (int)sizeof(rel)) {
        free(env);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    memset(&commit, 0, sizeof(commit));
    err = lvmps_store_structure_commit(store, rel, env, env_len,
                                       "store: key binding", &commit, &outcome,
                                       diag);
    memset(&digest, 0, sizeof(digest));
    digest.algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(env, env_len, digest.bytes);
    free(env);
    if (outcome == LV_STORE_OUTCOME_UNKNOWN) {
        lvmps_store_fill_result(out, LV_STORE_OUTCOME_UNKNOWN,
                                LV_AT3_REPO_COMMIT, env_len, &digest, &commit, gen);
        out->persisted = 0u;
        return err != LV_OK ? err
                            : lvmps_store_diag(diag, LV_E_NOT_READY,
                                               LV_REASON_UNKNOWN_OUTCOME,
                                               LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
    }
    if (err != LV_OK) {
        return err;
    }
    lvmps_store_fill_result(out, LV_STORE_OUTCOME_COMPLETED, LV_AT3_REPO_COMMIT,
                            env_len, &digest, &commit, gen);
    lvmps_diag_clear(diag);
    return LV_OK;
}

/* ------------------------------------------------------------- get */

static lv_err binding_get_unlocked(lv_store *store, uint32_t kind,
                               const lv_binding_key *key,
                               const char *structure_commit,
                               const lv_mono_time *now,
                               lv_binding_state *out_state,
                               lv_binding_record *out, lv_diag *diag)
{
    char dir[256];
    char prefix[260];
    char **paths = NULL;
    size_t count = 0u;
    lv_git_oid commit;
    bool present = false;
    lv_err err;
    size_t i;
    uint64_t max_gen = 0u;
    bool have_max = false;
    char *max_path = NULL;
    uint8_t *env = NULL;
    size_t env_len = 0u;
    lv_binding_record rec;
    lv_binding_state state = LV_BINDING_STATE_CORRUPT;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out_state != NULL) {
        *out_state = LV_BINDING_STATE_CORRUPT;
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (store == NULL || key == NULL || out_state == NULL || out == NULL ||
        !kind_valid(kind)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (!binding_dir_path(kind, key, dir)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_structure_resolve(store, structure_commit, &commit, &present,
                                        diag);
    if (err != LV_OK) {
        return err;
    }
    if (present) {
        (void)snprintf(prefix, sizeof(prefix), "%s/", dir);
        err = lvmps_store_structure_list(store, commit.hex, prefix, &paths, &count,
                                         diag);
        if (err != LV_OK) {
            return err;
        }
        for (i = 0u; i < count; ++i) {
            uint64_t g = 0u;
            if (parse_gen_file(paths[i], dir, &g) && (!have_max || g > max_gen)) {
                max_gen = g;
                have_max = true;
                free(max_path);
                max_path = strdup(paths[i]);
                if (max_path == NULL) {
                    lvmps_git_internal_free_paths(paths, count);
                    return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                            LVMPS_STORE_DETAIL_ARGS);
                }
            }
        }
    }
    lvmps_git_internal_free_paths(paths, count);
    if (!present || !have_max || max_path == NULL) {
        free(max_path);
        *out_state = LV_BINDING_STATE_ABSENT;
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_BINDING_ABSENT);
    }
    err = lvmps_store_structure_read(store, commit.hex, max_path, &env, &env_len,
                                     diag);
    free(max_path);
    if (err != LV_OK) {
        *out_state = LV_BINDING_STATE_CORRUPT;
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    memset(&rec, 0, sizeof(rec));
    err = binding_load_envelope(store, env, env_len, kind, key, now, &rec, &state,
                                diag);
    free(env);
    if (err != LV_OK) {
        *out_state = LV_BINDING_STATE_CORRUPT;
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
    *out = rec;
    *out_state = state;
    switch (state) {
    case LV_BINDING_STATE_ACTIVE:
        lvmps_diag_clear(diag);
        return LV_OK;
    case LV_BINDING_STATE_EXPIRED:
        return lvmps_store_diag(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                                LVMPS_STORE_DETAIL_BINDING_EXPIRED);
    case LV_BINDING_STATE_REVOKED:
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_STORE_DETAIL_BINDING_REVOKED);
    case LV_BINDING_STATE_ABSENT:
    case LV_BINDING_STATE_CORRUPT:
    default:
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_BINDING_CORRUPT);
    }
}

/* ------------------------------------------------------------- list */

static lv_err binding_list_unlocked(lv_store *store, uint32_t kind,
                                 const char *structure_commit,
                                 lv_binding_record *out, uint32_t cap,
                                 uint32_t *out_count, lv_diag *diag)
{
    char kind_prefix[64];
    size_t kind_prefix_len;
    char **paths = NULL;
    size_t count = 0u;
    lv_git_oid commit;
    bool present = false;
    lv_err err;
    size_t i;
    size_t group_count = 0u;
    char **dirs = NULL;
    uint64_t *gens = NULL;
    char **files = NULL;
    lv_binding_record *records = NULL;
    lv_binding_state *states = NULL;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (store == NULL || out_count == NULL || (out == NULL && cap > 0u) ||
        !kind_valid(kind)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_structure_resolve(store, structure_commit, &commit, &present,
                                        diag);
    if (err != LV_OK) {
        return err;
    }
    if (!present) {
        return LV_OK;
    }
    (void)snprintf(kind_prefix, sizeof(kind_prefix), ".lvmps/bindings/%08x-",
                   (unsigned)kind);
    kind_prefix_len = strlen(kind_prefix);
    err = lvmps_store_structure_list(store, commit.hex, ".lvmps/bindings", &paths,
                                     &count, diag);
    if (err != LV_OK) {
        return err;
    }
    /* Group paths by their directory (one group = one logical key). */
    for (i = 0u; i < count; ++i) {
        const char *slash = strrchr(paths[i], '/');
        size_t dlen;
        size_t g;
        bool seen = false;
        if (slash == NULL || strncmp(paths[i], kind_prefix, kind_prefix_len) != 0) {
            continue;
        }
        dlen = (size_t)(slash - paths[i]);
        for (g = 0u; g < group_count; ++g) {
            if (strlen(dirs[g]) == dlen && memcmp(dirs[g], paths[i], dlen) == 0) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            char **grown = (char **)realloc(dirs, (group_count + 1u) * sizeof(char *));
            if (grown == NULL) {
                goto oom;
            }
            dirs = grown;
            dirs[group_count] = (char *)malloc(dlen + 1u);
            if (dirs[group_count] == NULL) {
                goto oom;
            }
            memcpy(dirs[group_count], paths[i], dlen);
            dirs[group_count][dlen] = '\0';
            group_count += 1u;
        }
    }
    gens = (uint64_t *)calloc(group_count > 0u ? group_count : 1u, sizeof(uint64_t));
    files = (char **)calloc(group_count > 0u ? group_count : 1u, sizeof(char *));
    records = (lv_binding_record *)calloc(group_count > 0u ? group_count : 1u,
                                          sizeof(*records));
    states = (lv_binding_state *)calloc(group_count > 0u ? group_count : 1u,
                                        sizeof(*states));
    if (gens == NULL || files == NULL || records == NULL || states == NULL) {
        goto oom;
    }
    for (i = 0u; i < count; ++i) {
        const char *slash = strrchr(paths[i], '/');
        size_t dlen;
        size_t g;
        uint64_t gen = 0u;
        if (slash == NULL || strncmp(paths[i], kind_prefix, kind_prefix_len) != 0) {
            continue;
        }
        dlen = (size_t)(slash - paths[i]);
        for (g = 0u; g < group_count; ++g) {
            if (strlen(dirs[g]) == dlen && memcmp(dirs[g], paths[i], dlen) == 0) {
                break;
            }
        }
        if (g == group_count) {
            continue;
        }
        if (parse_gen_file(paths[i], dirs[g], &gen)) {
            if (files[g] == NULL || gen > gens[g]) {
                gens[g] = gen;
                files[g] = paths[i];
            }
        }
    }
    *out_count = (uint32_t)group_count;
    for (i = 0u; i < group_count; ++i) {
        uint8_t *env = NULL;
        size_t env_len = 0u;
        lv_binding_record rec;
        lv_binding_state state = LV_BINDING_STATE_CORRUPT;
        if (files[i] == NULL) {
            lvmps_git_internal_free_paths(paths, count);
            goto corrupt_cleanup;
        }
        err = lvmps_store_structure_read(store, commit.hex, files[i], &env, &env_len,
                                         diag);
        if (err != LV_OK) {
            lvmps_git_internal_free_paths(paths, count);
            goto corrupt_cleanup;
        }
        memset(&rec, 0, sizeof(rec));
        {
            const uint8_t *payload = NULL;
            size_t plen = 0u;
            lv_diag cdiag;
            uint8_t *copy;
            lv_binding_validation val;
            lv_mono_time synth;
            memset(&cdiag, 0, sizeof(cdiag));
            memset(&val, 0, sizeof(val));
            err = envelope_parse(env, env_len, &payload, &plen, diag);
            if (err != LV_OK) {
                free(env);
                lvmps_git_internal_free_paths(paths, count);
                goto corrupt_cleanup;
            }
            copy = (uint8_t *)malloc(plen > 0u ? plen : 1u);
            if (copy == NULL) {
                free(env);
                lvmps_git_internal_free_paths(paths, count);
                goto oom;
            }
            if (plen > 0u) {
                memcpy(copy, payload, plen);
            }
            err = lvmps_binding_decode((lv_bytes_in){copy, plen}, &rec, &cdiag);
            if (err != LV_OK || rec.kind != kind) {
                free(copy);
                free(env);
                lvmps_git_internal_free_paths(paths, count);
                goto corrupt_cleanup;
            }
            synth.ns = 0u;
            synth.boot_generation = rec.boot_generation;
            val.struct_size = sizeof(val);
            err = lvmps_binding_validate(&rec, &synth, &val, &cdiag);
            if (err != LV_OK) {
                free(copy);
                free(env);
                lvmps_git_internal_free_paths(paths, count);
                goto corrupt_cleanup;
            }
            err = binding_bufs_add(store, copy);
            if (err != LV_OK) {
                free(copy);
                free(env);
                lvmps_git_internal_free_paths(paths, count);
                goto oom;
            }
            state = (lv_binding_state)val.state;
            free(env);
            env = NULL;
        }
        records[i] = rec;
        states[i] = state;
    }
    lvmps_git_internal_free_paths(paths, count);
    for (i = 0u; i < group_count && i < (size_t)cap; ++i) {
        out[i] = records[i];
    }
    free(gens);
    free(files);
    free(records);
    free(states);
    for (i = 0u; i < group_count; ++i) {
        free(dirs[i]);
    }
    free(dirs);
    if (cap < (uint32_t)group_count) {
        return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_STORE_DETAIL_SIZE);
    }
    lvmps_diag_clear(diag);
    return LV_OK;

corrupt_cleanup:
    free(gens);
    free(files);
    free(records);
    free(states);
    for (i = 0u; i < group_count; ++i) {
        free(dirs[i]);
    }
    free(dirs);
    return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_STORE_DETAIL_BINDING_CORRUPT);

oom:
    lvmps_git_internal_free_paths(paths, count);
    free(gens);
    free(files);
    free(records);
    free(states);
    if (dirs != NULL) {
        for (i = 0u; i < group_count; ++i) {
            free(dirs[i]);
        }
        free(dirs);
    }
    return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                            LVMPS_STORE_DETAIL_ARGS);
}

/* --------------------------------------------------- thread-safe entry points */

/* Every binding operation (put/get/list) holds the per-store recursive mutex
 * for its whole duration. No callback is invoked while the lock is held; the
 * lock only serializes store state (git reads/writes, record retention). The
 * returned record strings borrow from append-only store-owned payload buffers
 * that are freed only by lvmps_store_close(), so concurrent readers never
 * invalidate each other's results. */

lv_err lvmps_store_put_binding(lv_store *store, const lv_binding_record *record,
                               uint32_t required_durability,
                               lv_store_write_result *out, lv_diag *diag)
{
    lv_err err;
    if (store == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    err = binding_put_unlocked(store, record, required_durability, out, diag);
    lvmps_store_unlock(store);
    return err;
}

lv_err lvmps_store_get_binding(lv_store *store, uint32_t kind,
                               const lv_binding_key *key,
                               const char *structure_commit,
                               const lv_mono_time *now,
                               lv_binding_state *out_state,
                               lv_binding_record *out, lv_diag *diag)
{
    lv_err err;
    if (store == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    err = binding_get_unlocked(store, kind, key, structure_commit, now, out_state,
                               out, diag);
    lvmps_store_unlock(store);
    return err;
}

lv_err lvmps_store_list_bindings(lv_store *store, uint32_t kind,
                                 const char *structure_commit,
                                 lv_binding_record *out, uint32_t cap,
                                 uint32_t *out_count, lv_diag *diag)
{
    lv_err err;
    if (store == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    err = binding_list_unlocked(store, kind, structure_commit, out, cap,
                                out_count, diag);
    lvmps_store_unlock(store);
    return err;
}
