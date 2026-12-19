/* M6b-P02: immutable objects, segmented journal (torn tail / mid-stream
 * corruption / pagination), cache and archival (independent verification,
 * task-50). Oracle: O2. */
#include "m6b_fixture.h"
#include "m6b_helpers.h"
#include "m6b_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static m6b_ctx g;

static void ck_err(const char *name, lv_err err, const lv_diag *diag,
                   lv_err st, lv_reason rs, const char *detail) {
    char buf[420];
    m6b_fmt_diag(diag, err, buf, sizeof(buf));
    m6b_check(&g, name, m6b_expect_err(err, diag, st, rs, detail),
              "got %s; want err=%d reason=%d detail=%s", buf, (int)st, (int)rs, detail);
}

static void ck_err_detail_in(const char *name, lv_err err, const lv_diag *diag,
                             lv_err st, const char *d1, const char *d2) {
    char buf[420];
    int ok = err == st && diag != NULL && diag->detail != NULL &&
             (strcmp(diag->detail, d1) == 0 || (d2 != NULL && strcmp(diag->detail, d2) == 0));
    m6b_fmt_diag(diag, err, buf, sizeof(buf));
    m6b_check(&g, name, ok, "got %s; want err=%d detail in {%s,%s}", buf, (int)st, d1,
              d2 != NULL ? d2 : "-");
}

static int scan_all(lv_store *s, uint64_t writer, lv_log_record *recs, uint32_t cap,
                    uint8_t *pbuf, size_t pcap, lv_store_log_scan_result *sr,
                    lv_diag *diag) {
    memset(diag, 0, sizeof(*diag));
    return m6b_store_scan_log(s, writer, 0, recs, cap, pbuf, pcap, sr, diag) == LV_OK;
}

int main(void) {
    m6b_init(&g, "M6b-P02", "real-abi");
    char base[512], rootA[700], rootT[700], rootM[700], rootC[700], rootK[700];
    lv_store *sa = NULL, *st = NULL, *sm = NULL, *sc = NULL, *sk = NULL;
    lv_diag diag;
    lv_err err;
    const lv_store_ops *ops = lvmps_store_ops_v1();

    if (m6b_scratch_create("p02", base, sizeof(base)) != 0 || ops == NULL) {
        m6b_blocked(&g, "scratch_or_ops", "scratch/ops unavailable");
        return m6b_finish(&g);
    }
    (void)snprintf(rootA, sizeof(rootA), "%s/storeA", base);
    (void)snprintf(rootT, sizeof(rootT), "%s/storeT", base);
    (void)snprintf(rootM, sizeof(rootM), "%s/storeM", base);
    (void)snprintf(rootC, sizeof(rootC), "%s/storeC", base);
    (void)snprintf(rootK, sizeof(rootK), "%s/storeK", base);
    (void)m6b_mkdir_p(rootA); (void)m6b_mkdir_p(rootT); (void)m6b_mkdir_p(rootM);
    (void)m6b_mkdir_p(rootC); (void)m6b_mkdir_p(rootK);

    /* ================= storeA: objects + cache ================= */
    memset(&diag, 0, sizeof(diag));
    err = m6b_open_store(&sa, rootA, NULL, 0u, LV_AT0_CONTEXT, &diag);
    if (err != LV_OK) {
        m6b_blocked(&g, "open.storeA", "open failed: %s", diag.detail ? diag.detail : "?");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }
    {
        /* source_path ingest */
        char src[800];
        lv_store_write_result wr;
        uint8_t buf[64];
        size_t olen = 0;
        lv_store_object_info oi;
        (void)snprintf(src, sizeof(src), "%s/ingest.bin", base);
        (void)m6b_write_file(src, "ingested-bytes", 14);
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(sa, LV_STORE_AREA_STRUCTURE, "in", "from-src.bin",
                                NULL, 0, src, LV_AT3_REPO_COMMIT, &wr, &diag);
        m6b_check(&g, "obj.source_path.ok", err == LV_OK && wr.size == 14 &&
                  wr.outcome == LV_STORE_OUTCOME_COMPLETED && wr.persisted == 1,
                  "err=%d size=%llu outcome=%u persisted=%u", (int)err,
                  (unsigned long long)wr.size, wr.outcome, wr.persisted);
        memset(&diag, 0, sizeof(diag));
        memset(&oi, 0, sizeof(oi));
        err = m6b_store_read(sa, LV_STORE_AREA_STRUCTURE, "in", "from-src.bin", NULL,
                             NULL, buf, sizeof(buf), &olen, &oi, &diag);
        m6b_check(&g, "obj.source_path.roundtrip",
                  err == LV_OK && olen == 14 && memcmp(buf, "ingested-bytes", 14) == 0,
                  "err=%d len=%zu", (int)err, olen);
    }
    {
        /* zero-byte inline object */
        lv_store_write_result wr;
        uint8_t buf[8];
        size_t olen = 99;
        lv_digest empty;
        m6bv_digest_sha256("", 0, &empty);
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(sa, LV_STORE_AREA_STRUCTURE, "in", "zero.bin",
                                NULL, 0, NULL, LV_AT3_REPO_COMMIT, &wr, &diag);
        m6b_check(&g, "obj.zero.publish", err == LV_OK && wr.size == 0 &&
                  m6bv_digest_eq(&wr.digest, &empty),
                  "err=%d size=%llu", (int)err, (unsigned long long)wr.size);
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_read(sa, LV_STORE_AREA_STRUCTURE, "in", "zero.bin", NULL,
                             NULL, buf, sizeof(buf), &olen, NULL, &diag);
        m6b_check(&g, "obj.zero.read", err == LV_OK && olen == 0, "err=%d len=%zu",
                  (int)err, olen);
    }
    {
        /* both sources given -> reject */
        lv_store_write_result wr;
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(sa, LV_STORE_AREA_STRUCTURE, "in", "both.bin",
                                "x", 1, "/tmp/nope", LV_AT3_REPO_COMMIT, &wr, &diag);
        m6b_check(&g, "obj.both_sources_rejected",
                  err == LV_E_INTERNAL && diag.detail != NULL &&
                  strcmp(diag.detail, "store.args") == 0,
                  "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "NULL");
    }
    {
        /* dev/release artifacts */
        lv_store_write_result wd, wrel, wrel0;
        uint8_t buf[32];
        size_t olen = 0;
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(sa, LV_STORE_AREA_ARTIFACT_DEV, "dev", "a.bin",
                                "devbytes", 8, NULL, LV_AT0_CONTEXT, &wd, &diag);
        m6b_check(&g, "obj.dev.publish", err == LV_OK && wd.size == 8,
                  "err=%d size=%llu", (int)err, (unsigned long long)wd.size);
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_read(sa, LV_STORE_AREA_ARTIFACT_DEV, "dev", "a.bin", NULL,
                             NULL, buf, sizeof(buf), &olen, NULL, &diag);
        m6b_check(&g, "obj.dev.read", err == LV_OK && olen == 8 &&
                  memcmp(buf, "devbytes", 8) == 0, "err=%d len=%zu", (int)err, olen);
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(sa, LV_STORE_AREA_ARTIFACT_RELEASE, "rel", "r.bin",
                                "releasebytes", 12, NULL, LV_AT1_ATOMIC_REPLACE, &wrel, &diag);
        m6b_check(&g, "obj.release.publish", err == LV_OK && wrel.persisted == 1,
                  "err=%d persisted=%u", (int)err, wrel.persisted);
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(sa, LV_STORE_AREA_ARTIFACT_RELEASE, "rel", "r0.bin",
                                "x", 1, NULL, LV_AT0_CONTEXT, &wrel0, &diag);
        ck_err("obj.release.at0_rejected", err, &diag, LV_E_OUT_OF_SCOPE,
               LV_REASON_MISSING_COVERAGE, "store.durability_insufficient");
    }
    {
        /* invalid names */
        lv_store_write_result wr;
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(sa, LV_STORE_AREA_STRUCTURE, NULL, "a\x01b",
                                "x", 1, NULL, LV_AT3_REPO_COMMIT, &wr, &diag);
        ck_err("obj.name.control", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
               "store.name");
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(sa, LV_STORE_AREA_STRUCTURE, NULL, ".",
                                "x", 1, NULL, LV_AT3_REPO_COMMIT, &wr, &diag);
        ck_err("obj.name.dot", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
               "store.name");
    }

    /* ---------------- cache (storeA) ---------------- */
    {
        static const char cp1[] = "cache-payload-one-7c1e";
        static const char cp2[] = "cache-payload-two-9d2f";
        lv_cache_info ci, clist[8];
        lv_store_write_result wr, we;
        lv_store_cache_evict ev;
        uint32_t n = 0;
        uint8_t cbuf[64];
        size_t clen = 0;
        uint64_t f1 = m6bv_fnv1a64(cp1, strlen(cp1));
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_cache_put(sa, 0x1001, 1, 0xAA55, 0x77, cp1, strlen(cp1),
                                  LV_AT1_ATOMIC_REPLACE, &wr, &diag);
        m6b_check(&g, "cache.put", err == LV_OK && wr.persisted == 1, "err=%d", (int)err);
        /* equal content for the same key is idempotent */
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_cache_put(sa, 0x1001, 1, 0xAA55, 0x77, cp1, strlen(cp1),
                                  LV_AT1_ATOMIC_REPLACE, &wr, &diag);
        m6b_check(&g, "cache.put.idempotent", err == LV_OK && wr.persisted == 1,
                  "err=%d", (int)err);
        /* cache_digest is part of the key: different content is a distinct key,
           not an overwrite; both entries coexist. */
        {
            uint64_t f2 = m6bv_fnv1a64(cp2, strlen(cp2));
            lv_cache_info ci2;
            uint8_t cbuf2[64];
            size_t clen2 = 0;
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_cache_put(sa, 0x1001, 1, 0xAA55, 0x77, cp2, strlen(cp2),
                                      LV_AT1_ATOMIC_REPLACE, &wr, &diag);
            m6b_check(&g, "cache.put.distinct_key", err == LV_OK, "err=%d", (int)err);
            memset(&ci2, 0, sizeof(ci2));
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_cache_get(sa, 0x1001, 1, 0xAA55, f2, 0x77, cbuf2, sizeof(cbuf2),
                                      &clen2, &ci2, &diag);
            m6b_check(&g, "cache.get.distinct_key",
                      err == LV_OK && clen2 == strlen(cp2) &&
                      memcmp(cbuf2, cp2, clen2) == 0 && ci2.key.cache_digest == f2,
                      "err=%d len=%zu", (int)err, clen2);
        }
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_cache_get(sa, 0x1001, 1, 0xAA55, f1, 0x77, cbuf, sizeof(cbuf),
                                  &clen, &ci, &diag);
        m6b_check(&g, "cache.first_entry_kept",
                  err == LV_OK && clen == strlen(cp1) && memcmp(cbuf, cp1, clen) == 0 &&
                  ci.key.cache_digest == f1 && ci.payload_len == strlen(cp1),
                  "err=%d len=%zu digest=%llu", (int)err, clen,
                  (unsigned long long)ci.key.cache_digest);
        memset(&diag, 0, sizeof(diag));
        memset(clist, 0, sizeof(clist));
        err = ops->cache_list(sa, clist, 8, &n, &diag);
        m6b_check(&g, "cache.list", err == LV_OK && n >= 1, "err=%d count=%u", (int)err, n);
        {
            lv_cache_key key;
            memset(&key, 0, sizeof(key));
            key.struct_size = (uint32_t)sizeof(key);
            key.representation_version = LVMPS_CACHE_REPRESENTATION_V1;
            key.type_id = 0x1001; key.type_version = 1; key.content_hash = 0xAA55;
            key.cache_digest = f1; key.created_by = 0x77;
            memset(&diag, 0, sizeof(diag));
            lv_cache_info vi;
            memset(&vi, 0, sizeof(vi));
            err = ops->cache_verify(sa, &key, &vi, &diag);
            m6b_check(&g, "cache.verify", err == LV_OK && vi.payload_len == strlen(cp1),
                      "err=%d len=%llu", (int)err, (unsigned long long)vi.payload_len);
            memset(&ev, 0, sizeof(ev));
            ev.struct_size = (uint32_t)sizeof(ev);
            ev.key = key;
            memset(&diag, 0, sizeof(diag));
            err = ops->cache_evict(sa, &ev, &we, &diag);
            m6b_check(&g, "cache.evict", err == LV_OK && we.revision == 1,
                      "err=%d revision=%llu", (int)err, (unsigned long long)we.revision);
            memset(&diag, 0, sizeof(diag));
            err = ops->cache_evict(sa, &ev, &we, &diag);
            m6b_check(&g, "cache.evict.idempotent", err == LV_OK && we.revision == 0,
                      "err=%d revision=%llu", (int)err, (unsigned long long)we.revision);
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_cache_get(sa, 0x1001, 1, 0xAA55, f1, 0x77, cbuf, sizeof(cbuf),
                                      &clen, &ci, &diag);
            ck_err("cache.evict.get_missing", err, &diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "cache.missing");
        }
        {
            /* wrong cache_digest -> reject, no entry */
            lv_store_cache_put spec;
            lv_store_write_result wbad;
            memset(&spec, 0, sizeof(spec));
            spec.struct_size = (uint32_t)sizeof(spec);
            spec.required_durability = LV_AT1_ATOMIC_REPLACE;
            m6b_cache_key_init(&spec.key, 0x1001, 1, 0xAA55, 0x77, "zz", 2);
            spec.key.cache_digest = m6bv_fnv1a64("zz", 2) ^ 1u;
            spec.payload.ptr = (const uint8_t *)"zz";
            spec.payload.len = 2;
            memset(&diag, 0, sizeof(diag));
            err = ops->cache_put(sa, &spec, &wbad, &diag);
            ck_err_detail_in("cache.put.bad_digest", err, &diag, LV_E_TYPE_MISMATCH,
                             "cache.corrupt", "store.corrupt");
        }
    }

    /* ================= storeT: torn tail ================= */
    {
        const char *pl[3] = {"TORN-PAYLOAD-ONE-xxxx", "TORN-PAYLOAD-TWO-xxxx",
                             "TORN-PAYLOAD-THREE-xxxx"};
        lv_store_log_append_result lr;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&st, rootT, NULL, 0u, LV_AT0_CONTEXT, &diag);
        m6b_check(&g, "torn.open", err == LV_OK, "err=%d", (int)err);
        for (int i = 0; i < 3 && err == LV_OK; i++) {
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_append_log(st, 100, LV_LOG_KIND_INTENT, m6b_op_id((uint64_t)(i + 1)),
                                       m6b_cell_id(1, 1), pl[i], strlen(pl[i]),
                                       LV_AT2_MULTI_FILE, &lr, &diag);
            m6b_check(&g, i == 0 ? "torn.append1" : (i == 1 ? "torn.append2" : "torn.append3"),
                      err == LV_OK && lr.sequence == (uint64_t)(i + 1), "err=%d seq=%llu",
                      (int)err, (unsigned long long)lr.sequence);
        }
        err = ops->close(st, &diag);
        st = NULL;
        {
            char seg[900];
            size_t fsize = 0, off = 0;
            int found = m6b_find_file_content(rootT, "TORN-PAYLOAD-THREE-xxxx", seg,
                                               sizeof(seg), &fsize, &off) == 0;
            m6b_check(&g, "torn.segment_found", found, "journal segment containing 3rd record");
            if (found) {
                size_t keep = fsize - 7u;
                m6b_check(&g, "torn.truncate_external", m6b_file_truncate(seg, keep) == 0,
                          "truncated %s from %zu to %zu", seg, fsize, keep);
            }
        }
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&st, rootT, NULL, 0u, LV_AT0_CONTEXT, &diag);
        m6b_check(&g, "torn.reopen", err == LV_OK, "err=%d", (int)err);
        if (err == LV_OK) {
            lv_log_record recs[8];
            uint8_t pbuf[256];
            lv_store_log_scan_result sr;
            memset(&diag, 0, sizeof(diag));
            memset(&sr, 0, sizeof(sr));
            err = m6b_store_scan_log(st, 100, 0, recs, 8, pbuf, sizeof(pbuf), &sr, &diag);
            m6b_check(&g, "torn.scan_flag",
                      err == LV_OK && (sr.flags & LV_STORE_LOG_SCAN_FLAG_TORN_TAIL) != 0 &&
                      sr.torn_tail_bytes > 0 && sr.records_read == 2,
                      "err=%d flags=0x%x torn_bytes=%llu n=%u", (int)err, sr.flags,
                      (unsigned long long)sr.torn_tail_bytes, sr.records_read);
            m6b_check(&g, "torn.complete_records_returned",
                      err == LV_OK && sr.records_read == 2 &&
                      recs[0].payload.len == strlen(pl[0]) &&
                      memcmp(recs[0].payload.ptr, pl[0], recs[0].payload.len) == 0 &&
                      recs[1].payload.len == strlen(pl[1]) &&
                      memcmp(recs[1].payload.ptr, pl[1], recs[1].payload.len) == 0,
                      "first two complete records preserved");
            m6b_check(&g, "torn.torn_record_not_returned",
                      err == LV_OK && recs[0].sequence == 1 && recs[1].sequence == 2,
                      "torn record not returned as complete");
            err = ops->close(st, &diag);
            st = NULL;
        }
    }

    /* ================= storeM: mid-stream corruption ================= */
    {
        const char *pl[4] = {"CORRUPT-PAYLOAD-ONE-11", "CORRUPT-PAYLOAD-TWO-22",
                             "CORRUPT-PAYLOAD-THREE-33", "CORRUPT-PAYLOAD-FOUR-44"};
        lv_store_log_append_result lr;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&sm, rootM, NULL, 0u, LV_AT0_CONTEXT, &diag);
        for (int i = 0; i < 4 && err == LV_OK; i++) {
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_append_log(sm, 101, LV_LOG_KIND_INTENT, m6b_op_id((uint64_t)(i + 1)),
                                       m6b_cell_id(1, 1), pl[i], strlen(pl[i]),
                                       LV_AT2_MULTI_FILE, &lr, &diag);
        }
        m6b_check(&g, "corrupt.setup", err == LV_OK, "append 4 err=%d", (int)err);
        (void)ops->close(sm, &diag);
        sm = NULL;
        {
            char seg[900];
            size_t fsize = 0, off = 0;
            int found = m6b_find_file_content(rootM, "CORRUPT-PAYLOAD-TWO-22", seg,
                                               sizeof(seg), &fsize, &off) == 0;
            m6b_check(&g, "corrupt.segment_found", found, "journal segment containing 2nd record");
            if (found) {
                m6b_check(&g, "corrupt.flip_external",
                          m6b_file_flip_byte(seg, off + 8u) == 0,
                          "flipped payload byte at %zu in %s", off + 8u, seg);
            }
        }
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&sm, rootM, NULL, 0u, LV_AT0_CONTEXT, &diag);
        if (err == LV_OK) {
            lv_log_record recs[8];
            uint8_t pbuf[256];
            lv_store_log_scan_result sr;
            memset(&diag, 0, sizeof(diag));
            memset(&sr, 0, sizeof(sr));
            err = m6b_store_scan_log(sm, 101, 0, recs, 8, pbuf, sizeof(pbuf), &sr, &diag);
            ck_err("corrupt.scan_rejected", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_TYPE_MISMATCH, "log.corrupt");
            m6b_check(&g, "corrupt.offset_reported", sr.corrupt_offset > 0,
                      "corrupt_offset=%llu", (unsigned long long)sr.corrupt_offset);
            (void)ops->close(sm, &diag);
            sm = NULL;
        } else {
            m6b_blocked(&g, "corrupt.reopen", "reopen failed err=%d", (int)err);
        }
    }

    /* ================= storeK: archival ================= */
    {
        lv_store_log_append_result lr;
        char big[20000];
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&sk, rootK, NULL, 0u, LV_AT0_CONTEXT, &diag);
        m6b_check(&g, "archive.open", err == LV_OK, "err=%d", (int)err);
        /* 5 x ~20KB records: local segment roll at 64KiB -> seg1 holds seq 1..3,
           seg2 holds seq 4..5. Archive boundaries are segment ends. */
        for (int i = 0; i < 5 && err == LV_OK; i++) {
            memset(big, 0, sizeof(big));
            (void)snprintf(big, sizeof(big), "ARCHIVE-REC-%d-", i + 1);
            memset(big + strlen(big), 'A' + i, sizeof(big) - strlen(big));
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_append_log(sk, 50, LV_LOG_KIND_INTENT, m6b_op_id((uint64_t)(i + 1)),
                                       m6b_cell_id(1, 1), big, sizeof(big),
                                       LV_AT2_MULTI_FILE, &lr, &diag);
            if (i == 0) m6b_check(&g, "archive.setup.seq1", err == LV_OK, "err=%d", (int)err);
        }
        m6b_check(&g, "archive.setup", err == LV_OK, "append 5 err=%d", (int)err);
        {
            lv_store_archive_item item;
            lv_store_archive_request req;
            lv_store_archive_result ar;
            memset(&item, 0, sizeof(item));
            item.struct_size = (uint32_t)sizeof(item);
            item.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED;
            item.area = LV_STORE_AREA_JOURNAL;
            item.writer_id = 50;
            item.through_sequence = 3; /* end of seg1 */
            item.evidence_ref = 0xAAA1ull;
            memset(&req, 0, sizeof(req));
            req.struct_size = (uint32_t)sizeof(req);
            req.archive_name = "arch-001";
            req.item_count = 1;
            req.items = &item;
            req.required_durability = LV_AT2_MULTI_FILE;
            memset(&ar, 0, sizeof(ar));
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            m6b_check(&g, "archive.range1.ok",
                      err == LV_OK && ar.outcome == LV_STORE_OUTCOME_COMPLETED &&
                      ar.persisted == 1 && ar.records_archived == 3 &&
                      ar.items_archived == 1 &&
                      (ar.flags & LV_STORE_ARCHIVE_RESULT_FLAG_SOURCES_RETAINED) != 0 &&
                      !m6bv_digest_is_zero(&ar.archive_digest),
                      "err=%d detail=%s outcome=%u persisted=%u flags=0x%x records=%llu items=%u",
                      (int)err, diag.detail ? diag.detail : "NULL", ar.outcome, ar.persisted,
                      ar.flags, (unsigned long long)ar.records_archived, ar.items_archived);
            {
                lv_log_record recs[8];
                uint8_t *pbuf = (uint8_t *)malloc(5u * 22000u);
                lv_store_log_scan_result sr;
                int ok = pbuf != NULL &&
                         scan_all(sk, 50, recs, 8, pbuf, 5u * 22000u, &sr, &diag);
                m6b_check(&g, "archive.sources_retained", ok && sr.records_read == 5,
                          "source journal still has 5 records (n=%u)", sr.records_read);
                free(pbuf);
            }
            {
                char af[900];
                size_t asz = 0;
                int found = m6b_find_file(rootK, "arch-001", af, sizeof(af), &asz) == 0;
                m6b_check(&g, "archive.output_exists", found && asz > 0,
                          "archive unit present under root (%s size=%zu)", af, asz);
            }
            /* re-archiving same boundary: empty coverage -> archive_empty */
            req.archive_name = "arch-002";
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            {
                int ok = err == LV_E_OUT_OF_SCOPE && diag.reason == LV_REASON_OUT_OF_SCOPE &&
                         diag.detail != NULL &&
                         (strcmp(diag.detail, "store.archive_empty") == 0 ||
                          strcmp(diag.detail, "store.archive_overlap") == 0);
                char mbuf[420];
                m6b_fmt_diag(&diag, err, mbuf, sizeof(mbuf));
                m6b_check(&g, "archive.repeat_rejected", ok,
                          "got %s; want archive_empty/overlap", mbuf);
            }
            /* remaining range 4..5 (seg2 end) */
            item.through_sequence = 5;
            req.archive_name = "arch-003";
            memset(&ar, 0, sizeof(ar));
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            m6b_check(&g, "archive.range2.ok",
                      err == LV_OK && ar.records_archived == 2 &&
                      (ar.flags & LV_STORE_ARCHIVE_RESULT_FLAG_SOURCES_RETAINED) != 0,
                      "err=%d detail=%s records=%llu", (int)err,
                      diag.detail ? diag.detail : "NULL",
                      (unsigned long long)ar.records_archived);
        }
        /* unsettled / active / pending / zero-throughput */
        {
            lv_store_archive_item item;
            lv_store_archive_request req;
            lv_store_archive_result ar;
            lv_store_log_append_result lr2;
            for (int i = 0; i < 2; i++) {
                char payload[48];
                (void)snprintf(payload, sizeof(payload), "UNSETTLED-REC-%d", i + 1);
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_append_log(sk, 51, LV_LOG_KIND_INTENT, m6b_op_id((uint64_t)(i + 1)),
                                           m6b_cell_id(1, 1), payload, strlen(payload),
                                           LV_AT2_MULTI_FILE, &lr2, &diag);
            }
            memset(&item, 0, sizeof(item));
            item.struct_size = (uint32_t)sizeof(item);
            item.area = LV_STORE_AREA_JOURNAL;
            item.writer_id = 51;
            item.through_sequence = 2;
            item.evidence_ref = 0xBBB2ull;
            memset(&req, 0, sizeof(req));
            req.struct_size = (uint32_t)sizeof(req);
            req.archive_name = "arch-unsettled";
            req.item_count = 1;
            req.items = &item;
            req.required_durability = LV_AT2_MULTI_FILE;
            item.flags = 0; /* missing SETTLED */
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            ck_err("archive.unsettled_rejected", err, &diag, LV_E_NOT_READY,
                   LV_REASON_NOT_READY, "store.archive_unsettled");
            item.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED | LV_STORE_ARCHIVE_ITEM_FLAG_ACTIVE;
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            ck_err("archive.active_rejected", err, &diag, LV_E_NOT_READY,
                   LV_REASON_NOT_READY, "store.archive_active");
            item.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED | LV_STORE_ARCHIVE_ITEM_FLAG_PENDING;
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            ck_err("archive.pending_rejected", err, &diag, LV_E_NOT_READY,
                   LV_REASON_NOT_READY, "store.archive_unsettled");
            item.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED;
            req.archive_name = "arch-unsettled-ok";
            memset(&ar, 0, sizeof(ar));
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            m6b_check(&g, "archive.settled_after_unsettled_ok",
                      err == LV_OK && ar.records_archived == 2,
                      "err=%d detail=%s records=%llu", (int)err,
                      diag.detail ? diag.detail : "NULL",
                      (unsigned long long)ar.records_archived);
        }
        {
            /* zero-throughput item -> archive_empty */
            lv_store_archive_item item;
            lv_store_archive_request req;
            lv_store_archive_result ar;
            memset(&item, 0, sizeof(item));
            item.struct_size = (uint32_t)sizeof(item);
            item.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED;
            item.area = LV_STORE_AREA_JOURNAL;
            item.writer_id = 53;
            item.through_sequence = 0;
            item.evidence_ref = 1;
            memset(&req, 0, sizeof(req));
            req.struct_size = (uint32_t)sizeof(req);
            req.archive_name = "arch-empty";
            req.item_count = 1;
            req.items = &item;
            req.required_durability = LV_AT2_MULTI_FILE;
            memset(&ar, 0, sizeof(ar));
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            ck_err_detail_in("archive.empty_rejected", err, &diag, LV_E_OUT_OF_SCOPE,
                             "store.archive_empty", NULL);
        }
        {
            /* artifact object archive item */
            lv_store_write_result w;
            lv_store_archive_item item;
            lv_store_archive_request req;
            lv_store_archive_result ar;
            uint8_t buf[32];
            size_t olen = 0;
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_publish(sk, LV_STORE_AREA_ARTIFACT_DEV, "objns", "art1.bin",
                                    "artifact-one", 12, NULL, LV_AT0_CONTEXT, &w, &diag);
            m6b_check(&g, "archive.object.publish", err == LV_OK, "publish err=%d", (int)err);
            memset(&item, 0, sizeof(item));
            item.struct_size = (uint32_t)sizeof(item);
            item.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED;
            item.area = LV_STORE_AREA_ARTIFACT_DEV;
            item.namespace = "objns";
            item.name = "art1.bin";
            item.evidence_ref = 0xCCC3ull;
            memset(&req, 0, sizeof(req));
            req.struct_size = (uint32_t)sizeof(req);
            req.archive_name = "arch-object";
            req.item_count = 1;
            req.items = &item;
            req.required_durability = LV_AT1_ATOMIC_REPLACE;
            memset(&ar, 0, sizeof(ar));
            memset(&diag, 0, sizeof(diag));
            err = ops->archive(sk, &req, &ar, &diag);
            m6b_check(&g, "archive.object.ok",
                      err == LV_OK && ar.items_archived == 1 &&
                      (ar.flags & LV_STORE_ARCHIVE_RESULT_FLAG_SOURCES_RETAINED) != 0,
                      "err=%d detail=%s items=%u outcome=%u flags=0x%x", (int)err,
                      diag.detail ? diag.detail : "NULL", ar.items_archived, ar.outcome,
                      ar.flags);
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_read(sk, LV_STORE_AREA_ARTIFACT_DEV, "objns", "art1.bin", NULL,
                                 NULL, buf, sizeof(buf), &olen, NULL, &diag);
            m6b_check(&g, "archive.object.source_retained",
                      err == LV_OK && olen == 12 && memcmp(buf, "artifact-one", 12) == 0,
                      "source object retained after archive");
        }
        (void)ops->close(sk, &diag);
        sk = NULL;
    }

    /* ================= storeC: corrupt cache entry ================= */
    {
        static const char cp[] = "CACHE-CORRUPT-TARGET-55aa";
        uint64_t f = m6bv_fnv1a64(cp, strlen(cp));
        lv_store_write_result w;
        uint8_t cbuf[64];
        size_t clen = 0;
        lv_cache_info ci;
        char cf[900];
        size_t csize = 0, off = 0;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&sc, rootC, NULL, 0u, LV_AT0_CONTEXT, &diag);
        err = m6b_store_cache_put(sc, 0x2002, 3, 0xBB66, 0x88, cp, strlen(cp),
                                  LV_AT1_ATOMIC_REPLACE, &w, &diag);
        m6b_check(&g, "cachecorrupt.setup", err == LV_OK, "put err=%d", (int)err);
        (void)ops->close(sc, &diag);
        sc = NULL;
        int found = m6b_find_file_content(rootC, cp, cf, sizeof(cf), &csize, &off) == 0;
        m6b_check(&g, "cachecorrupt.file_found", found, "cache file containing payload");
        if (found) {
            m6b_check(&g, "cachecorrupt.flip", m6b_file_flip_byte(cf, off + 5u) == 0,
                      "flipped cache payload byte at %zu in %s", off + 5u, cf);
        }
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&sc, rootC, NULL, 0u, LV_AT0_CONTEXT, &diag);
        if (err == LV_OK) {
            memset(&diag, 0, sizeof(diag));
            memset(&ci, 0, sizeof(ci));
            err = m6b_store_cache_get(sc, 0x2002, 3, 0xBB66, f, 0x88, cbuf, sizeof(cbuf),
                                      &clen, &ci, &diag);
            ck_err_detail_in("cachecorrupt.get_rejected", err, &diag, LV_E_TYPE_MISMATCH,
                             "cache.corrupt", "store.corrupt");
            {
                lv_cache_key key;
                lv_cache_info vi;
                memset(&key, 0, sizeof(key));
                key.struct_size = (uint32_t)sizeof(key);
                key.representation_version = LVMPS_CACHE_REPRESENTATION_V1;
                key.type_id = 0x2002; key.type_version = 3; key.content_hash = 0xBB66;
                key.cache_digest = f; key.created_by = 0x88;
                memset(&vi, 0, sizeof(vi));
                memset(&diag, 0, sizeof(diag));
                err = ops->cache_verify(sc, &key, &vi, &diag);
                ck_err_detail_in("cachecorrupt.verify_rejected", err, &diag,
                                 LV_E_TYPE_MISMATCH, "cache.corrupt", "store.corrupt");
            }
            (void)ops->close(sc, &diag);
        } else {
            m6b_blocked(&g, "cachecorrupt.reopen", "reopen err=%d", (int)err);
        }
    }

    if (sa != NULL) (void)ops->close(sa, &diag);
    (void)m6b_scratch_rm(base);
    return m6b_finish(&g);
}