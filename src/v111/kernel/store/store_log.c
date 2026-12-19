/* lv-MPS v1.11 journal plane: segmented per-writer append log.
 *
 * Segments are per-writer files under journal/w<writer:016x>/seg-<id:016x>.log
 * (see the frame layout in store_internal.h). Records are append-only with a
 * per-writer monotonic sequence starting at 1. A partial trailing frame is a
 * torn tail: scan reports TORN_TAIL and never returns it; append refuses until
 * open(RECOVER) discards the incomplete trailing bytes (whole frame only, never
 * valid records); mid-stream corruption is always log.corrupt, never skipped.
 * The log is a locating index and responsibility record, never proof that an
 * external effect happened or did not happen.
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
#include <unistd.h>

#define JFRAME_HEADER LVMPS_STORE_LOG_HEADER_BYTES
#define JFRAME_MAGIC UINT32_C(0x3152564c) /* bytes 'L','V','R','1' */

static uint32_t j_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t j_rd_u64(const uint8_t *p)
{
    return (uint64_t)j_rd_u32(p) | ((uint64_t)j_rd_u32(p + 4) << 32);
}

static void j_wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void j_wr_u64(uint8_t *p, uint64_t v)
{
    j_wr_u32(p, (uint32_t)(v & 0xffffffffu));
    j_wr_u32(p + 4, (uint32_t)(v >> 32));
}

static uint64_t j_checksum(const uint8_t *frame, size_t payload_len)
{
    uint64_t h = 14695981039346656037ull;
    size_t i;

    for (i = 0u; i < 104u; ++i) {
        h ^= frame[i];
        h *= 1099511628211ull;
    }
    for (i = 0u; i < payload_len; ++i) {
        h ^= frame[JFRAME_HEADER + i];
        h *= 1099511628211ull;
    }
    return h;
}

/* ----------------------------------------------------- writer/segment list */

typedef struct jseg {
    uint64_t id;
    char *path;
} jseg;

static int jseg_cmp(const void *a, const void *b)
{
    const jseg *x = (const jseg *)a;
    const jseg *y = (const jseg *)b;
    if (x->id < y->id) {
        return -1;
    }
    if (x->id > y->id) {
        return 1;
    }
    return 0;
}

static void jsegs_free(jseg *segs, size_t count)
{
    size_t i;
    if (segs == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        free(segs[i].path);
    }
    free(segs);
}

static char *j_writer_dir(const lv_store *store, uint64_t writer_id)
{
    char rel[96];
    (void)snprintf(rel, sizeof(rel), LVMPS_STORE_REL_JOURNAL "/w%016llx",
                   (unsigned long long)writer_id);
    return lvmps_store_join(store, rel);
}

static bool j_parse_hex16(const char *s, size_t slen, uint64_t *out)
{
    uint8_t raw[8];
    size_t i;
    if (slen != 16u || !lvmps_hex_decode(s, 16u, raw, 8u)) {
        return false;
    }
    /* Names are printed most-significant byte first (%016llx). */
    *out = 0u;
    for (i = 0u; i < 8u; ++i) {
        *out = (*out << 8) | (uint64_t)raw[i];
    }
    return true;
}

static lv_err j_list_segments(const lv_store *store, uint64_t writer_id,
                              jseg **out, size_t *out_count)
{
    char *dir = j_writer_dir(store, writer_id);
    DIR *d;
    struct dirent *ent;
    jseg *segs = NULL;
    size_t count = 0u;
    size_t cap = 0u;

    *out = NULL;
    *out_count = 0u;
    if (dir == NULL) {
        return LV_E_INTERNAL;
    }
    d = opendir(dir);
    if (d == NULL) {
        int e = errno;
        free(dir);
        return e == ENOENT ? LV_OK : LV_E_NOT_READY;
    }
    while ((ent = readdir(d)) != NULL) {
        uint64_t id = 0u;
        const char *name = ent->d_name;
        size_t len = strlen(name);
        if (len != 4u + 16u + 4u || strncmp(name, "seg-", 4u) != 0 ||
            strcmp(name + 20u, ".log") != 0 || !j_parse_hex16(name + 4u, 16u, &id)) {
            continue;
        }
        if (count == cap) {
            size_t ncap = cap != 0u ? cap * 2u : 8u;
            jseg *grown = (jseg *)realloc(segs, ncap * sizeof(*segs));
            if (grown == NULL) {
                closedir(d);
                free(dir);
                jsegs_free(segs, count);
                return LV_E_INTERNAL;
            }
            segs = grown;
            cap = ncap;
        }
        segs[count].id = id;
        {
            char p[512];
            int n = snprintf(p, sizeof(p), "%s/%s", dir, name);
            if (n <= 0 || (size_t)n >= sizeof(p)) {
                closedir(d);
                free(dir);
                jsegs_free(segs, count);
                return LV_E_INTERNAL;
            }
            segs[count].path = strdup(p);
        }
        if (segs[count].path == NULL) {
            closedir(d);
            free(dir);
            jsegs_free(segs, count);
            return LV_E_INTERNAL;
        }
        count += 1u;
    }
    closedir(d);
    free(dir);
    if (count > 1u) {
        qsort(segs, count, sizeof(*segs), jseg_cmp);
    }
    *out = segs;
    *out_count = count;
    return LV_OK;
}

static lv_err j_list_writers(const lv_store *store, uint64_t **out,
                             size_t *out_count)
{
    char *dir = lvmps_store_join(store, LVMPS_STORE_REL_JOURNAL);
    DIR *d;
    struct dirent *ent;
    uint64_t *ids = NULL;
    size_t count = 0u;
    size_t cap = 0u;
    size_t i;

    *out = NULL;
    *out_count = 0u;
    if (dir == NULL) {
        return LV_E_INTERNAL;
    }
    d = opendir(dir);
    if (d == NULL) {
        int e = errno;
        free(dir);
        return e == ENOENT ? LV_OK : LV_E_NOT_READY;
    }
    while ((ent = readdir(d)) != NULL) {
        uint64_t id = 0u;
        const char *name = ent->d_name;
        if (strlen(name) != 1u + 16u || name[0] != 'w' ||
            !j_parse_hex16(name + 1u, 16u, &id)) {
            continue;
        }
        if (count == cap) {
            size_t ncap = cap != 0u ? cap * 2u : 8u;
            uint64_t *grown = (uint64_t *)realloc(ids, ncap * sizeof(*ids));
            if (grown == NULL) {
                closedir(d);
                free(dir);
                free(ids);
                return LV_E_INTERNAL;
            }
            ids = grown;
            cap = ncap;
        }
        ids[count++] = id;
    }
    closedir(d);
    free(dir);
    for (i = 1u; i < count; ++i) {
        uint64_t key = ids[i];
        size_t m = i;
        while (m > 0u && ids[m - 1u] > key) {
            ids[m] = ids[m - 1u];
            m -= 1u;
        }
        ids[m] = key;
    }
    *out = ids;
    *out_count = count;
    return LV_OK;
}

/* --------------------------------------------------------- frame parsing */

typedef struct jframe {
    uint64_t writer_id;
    uint64_t sequence;
    uint32_t kind;
    lv_op_id op;
    lv_cell_id subject;
    lv_wall_time occurred_at;
    uint64_t checksum;
    size_t payload_len;
    size_t frame_len;
} jframe;

#define J_OK 0
#define J_TORN 1
#define J_CORRUPT 2

/* Parse one frame at data[off..len). Returns J_OK with *out_frame and
 * *out_next; J_TORN when the remaining bytes are an incomplete trailing frame
 * (only acceptable in the last segment); J_CORRUPT otherwise. *out_corrupt_off
 * is the absolute segment offset for corruption/torn reporting. */
static int j_parse_frame(const uint8_t *data, size_t len, size_t off,
                         uint64_t expected_writer, uint64_t expected_seq,
                         jframe *out_frame, size_t *out_next,
                         size_t *out_corrupt_off)
{
    uint32_t magic;
    uint32_t header_len;
    uint32_t frame_len;
    uint32_t kind;
    uint64_t payload_len;
    uint64_t writer_id;
    uint64_t sequence;
    uint64_t checksum;

    if (off >= len) {
        return J_CORRUPT;
    }
    if (len - off < JFRAME_HEADER) {
        *out_corrupt_off = off;
        return J_TORN;
    }
    magic = j_rd_u32(data + off);
    if (magic != JFRAME_MAGIC) {
        *out_corrupt_off = off;
        return J_CORRUPT;
    }
    header_len = j_rd_u32(data + off + 4u);
    frame_len = j_rd_u32(data + off + 8u);
    kind = j_rd_u32(data + off + 12u);
    payload_len = j_rd_u64(data + off + 16u);
    writer_id = j_rd_u64(data + off + 24u);
    sequence = j_rd_u64(data + off + 32u);
    checksum = j_rd_u64(data + off + 104u);
    if (header_len != JFRAME_HEADER || frame_len < JFRAME_HEADER ||
        payload_len > LVMPS_STORE_LOG_RECORD_MAX ||
        (uint64_t)frame_len != (uint64_t)JFRAME_HEADER + payload_len) {
        *out_corrupt_off = off;
        return J_CORRUPT;
    }
    if ((size_t)frame_len > len - off) {
        *out_corrupt_off = off;
        return J_TORN;
    }
    if (writer_id != expected_writer || sequence != expected_seq ||
        kind < (uint32_t)LV_LOG_KIND_INTENT || kind > (uint32_t)LV_LOG_KIND_CUSTOM) {
        *out_corrupt_off = off;
        return J_CORRUPT;
    }
    {
        size_t i;
        for (i = 112u; i < JFRAME_HEADER; ++i) {
            if (data[off + i] != 0u) {
                *out_corrupt_off = off;
                return J_CORRUPT;
            }
        }
        if (j_rd_u32(data + off + 52u) != 0u) {
            *out_corrupt_off = off;
            return J_CORRUPT;
        }
    }
    if (j_checksum(data + off, (size_t)payload_len) != checksum) {
        *out_corrupt_off = off;
        return J_CORRUPT;
    }
    out_frame->writer_id = writer_id;
    out_frame->sequence = sequence;
    out_frame->kind = kind;
    out_frame->op.issuance_domain = j_rd_u64(data + off + 56u);
    out_frame->op.boot_generation = j_rd_u64(data + off + 64u);
    out_frame->op.sequence = j_rd_u64(data + off + 72u);
    out_frame->subject.realm = j_rd_u64(data + off + 80u);
    out_frame->subject.instance = j_rd_u64(data + off + 88u);
    out_frame->subject.generation = j_rd_u64(data + off + 96u);
    out_frame->occurred_at.seconds = (int64_t)j_rd_u64(data + off + 40u);
    out_frame->occurred_at.nanos = j_rd_u32(data + off + 48u);
    out_frame->occurred_at.reserved = 0u;
    out_frame->checksum = checksum;
    out_frame->payload_len = (size_t)payload_len;
    out_frame->frame_len = (size_t)frame_len;
    *out_next = off + (size_t)frame_len;
    return J_OK;
}

/* Scan one writer stream. When stop_on_capacity is true and the next record
 * does not fit in the caller buffers, *out_stop is set and the scan ends
 * successfully with the position of that record. */
typedef struct jscan_ctx {
    const lv_store_log_scan *spec;
    lv_store_log_scan_result *res;
    bool has_records;
    bool has_payload;
    bool stop;
} jscan_ctx;

static lv_err j_scan_writer(const lv_store *store, uint64_t writer_id,
                            uint64_t from_sequence, jscan_ctx *ctx,
                            bool *out_has_torn, uint64_t *out_torn_bytes,
                            uint64_t *out_torn_seg, uint64_t *inout_next_seq,
                            lv_diag *diag)
{
    jseg *segs = NULL;
    size_t scount = 0u;
    size_t si;
    lv_err err;
    uint64_t expected_seq = *inout_next_seq;

    err = j_list_segments(store, writer_id, &segs, &scount);
    if (err != LV_OK) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    for (si = 0u; si < scount; ++si) {
        uint8_t *data = NULL;
        size_t len = 0u;
        size_t off = 0u;
        bool last_segment = (si + 1u == scount);

        err = lvmps_store_read_file(segs[si].path, &data, &len,
                                    (size_t)LVMPS_STORE_MAX_SEGMENT_BYTES +
                                        2u * (size_t)LVMPS_STORE_LOG_RECORD_MAX);
        if (err != LV_OK) {
            jsegs_free(segs, scount);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        while (off < len) {
            jframe f;
            size_t next = 0u;
            size_t corrupt_off = off;
            int prc = j_parse_frame(data, len, off, writer_id, expected_seq, &f,
                                    &next, &corrupt_off);
            if (prc == J_TORN) {
                if (last_segment) {
                    *out_has_torn = true;
                    *out_torn_bytes = (uint64_t)(len - off);
                    *out_torn_seg = segs[si].id;
                    break;
                }
                free(data);
                jsegs_free(segs, scount);
                ctx->res->corrupt_offset = (uint64_t)corrupt_off;
                return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_TYPE_MISMATCH,
                                        LVMPS_STORE_DETAIL_LOG_CORRUPT);
            }
            if (prc == J_CORRUPT) {
                free(data);
                jsegs_free(segs, scount);
                ctx->res->corrupt_offset = (uint64_t)corrupt_off;
                return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_TYPE_MISMATCH,
                                        LVMPS_STORE_DETAIL_LOG_CORRUPT);
            }
            if (ctx->stop) {
                break;
            }
            if (f.sequence >= from_sequence) {
                size_t need_payload = f.payload_len;
                bool fits = true;
                if (ctx->has_records &&
                    ctx->res->records_read >= ctx->spec->record_cap) {
                    fits = false;
                }
                if (ctx->has_payload &&
                    ctx->res->payload_bytes + need_payload > ctx->spec->payload_cap) {
                    fits = false;
                }
                if (!fits) {
                    ctx->res->flags |= LV_STORE_LOG_SCAN_FLAG_HAS_MORE;
                    ctx->res->next_writer_id = writer_id;
                    ctx->res->next_sequence = f.sequence;
                    ctx->stop = true;
                    break;
                }
                {
                    lv_log_record *rec =
                        &ctx->spec->out_records[ctx->res->records_read];
                    size_t prev_payload = (size_t)ctx->res->payload_bytes;
                    memset(rec, 0, sizeof(*rec));
                    rec->struct_size = sizeof(*rec);
                    rec->kind = f.kind;
                    rec->flags = 0u;
                    rec->writer_id = f.writer_id;
                    rec->sequence = f.sequence;
                    rec->op = f.op;
                    rec->subject = f.subject;
                    rec->occurred_at = f.occurred_at;
                    rec->checksum = f.checksum;
                    rec->payload.len = f.payload_len;
                    if (f.payload_len > 0u) {
                        memcpy(ctx->spec->payload_buf + prev_payload,
                               data + next - f.frame_len + JFRAME_HEADER,
                               f.payload_len);
                        rec->payload.ptr = ctx->spec->payload_buf + prev_payload;
                    } else {
                        rec->payload.ptr = NULL;
                    }
                    ctx->res->payload_bytes += f.payload_len;
                    ctx->res->records_read += 1u;
                }
            }
            expected_seq = f.sequence + 1u;
            off = next;
        }
        free(data);
        if (ctx->stop) {
            break;
        }
    }
    jsegs_free(segs, scount);
    *inout_next_seq = expected_seq;
    return LV_OK;
}

/* ------------------------------------------------------------- append */

lv_err lvmps_store_append_log(lv_store *store, const lv_store_log_append *spec,
                              lv_store_log_append_result *out, lv_diag *diag)
{
    lv_err err;
    uint64_t writer_id;
    uint32_t achieved;
    uint32_t sync_level;
    uint8_t *frame = NULL;
    size_t frame_len;
    uint64_t next_seq = 1u;
    uint64_t seg_id = 1u;
    uint64_t seg_offset = 0u;
    uint64_t last_seg_id = 0u;
    size_t last_seg_size = 0u;
    jseg *segs = NULL;
    size_t scount = 0u;
    size_t si;
    char *wdir = NULL;
    char *seg_path = NULL;
    int fd = -1;
    int wrc;
    size_t written = 0u;
    uint64_t checksum;
    lv_store_outcome outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u || spec->writer_id == 0u ||
        spec->kind < (uint32_t)LV_LOG_KIND_INTENT ||
        spec->kind > (uint32_t)LV_LOG_KIND_CUSTOM ||
        (spec->payload.ptr == NULL && spec->payload.len != 0u) ||
        spec->payload.len > LVMPS_STORE_LOG_RECORD_MAX || out == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (spec->required_durability > LV_AT2_MULTI_FILE) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY);
    }
    if (store->read_only) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_READ_ONLY);
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    if (spec->required_durability > store->effective_durability) {
        err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                               LVMPS_STORE_DETAIL_DURABILITY);
        goto cleanup;
    }
    if (store->effective_durability == LV_AT0_CONTEXT) {
        achieved = LV_AT0_CONTEXT;
    } else if (spec->required_durability >= LV_AT2_MULTI_FILE) {
        achieved = LV_AT2_MULTI_FILE;
    } else {
        achieved = LV_AT1_ATOMIC_REPLACE;
    }
    sync_level = achieved;
    writer_id = spec->writer_id;

    /* Determine next sequence and last segment by walking the writer stream. */
    err = j_list_segments(store, writer_id, &segs, &scount);
    if (err != LV_OK) {
        err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               LVMPS_STORE_DETAIL_IO);
        goto cleanup;
    }
    {
    uint64_t exp = 1u;
    for (si = 0u; si < scount; ++si) {
        uint8_t *data = NULL;
        size_t len = 0u;
        size_t off = 0u;
        bool last = (si + 1u == scount);
        err = lvmps_store_read_file(segs[si].path, &data, &len,
                                    (size_t)LVMPS_STORE_MAX_SEGMENT_BYTES +
                                        2u * (size_t)LVMPS_STORE_LOG_RECORD_MAX);
        if (err != LV_OK) {
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_STORE_DETAIL_IO);
            goto cleanup;
        }
        while (off < len) {
            jframe f;
            size_t next = 0u;
            size_t corrupt_off = off;
            int prc = j_parse_frame(data, len, off, writer_id, exp, &f, &next,
                                    &corrupt_off);
            if (prc == J_TORN) {
                free(data);
                /* A torn tail must be recovered (open RECOVER) before new
                 * records may be appended; never append after partial bytes. */
                err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_LOG_CORRUPT);
                goto cleanup;
            }
            if (prc == J_CORRUPT) {
                free(data);
                err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_LOG_CORRUPT);
                goto cleanup;
            }
            exp = f.sequence + 1u;
            off = next;
        }
        (void)last;
        next_seq = exp;
        last_seg_id = segs[si].id;
        last_seg_size = len;
        free(data);
    }
    }
    if (scount == 0u) {
        next_seq = 1u;
        last_seg_id = 0u;
        last_seg_size = 0u;
    }
    frame_len = JFRAME_HEADER + spec->payload.len;
    {
        uint32_t kind = spec->kind;
        frame = (uint8_t *)calloc(1u, frame_len);
        if (frame == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        j_wr_u32(frame + 0, JFRAME_MAGIC);
        j_wr_u32(frame + 4, JFRAME_HEADER);
        j_wr_u32(frame + 8, (uint32_t)frame_len);
        j_wr_u32(frame + 12, kind);
        j_wr_u64(frame + 16, (uint64_t)spec->payload.len);
        j_wr_u64(frame + 24, writer_id);
        j_wr_u64(frame + 32, next_seq);
        {
            lv_wall_time now;
            struct timespec ts;
            if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
                now.seconds = (int64_t)ts.tv_sec;
                now.nanos = (uint32_t)ts.tv_nsec;
            } else {
                now.seconds = 0;
                now.nanos = 0u;
            }
            now.reserved = 0u;
            j_wr_u64(frame + 40, (uint64_t)now.seconds);
            j_wr_u32(frame + 48, now.nanos);
        }
        j_wr_u64(frame + 56, spec->op.issuance_domain);
        j_wr_u64(frame + 64, spec->op.boot_generation);
        j_wr_u64(frame + 72, spec->op.sequence);
        j_wr_u64(frame + 80, spec->subject.realm);
        j_wr_u64(frame + 88, spec->subject.instance);
        j_wr_u64(frame + 96, spec->subject.generation);
        if (spec->payload.len > 0u) {
            memcpy(frame + JFRAME_HEADER, spec->payload.ptr, spec->payload.len);
        }
        checksum = j_checksum(frame, spec->payload.len);
        j_wr_u64(frame + 104, checksum);
    }
    /* Roll to a new segment when the current one would exceed the local roll
     * bound (a single oversized record gets its own segment). */
    if (last_seg_id == 0u || (last_seg_size > 0u &&
                              last_seg_size + frame_len > LVMPS_STORE_LOCAL_SEGMENT_ROLL_BYTES)) {
        seg_id = last_seg_id + 1u;
        seg_offset = 0u;
    } else {
        seg_id = last_seg_id;
        seg_offset = (uint64_t)last_seg_size;
    }
    wdir = j_writer_dir(store, writer_id);
    if (wdir == NULL || lvmps_store_mkdir_p(wdir) != LV_OK) {
        err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               LVMPS_STORE_DETAIL_IO);
        goto cleanup;
    }
    {
        size_t plen = strlen(wdir) + 64u;
        seg_path = (char *)malloc(plen);
        if (seg_path == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        (void)snprintf(seg_path, plen, "%s/seg-%016llx.log", wdir,
                       (unsigned long long)seg_id);
    }
    fd = open(seg_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) {
        err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               LVMPS_STORE_DETAIL_IO);
        goto cleanup;
    }
    wrc = lvmps_store_write_all(store, fd, frame, frame_len, &written);
    if (wrc != 0) {
        close(fd);
        fd = -1;
        if (written == 0u) {
            outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
            if (wrc == ENOSPC) {
                err = lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                       LVMPS_STORE_DETAIL_NO_SPACE);
            } else {
                err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                       LVMPS_STORE_DETAIL_IO);
            }
        } else {
            /* Partial frame bytes are now a torn tail; the record never became
             * complete. Report UNKNOWN and require recovery. */
            outcome = LV_STORE_OUTCOME_UNKNOWN;
            if (wrc == ENOSPC) {
                err = lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                       LVMPS_STORE_DETAIL_NO_SPACE);
            } else {
                err = lvmps_store_diag(diag, LV_E_NOT_READY,
                                       LV_REASON_UNKNOWN_OUTCOME,
                                       LVMPS_STORE_DETAIL_IO);
            }
        }
        goto fill_fail;
    }
    if (sync_level >= LV_AT1_ATOMIC_REPLACE) {
        if (lvmps_store_fsync_file_fd(store, fd) != 0) {
            close(fd);
            fd = -1;
            outcome = LV_STORE_OUTCOME_PUBLISHED_UNSYNCED;
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
            goto fill_fail;
        }
    }
    if (close(fd) != 0) {
        fd = -1;
        outcome = LV_STORE_OUTCOME_PUBLISHED_UNSYNCED;
        err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                               LVMPS_STORE_DETAIL_IO);
        goto fill_fail;
    }
    fd = -1;
    if (sync_level >= LV_AT1_ATOMIC_REPLACE) {
        if (lvmps_store_fsync_dir_path(store, wdir) != 0) {
            outcome = LV_STORE_OUTCOME_PUBLISHED_UNSYNCED;
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                   LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
            goto fill_fail;
        }
        {
            char *jdir = lvmps_store_join(store, LVMPS_STORE_REL_JOURNAL);
            int jrc = jdir != NULL ? lvmps_store_fsync_dir_path(store, jdir) : EIO;
            free(jdir);
            if (jrc != 0) {
                outcome = LV_STORE_OUTCOME_PUBLISHED_UNSYNCED;
                err = lvmps_store_diag(diag, LV_E_NOT_READY,
                                       LV_REASON_UNKNOWN_OUTCOME,
                                       LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
                goto fill_fail;
            }
        }
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->outcome = LV_STORE_OUTCOME_COMPLETED;
    out->achieved_durability = achieved;
    out->persisted = achieved >= LV_AT1_ATOMIC_REPLACE ? 1u : 0u;
    out->writer_id = writer_id;
    out->sequence = next_seq;
    out->checksum = checksum;
    out->segment_id = seg_id;
    out->segment_offset = seg_offset;
    err = LV_OK;
    goto cleanup;

fill_fail:
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->outcome = outcome;
    out->achieved_durability = LV_AT0_CONTEXT;
    out->persisted = 0u;
    if (outcome != LV_STORE_OUTCOME_NOT_PUBLISHED) {
        out->writer_id = writer_id;
        out->sequence = next_seq;
        out->checksum = checksum;
        out->segment_id = seg_id;
        out->segment_offset = seg_offset;
    }

cleanup:
    if (fd >= 0) {
        close(fd);
    }
    free(frame);
    free(seg_path);
    free(wdir);
    jsegs_free(segs, scount);
    lvmps_store_unlock(store);
    return err;
}

/* --------------------------------------------------------------- scan */

lv_err lvmps_store_scan_log(lv_store *store, const lv_store_log_scan *spec,
                            lv_store_log_scan_result *out, lv_diag *diag)
{
    uint64_t *writers = NULL;
    size_t wcount = 0u;
    size_t wi;
    lv_err err;
    jscan_ctx ctx;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u || out == NULL ||
        (spec->out_records == NULL && spec->record_cap != 0u) ||
        (spec->out_records != NULL && spec->record_cap == 0u) ||
        (spec->payload_buf == NULL && spec->payload_cap != 0u)) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.spec = spec;
    ctx.res = out;
    ctx.has_records = spec->out_records != NULL;
    ctx.has_payload = spec->payload_buf != NULL;
    out->struct_size = sizeof(*out);
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    if (spec->writer_id != 0u) {
        writers = (uint64_t *)calloc(1u, sizeof(uint64_t));
        if (writers == NULL) {
            lvmps_store_unlock(store);
            return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                    LVMPS_STORE_DETAIL_ARGS);
        }
        writers[0] = spec->writer_id;
        wcount = 1u;
    } else {
        err = j_list_writers(store, &writers, &wcount);
        if (err != LV_OK) {
            lvmps_store_unlock(store);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
    }
    for (wi = 0u; wi < wcount && !ctx.stop; ++wi) {
        bool torn = false;
        uint64_t torn_bytes = 0u;
        uint64_t torn_seg = 0u;
        uint64_t next_seq = 1u;
        err = j_scan_writer(store, writers[wi], spec->from_sequence, &ctx,
                            &torn, &torn_bytes, &torn_seg, &next_seq, diag);
        if (torn) {
            out->flags |= LV_STORE_LOG_SCAN_FLAG_TORN_TAIL;
            if (out->torn_tail_bytes == 0u) {
                out->torn_tail_bytes = torn_bytes;
                out->torn_tail_segment = torn_seg;
            }
        }
        if (err != LV_OK) {
            free(writers);
            lvmps_store_unlock(store);
            return err;
        }
    }
    free(writers);
    lvmps_store_unlock(store);
    if (out->flags & LV_STORE_LOG_SCAN_FLAG_HAS_MORE) {
        return LV_OK;
    }
    return LV_OK;
}

/* ------------------------------------------------------------- recover */

lv_err lvmps_store_journal_recover(lv_store *store, lv_diag *diag)
{
    uint64_t *writers = NULL;
    size_t wcount = 0u;
    size_t wi;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (store == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = j_list_writers(store, &writers, &wcount);
    if (err != LV_OK) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    for (wi = 0u; wi < wcount; ++wi) {
        jseg *segs = NULL;
        size_t scount = 0u;
        size_t si;
        uint64_t exp = 1u;
        err = j_list_segments(store, writers[wi], &segs, &scount);
        if (err != LV_OK) {
            free(writers);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        for (si = 0u; si < scount; ++si) {
            uint8_t *data = NULL;
            size_t len = 0u;
            size_t off = 0u;
            bool last = (si + 1u == scount);
            size_t valid_end = 0u;
            err = lvmps_store_read_file(segs[si].path, &data, &len,
                                        (size_t)LVMPS_STORE_MAX_SEGMENT_BYTES +
                                            2u * (size_t)LVMPS_STORE_LOG_RECORD_MAX);
            if (err != LV_OK) {
                jsegs_free(segs, scount);
                free(writers);
                return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                        LVMPS_STORE_DETAIL_IO);
            }
            while (off < len) {
                jframe f;
                size_t next = 0u;
                size_t corrupt_off = off;
                int prc = j_parse_frame(data, len, off, writers[wi], exp, &f, &next,
                                        &corrupt_off);
                if (prc == J_TORN) {
                    if (!last) {
                        free(data);
                        jsegs_free(segs, scount);
                        free(writers);
                        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                                LV_REASON_TYPE_MISMATCH,
                                                LVMPS_STORE_DETAIL_LOG_CORRUPT);
                    }
                    break;
                }
                if (prc == J_CORRUPT) {
                    free(data);
                    jsegs_free(segs, scount);
                    free(writers);
                    return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                            LV_REASON_TYPE_MISMATCH,
                                            LVMPS_STORE_DETAIL_LOG_CORRUPT);
                }
                exp = f.sequence + 1u;
                off = next;
            }
            valid_end = off;
            free(data);
            if (valid_end < len) {
                /* Discard the incomplete trailing bytes as a whole. */
                if (truncate(segs[si].path, (off_t)valid_end) != 0) {
                    jsegs_free(segs, scount);
                    free(writers);
                    return lvmps_store_diag(diag, LV_E_NOT_READY,
                                            LV_REASON_NOT_READY,
                                            LVMPS_STORE_DETAIL_IO);
                }
            }
        }
        jsegs_free(segs, scount);
    }
    free(writers);
    lvmps_diag_clear(diag);
    return LV_OK;
}

lv_err lvmps_store_journal_segment_ids(lv_store *store, uint64_t writer_id,
                                       uint64_t first_seq, uint64_t through_seq,
                                       uint64_t *out_ids, uint32_t cap,
                                       uint32_t *out_count, lv_diag *diag)
{
    jseg *segs = NULL;
    size_t scount = 0u;
    size_t si;
    uint32_t count = 0u;
    lv_err err;
    uint64_t expected_seq = 1u;

    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (store == NULL || out_count == NULL || writer_id == 0u ||
        first_seq == 0u || through_seq < first_seq) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_lock(store, diag);
    if (err != LV_OK) {
        return err;
    }
    err = j_list_segments(store, writer_id, &segs, &scount);
    if (err != LV_OK) {
        lvmps_store_unlock(store);
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    for (si = 0u; si < scount; ++si) {
        uint8_t *data = NULL;
        size_t len = 0u;
        size_t off = 0u;
        bool in_range = false;
        err = lvmps_store_read_file(segs[si].path, &data, &len,
                                    (size_t)LVMPS_STORE_MAX_SEGMENT_BYTES +
                                        2u * (size_t)LVMPS_STORE_LOG_RECORD_MAX);
        if (err != LV_OK) {
            jsegs_free(segs, scount);
            lvmps_store_unlock(store);
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_STORE_DETAIL_IO);
        }
        while (off < len) {
            jframe f;
            size_t next = 0u;
            size_t corrupt_off = off;
            int prc = j_parse_frame(data, len, off, writer_id, expected_seq, &f,
                                    &next, &corrupt_off);
            if (prc != J_OK) {
                free(data);
                jsegs_free(segs, scount);
                lvmps_store_unlock(store);
                return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_TYPE_MISMATCH,
                                        LVMPS_STORE_DETAIL_LOG_CORRUPT);
            }
            if (f.sequence >= first_seq && f.sequence <= through_seq) {
                in_range = true;
            }
            expected_seq = f.sequence + 1u;
            off = next;
        }
        free(data);
        if (in_range) {
            if (count < cap && out_ids != NULL) {
                out_ids[count] = segs[si].id;
            }
            count += 1u;
        }
    }
    jsegs_free(segs, scount);
    lvmps_store_unlock(store);
    *out_count = count;
    if (count > cap || (count > 0u && out_ids == NULL)) {
        return lvmps_store_diag(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                LVMPS_STORE_DETAIL_SIZE);
    }
    lvmps_diag_clear(diag);
    return LV_OK;
}
