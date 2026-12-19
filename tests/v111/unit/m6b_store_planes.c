/* M6b store unit test B: journal, cache, snapshots, key bindings, archive,
 * instance registration (D-3) and opaque retirement objects (D-4 store side). */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>
#include <lvmps/kernel/git.h>

#include "../../src/v111/internal/store/store_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern const lv_store_ops *lvmps_store_ops_v1(void);

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static char g_root[512];

static void make_root(const char *tag)
{
    snprintf(g_root, sizeof(g_root), "/var/tmp/lvmps-m6b-planes-%s-XXXXXX", tag);
    CHECK(mkdtemp(g_root) != NULL);
}

static void cleanup_root(void)
{
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_root);
    if (system(cmd) != 0) {
        fprintf(stderr, "warning: cleanup failed\n");
    }
}

static lv_store *open_store(const lv_store_ops *ops, uint32_t flags,
                            uint32_t required, lv_diag *diag)
{
    lv_store_open_config cfg;
    lv_store *store = NULL;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = sizeof(cfg);
    cfg.flags = flags;
    cfg.root_path = g_root;
    cfg.required_durability = required;
    CHECK(ops->open(&cfg, &store, diag) == LV_OK);
    return store;
}

/* ---- minimal valid M2 snapshot container (opaque payload for the store) ---- */
static size_t build_snapshot(uint64_t gen, const char *payload,
                             uint8_t *out, size_t cap)
{
    size_t plen = strlen(payload);
    uint32_t v32;
    uint64_t v64;
    uint64_t h;
    size_t i;

    CHECK(cap >= 64u + plen);
    memset(out, 0, 64u + plen);
    memcpy(out, "LVMPS-TS", 8u);
    v32 = LVMPS_TYPE_SNAPSHOT_FORMAT_V1;
    memcpy(out + 8, &v32, 4u);
    v32 = LVMPS_TYPE_SNAPSHOT_SCHEMA_V1;
    memcpy(out + 12, &v32, 4u);
    v32 = LVMPS_TYPE_CONTRACT_VERSION;
    memcpy(out + 16, &v32, 4u);
    v64 = gen;
    memcpy(out + 24, &v64, 8u);
    v32 = 1u;
    memcpy(out + 32, &v32, 4u); /* checker_count (not interpreted by store) */
    memcpy(out + 36, &v32, 4u); /* type_count */
    v64 = plen;
    memcpy(out + 40, &v64, 8u);
    memcpy(out + 64, payload, plen);
    h = lvmps_fnv1a64(out + 64, plen);
    memcpy(out + 48, &h, 8u);
    h = lvmps_fnv1a64(out, 56u);
    {
        uint8_t tmp[64];
        uint64_t hh = 14695981039346656037ull;
        memcpy(tmp, out, 56u);
        for (i = 0u; i < 56u; ++i) {
            hh ^= tmp[i];
            hh *= 1099511628211ull;
        }
        for (i = 0u; i < plen; ++i) {
            hh ^= (uint8_t)payload[i];
            hh *= 1099511628211ull;
        }
        h = hh;
    }
    memcpy(out + 56, &h, 8u);
    (void)i;
    return 64u + plen;
}

static lv_binding_record make_disposal(uint64_t gen, uint64_t issued,
                                       uint64_t expires, uint64_t boot_gen,
                                       uint32_t flags)
{
    lv_binding_record r;
    memset(&r, 0, sizeof(r));
    r.struct_size = sizeof(r);
    r.kind = LV_BINDING_KIND_DISPOSAL_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.flags = flags;
    r.key.scope = LV_BINDING_SCOPE_DOMAIN;
    r.key.realm = 11u;
    r.key.domain = 22u;
    r.record_generation = gen;
    r.content_hash = 0u;
    r.issued_at_ns = issued;
    r.expires_at_ns = expires;
    r.boot_generation = boot_gen;
    r.u.disposal.disposal_kind = LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r.u.disposal.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r.u.disposal.issuer_id_hash = 0x1234u;
    return r;
}

static void append_rec(const lv_store_ops *ops, lv_store *st, uint64_t writer,
                       uint64_t kind, const char *payload, size_t plen,
                       uint32_t required, lv_store_log_append_result *res,
                       lv_diag *diag)
{
    lv_store_log_append ap;
    memset(&ap, 0, sizeof(ap));
    ap.struct_size = sizeof(ap);
    ap.writer_id = writer;
    ap.kind = (uint32_t)kind;
    ap.op.issuance_domain = 1u;
    ap.op.boot_generation = 2u;
    ap.op.sequence = 3u;
    ap.subject.realm = 4u;
    ap.subject.instance = 5u;
    ap.subject.generation = 6u;
    ap.payload.ptr = (const uint8_t *)payload;
    ap.payload.len = plen;
    ap.required_durability = required;
    memset(res, 0, sizeof(*res));
    CHECK(ops->append_log(st, &ap, res, diag) == LV_OK);
}

int main(void)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_diag diag;
    lv_store *st;
    lv_store_log_append_result lr;
    lv_store_log_scan scan;
    lv_store_log_scan_result sr;
    lv_log_record recs[8];
    uint8_t pbuf[128 * 1024];
    char big[40000];
    uint8_t buf[512];
    int i;

    memset(big, 'A', sizeof(big));

    /* ============================ journal ============================ */
    make_root("journal");
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    append_rec(ops, st, 0x11u, LV_LOG_KIND_INTENT, big, sizeof(big),
               LV_AT1_ATOMIC_REPLACE, &lr, &diag);
    CHECK(lr.sequence == 1u && lr.segment_id == 1u && lr.persisted == 1u);
    CHECK(lr.achieved_durability == LV_AT1_ATOMIC_REPLACE && lr.checksum != 0u);
    append_rec(ops, st, 0x11u, LV_LOG_KIND_OBSERVATION, big, sizeof(big),
               LV_AT1_ATOMIC_REPLACE, &lr, &diag);
    if (!(lr.sequence == 2u && lr.segment_id == 2u)) fprintf(stderr, "r2 seq=%llu seg=%llu off=%llu\n", (unsigned long long)lr.sequence, (unsigned long long)lr.segment_id, (unsigned long long)lr.segment_offset);
    CHECK(lr.sequence == 2u && lr.segment_id == 2u);
    append_rec(ops, st, 0x11u, LV_LOG_KIND_CLOSEOUT, "tail", 4u,
               LV_AT1_ATOMIC_REPLACE, &lr, &diag);
    CHECK(lr.sequence == 3u && lr.segment_id == 2u);
    /* AT3/AT4 for the journal are rejected; AT0 completes non-durably only on
     * an AT0 store (persistent store upgrades to AT1). */
    {
        lv_store_log_append ap;
        memset(&ap, 0, sizeof(ap));
        ap.struct_size = sizeof(ap);
        ap.writer_id = 0x11u;
        ap.kind = LV_LOG_KIND_OBSERVATION;
        ap.required_durability = LV_AT3_REPO_COMMIT;
        CHECK(ops->append_log(st, &ap, &lr, &diag) == LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_DURABILITY) == 0);
    }
    /* scan all */
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.out_records = recs;
    scan.record_cap = 8u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK);
    CHECK(sr.records_read == 3u && sr.payload_bytes == 80004u);
    CHECK(sr.flags == LV_STORE_LOG_SCAN_FLAG_NONE);
    CHECK(recs[0].sequence == 1u && recs[1].sequence == 2u && recs[2].sequence == 3u);
    CHECK(recs[2].payload.len == 4u && memcmp(recs[2].payload.ptr, "tail", 4) == 0);
    CHECK(recs[0].kind == LV_LOG_KIND_INTENT && recs[2].kind == LV_LOG_KIND_CLOSEOUT);
    CHECK(recs[0].writer_id == 0x11u && recs[0].occurred_at.seconds != 0);
    /* pagination by records */
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.out_records = recs;
    scan.record_cap = 2u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK);
    CHECK(sr.records_read == 2u &&
          (sr.flags & LV_STORE_LOG_SCAN_FLAG_HAS_MORE) != 0u);
    CHECK(sr.next_writer_id == 0x11u && sr.next_sequence == 3u);
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.writer_id = sr.next_writer_id;
    scan.from_sequence = sr.next_sequence;
    scan.out_records = recs;
    scan.record_cap = 8u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK);
    CHECK(sr.records_read == 1u && recs[0].sequence == 3u);
    /* from_sequence */
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.writer_id = 0x11u;
    scan.from_sequence = 2u;
    scan.out_records = recs;
    scan.record_cap = 8u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK);
    CHECK(sr.records_read == 2u && recs[0].sequence == 2u);
    /* payload buffer too small: stop with HAS_MORE, no truncated record */
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.out_records = recs;
    scan.record_cap = 8u;
    scan.payload_buf = pbuf;
    scan.payload_cap = 10u;
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK);
    CHECK(sr.records_read == 0u &&
          (sr.flags & LV_STORE_LOG_SCAN_FLAG_HAS_MORE) != 0u &&
          sr.next_sequence == 1u);
    /* unknown writer */
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.writer_id = 0x99u;
    scan.out_records = recs;
    scan.record_cap = 1u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK && sr.records_read == 0u);
    CHECK(ops->close(st, &diag) == LV_OK);

    /* torn tail: append incomplete bytes at the end of the last segment */
    {
        char seg[640];
        FILE *fp;
        uint8_t garbage[20];
        snprintf(seg, sizeof(seg), "%s/journal/w%016llx/seg-%016llx.log", g_root,
                 (unsigned long long)0x11u, (unsigned long long)2u);
        fp = fopen(seg, "ab");
        CHECK(fp != NULL);
        memset(garbage, 0x5A, sizeof(garbage));
        fwrite(garbage, 1u, sizeof(garbage), fp);
        fclose(fp);
    }
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.out_records = recs;
    scan.record_cap = 8u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK);
    CHECK(sr.records_read == 3u);
    CHECK((sr.flags & LV_STORE_LOG_SCAN_FLAG_TORN_TAIL) != 0u);
    CHECK(sr.torn_tail_bytes == 20u && sr.torn_tail_segment == 2u);
    /* append refuses while a torn tail exists */
    {
        lv_store_log_append ap;
        memset(&ap, 0, sizeof(ap));
        ap.struct_size = sizeof(ap);
        ap.writer_id = 0x11u;
        ap.kind = LV_LOG_KIND_OBSERVATION;
        ap.required_durability = LV_AT1_ATOMIC_REPLACE;
        CHECK(ops->append_log(st, &ap, &lr, &diag) == LV_E_TYPE_MISMATCH &&
              diag.reason == LV_REASON_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_LOG_CORRUPT) == 0);
    }
    CHECK(ops->close(st, &diag) == LV_OK);
    /* reopen with RECOVER: incomplete trailing bytes are discarded as a whole */
    st = open_store(ops, LV_STORE_OPEN_FLAG_RECOVER, LV_AT3_REPO_COMMIT, &diag);
    {
        lv_store_info info;
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(ops->info(st, &info, &diag) == LV_OK);
        CHECK((info.flags & LV_STORE_INFO_FLAG_RECOVERY_SCAN) != 0u);
    }
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.out_records = recs;
    scan.record_cap = 8u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK);
    CHECK(sr.records_read == 3u &&
          (sr.flags & LV_STORE_LOG_SCAN_FLAG_TORN_TAIL) == 0u);
    append_rec(ops, st, 0x11u, LV_LOG_KIND_OBSERVATION, "after", 5u,
               LV_AT1_ATOMIC_REPLACE, &lr, &diag);
    CHECK(lr.sequence == 4u);
    CHECK(ops->close(st, &diag) == LV_OK);
    cleanup_root();

    /* mid-stream corruption is a hard error (never skipped) */
    make_root("corrupt");
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    append_rec(ops, st, 0x22u, LV_LOG_KIND_INTENT, "record-one", 10u,
               LV_AT1_ATOMIC_REPLACE, &lr, &diag);
    append_rec(ops, st, 0x22u, LV_LOG_KIND_CLOSEOUT, "record-two", 10u,
               LV_AT1_ATOMIC_REPLACE, &lr, &diag);
    CHECK(ops->close(st, &diag) == LV_OK);
    {
        char seg[640];
        FILE *fp;
        long pos;
        int ch;
        snprintf(seg, sizeof(seg), "%s/journal/w%016llx/seg-%016llx.log", g_root,
                 (unsigned long long)0x22u, (unsigned long long)1u);
        fp = fopen(seg, "r+b");
        CHECK(fp != NULL);
        pos = 144 + 3; /* inside the first payload */
        CHECK(fseek(fp, pos, SEEK_SET) == 0);
        ch = fgetc(fp);
        CHECK(ch != EOF);
        CHECK(fseek(fp, pos, SEEK_SET) == 0);
        fputc(ch ^ 0xFF, fp);
        fclose(fp);
    }
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.out_records = recs;
    scan.record_cap = 8u;
    scan.payload_buf = pbuf;
    scan.payload_cap = sizeof(pbuf);
    memset(&sr, 0, sizeof(sr));
    CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_E_TYPE_MISMATCH &&
          diag.reason == LV_REASON_TYPE_MISMATCH &&
          strcmp(diag.detail, LVMPS_STORE_DETAIL_LOG_CORRUPT) == 0);
    CHECK(sr.corrupt_offset == 0u);
    CHECK(ops->close(st, &diag) == LV_OK);
    cleanup_root();

    /* ============================= cache ============================= */
    make_root("cache");
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    {
        lv_cache_key key;
        lv_store_cache_put cp;
        lv_store_write_result wres;
        lv_cache_info cinfo;
        lv_store_cache_evict ev;
        lv_bytes_out bout;
        const char *payload = "cache-data-1";
        uint64_t fnv;
        memset(&key, 0, sizeof(key));
        key.struct_size = sizeof(key);
        key.representation_version = LVMPS_CACHE_REPRESENTATION_V1;
        key.type_id = 7u;
        key.type_version = 2u;
        key.content_hash = 0xabcdu;
        key.created_by = 9u;
        fnv = lvmps_fnv1a64(payload, strlen(payload));
        key.cache_digest = fnv;
        memset(&cp, 0, sizeof(cp));
        cp.struct_size = sizeof(cp);
        cp.required_durability = LV_AT1_ATOMIC_REPLACE;
        cp.key = key;
        cp.payload.ptr = (const uint8_t *)payload;
        cp.payload.len = strlen(payload);
        CHECK(ops->cache_put(st, &cp, &wres, &diag) == LV_OK);
        CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED && wres.persisted == 1u);
        CHECK(wres.size == strlen(payload));
        /* idempotent */
        CHECK(ops->cache_put(st, &cp, &wres, &diag) == LV_OK);
        /* wrong cache_digest for payload is rejected */
        cp.key.cache_digest = fnv ^ 1u;
        CHECK(ops->cache_put(st, &cp, &wres, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_CACHE_CORRUPT) == 0);
        cp.key.cache_digest = fnv;
        memset(&bout, 0, sizeof(bout));
        bout.buf = buf;
        bout.cap = sizeof(buf);
        memset(&cinfo, 0, sizeof(cinfo));
        CHECK(ops->cache_get(st, &key, &bout, &cinfo, &diag) == LV_OK);
        CHECK(bout.len == strlen(payload) &&
              memcmp(buf, payload, bout.len) == 0);
        CHECK(cinfo.payload_len == strlen(payload));
        CHECK(ops->cache_verify(st, &key, NULL, &diag) == LV_OK);
        /* missing key -> cache.missing */
        {
            lv_cache_key k2 = key;
            k2.created_by = 10u;
            CHECK(ops->cache_get(st, &k2, &bout, &cinfo, &diag) == LV_E_NOT_READY &&
                  diag.reason == LV_REASON_NOT_READY &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_CACHE_MISSING) == 0);
        }
        /* list + insufficient cap */
        {
            lv_cache_info list[2];
            uint32_t total = 0u;
            CHECK(ops->cache_list(st, list, 0u, &total, &diag) == LV_E_ARENA_FULL &&
                  total == 1u);
            CHECK(ops->cache_list(st, list, 2u, &total, &diag) == LV_OK &&
                  total == 1u);
            CHECK(list[0].key.type_id == 7u);
        }
        /* evict is idempotent and only touches the cache */
        memset(&ev, 0, sizeof(ev));
        ev.struct_size = sizeof(ev);
        ev.key = key;
        CHECK(ops->cache_evict(st, &ev, &wres, &diag) == LV_OK);
        CHECK(wres.revision == 1u);
        CHECK(ops->cache_evict(st, &ev, &wres, &diag) == LV_OK);
        CHECK(wres.revision == 0u);
        CHECK(ops->cache_get(st, &key, &bout, &cinfo, &diag) == LV_E_NOT_READY);
        /* corrupt entry: tamper payload after re-put */
        CHECK(ops->cache_put(st, &cp, &wres, &diag) == LV_OK);
        {
            char path[700];
            FILE *fp;
            long pos;
            int ch;
            snprintf(path, sizeof(path),
                     "%s/cache/%08x-%016llx-%016llx-%016llx-%016llx-%016llx.entry",
                     g_root, (unsigned)key.representation_version,
                     (unsigned long long)key.type_id,
                     (unsigned long long)key.type_version,
                     (unsigned long long)key.content_hash,
                     (unsigned long long)key.cache_digest,
                     (unsigned long long)key.created_by);
            fp = fopen(path, "r+b");
            CHECK(fp != NULL);
            pos = 128 + 2;
            CHECK(fseek(fp, pos, SEEK_SET) == 0);
            ch = fgetc(fp);
            CHECK(fseek(fp, pos, SEEK_SET) == 0);
            fputc(ch ^ 0x7F, fp);
            fclose(fp);
        }
        CHECK(ops->cache_get(st, &key, &bout, &cinfo, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_CACHE_CORRUPT) == 0);
        CHECK(ops->cache_verify(st, &key, NULL, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_CACHE_CORRUPT) == 0);
        CHECK(ops->cache_put(st, &cp, &wres, &diag) == LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_CACHE_CORRUPT) == 0);
    }
    CHECK(ops->close(st, &diag) == LV_OK);
    cleanup_root();

    /* ============================ snapshots ============================ */
    make_root("snap");
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    {
        uint8_t s1[256];
        uint8_t s2[256];
        size_t l1 = build_snapshot(1u, "snap-one", s1, sizeof(s1));
        size_t l2 = build_snapshot(2u, "snap-two", s2, sizeof(s2));
        lv_store_type_snapshot_put sp;
        lv_store_write_result wres;
        lv_store_type_snapshot_record recs2[4];
        lv_store_type_snapshot_record r;
        lv_store_type_snapshot_get get;
        lv_bytes_out bout;
        uint32_t total = 0u;
        lv_git_oid commit1;
        lv_git_oid commit2;

        memset(&sp, 0, sizeof(sp));
        sp.struct_size = sizeof(sp);
        sp.bytes.ptr = s1;
        sp.bytes.len = l1;
        sp.required_durability = LV_AT3_REPO_COMMIT;
        CHECK(ops->put_type_snapshot(st, &sp, &wres, &diag) == LV_OK);
        CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED && wres.persisted == 1u);
        CHECK(wres.revision == 1u && strlen(wres.commit.hex) == 40u);
        commit1 = wres.commit;
        /* idempotent returns the same commit */
        CHECK(ops->put_type_snapshot(st, &sp, &wres, &diag) == LV_OK);
        CHECK(strcmp(wres.commit.hex, commit1.hex) == 0);
        /* same generation, different bytes -> snapshot.conflict */
        {
            uint8_t s1b[256];
            size_t l1b = build_snapshot(1u, "snap-XXX", s1b, sizeof(s1b));
            lv_store_type_snapshot_put spb = sp;
            spb.bytes.ptr = s1b;
            spb.bytes.len = l1b;
            CHECK(ops->put_type_snapshot(st, &spb, &wres, &diag) ==
                  LV_E_TYPE_MISMATCH && diag.reason == LV_REASON_VERSION_MISMATCH &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_SNAPSHOT_CONFLICT) == 0);
            CHECK(wres.outcome == LV_STORE_OUTCOME_NOT_PUBLISHED);
        }
        /* append generation 2 */
        sp.bytes.ptr = s2;
        sp.bytes.len = l2;
        CHECK(ops->put_type_snapshot(st, &sp, &wres, &diag) == LV_OK);
        CHECK(wres.revision == 2u);
        commit2 = wres.commit;
        /* older generation not already present -> snapshot.regression */
        {
            uint8_t s0[256];
            size_t l0 = build_snapshot(0u, "zero", s0, sizeof(s0));
            lv_store_type_snapshot_put sp0 = sp;
            /* generation 0 is rejected as malformed before regression */
            sp0.bytes.ptr = s0;
            sp0.bytes.len = l0;
            CHECK(ops->put_type_snapshot(st, &sp0, &wres, &diag) ==
                  LV_E_TYPE_MISMATCH &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_SNAPSHOT_MALFORMED) == 0);
        }
        /* get by generation / hash / latest */
        memset(&get, 0, sizeof(get));
        get.struct_size = sizeof(get);
        get.selector = LV_STORE_SNAPSHOT_SELECT_GENERATION;
        get.generation = 1u;
        bout.buf = buf;
        bout.cap = sizeof(buf);
        memset(&r, 0, sizeof(r));
        CHECK(ops->get_type_snapshot(st, &get, &bout, &r, &diag) == LV_OK);
        CHECK(bout.len == l1 && memcmp(buf, s1, l1) == 0 && r.generation == 1u);
        CHECK(strcmp(r.commit.hex, commit2.hex) == 0); /* head commit containing it */
        {
            uint64_t hash2;
            uint8_t s2_check[256];
            size_t lc = build_snapshot(2u, "snap-two", s2_check, sizeof(s2_check));
            (void)lc;
            memcpy(&hash2, s2 + 56, 8u);
            memset(&get, 0, sizeof(get));
            get.struct_size = sizeof(get);
            get.selector = LV_STORE_SNAPSHOT_SELECT_HASH;
            get.snapshot_hash = hash2;
            bout.buf = buf;
            bout.cap = sizeof(buf);
            CHECK(ops->get_type_snapshot(st, &get, &bout, &r, &diag) == LV_OK);
            CHECK(r.generation == 2u && bout.len == l2);
        }
        memset(&get, 0, sizeof(get));
        get.struct_size = sizeof(get);
        get.selector = LV_STORE_SNAPSHOT_SELECT_LATEST;
        bout.buf = buf;
        bout.cap = 4u;
        CHECK(ops->get_type_snapshot(st, &get, &bout, &r, &diag) == LV_E_ARENA_FULL &&
              bout.len == l2 && r.generation == 2u);
        memset(&get, 0, sizeof(get));
        get.struct_size = sizeof(get);
        get.selector = LV_STORE_SNAPSHOT_SELECT_GENERATION;
        get.generation = 9u;
        bout.cap = sizeof(buf);
        CHECK(ops->get_type_snapshot(st, &get, &bout, &r, &diag) ==
              LV_E_STALE_HANDLE && diag.reason == LV_REASON_HANDLE_STALE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_SNAPSHOT_MISSING) == 0);
        /* list */
        CHECK(ops->list_type_snapshots(st, recs2, 1u, &total, &diag) ==
              LV_E_ARENA_FULL && total == 2u && recs2[0].generation == 1u);
        CHECK(ops->list_type_snapshots(st, recs2, 4u, &total, &diag) == LV_OK &&
              total == 2u && recs2[1].generation == 2u);
        CHECK(recs2[1].content_digest.algorithm == LVMPS_DIGEST_SHA256);
        /* invalid containers are rejected before any commit */
        {
            uint8_t bad[256];
            lv_store_type_snapshot_put badp = sp;
            size_t bl = build_snapshot(5u, "bad-magic", bad, sizeof(bad));
            bad[0] = 'X';
            badp.bytes.ptr = bad;
            badp.bytes.len = bl;
            CHECK(ops->put_type_snapshot(st, &badp, &wres, &diag) ==
                  LV_E_TYPE_MISMATCH &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_SNAPSHOT_MAGIC) == 0);
            bl = build_snapshot(5u, "bad-hash", bad, sizeof(bad));
            bad[64] ^= 1;
            badp.bytes.ptr = bad;
            badp.bytes.len = bl;
            CHECK(ops->put_type_snapshot(st, &badp, &wres, &diag) ==
                  LV_E_TYPE_MISMATCH &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_SNAPSHOT_HASH) == 0);
        }
    }
    CHECK(ops->close(st, &diag) == LV_OK);
    cleanup_root();

    /* ============================ bindings ============================ */
    make_root("bind");
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    {
        lv_binding_record b1 = make_disposal(1u, 10u, 0u, 0u, 0u);
        lv_binding_record b2 = make_disposal(2u, 20u, 0u, 0u, 0u);
        lv_binding_record b1diff = make_disposal(1u, 11u, 0u, 0u, 0u);
        lv_store_write_result wres;
        lv_git_oid c1;
        lv_git_oid c2;
        lv_binding_key key;
        lv_binding_state state;
        lv_binding_record out;
        lv_binding_record list[4];
        uint32_t total = 0u;
        lv_mono_time now;

        memset(&key, 0, sizeof(key));
        key.scope = LV_BINDING_SCOPE_DOMAIN;
        key.realm = 11u;
        key.domain = 22u;

        CHECK(ops->put_binding(st, &b1, LV_AT3_REPO_COMMIT, &wres, &diag) == LV_OK);
        CHECK(wres.outcome == LV_STORE_OUTCOME_COMPLETED && wres.persisted == 1u);
        CHECK(wres.revision == 1u && strlen(wres.commit.hex) == 40u);
        c1 = wres.commit;
        /* idempotent equal generation + identical bytes */
        { lv_err pe = ops->put_binding(st, &b1, LV_AT3_REPO_COMMIT, &wres, &diag); if (pe != LV_OK) fprintf(stderr, "put2 err=%d reason=%s detail=%s\n", (int)pe, lvmps_reason_name(diag.reason), diag.detail?diag.detail:""); }
        if (strcmp(wres.commit.hex, c1.hex) != 0 || wres.revision != 1u) fprintf(stderr, "idem commit=%s c1=%s rev=%llu outcome=%u\n", wres.commit.hex, c1.hex, (unsigned long long)wres.revision, wres.outcome);
        CHECK(strcmp(wres.commit.hex, c1.hex) == 0 && wres.revision == 1u);
        /* equal generation different content -> BINDING_STALE */
        CHECK(ops->put_binding(st, &b1diff, LV_AT3_REPO_COMMIT, &wres, &diag) ==
              LV_E_CONSTRAINT_CHANGED && diag.reason == LV_REASON_BINDING_STALE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_BINDING_GENERATION) == 0);
        /* higher generation appends */
        CHECK(ops->put_binding(st, &b2, LV_AT3_REPO_COMMIT, &wres, &diag) == LV_OK);
        CHECK(wres.revision == 2u);
        c2 = wres.commit;
        /* lower generation -> BINDING_STALE even though it is in history */
        CHECK(ops->put_binding(st, &b1, LV_AT3_REPO_COMMIT, &wres, &diag) ==
              LV_E_CONSTRAINT_CHANGED &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_BINDING_GENERATION) == 0);
        /* get head -> gen 2; anchored at c1 -> gen 1 */
        memset(&out, 0, sizeof(out));
        CHECK(ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &key, NULL,
                               NULL, &state, &out, &diag) == LV_OK);
        CHECK(state == LV_BINDING_STATE_ACTIVE && out.record_generation == 2u);
        CHECK(out.key.realm == 11u && out.u.disposal.issuer_id_hash == 0x1234u);
        memset(&out, 0, sizeof(out));
        CHECK(ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &key, c1.hex,
                               NULL, &state, &out, &diag) == LV_OK);
        CHECK(state == LV_BINDING_STATE_ACTIVE && out.record_generation == 1u);
        /* unknown anchor rejected, never head fallback */
        CHECK(ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &key,
                               "0000000000000000000000000000000000000000",
                               NULL, &state, &out, &diag) == LV_E_STALE_HANDLE);
        /* absent key -> ABSENT, never a default */
        {
            lv_binding_key k2 = key;
            k2.domain = 99u;
            memset(&out, 0xFF, sizeof(out));
            CHECK(ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &k2, NULL,
                                   NULL, &state, &out, &diag) == LV_E_NOT_READY &&
                  diag.reason == LV_REASON_NOT_READY &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_BINDING_ABSENT) == 0);
            CHECK(state == LV_BINDING_STATE_ABSENT);
        }
        /* list */
        CHECK(ops->list_bindings(st, LV_BINDING_KIND_DISPOSAL_BINDING, NULL, list,
                                 4u, &total, &diag) == LV_OK);
        CHECK(total == 1u && list[0].record_generation == 2u);
        CHECK(ops->list_bindings(st, LV_BINDING_KIND_DISPOSAL_BINDING, NULL, list,
                                 0u, &total, &diag) == LV_E_ARENA_FULL && total == 1u);
        /* expired record */
        {
            lv_binding_record b3 = make_disposal(3u, 1u, 100u, 5u, 0u);
            CHECK(ops->put_binding(st, &b3, LV_AT3_REPO_COMMIT, &wres, &diag) == LV_OK);
            now.ns = 50u;
            now.boot_generation = 5u;
            CHECK(ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &key, NULL,
                                   &now, &state, &out, &diag) == LV_OK &&
                  state == LV_BINDING_STATE_ACTIVE);
            now.ns = 200u;
            CHECK(ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &key, NULL,
                                   &now, &state, &out, &diag) == LV_E_LEASE_EXPIRED &&
                  diag.reason == LV_REASON_LEASE_EXPIRED &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_BINDING_EXPIRED) == 0 &&
                  state == LV_BINDING_STATE_EXPIRED && out.record_generation == 3u);
            /* without a clock a time-bound record is reported ACTIVE */
            CHECK(ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &key, NULL,
                                   NULL, &state, &out, &diag) == LV_OK &&
                  state == LV_BINDING_STATE_ACTIVE);
        }
        /* revoked record */
        {
            lv_binding_record b4 = make_disposal(4u, 30u, 0u, 0u,
                                                 LV_BINDING_FLAG_REVOKED);
            CHECK(ops->put_binding(st, &b4, LV_AT3_REPO_COMMIT, &wres, &diag) == LV_OK);
            CHECK(ops->get_binding(st, LV_BINDING_KIND_DISPOSAL_BINDING, &key, NULL,
                                   NULL, &state, &out, &diag) == LV_E_OUT_OF_SCOPE &&
                  diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_BINDING_REVOKED) == 0 &&
                  state == LV_BINDING_STATE_REVOKED);
        }
        /* wrong kind lookup is absent, not a cross-kind match */
        CHECK(ops->get_binding(st, LV_BINDING_KIND_MODE_GRANT, &key, NULL, NULL,
                               &state, &out, &diag) == LV_E_NOT_READY &&
              state == LV_BINDING_STATE_ABSENT);
        (void)c2;
    }
    CHECK(ops->close(st, &diag) == LV_OK);
    cleanup_root();

    /* ============================= archive ============================= */
    make_root("archive");
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    {
        lv_store_archive_item items[2];
        lv_store_archive_request ar;
        lv_store_archive_result ares;
        lv_store_object_spec ospec;
        lv_store_write_result wres;
        const char *payloads[3] = {"a", "bbbb", "ccc"};

        (void)payloads;
        append_rec(ops, st, 0x22u, LV_LOG_KIND_INTENT, "a", 1u,
                   LV_AT1_ATOMIC_REPLACE, &lr, &diag);
        append_rec(ops, st, 0x22u, LV_LOG_KIND_OBSERVATION, big, sizeof(big),
                   LV_AT1_ATOMIC_REPLACE, &lr, &diag);
        append_rec(ops, st, 0x22u, LV_LOG_KIND_CLOSEOUT, big, sizeof(big),
                   LV_AT1_ATOMIC_REPLACE, &lr, &diag);
        /* layout: seq1+seq2 in seg1 (145+40144 <= roll); seq3 rolls to seg2. */
        CHECK(lr.sequence == 3u && lr.segment_id == 2u);

        memset(&items, 0, sizeof(items));
        items[0].struct_size = sizeof(items[0]);
        items[0].flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED;
        items[0].area = LV_STORE_AREA_JOURNAL;
        items[0].writer_id = 0x22u;
        items[0].through_sequence = 1u;
        items[0].evidence_ref = 0x777u;
        memset(&ar, 0, sizeof(ar));
        ar.struct_size = sizeof(ar);
        ar.archive_name = "unit-1";
        ar.item_count = 1u;
        ar.items = items;
        ar.required_durability = LV_AT2_MULTI_FILE;
        memset(&ares, 0, sizeof(ares));
        /* through=1 while seq2 is in the same segment -> active segment refusal */
        CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_NOT_READY &&
              diag.reason == LV_REASON_NOT_READY &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_ARCHIVE_ACTIVE) == 0);
        CHECK(ares.outcome == LV_STORE_OUTCOME_NOT_PUBLISHED);
        /* through=2: seq3 lives in segment 2, so segment 1 is sealed */
        items[0].through_sequence = 2u;
        memset(&ares, 0, sizeof(ares));
        CHECK(ops->archive(st, &ar, &ares, &diag) == LV_OK);
        CHECK(ares.outcome == LV_STORE_OUTCOME_COMPLETED && ares.persisted == 1u);
        CHECK(ares.achieved_durability == LV_AT2_MULTI_FILE);
        CHECK((ares.flags & LV_STORE_ARCHIVE_RESULT_FLAG_SOURCES_RETAINED) != 0u);
        CHECK((ares.flags & LV_STORE_ARCHIVE_RESULT_FLAG_COVERAGE_VERIFIED) != 0u);
        CHECK(ares.items_archived == 1u && ares.records_archived == 2u);
        CHECK(ares.segments_archived == 1u);
        CHECK(ares.archive_digest.algorithm == LVMPS_DIGEST_SHA256);
        {
            char path[700];
            struct stat sst;
            snprintf(path, sizeof(path), "%s/archive/unit-1/manifest.bin", g_root);
            CHECK(stat(path, &sst) == 0 && sst.st_size > 64);
        }
        /* sources remain: scan still sees all records */
        memset(&scan, 0, sizeof(scan));
        scan.struct_size = sizeof(scan);
        scan.writer_id = 0x22u;
        scan.out_records = recs;
        scan.record_cap = 8u;
        scan.payload_buf = pbuf;
        scan.payload_cap = sizeof(pbuf);
        memset(&sr, 0, sizeof(sr));
        CHECK(ops->scan_log(st, &scan, &sr, &diag) == LV_OK && sr.records_read == 3u);
        /* overlap / empty / gap (each attempt uses a fresh archive name so
         * the name-conflict check does not mask the coverage check):
         * through < prev (already archived) -> overlap; through == prev (zero
         * new records) -> empty; through beyond the stream -> gap. */
        items[0].through_sequence = 1u;
        ar.archive_name = "unit-overlap";
        memset(&ares, 0, sizeof(ares));
        CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_ARCHIVE_OVERLAP) == 0);
        items[0].through_sequence = 2u;
        ar.archive_name = "unit-empty";
        CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_ARCHIVE_EMPTY) == 0);
        items[0].through_sequence = 9u;
        ar.archive_name = "unit-gap";
        CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_OUT_OF_SCOPE &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_ARCHIVE_GAP) == 0);
        /* next range 3..3 */
        items[0].through_sequence = 3u;
        ar.archive_name = "unit-2";
        memset(&ares, 0, sizeof(ares));
        CHECK(ops->archive(st, &ar, &ares, &diag) == LV_OK);
        CHECK(ares.records_archived == 1u && ares.segments_archived == 1u);
        /* reusing an archive name is a conflict */
        {
            lv_store_archive_item it2 = items[0];
            it2.through_sequence = 3u;
            ar.archive_name = "unit-2";
            ar.items = &it2;
            CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_TYPE_MISMATCH &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_OBJECT_CONFLICT) == 0);
        }
        /* flags: unsettled / pending / active / structure area */
        {
            lv_store_archive_item bad = items[0];
            bad.through_sequence = 3u;
            ar.items = &bad;
            ar.archive_name = "bad-1";
            bad.flags = LV_STORE_ARCHIVE_ITEM_FLAG_NONE;
            bad.evidence_ref = 1u;
            CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_NOT_READY &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_ARCHIVE_UNSETTLED) == 0);
            bad.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED |
                        LV_STORE_ARCHIVE_ITEM_FLAG_PENDING;
            CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_NOT_READY &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_ARCHIVE_UNSETTLED) == 0);
            bad.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED |
                        LV_STORE_ARCHIVE_ITEM_FLAG_ACTIVE;
            CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_NOT_READY &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_ARCHIVE_ACTIVE) == 0);
            bad.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED;
            bad.area = LV_STORE_AREA_STRUCTURE;
            CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_OUT_OF_SCOPE &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_ARCHIVE_AREA) == 0);
        }
        /* archived artifact item */
        memset(&ospec, 0, sizeof(ospec));
        ospec.struct_size = sizeof(ospec);
        ospec.area = LV_STORE_AREA_ARTIFACT_DEV;
        ospec.name = "obj.bin";
        ospec.data.ptr = (const uint8_t *)"artifact-archive";
        ospec.data.len = 16;
        ospec.required_durability = LV_AT1_ATOMIC_REPLACE;
        CHECK(ops->publish_object(st, &ospec, &wres, &diag) == LV_OK);
        {
            lv_store_archive_item ai;
            memset(&ai, 0, sizeof(ai));
            ai.struct_size = sizeof(ai);
            ai.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED;
            ai.area = LV_STORE_AREA_ARTIFACT_DEV;
            ai.name = "obj.bin";
            ai.evidence_ref = 42u;
            ar.archive_name = "unit-obj";
            ar.items = &ai;
            ar.item_count = 1u;
            memset(&ares, 0, sizeof(ares));
            CHECK(ops->archive(st, &ar, &ares, &diag) == LV_OK);
            CHECK(ares.items_archived == 1u && ares.records_archived == 0u);
            ai.name = "missing.bin";
            ar.archive_name = "unit-obj2";
            CHECK(ops->archive(st, &ar, &ares, &diag) == LV_E_STALE_HANDLE &&
                  strcmp(diag.detail, LVMPS_STORE_DETAIL_OBJECT_MISSING) == 0);
        }
    }
    CHECK(ops->close(st, &diag) == LV_OK);
    cleanup_root();

    /* ============== registration (D-3) and retirement (D-4) ============== */
    make_root("reg");
    st = open_store(ops, 0u, LV_AT3_REPO_COMMIT, &diag);
    {
        lv_store_instance_registration reg;
        lv_store_registration_artifact arts[2];
        lv_store_instance_registration dec;
        lv_store_registration_artifact dec_arts[4];
        lv_bytes_out enc;
        uint8_t bytes[2048];
        uint32_t acount = 0u;
        uint8_t digest_a[32];
        uint8_t digest_b[32];
        lv_store_object_spec ospec;
        lv_store_object_read rspec;
        lv_store_write_result wres;
        lv_store_object_info oinfo;
        lv_bytes_out bout;
        char repo[1024];

        lvmps_sha256("a", 1u, digest_a);
        lvmps_sha256("bb", 2u, digest_b);
        memset(arts, 0, sizeof(arts));
        arts[0].name = "lib/b.so";
        arts[0].digest.algorithm = LVMPS_DIGEST_SHA256;
        memcpy(arts[0].digest.bytes, digest_b, 32u);
        arts[0].size = 2u;
        arts[1].name = "lib/a.so";
        arts[1].digest.algorithm = LVMPS_DIGEST_SHA256;
        memcpy(arts[1].digest.bytes, digest_a, 32u);
        arts[1].size = 1u;
        memset(&reg, 0, sizeof(reg));
        reg.struct_size = sizeof(reg);
        reg.format = LVMPS_STORE_REGISTRATION_FORMAT_V1;
        reg.cell.realm = 1u;
        reg.cell.instance = 2u;
        reg.cell.generation = 3u;
        reg.instance_generation = 4u;
        reg.instance_name = "inst-1";
        reg.image_repo = "repo";
        reg.image_commit = "0123456789abcdef0123456789abcdef01234567";
        reg.image_flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
        reg.image_format = LVMPS_IMAGE_FORMAT_VERSION;
        reg.abi_major = LVMPS_ABI_CURRENT >> 16;
        reg.abi_minor = LVMPS_ABI_CURRENT & 0xffffu;
        reg.abi_patch = 0u;
        reg.codec_version = LVMPS_CODEC_VERSION;
        reg.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
        reg.manifest_root = "";
        reg.compat_manifest = "";
        reg.signature_ref = "";
        reg.artifacts = arts;
        reg.artifact_count = 2u;
        reg.registered_at_ns = 123456u;
        reg.registration_generation = 7u;
        reg.registered_by = "ctl";
        /* size query */
        memset(&enc, 0, sizeof(enc));
        CHECK(lvmps_store_registration_encode(&reg, &enc, &diag) == LV_E_ARENA_FULL &&
              enc.len > 64u && enc.len < sizeof(bytes));
        enc.buf = bytes;
        enc.cap = sizeof(bytes);
        enc.len = 0u;
        CHECK(lvmps_store_registration_encode(&reg, &enc, &diag) == LV_OK);
        /* decode zero-copy */
        memset(&dec, 0, sizeof(dec));
        CHECK(lvmps_store_registration_decode((lv_bytes_in){bytes, enc.len}, &dec,
                                              dec_arts, 4u, &acount, &diag) == LV_OK);
        CHECK(acount == 2u);
        CHECK(strcmp(dec.instance_name, "inst-1") == 0);
        CHECK(strcmp(dec.registered_by, "ctl") == 0);
        CHECK(strcmp(dec.image_commit, reg.image_commit) == 0);
        CHECK(dec.artifacts == dec_arts);
        CHECK(strcmp(dec_arts[0].name, "lib/a.so") == 0);
        CHECK(strcmp(dec_arts[1].name, "lib/b.so") == 0);
        CHECK(dec_arts[1].size == 2u);
        CHECK(dec.cell.realm == 1u && dec.registration_generation == 7u);
        /* insufficient artifact capacity -> E_ARENA_FULL with required count */
        CHECK(lvmps_store_registration_decode((lv_bytes_in){bytes, enc.len}, &dec,
                                              dec_arts, 1u, &acount, &diag) ==
              LV_E_ARENA_FULL && acount == 2u);
        /* tampered byte -> corrupt */
        bytes[enc.len - 1u] ^= 0x55u;
        CHECK(lvmps_store_registration_decode((lv_bytes_in){bytes, enc.len}, &dec,
                                              dec_arts, 4u, &acount, &diag) ==
              LV_E_TYPE_MISMATCH &&
              strcmp(diag.detail, LVMPS_STORE_DETAIL_CORRUPT) == 0);
        bytes[enc.len - 1u] ^= 0x55u;

        /* persist as an instances/ structure object and read at anchor */
        memset(&ospec, 0, sizeof(ospec));
        ospec.struct_size = sizeof(ospec);
        ospec.area = LV_STORE_AREA_STRUCTURE;
        ospec.namespace = "instances";
        ospec.name = "inst-1";
        ospec.data.ptr = bytes;
        ospec.data.len = enc.len;
        ospec.required_durability = LV_AT3_REPO_COMMIT;
        CHECK(ops->publish_object(st, &ospec, &wres, &diag) == LV_OK);
        memset(&rspec, 0, sizeof(rspec));
        rspec.struct_size = sizeof(rspec);
        rspec.area = LV_STORE_AREA_STRUCTURE;
        rspec.namespace = "instances";
        rspec.name = "inst-1";
        bout.buf = (uint8_t *)bytes;
        bout.cap = sizeof(bytes);
        memset(&oinfo, 0, sizeof(oinfo));
        CHECK(ops->read_object(st, &rspec, &bout, &oinfo, &diag) == LV_OK);
        CHECK(bout.len == enc.len);
        CHECK(oinfo.digest.algorithm == LVMPS_DIGEST_SHA256);

        /* D-4: retirement records are opaque bytes owned by the recovery lane;
         * the store persists them under namespace "retirement" and reads them
         * back at an explicit anchor without interpretation. */
        {
            const char *ret = "LVMPS-RT-opaque-retirement-record";
            lv_store_object_spec ro;
            lv_store_object_read rr;
            memset(&ro, 0, sizeof(ro));
            ro.struct_size = sizeof(ro);
            ro.area = LV_STORE_AREA_STRUCTURE;
            ro.namespace = "retirement";
            ro.name = "type/0000000000000007/0000000000000002";
            ro.data.ptr = (const uint8_t *)ret;
            ro.data.len = strlen(ret);
            ro.required_durability = LV_AT3_REPO_COMMIT;
            CHECK(ops->publish_object(st, &ro, &wres, &diag) == LV_OK);
            memset(&rr, 0, sizeof(rr));
            rr.struct_size = sizeof(rr);
            rr.area = LV_STORE_AREA_STRUCTURE;
            rr.namespace = "retirement";
            rr.name = "type/0000000000000007/0000000000000002";
            rr.revision = wres.commit.hex;
            bout.buf = buf;
            bout.cap = sizeof(buf);
            CHECK(ops->read_object(st, &rr, &bout, &oinfo, &diag) == LV_OK);
            CHECK(bout.len == strlen(ret) && memcmp(buf, ret, bout.len) == 0);
        }
        /* recovery-lane helper: structure repo path */
        CHECK(lvmps_store_internal_structure_repo(ops, st, repo, sizeof(repo),
                                                  &diag) == LV_OK);
        CHECK(strlen(repo) > 10u &&
              strcmp(repo + strlen(repo) - 10u, "/structure") == 0);
        {
            bool is_repo = false;
            CHECK(lvmps_git_is_repo(repo, &is_repo, &diag) == LV_OK && is_repo);
        }
        CHECK(lvmps_store_internal_structure_repo(ops, st, repo, 4u, &diag) ==
              LV_E_ARENA_FULL);
    }
    CHECK(ops->close(st, &diag) == LV_OK);
    cleanup_root();

    (void)i;
    printf("M6B STORE PLANES: PASS\n");
    return 0;
}
