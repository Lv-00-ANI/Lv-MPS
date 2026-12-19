/* lv-MPS v1.11 sealed archive units.
 *
 * An archive request seals settled journal ranges and/or settled objects into
 * an immutable unit archive/<archive_name>/ (payload files + manifest.bin).
 * The manifest is written last as the commit point; sources are never deleted
 * or modified (SOURCES_RETAINED). Active/unsettled/pending items and partly
 * covered active segments are refused; coverage is verified before sealing.
 * Manifest layout (little-endian):
 *   0   8   magic "LVMPS-AM"
 *   8   4   format = 1
 *   12  4   reserved (0)
 *   16  4   item_count
 *   20  4   flags (bit0 SOURCES_RETAINED, always set)
 *   24  8   payload_len
 *   32  8   payload_hash = FNV-1a 64(payload)
 *   40  16  reserved (0)
 *   56  8   manifest_hash = FNV-1a 64(header[0..55] || payload)
 *   64  ... payload: item_count records in request order:
 *             u32 area, u32 reserved(0), u64 evidence_ref,
 *             str namespace (u32 len + bytes), str name,
 *             u64 writer_id, u64 first_sequence, u64 through_sequence,
 *             u64 record_count, u64 bytes, digest payload_sha256 (40 bytes),
 *             str unit_path
 * archive_digest = SHA-256(full canonical manifest bytes).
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

#define AM_HEADER LVMPS_STORE_ARCHIVE_HEADER_BYTES
#define AM_ITEM_MAX LVMPS_STORE_ARCHIVE_ITEMS_MAX
#define JFRAME_HEADER LVMPS_STORE_LOG_HEADER_BYTES

typedef struct arch_wm {
    uint64_t writer;
    uint64_t through;
} arch_wm;

typedef struct arch_plan {
    const lv_store_archive_item *item;
    char *unit_path;
    uint8_t *data;
    size_t len;
    lv_digest digest;
    uint64_t writer_id;
    uint64_t first_seq;
    uint64_t through_seq;
    uint64_t record_count;
    uint64_t segments;
} arch_plan;

static uint32_t am_rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t am_rd_u64(const uint8_t *p)
{
    return (uint64_t)am_rd_u32(p) | ((uint64_t)am_rd_u32(p + 4) << 32);
}

static void am_wr_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void am_wr_u64(uint8_t *p, uint64_t v)
{
    am_wr_u32(p, (uint32_t)(v & 0xffffffffu));
    am_wr_u32(p + 4, (uint32_t)(v >> 32));
}

static uint64_t am_fnv(const void *data, size_t len)
{
    return lvmps_fnv1a64(data, len);
}

/* --------------------------------------------------------- watermarks */

static lv_err wm_add(arch_wm **wms, size_t *count, uint64_t writer,
                     uint64_t through)
{
    size_t i;
    for (i = 0u; i < *count; ++i) {
        if ((*wms)[i].writer == writer) {
            if (through > (*wms)[i].through) {
                (*wms)[i].through = through;
            }
            return LV_OK;
        }
    }
    {
        arch_wm *grown = (arch_wm *)realloc(*wms, (*count + 1u) * sizeof(**wms));
        if (grown == NULL) {
            return LV_E_INTERNAL;
        }
        *wms = grown;
        (*wms)[*count].writer = writer;
        (*wms)[*count].through = through;
        *count += 1u;
    }
    return LV_OK;
}

static uint64_t wm_get(const arch_wm *wms, size_t count, uint64_t writer)
{
    size_t i;
    for (i = 0u; i < count; ++i) {
        if (wms[i].writer == writer) {
            return wms[i].through;
        }
    }
    return 0u;
}

/* Parse a canonical archive manifest and fold its journal coverage into the
 * watermark table. Any malformed field/trailing byte/hash mismatch fails. */
static lv_err manifest_parse(const uint8_t *bytes, size_t len, arch_wm **wms,
                             size_t *wm_count, uint32_t *out_item_count,
                             lv_diag *diag)
{
    uint32_t format;
    uint32_t flags;
    uint32_t item_count;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t manifest_hash;
    const uint8_t *payload;
    size_t off = 0u;
    uint32_t i;

    if (bytes == NULL || len < AM_HEADER ||
        memcmp(bytes, LVMPS_STORE_ARCHIVE_MAGIC, 8u) != 0) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CORRUPT);
    }
    format = am_rd_u32(bytes + 8);
    flags = am_rd_u32(bytes + 20);
    item_count = am_rd_u32(bytes + 16);
    payload_len = am_rd_u64(bytes + 24);
    payload_hash = am_rd_u64(bytes + 32);
    manifest_hash = am_rd_u64(bytes + 56);
    if (format != LVMPS_STORE_ARCHIVE_FORMAT_V1 || (flags & ~1u) != 0u ||
        (flags & 1u) == 0u || item_count == 0u || item_count > AM_ITEM_MAX ||
        payload_len > 64u * 1024u * 1024u ||
        len != AM_HEADER + (size_t)payload_len) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CORRUPT);
    }
    payload = bytes + AM_HEADER;
    if (am_fnv(payload, (size_t)payload_len) != payload_hash) {
        return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                LVMPS_STORE_DETAIL_CORRUPT);
    }
    {
        uint64_t h = 14695981039346656037ull;
        size_t k;
        for (k = 0u; k < 56u; ++k) {
            h ^= bytes[k];
            h *= 1099511628211ull;
        }
        for (k = 0u; k < (size_t)payload_len; ++k) {
            h ^= payload[k];
            h *= 1099511628211ull;
        }
        if (h != manifest_hash) {
            return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                    LVMPS_STORE_DETAIL_CORRUPT);
        }
    }
    for (i = 0u; i < item_count; ++i) {
        uint32_t area;
        uint32_t nslen;
        uint32_t namelen;
        uint32_t uplen;
        uint64_t writer = 0u;
        uint64_t through = 0u;
        if (off + 8u > (size_t)payload_len) {
            goto malformed;
        }
        area = am_rd_u32(payload + off);
        off += 8u; /* area + reserved */
        if (off + 8u > (size_t)payload_len) {
            goto malformed;
        }
        off += 8u; /* evidence_ref */
        if (off + 4u > (size_t)payload_len) {
            goto malformed;
        }
        nslen = am_rd_u32(payload + off);
        off += 4u;
        if (nslen > 256u || off + nslen + 4u > (size_t)payload_len) {
            goto malformed;
        }
        off += nslen;
        namelen = am_rd_u32(payload + off);
        off += 4u;
        if (namelen > 256u || off + namelen + 8u * 5u + 40u + 4u > (size_t)payload_len) {
            goto malformed;
        }
        off += namelen;
        writer = am_rd_u64(payload + off);
        off += 8u;
        off += 8u; /* first_sequence */
        through = am_rd_u64(payload + off);
        off += 8u;
        off += 8u; /* record_count */
        off += 8u; /* bytes */
        off += 40u; /* payload digest */
        uplen = am_rd_u32(payload + off);
        off += 4u;
        if (uplen > 1024u || off + uplen > (size_t)payload_len) {
            goto malformed;
        }
        off += uplen;
        if (area == LV_STORE_AREA_JOURNAL) {
            if (writer == 0u || through == 0u) {
                goto malformed;
            }
            if (wm_add(wms, wm_count, writer, through) != LV_OK) {
                return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                        LVMPS_STORE_DETAIL_ARGS);
            }
        }
    }
    if (off != (size_t)payload_len) {
        goto malformed;
    }
    if (out_item_count != NULL) {
        *out_item_count = item_count;
    }
    return LV_OK;

malformed:
    return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            LVMPS_STORE_DETAIL_CORRUPT);
}

static lv_err wm_scan_dir(lv_store *store, const char *abs_dir, arch_wm **wms,
                          size_t *wm_count, lv_diag *diag, bool *out_corrupt)
{
    DIR *d = opendir(abs_dir);
    struct dirent *ent;
    lv_err err = LV_OK;

    if (d == NULL) {
        if (errno == ENOENT) {
            return LV_OK;
        }
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    while ((ent = readdir(d)) != NULL) {
        char child[4096];
        struct stat st;
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        if (snprintf(child, sizeof(child), "%s/%s", abs_dir, ent->d_name) >=
            (int)sizeof(child)) {
            err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_CORRUPT);
            break;
        }
        if (lstat(child, &st) != 0) {
            err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_STORE_DETAIL_CORRUPT);
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            bool bad = false;
            err = wm_scan_dir(store, child, wms, wm_count, diag, &bad);
            if (err != LV_OK || bad) {
                break;
            }
        } else if (S_ISREG(st.st_mode) &&
                   strcmp(ent->d_name, LVMPS_STORE_ARCHIVE_UNIT_MANIFEST) == 0) {
            uint8_t *bytes = NULL;
            size_t len = 0u;
            lv_err rerr = lvmps_store_read_file(child, &bytes, &len, 64u * 1024u * 1024u);
            if (rerr != LV_OK) {
                err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_CORRUPT);
                break;
            }
            err = manifest_parse(bytes, len, wms, wm_count, NULL, diag);
            free(bytes);
            if (err != LV_OK) {
                if (out_corrupt != NULL) {
                    *out_corrupt = true;
                }
                break;
            }
        }
    }
    closedir(d);
    return err;
}

static lv_err wm_load(lv_store *store, arch_wm **wms, size_t *wm_count,
                      lv_diag *diag)
{
    char *dir = lvmps_store_join(store, LVMPS_STORE_REL_ARCHIVE);
    lv_err err;

    *wms = NULL;
    *wm_count = 0u;
    if (dir == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = wm_scan_dir(store, dir, wms, wm_count, diag, NULL);
    free(dir);
    return err;
}

/* ------------------------------------------------------- journal frames */

static uint8_t *plan_frame_build(const lv_log_record *rec, size_t *out_len)
{
    size_t plen = rec->payload.len;
    size_t flen = JFRAME_HEADER + plen;
    uint8_t *f = (uint8_t *)calloc(1u, flen);
    uint64_t h = 14695981039346656037ull;
    size_t i;

    if (f == NULL) {
        return NULL;
    }
    am_wr_u32(f + 0, 0x3152564cu);
    am_wr_u32(f + 4, JFRAME_HEADER);
    am_wr_u32(f + 8, (uint32_t)flen);
    am_wr_u32(f + 12, rec->kind);
    am_wr_u64(f + 16, (uint64_t)plen);
    am_wr_u64(f + 24, rec->writer_id);
    am_wr_u64(f + 32, rec->sequence);
    am_wr_u64(f + 40, (uint64_t)rec->occurred_at.seconds);
    am_wr_u32(f + 48, rec->occurred_at.nanos);
    am_wr_u64(f + 56, rec->op.issuance_domain);
    am_wr_u64(f + 64, rec->op.boot_generation);
    am_wr_u64(f + 72, rec->op.sequence);
    am_wr_u64(f + 80, rec->subject.realm);
    am_wr_u64(f + 88, rec->subject.instance);
    am_wr_u64(f + 96, rec->subject.generation);
    /* header fields up to offset 104 are covered by the checksum */
    for (i = 0u; i < 104u; ++i) {
        h ^= f[i];
        h *= 1099511628211ull;
    }
    if (plen > 0u && rec->payload.ptr != NULL) {
        memcpy(f + JFRAME_HEADER, rec->payload.ptr, plen);
        for (i = 0u; i < plen; ++i) {
            h ^= f[JFRAME_HEADER + i];
            h *= 1099511628211ull;
        }
    }
    if (h != rec->checksum) {
        free(f);
        return NULL;
    }
    am_wr_u64(f + 104, h);
    *out_len = flen;
    return f;
}

static bool append_bytes(uint8_t **buf, size_t *len, size_t *cap,
                         const uint8_t *data, size_t n)
{
    if (*len + n > *cap) {
        size_t ncap = *cap != 0u ? *cap : 1024u;
        uint8_t *grown;
        while (ncap < *len + n) {
            if (ncap > ((size_t)-1) / 2u) {
                return false;
            }
            ncap *= 2u;
        }
        grown = (uint8_t *)realloc(*buf, ncap);
        if (grown == NULL) {
            return false;
        }
        *buf = grown;
        *cap = ncap;
    }
    if (n > 0u) {
        memcpy(*buf + *len, data, n);
    }
    *len += n;
    return true;
}

/* Collect canonical frames for writer records in [first, through]. Returns
 * LV_OK with data/count; LV_E_NOT_READY on gap (through not reached); other
 * errors propagate. */
static lv_err journal_collect(lv_store *store, uint64_t writer,
                              uint64_t first, uint64_t through,
                              uint8_t **out_data, size_t *out_len,
                              uint64_t *out_records, lv_diag *diag)
{
    uint8_t *data = NULL;
    size_t len = 0u;
    size_t cap = 0u;
    uint64_t from = first;
    uint64_t records = 0u;
    bool saw_through = false;

    *out_data = NULL;
    *out_len = 0u;
    *out_records = 0u;
    while (!saw_through) {
        lv_log_record recs[64];
        uint8_t payload_buf[64u * 1024u];
        lv_store_log_scan scan;
        lv_store_log_scan_result res;
        lv_err err;
        uint32_t i;

        memset(&scan, 0, sizeof(scan));
        scan.struct_size = sizeof(scan);
        scan.writer_id = writer;
        scan.from_sequence = from;
        scan.out_records = recs;
        scan.record_cap = 64u;
        scan.payload_buf = payload_buf;
        scan.payload_cap = sizeof(payload_buf);
        memset(&res, 0, sizeof(res));
        err = lvmps_store_scan_log(store, &scan, &res, diag);
        if (err != LV_OK) {
            free(data);
            return err;
        }
        if (res.records_read == 0u) {
            break;
        }
        for (i = 0u; i < res.records_read; ++i) {
            if (recs[i].sequence > through) {
                saw_through = true;
                break;
            }
            {
                size_t flen = 0u;
                uint8_t *frame = plan_frame_build(&recs[i], &flen);
                if (frame == NULL) {
                    free(data);
                    return lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                            LV_REASON_TYPE_MISMATCH,
                                            LVMPS_STORE_DETAIL_LOG_CORRUPT);
                }
                if (!append_bytes(&data, &len, &cap, frame, flen)) {
                    free(frame);
                    free(data);
                    return lvmps_store_diag(diag, LV_E_INTERNAL,
                                            LV_REASON_INTERNAL,
                                            LVMPS_STORE_DETAIL_ARGS);
                }
                free(frame);
                records += 1u;
                if (recs[i].sequence == through) {
                    saw_through = true;
                    break;
                }
            }
        }
        if (saw_through) {
            break;
        }
        if ((res.flags & LV_STORE_LOG_SCAN_FLAG_HAS_MORE) == 0u) {
            break;
        }
        from = res.next_sequence;
    }
    if (!saw_through || records != through - first + 1u) {
        free(data);
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_STORE_DETAIL_ARCHIVE_GAP);
    }
    *out_data = data;
    *out_len = len;
    *out_records = records;
    return LV_OK;
}

/* ------------------------------------------------------ plan assembly */

static lv_err plan_journal(lv_store *store, const lv_store_archive_item *item,
                           arch_wm **wms, size_t *wm_count, arch_plan *plan,
                           lv_diag *diag)
{
    uint64_t prev;
    uint64_t through = item->through_sequence;
    uint64_t writer = item->writer_id;
    uint8_t *data = NULL;
    size_t len = 0u;
    uint64_t records = 0u;
    uint64_t seg_ids[64];
    uint32_t seg_count = 0u;
    uint32_t i;
    lv_err err;

    if ((item->namespace != NULL && item->namespace[0] != '\0') ||
        (item->name != NULL && item->name[0] != '\0')) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (writer == 0u || through == 0u) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_STORE_DETAIL_ARCHIVE_EMPTY);
    }
    prev = wm_get(*wms, *wm_count, writer);
    if (through < prev) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_STORE_DETAIL_ARCHIVE_OVERLAP);
    }
    if (through == prev) {
        return lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                LVMPS_STORE_DETAIL_ARCHIVE_EMPTY);
    }
    err = journal_collect(store, writer, prev + 1u, through, &data, &len,
                          &records, diag);
    if (err != LV_OK) {
        return err;
    }
    /* The segment holding through_sequence must be sealed at that point: a
     * later record in the same segment means the segment is still active. */
    {
        uint64_t through_seg = 0u;
        uint32_t tc = 0u;
        err = lvmps_store_journal_segment_ids(store, writer, through, through,
                                              &through_seg, 1u, &tc, diag);
        if (err != LV_OK || tc != 1u) {
            free(data);
            return err != LV_OK ? err
                                : lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE,
                                                   LV_REASON_OUT_OF_SCOPE,
                                                   LVMPS_STORE_DETAIL_ARCHIVE_GAP);
        }
        /* Look for the next record (through + 1). */
        {
            lv_log_record next_rec;
            uint8_t next_payload[LVMPS_STORE_LOG_RECORD_MAX];
            lv_store_log_scan scan;
            lv_store_log_scan_result res;
            memset(&scan, 0, sizeof(scan));
            scan.struct_size = sizeof(scan);
            scan.writer_id = writer;
            scan.from_sequence = through + 1u;
            scan.out_records = &next_rec;
            scan.record_cap = 1u;
            scan.payload_buf = next_payload;
            scan.payload_cap = sizeof(next_payload);
            memset(&res, 0, sizeof(res));
            err = lvmps_store_scan_log(store, &scan, &res, diag);
            if (err != LV_OK) {
                free(data);
                return err;
            }
            if (res.records_read > 0u) {
                uint64_t next_seg = 0u;
                uint32_t nc = 0u;
                err = lvmps_store_journal_segment_ids(store, writer,
                                                      next_rec.sequence,
                                                      next_rec.sequence,
                                                      &next_seg, 1u, &nc, diag);
                if (err != LV_OK) {
                    free(data);
                    return err;
                }
                if (nc == 1u && next_seg == through_seg) {
                    free(data);
                    return lvmps_store_diag(diag, LV_E_NOT_READY,
                                            LV_REASON_NOT_READY,
                                            LVMPS_STORE_DETAIL_ARCHIVE_ACTIVE);
                }
            }
        }
    }
    if (lvmps_store_journal_segment_ids(store, writer, prev + 1u, through,
                                        seg_ids, 64u, &seg_count, diag) != LV_OK) {
        free(data);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    plan->unit_path = (char *)malloc(128u);
    if (plan->unit_path == NULL) {
        free(data);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    (void)snprintf(plan->unit_path, 128u, "journal/%016llx-%016llx-%016llx.log",
                   (unsigned long long)writer, (unsigned long long)(prev + 1u),
                   (unsigned long long)through);
    plan->data = data;
    plan->len = len;
    plan->digest.algorithm = LVMPS_DIGEST_SHA256;
    plan->digest.reserved = 0u;
    lvmps_sha256(data, len, plan->digest.bytes);
    plan->writer_id = writer;
    plan->first_seq = prev + 1u;
    plan->through_seq = through;
    plan->record_count = records;
    plan->segments = seg_count;
    (void)i;
    if (wm_add(wms, wm_count, writer, through) != LV_OK) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    return LV_OK;
}

static lv_err plan_artifact(lv_store *store, const lv_store_archive_item *item,
                            arch_plan *plan, lv_diag *diag)
{
    lv_err err;
    char *abs;
    uint8_t *data = NULL;
    size_t len = 0u;
    const char *area_dir;
    char *base;
    size_t nslen;
    size_t namelen;

    if (item->name == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_validate_namespace(item->namespace, diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_store_validate_name(item->name, true, diag);
    if (err != LV_OK) {
        return err;
    }
    abs = lvmps_store_object_abs(store, item->area, item->namespace, item->name);
    if (abs == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_read_file(abs, &data, &len,
                                (size_t)LVMPS_STORE_MAX_OBJECT_BYTES);
    free(abs);
    if (err == LV_E_STALE_HANDLE) {
        return lvmps_store_diag(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                                LVMPS_STORE_DETAIL_OBJECT_MISSING);
    }
    if (err != LV_OK) {
        return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_STORE_DETAIL_IO);
    }
    area_dir = item->area == LV_STORE_AREA_ARTIFACT_DEV ? "dev" : "release";
    nslen = (item->namespace != NULL && item->namespace[0] != '\0')
                ? strlen(item->namespace)
                : 0u;
    namelen = strlen(item->name);
    base = (char *)malloc(strlen(area_dir) + nslen + namelen + 32u);
    if (base == NULL) {
        free(data);
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    if (nslen > 0u) {
        (void)snprintf(base, 128u, "objects/%s/%.*s/%s", area_dir, (int)nslen,
                       item->namespace, item->name);
    } else {
        (void)snprintf(base, 128u, "objects/%s/%s", area_dir, item->name);
    }
    plan->unit_path = base;
    plan->data = data;
    plan->len = len;
    plan->digest.algorithm = LVMPS_DIGEST_SHA256;
    plan->digest.reserved = 0u;
    lvmps_sha256(data, len, plan->digest.bytes);
    plan->writer_id = 0u;
    plan->first_seq = 0u;
    plan->through_seq = 0u;
    plan->record_count = 0u;
    plan->segments = 0u;
    return LV_OK;
}

/* Build the canonical manifest for the plans. */
static uint8_t *manifest_build(arch_plan *plans, uint32_t count,
                               const lv_store_archive_request *spec,
                               size_t *out_len)
{
    uint8_t *payload = NULL;
    size_t plen = 0u;
    size_t pcap = 0u;
    uint8_t *manifest;
    uint32_t i;

    for (i = 0u; i < count; ++i) {
        const arch_plan *p = &plans[i];
        const char *ns = p->item->namespace != NULL ? p->item->namespace : "";
        const char *nm = p->item->name != NULL ? p->item->name : "";
        uint32_t nlen = (uint32_t)strlen(ns);
        uint32_t mlen = (uint32_t)strlen(nm);
        uint32_t ulen = (uint32_t)strlen(p->unit_path);
        uint8_t tmp[8];

        am_wr_u32(tmp, p->item->area);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 8u)) {
            goto oom;
        }
        am_wr_u64(tmp, p->item->evidence_ref);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 8u)) {
            goto oom;
        }
        am_wr_u32(tmp, nlen);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 4u) ||
            !append_bytes(&payload, &plen, &pcap, (const uint8_t *)ns, nlen)) {
            goto oom;
        }
        am_wr_u32(tmp, mlen);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 4u) ||
            !append_bytes(&payload, &plen, &pcap, (const uint8_t *)nm, mlen)) {
            goto oom;
        }
        am_wr_u64(tmp, p->writer_id);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 8u)) {
            goto oom;
        }
        am_wr_u64(tmp, p->first_seq);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 8u)) {
            goto oom;
        }
        am_wr_u64(tmp, p->through_seq);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 8u)) {
            goto oom;
        }
        am_wr_u64(tmp, p->record_count);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 8u)) {
            goto oom;
        }
        am_wr_u64(tmp, (uint64_t)p->len);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 8u)) {
            goto oom;
        }
        {
            uint8_t dg[40];
            memset(dg, 0, sizeof(dg));
            am_wr_u32(dg, LVMPS_DIGEST_SHA256);
            memcpy(dg + 8, p->digest.bytes, 32u);
            if (!append_bytes(&payload, &plen, &pcap, dg, 40u)) {
                goto oom;
            }
        }
        am_wr_u32(tmp, ulen);
        if (!append_bytes(&payload, &plen, &pcap, tmp, 4u) ||
            !append_bytes(&payload, &plen, &pcap, (const uint8_t *)p->unit_path,
                          ulen)) {
            goto oom;
        }
    }
    manifest = (uint8_t *)calloc(1u, AM_HEADER + plen);
    if (manifest == NULL) {
        goto oom;
    }
    memcpy(manifest, LVMPS_STORE_ARCHIVE_MAGIC, 8u);
    am_wr_u32(manifest + 8, LVMPS_STORE_ARCHIVE_FORMAT_V1);
    am_wr_u32(manifest + 12, 0u);
    am_wr_u32(manifest + 16, count);
    am_wr_u32(manifest + 20, LVMPS_STORE_ARCHIVE_FLAG_SOURCES_RETAINED);
    am_wr_u64(manifest + 24, (uint64_t)plen);
    am_wr_u64(manifest + 32, am_fnv(payload, plen));
    {
        uint64_t h = 14695981039346656037ull;
        size_t k;
        for (k = 0u; k < 56u; ++k) {
            h ^= manifest[k];
            h *= 1099511628211ull;
        }
        for (k = 0u; k < plen; ++k) {
            h ^= payload[k];
            h *= 1099511628211ull;
        }
        am_wr_u64(manifest + 56, h);
    }
    if (plen > 0u) {
        memcpy(manifest + AM_HEADER, payload, plen);
    }
    free(payload);
    *out_len = AM_HEADER + plen;
    (void)spec;
    return manifest;

oom:
    free(payload);
    return NULL;
}

/* Count regular files in a directory tree; used for AT2 write-set checks. */
static lv_err unit_verify(lv_store *store, const char *unit_abs,
                          arch_plan *plans, uint32_t count, lv_diag *diag)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        char path[4096];
        uint8_t *bytes = NULL;
        size_t len = 0u;
        lv_digest dg;
        lv_err err;
        if (snprintf(path, sizeof(path), "%s/%s", unit_abs,
                     plans[i].unit_path) >= (int)sizeof(path)) {
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                    LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
        }
        err = lvmps_store_read_file(path, &bytes, &len, 64u * 1024u * 1024u);
        if (err != LV_OK) {
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                    LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
        }
        memset(&dg, 0, sizeof(dg));
        dg.algorithm = LVMPS_DIGEST_SHA256;
        lvmps_sha256(bytes, len, dg.bytes);
        free(bytes);
        if (len != plans[i].len ||
            memcmp(dg.bytes, plans[i].digest.bytes, 32u) != 0) {
            return lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                                    LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
        }
    }
    return LV_OK;
}

static void plans_free(arch_plan *plans, uint32_t count)
{
    uint32_t i;
    if (plans == NULL) {
        return;
    }
    for (i = 0u; i < count; ++i) {
        free(plans[i].unit_path);
        free(plans[i].data);
    }
    free(plans);
}

lv_err lvmps_store_archive(lv_store *store,
                           const lv_store_archive_request *spec,
                           lv_store_archive_result *out, lv_diag *diag)
{
    arch_wm *wms = NULL;
    size_t wm_count = 0u;
    arch_plan *plans = NULL;
    uint32_t i;
    uint32_t j;
    lv_err err;
    uint64_t total_records = 0u;
    uint64_t total_segments = 0u;
    uint64_t total_bytes = 0u;
    char unit_rel[600];
    char *unit_abs = NULL;
    bool unit_created = false;
    uint8_t *manifest = NULL;
    size_t manifest_len = 0u;
    lv_digest archive_digest;
    uint32_t sync_level;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (spec == NULL || spec->struct_size != sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u || spec->items == NULL ||
        spec->item_count == 0u || spec->item_count > AM_ITEM_MAX ||
        spec->archive_name == NULL || out == NULL) {
        return lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_STORE_DETAIL_ARGS);
    }
    err = lvmps_store_validate_name(spec->archive_name, true, diag);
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
    if (spec->required_durability != LV_AT1_ATOMIC_REPLACE &&
        spec->required_durability != LV_AT2_MULTI_FILE) {
        err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                               LVMPS_STORE_DETAIL_DURABILITY);
        goto cleanup;
    }
    if (spec->required_durability > store->effective_durability) {
        err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                               LVMPS_STORE_DETAIL_DURABILITY);
        goto cleanup;
    }
    for (i = 0u; i < spec->item_count; ++i) {
        const lv_store_archive_item *it = &spec->items[i];
        if (it->struct_size != sizeof(*it) || it->reserved != 0u ||
            it->reserved2 != 0u) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        if ((it->flags & LV_STORE_ARCHIVE_ITEM_FLAG_RESERVED_MASK) != 0u) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        if ((it->flags & LV_STORE_ARCHIVE_ITEM_FLAG_ACTIVE) != 0u) {
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_STORE_DETAIL_ARCHIVE_ACTIVE);
            goto cleanup;
        }
        if ((it->flags & LV_STORE_ARCHIVE_ITEM_FLAG_PENDING) != 0u) {
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_STORE_DETAIL_ARCHIVE_UNSETTLED);
            goto cleanup;
        }
        if ((it->flags & LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED) == 0u ||
            it->evidence_ref == 0u) {
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_STORE_DETAIL_ARCHIVE_UNSETTLED);
            goto cleanup;
        }
        if (it->area == LV_STORE_AREA_STRUCTURE) {
            err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_STORE_DETAIL_ARCHIVE_AREA);
            goto cleanup;
        }
        if (it->area != LV_STORE_AREA_JOURNAL &&
            it->area != LV_STORE_AREA_ARTIFACT_DEV &&
            it->area != LV_STORE_AREA_ARTIFACT_RELEASE) {
            err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                                   LVMPS_STORE_DETAIL_ARCHIVE_AREA);
            goto cleanup;
        }
    }
    /* Truncate the unit name to a path-safe prefix; the directory must be new. */
    if (snprintf(unit_rel, sizeof(unit_rel), LVMPS_STORE_REL_ARCHIVE "/%s",
                 spec->archive_name) >= (int)sizeof(unit_rel)) {
        err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
        goto cleanup;
    }
    unit_abs = lvmps_store_join(store, unit_rel);
    if (unit_abs == NULL) {
        err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
        goto cleanup;
    }
    if (lvmps_store_path_exists(unit_abs)) {
        err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                               LVMPS_STORE_DETAIL_OBJECT_CONFLICT);
        goto cleanup;
    }
    err = wm_load(store, &wms, &wm_count, diag);
    if (err != LV_OK) {
        goto cleanup;
    }
    plans = (arch_plan *)calloc(spec->item_count, sizeof(*plans));
    if (plans == NULL) {
        err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
        goto cleanup;
    }
    for (i = 0u; i < spec->item_count; ++i) {
        plans[i].item = &spec->items[i];
        if (spec->items[i].area == LV_STORE_AREA_JOURNAL) {
            err = plan_journal(store, &spec->items[i], &wms, &wm_count,
                               &plans[i], diag);
        } else {
            err = plan_artifact(store, &spec->items[i], &plans[i], diag);
        }
        if (err != LV_OK) {
            goto cleanup;
        }
        total_records += plans[i].record_count;
        total_segments += plans[i].segments;
        total_bytes += (uint64_t)plans[i].len;
        for (j = 0u; j < i; ++j) {
            if (strcmp(plans[j].unit_path, plans[i].unit_path) == 0) {
                err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE,
                                       LV_REASON_OUT_OF_SCOPE,
                                       LVMPS_STORE_DETAIL_ARCHIVE_OVERLAP);
                goto cleanup;
            }
        }
    }
    /* Create the unit directory exclusively after creating its parent chain. */
    {
        char *uparent = strdup(unit_abs);
        char *uslash;
        if (uparent == NULL) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        uslash = strrchr(uparent, '/');
        if (uslash == NULL) {
            free(uparent);
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        *uslash = '\0';
        if (lvmps_store_mkdir_p(uparent) != LV_OK) {
            free(uparent);
            err = lvmps_store_diag(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   LVMPS_STORE_DETAIL_IO);
            goto cleanup;
        }
        free(uparent);
    }
    if (mkdir(unit_abs, 0755) != 0) {
        err = lvmps_store_diag(diag, errno == EEXIST ? LV_E_TYPE_MISMATCH
                                                     : LV_E_NOT_READY,
                               errno == EEXIST ? LV_REASON_TYPE_MISMATCH
                                               : LV_REASON_NOT_READY,
                               errno == EEXIST ? LVMPS_STORE_DETAIL_OBJECT_CONFLICT
                                               : LVMPS_STORE_DETAIL_IO);
        goto cleanup;
    }
    unit_created = true;
    sync_level = spec->required_durability;

    /* Write payload files (not yet referenced by any manifest). */
    for (i = 0u; i < spec->item_count; ++i) {
        char rel[1200];
        lv_store_write_result wres;
        bool existed = false;
        if (snprintf(rel, sizeof(rel), "%s/%s", unit_rel, plans[i].unit_path) >=
            (int)sizeof(rel)) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        memset(&wres, 0, sizeof(wres));
        err = lvmps_store_publish_file(store, rel, plans[i].data, plans[i].len,
                                       sync_level, false, &wres, &existed, diag);
        if (err != LV_OK || existed) {
            if (err == LV_OK) {
                err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_OBJECT_CONFLICT);
            }
            goto cleanup;
        }
    }
    /* AT2 read-set recheck: archived watermarks and source payloads must be
     * unchanged since the plan was built (no concurrent archive or mutation). */
    if (spec->required_durability >= LV_AT2_MULTI_FILE) {
        arch_wm *wms2 = NULL;
        size_t wm2_count = 0u;
        err = wm_load(store, &wms2, &wm2_count, diag);
        if (err != LV_OK) {
            goto cleanup;
        }
        for (i = 0u; i < spec->item_count; ++i) {
            if (plans[i].item->area == LV_STORE_AREA_JOURNAL) {
                uint64_t prev = plans[i].first_seq - 1u;
                if (wm_get(wms2, wm2_count, plans[i].writer_id) != prev) {
                    free(wms2);
                    err = lvmps_store_diag(diag, LV_E_OUT_OF_SCOPE,
                                           LV_REASON_OUT_OF_SCOPE,
                                           LVMPS_STORE_DETAIL_ARCHIVE_OVERLAP);
                    goto cleanup;
                }
                {
                    uint8_t *data2 = NULL;
                    size_t len2 = 0u;
                    uint64_t rec2 = 0u;
                    lv_digest dg2;
                    lv_err cerr = journal_collect(store, plans[i].writer_id,
                                                  plans[i].first_seq,
                                                  plans[i].through_seq, &data2,
                                                  &len2, &rec2, diag);
                    if (cerr != LV_OK) {
                        free(wms2);
                        err = cerr;
                        goto cleanup;
                    }
                    memset(&dg2, 0, sizeof(dg2));
                    dg2.algorithm = LVMPS_DIGEST_SHA256;
                    lvmps_sha256(data2, len2, dg2.bytes);
                    {
                        bool same = (len2 == plans[i].len &&
                                     memcmp(dg2.bytes, plans[i].digest.bytes, 32u) == 0);
                        free(data2);
                        if (!same) {
                            free(wms2);
                            err = lvmps_store_diag(diag, LV_E_NOT_READY,
                                                   LV_REASON_UNKNOWN_OUTCOME,
                                                   LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
                            goto cleanup;
                        }
                    }
                }
            } else {
                char *abs = lvmps_store_object_abs(store, plans[i].item->area,
                                                   plans[i].item->namespace,
                                                   plans[i].item->name);
                uint8_t *data2 = NULL;
                size_t len2 = 0u;
                lv_digest dg2;
                lv_err rerr;
                if (abs == NULL) {
                    free(wms2);
                    err = lvmps_store_diag(diag, LV_E_INTERNAL,
                                           LV_REASON_INTERNAL,
                                           LVMPS_STORE_DETAIL_ARGS);
                    goto cleanup;
                }
                rerr = lvmps_store_read_file(abs, &data2, &len2,
                                             (size_t)LVMPS_STORE_MAX_OBJECT_BYTES);
                free(abs);
                if (rerr != LV_OK) {
                    free(wms2);
                    err = lvmps_store_diag(diag, LV_E_NOT_READY,
                                           LV_REASON_UNKNOWN_OUTCOME,
                                           LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
                    goto cleanup;
                }
                memset(&dg2, 0, sizeof(dg2));
                dg2.algorithm = LVMPS_DIGEST_SHA256;
                lvmps_sha256(data2, len2, dg2.bytes);
                {
                    bool same = (len2 == plans[i].len &&
                                 memcmp(dg2.bytes, plans[i].digest.bytes, 32u) == 0);
                    free(data2);
                    if (!same) {
                        free(wms2);
                        err = lvmps_store_diag(diag, LV_E_NOT_READY,
                                               LV_REASON_UNKNOWN_OUTCOME,
                                               LVMPS_STORE_DETAIL_SYNC_UNKNOWN);
                        goto cleanup;
                    }
                }
            }
        }
        free(wms2);
    }
    manifest = manifest_build(plans, spec->item_count, spec, &manifest_len);
    if (manifest == NULL) {
        err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                               LVMPS_STORE_DETAIL_ARGS);
        goto cleanup;
    }
    memset(&archive_digest, 0, sizeof(archive_digest));
    archive_digest.algorithm = LVMPS_DIGEST_SHA256;
    lvmps_sha256(manifest, manifest_len, archive_digest.bytes);

    /* Manifest last: the logical commit point of the archive unit. */
    {
        char rel[1200];
        lv_store_write_result wres;
        bool existed = false;
        if (snprintf(rel, sizeof(rel), "%s/%s", unit_rel,
                     LVMPS_STORE_ARCHIVE_UNIT_MANIFEST) >= (int)sizeof(rel)) {
            err = lvmps_store_diag(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   LVMPS_STORE_DETAIL_ARGS);
            goto cleanup;
        }
        memset(&wres, 0, sizeof(wres));
        err = lvmps_store_publish_file(store, rel, manifest, manifest_len,
                                       sync_level, false, &wres, &existed, diag);
        if (err != LV_OK || existed) {
            uint32_t outcome = wres.outcome;
            if (err == LV_OK) {
                err = lvmps_store_diag(diag, LV_E_TYPE_MISMATCH,
                                       LV_REASON_TYPE_MISMATCH,
                                       LVMPS_STORE_DETAIL_OBJECT_CONFLICT);
            }
            if (outcome == LV_STORE_OUTCOME_PUBLISHED_UNSYNCED) {
                /* Visible unit with unsynced manifest: never reported complete. */
                unit_created = false;
                out->struct_size = sizeof(*out);
                out->flags = LV_STORE_ARCHIVE_RESULT_FLAG_SOURCES_RETAINED;
                out->outcome = LV_STORE_OUTCOME_PUBLISHED_UNSYNCED;
                out->achieved_durability = LV_AT0_CONTEXT;
                out->persisted = 0u;
                out->items_archived = spec->item_count;
                out->segments_archived = (uint32_t)total_segments;
                out->records_archived = total_records;
                out->bytes_archived = total_bytes;
                out->archive_digest = archive_digest;
                goto cleanup;
            }
            goto cleanup;
        }
    }
    unit_created = false;
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->flags = LV_STORE_ARCHIVE_RESULT_FLAG_SOURCES_RETAINED |
                 LV_STORE_ARCHIVE_RESULT_FLAG_COVERAGE_VERIFIED;
    out->outcome = LV_STORE_OUTCOME_COMPLETED;
    out->achieved_durability = sync_level;
    out->persisted = 1u;
    out->items_archived = spec->item_count;
    out->segments_archived = (uint32_t)total_segments;
    out->records_archived = total_records;
    out->bytes_archived = total_bytes;
    out->archive_digest = archive_digest;
    if (spec->required_durability >= LV_AT2_MULTI_FILE) {
        lv_err verr = unit_verify(store, unit_abs, plans, spec->item_count, diag);
        if (verr != LV_OK) {
            out->outcome = LV_STORE_OUTCOME_UNKNOWN;
            out->achieved_durability = LV_AT0_CONTEXT;
            out->persisted = 0u;
            err = verr;
            goto cleanup;
        }
    }
    err = LV_OK;

cleanup:
    if (unit_created && unit_abs != NULL) {
        lvmps_store_rm_rf(unit_abs);
    }
    if (err != LV_OK && out != NULL && out->outcome == 0u) {
        out->struct_size = sizeof(*out);
        out->outcome = LV_STORE_OUTCOME_NOT_PUBLISHED;
    }
    free(unit_abs);
    free(manifest);
    plans_free(plans, spec != NULL ? spec->item_count : 0u);
    free(wms);
    lvmps_store_unlock(store);
    return err;
}
