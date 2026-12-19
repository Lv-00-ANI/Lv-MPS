/* M6b-P01: three planes, AT0-AT4 durability, capability/effective level,
 * explicit volatile degradation, read-only, write outcomes never faking
 * completion (independent verification, task-50). Oracle: O1. */
#include "m6b_fixture.h"
#include "m6b_helpers.h"
#include "m6b_model.h"

#include <dirent.h>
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

static uint32_t cap_max(uint64_t mask) {
    uint64_t at1 = LVMPS_STORE_CAPS_AT1;
    uint64_t at2 = LVMPS_STORE_CAPS_AT2;
    uint64_t at3 = LVMPS_STORE_CAPS_AT3;
    uint64_t at4 = LVMPS_STORE_CAPS_AT4;
    if ((mask & at4) == at4) return LV_AT4_CROSS_REPO;
    if ((mask & at3) == at3) return LV_AT3_REPO_COMMIT;
    if ((mask & at2) == at2) return LV_AT2_MULTI_FILE;
    if ((mask & at1) == at1) return LV_AT1_ATOMIC_REPLACE;
    return LV_AT0_CONTEXT;
}

/* Independent write-result invariant (O1 E2):
 *  - LV_OK iff outcome==COMPLETED && achieved>=required (and, for durable
 *    completion, persisted is exactly 1 iff achieved>=AT1; explicit AT0
 *    completion has persisted=0);
 *  - on failure outcome != COMPLETED and persisted == 0. */
static int wr_ok(lv_err err, const lv_store_write_result *r, uint32_t required,
                 char *msg, size_t cap) {
    int ok = 1;
    uint32_t achieved = r->achieved_durability;
    uint32_t outcome = r->outcome;
    if (err == LV_OK) {
        if (outcome != LV_STORE_OUTCOME_COMPLETED || achieved < required) ok = 0;
        if (achieved >= LV_AT1_ATOMIC_REPLACE) {
            if (r->persisted != 1u) ok = 0;
        } else {
            if (r->persisted != 0u) ok = 0;
        }
    } else {
        if (outcome == LV_STORE_OUTCOME_COMPLETED || r->persisted != 0u) ok = 0;
    }
    if (!ok) {
        (void)snprintf(msg, cap, "err=%d outcome=%u achieved=%u persisted=%u required=%u",
                       (int)err, outcome, achieved, r->persisted, required);
    }
    return ok;
}

static int append_inv(lv_err err, const lv_store_log_append_result *r, uint32_t required,
                      char *msg, size_t cap) {
    lv_store_write_result w;
    memset(&w, 0, sizeof(w));
    w.outcome = r->outcome;
    w.achieved_durability = r->achieved_durability;
    w.persisted = r->persisted;
    return wr_ok(err, &w, required, msg, cap);
}

static int dir_entries(const char *path) {
    DIR *d = opendir(path);
    struct dirent *e;
    int n = 0;
    if (d == NULL) return 0;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) n++;
    }
    closedir(d);
    return n;
}

int main(void) {
    m6b_init(&g, "M6b-P01", "real-abi");
    char base[512], root[700], root4[700], rootv[700];
    lv_store *s = NULL;
    lv_diag diag;
    lv_err err;
    const lv_store_ops *ops = lvmps_store_ops_v1();

    if (m6b_scratch_create("p01", base, sizeof(base)) != 0) {
        m6b_blocked(&g, "scratch", "cannot create scratch");
        return m6b_finish(&g);
    }
    (void)snprintf(root, sizeof(root), "%s/store", base);
    (void)snprintf(root4, sizeof(root4), "%s/store4", base);
    (void)snprintf(rootv, sizeof(rootv), "%s/storev", base);
    (void)m6b_mkdir_p(root);
    (void)m6b_mkdir_p(root4);
    (void)m6b_mkdir_p(rootv);

    if (ops == NULL) {
        m6b_blocked(&g, "store.ops", "lvmps_store_ops_v1 is NULL");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }

    /* ---------------- open posix, caps/effective ---------------- */
    memset(&diag, 0, sizeof(diag));
    err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
    m6b_check(&g, "open.posix", err == LV_OK && s != NULL, "open err=%d", (int)err);
    if (err == LV_OK) {
        lv_store_info info;
        lv_store_caps caps;
        uint32_t cm;
        memset(&info, 0, sizeof(info));
        memset(&caps, 0, sizeof(caps));
        info.struct_size = (uint32_t)sizeof(info);
        caps.struct_size = (uint32_t)sizeof(caps);
        memset(&diag, 0, sizeof(diag));
        err = ops->info(s, &info, &diag);
        m6b_check(&g, "info.ok", err == LV_OK, "info err=%d", (int)err);
        memset(&diag, 0, sizeof(diag));
        err = ops->caps(s, NULL, NULL, &caps, &diag);
        m6b_check(&g, "caps.ok", err == LV_OK, "caps err=%d", (int)err);
        cm = cap_max(caps.capability_mask);
        m6b_check(&g, "caps.effective_derivation",
                  info.effective_durability == (caps.max_durability < cm ? caps.max_durability : cm),
                  "effective=%u derived_cap_max=%u declared_max=%u mask=0x%llx",
                  info.effective_durability, cm, caps.max_durability,
                  (unsigned long long)caps.capability_mask);
        m6b_check(&g, "caps.claim_not_over",
                  caps.max_durability <= cm,
                  "declared max=%u <= capability-derived max=%u", caps.max_durability, cm);
        m6b_check(&g, "info.posix.level", info.effective_durability >= LV_AT3_REPO_COMMIT,
                  "posix effective durability=%u (expect >= AT3)", info.effective_durability);
        m6b_check(&g, "info.powerloss_unverified",
                  (info.flags & LV_STORE_INFO_FLAG_POWERLOSS_UNVERIFIED) != 0 &&
                  (caps.flags & LV_STORE_CAPS_FLAG_POWERLOSS_UNVERIFIED) != 0,
                  "WSL/9p power-loss must be reported unverified (info flags=0x%x caps flags=0x%x)",
                  info.flags, caps.flags);
        m6b_check(&g, "info.read_only_clear", (info.flags & LV_STORE_INFO_FLAG_READ_ONLY) == 0,
                  "not read-only");
    } else {
        m6b_blocked(&g, "store.open", "posix store open failed: %s", diag.detail ? diag.detail : "?");
        (void)m6b_scratch_rm(base);
        return m6b_finish(&g);
    }

    /* ---------------- AT4 request rejected ---------------- */
    {
        lv_store *s4 = NULL;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&s4, root4, NULL, 0u, LV_AT4_CROSS_REPO, &diag);
        ck_err("open.at4_insufficient", err, &diag, LV_E_OUT_OF_SCOPE,
               LV_REASON_MISSING_COVERAGE, "store.durability_insufficient");
        m6b_check(&g, "open.at4.no_handle", s4 == NULL && dir_entries(root4) == 0,
                  "failed open must not leave state");
    }

    /* ---------------- volatile backend ---------------- */
    {
        lv_store *sv = NULL;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&sv, rootv, "volatile", 0u, LV_AT0_CONTEXT, &diag);
        ck_err("open.volatile_not_explicit", err, &diag, LV_E_OUT_OF_SCOPE,
               LV_REASON_MISSING_COVERAGE, "store.volatile_not_explicit");
        m6b_check(&g, "open.volatile_not_explicit.no_handle", sv == NULL, "no handle");
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&sv, rootv, "volatile", LV_STORE_OPEN_FLAG_VOLATILE,
                             LV_AT0_CONTEXT, &diag);
        m6b_check(&g, "open.volatile_explicit", err == LV_OK && sv != NULL,
                  "explicit volatile open err=%d", (int)err);
        if (err == LV_OK) {
            lv_store_info info;
            memset(&info, 0, sizeof(info));
            info.struct_size = (uint32_t)sizeof(info);
            memset(&diag, 0, sizeof(diag));
            err = ops->info(sv, &info, &diag);
            m6b_check(&g, "volatile.info",
                      err == LV_OK && info.effective_durability == LV_AT0_CONTEXT &&
                      (info.flags & LV_STORE_INFO_FLAG_VOLATILE) != 0,
                      "effective=%u flags=0x%x", info.effective_durability, info.flags);
            {
                lv_store_log_append_result lr;
                char msg[256] = "";
                lv_op_id op = m6b_op_id(1);
                lv_cell_id subj = m6b_cell_id(1, 1);
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_append_log(sv, 9, LV_LOG_KIND_INTENT, op, subj,
                                           "volatile-intent", 15, LV_AT0_CONTEXT, &lr, &diag);
                m6b_check(&g, "volatile.at0_complete",
                          err == LV_OK && append_inv(err, &lr, LV_AT0_CONTEXT, msg, sizeof(msg)),
                          "err=%d outcome=%u achieved=%u persisted=%u (%s)",
                          (int)err, lr.outcome, lr.achieved_durability, lr.persisted, msg);
                m6b_check(&g, "volatile.at0_not_persisted",
                          lr.outcome == LV_STORE_OUTCOME_COMPLETED &&
                          lr.achieved_durability == LV_AT0_CONTEXT && lr.persisted == 0,
                          "AT0 completion must report persisted=0 (outcome=%u achieved=%u persisted=%u)",
                          lr.outcome, lr.achieved_durability, lr.persisted);
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_append_log(sv, 9, LV_LOG_KIND_INTENT, op, subj,
                                           "durable-request", 15, LV_AT1_ATOMIC_REPLACE, &lr, &diag);
                ck_err("volatile.durable_rejected", err, &diag, LV_E_OUT_OF_SCOPE,
                       LV_REASON_MISSING_COVERAGE, "store.durability_insufficient");
                m6b_check(&g, "volatile.root_untouched", dir_entries(rootv) == 0,
                          "volatile backend must not write root_path (entries=%d)", dir_entries(rootv));
            }
            memset(&diag, 0, sizeof(diag));
            err = ops->close(sv, &diag);
            m6b_check(&g, "volatile.close", err == LV_OK, "close err=%d", (int)err);
        }
    }

    /* ---------------- posix durable writes ---------------- */
    {
        lv_store_write_result wr;
        char msg[256] = "";
        static const char payload[] = "hello";
        lv_digest want;
        m6bv_digest_sha256(payload, 5, &want);
        memset(&diag, 0, sizeof(diag));
        err = m6b_store_publish(s, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin",
                                payload, 5, NULL, LV_AT3_REPO_COMMIT, &wr, &diag);
        m6b_check(&g, "obj.publish.ok",
                  err == LV_OK && wr_ok(err, &wr, LV_AT3_REPO_COMMIT, msg, sizeof(msg)),
                  "err=%d outcome=%u achieved=%u persisted=%u (%s)",
                  (int)err, wr.outcome, wr.achieved_durability, wr.persisted, msg);
        m6b_check(&g, "obj.publish.identity",
                  wr.size == 5 && m6bv_digest_eq(&wr.digest, &want),
                  "size=%llu digest_match=%d commit=%s", (unsigned long long)wr.size,
                  m6bv_digest_eq(&wr.digest, &want), wr.commit.hex);
        m6b_check(&g, "obj.publish.commit_nonzero", wr.commit.hex[0] != '\0',
                  "structure commit=%s", wr.commit.hex);

        /* read back + capacity + expected digest */
        {
            uint8_t buf[64];
            size_t olen = 0;
            lv_store_object_info oi;
            memset(&diag, 0, sizeof(diag));
            memset(buf, 0xAA, sizeof(buf));
            err = m6b_store_read(s, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin", NULL,
                                 &want, buf, sizeof(buf), &olen, &oi, &diag);
            m6b_check(&g, "obj.read.ok",
                      err == LV_OK && olen == 5 && memcmp(buf, payload, 5) == 0 &&
                      oi.size == 5 && m6bv_digest_eq(&oi.digest, &want) &&
                      strcmp(oi.commit.hex, wr.commit.hex) == 0,
                      "err=%d len=%zu size=%llu commit=%s", (int)err, olen,
                      (unsigned long long)oi.size, oi.commit.hex);

            memset(buf, 0xAA, sizeof(buf));
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_read(s, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin", NULL,
                                 NULL, buf, 2, &olen, NULL, &diag);
            ck_err("obj.read.capacity", err, &diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                   "store.size");
            m6b_check(&g, "obj.read.capacity_no_write",
                      olen == 5 && buf[0] == 0xAA && buf[1] == 0xAA,
                      "out.len=%zu buf[0]=0x%02x buf[1]=0x%02x", olen, buf[0], buf[1]);

            {
                lv_digest bad = want;
                bad.bytes[0] ^= 0xffu;
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_read(s, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin", NULL,
                                     &bad, buf, sizeof(buf), &olen, NULL, &diag);
                ck_err("obj.read.digest_mismatch", err, &diag, LV_E_TYPE_MISMATCH,
                       LV_REASON_TYPE_MISMATCH, "store.corrupt");
            }
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_read(s, LV_STORE_AREA_STRUCTURE, "cfg", "no-such", NULL,
                                 NULL, buf, sizeof(buf), &olen, NULL, &diag);
            ck_err("obj.read.missing", err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                   "store.object_missing");
        }

        /* conflict / invalid names / wrong durability */
        {
            lv_store_write_result w2;
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_publish(s, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin",
                                    "HELLO", 5, NULL, LV_AT3_REPO_COMMIT, &w2, &diag);
            ck_err("obj.publish.conflict", err, &diag, LV_E_TYPE_MISMATCH,
                   LV_REASON_TYPE_MISMATCH, "store.object_conflict");
            {
                uint8_t buf[16];
                size_t olen = 0;
                err = m6b_store_read(s, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin", NULL,
                                     NULL, buf, sizeof(buf), &olen, NULL, &diag);
                m6b_check(&g, "obj.publish.conflict_keeps_old",
                          err == LV_OK && olen == 5 && memcmp(buf, "hello", 5) == 0,
                          "old content must remain 'hello'");
            }
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_publish(s, LV_STORE_AREA_STRUCTURE, NULL, "../evil",
                                    "x", 1, NULL, LV_AT3_REPO_COMMIT, &w2, &diag);
            ck_err("obj.publish.escape", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                   "store.name");
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_publish(s, LV_STORE_AREA_STRUCTURE, NULL, "/abs",
                                    "x", 1, NULL, LV_AT3_REPO_COMMIT, &w2, &diag);
            ck_err("obj.publish.absolute", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                   "store.name");
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_publish(s, LV_STORE_AREA_STRUCTURE, "cfg", "low",
                                    "x", 1, NULL, LV_AT1_ATOMIC_REPLACE, &w2, &diag);
            ck_err("obj.publish.structure_needs_at3", err, &diag, LV_E_OUT_OF_SCOPE,
                   LV_REASON_MISSING_COVERAGE, "store.durability_insufficient");
        }

        /* idempotent same content */
        {
            lv_store_write_result w3;
            char out[256];
            int rc;
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_publish(s, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin",
                                    payload, 5, NULL, LV_AT3_REPO_COMMIT, &w3, &diag);
            m6b_check(&g, "obj.publish.idempotent",
                      err == LV_OK && m6bv_digest_eq(&w3.digest, &want) &&
                      strcmp(w3.commit.hex, wr.commit.hex) == 0,
                      "err=%d commit=%s (first=%s)", (int)err, w3.commit.hex, wr.commit.hex);
            (void)rc;
            (void)out;
        }

        /* ---------------- journal: append + scan ---------------- */
        {
            lv_store_log_append_result lr[3];
            const char *pl[3] = {"intent-1", "obs-2", "close-3"};
            uint32_t kinds[3] = {LV_LOG_KIND_INTENT, LV_LOG_KIND_OBSERVATION, LV_LOG_KIND_CLOSEOUT};
            lv_op_id op = m6b_op_id(11);
            lv_cell_id subj = m6b_cell_id(3, 1);
            for (int i = 0; i < 3; i++) {
                char m[256] = "";
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_append_log(s, 42, kinds[i], op, subj, pl[i], strlen(pl[i]),
                                           LV_AT1_ATOMIC_REPLACE, &lr[i], &diag);
                m6b_check(&g, i == 0 ? "log.append1" : (i == 1 ? "log.append2" : "log.append3"),
                          err == LV_OK && append_inv(err, &lr[i], LV_AT1_ATOMIC_REPLACE, m, sizeof(m)) &&
                          lr[i].writer_id == 42 && lr[i].sequence == (uint64_t)(i + 1) && lr[i].checksum != 0,
                          "err=%d seq=%llu persisted=%u checksum=%llu (%s)", (int)err,
                          (unsigned long long)lr[i].sequence, lr[i].persisted,
                          (unsigned long long)lr[i].checksum, m);
            }
            {
                lv_log_record recs[8];
                uint8_t pbuf[256];
                lv_store_log_scan_result sr;
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_scan_log(s, 42, 0, recs, 8, pbuf, sizeof(pbuf), &sr, &diag);
                m6b_check(&g, "log.scan.writer",
                          err == LV_OK && sr.records_read == 3 && (sr.flags & LV_STORE_LOG_SCAN_FLAG_HAS_MORE) == 0 &&
                          recs[0].sequence == 1 && recs[0].kind == kinds[0] && recs[0].writer_id == 42 &&
                          recs[0].payload.len == 8 && memcmp(recs[0].payload.ptr, "intent-1", 8) == 0 &&
                          recs[2].sequence == 3 && recs[2].kind == LV_LOG_KIND_CLOSEOUT &&
                          recs[2].payload.len == 7 && memcmp(recs[2].payload.ptr, "close-3", 7) == 0 &&
                          recs[0].checksum == lr[0].checksum,
                          "err=%d n=%u flags=0x%x seq0=%llu kind0=%u len0=%zu",
                          (int)err, sr.records_read, sr.flags,
                          (unsigned long long)recs[0].sequence, recs[0].kind, recs[0].payload.len);
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_scan_log(s, 43, 0, recs, 8, pbuf, sizeof(pbuf), &sr, &diag);
                m6b_check(&g, "log.scan.unknown_writer_empty", err == LV_OK && sr.records_read == 0,
                          "unknown writer err=%d n=%u", (int)err, sr.records_read);
            }
        }

        /* ---------------- cache ---------------- */
        {
            static const char cp[] = "cache-bytes-7c1e";
            lv_cache_info ci;
            uint8_t cbuf[64];
            size_t clen = 0;
            uint64_t f = m6bv_fnv1a64(cp, strlen(cp));
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_cache_put(s, 0x1001, 1, 0xAA55, 0x77, cp, strlen(cp),
                                      LV_AT1_ATOMIC_REPLACE, &wr, &diag);
            m6b_check(&g, "cache.put", err == LV_OK && wr_ok(err, &wr, LV_AT1_ATOMIC_REPLACE, msg, sizeof(msg)),
                      "err=%d persisted=%u", (int)err, wr.persisted);
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_cache_get(s, 0x1001, 1, 0xAA55, f, 0x77, cbuf, sizeof(cbuf),
                                      &clen, &ci, &diag);
            m6b_check(&g, "cache.get",
                      err == LV_OK && clen == strlen(cp) && memcmp(cbuf, cp, clen) == 0 &&
                      ci.key.cache_digest == f && ci.payload_len == strlen(cp),
                      "err=%d len=%zu digest=%llu", (int)err, clen,
                      (unsigned long long)ci.key.cache_digest);
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_cache_get(s, 0x1001, 1, 0xAA55, f, 0x78, cbuf, sizeof(cbuf),
                                      &clen, &ci, &diag);
            ck_err("cache.get.missing", err, &diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "cache.missing");
        }

        /* ---------------- structure repo: three planes separation ---------------- */
        {
            char gitrepo[900], out[4096];
            if (m6b_find_git_repo(root, gitrepo, sizeof(gitrepo)) != 0) {
                m6b_blocked(&g, "planes.git_repo", "structure git repository not found under %s", root);
            } else {
                int rc = m6b_git_capture(gitrepo, "rev-parse HEAD", out, sizeof(out));
                char head[80] = "";
                if (rc == 0) {
                    size_t n = strlen(out);
                    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
                    (void)snprintf(head, sizeof(head), "%s", out);
                }
                m6b_check(&g, "planes.structure_is_git",
                          rc == 0 && strlen(head) >= 40, "git repo=%s head=%s", gitrepo, head);
                (void)snprintf(out, sizeof(out), "cat-file -t %s", head);
                m6b_check(&g, "planes.structure_commit_exists",
                          m6b_git_capture(gitrepo, out, out, sizeof(out)) == 0 &&
                          strstr(out, "commit") != NULL, "head is commit");
                (void)snprintf(out, sizeof(out), "ls-tree -r --name-only %s", head);
                {
                    char tree[16384];
                    int rc2 = m6b_git_capture(gitrepo, out, tree, sizeof(tree));
                    m6b_check(&g, "planes.structure_object_in_git",
                              rc2 == 0 && (strstr(tree, "obj.bin") != NULL),
                              "structure object path in git tree (rc=%d)", rc2);
                    m6b_check(&g, "planes.log_not_in_git",
                              !(rc2 == 0 && strstr(tree, "intent-1") != NULL) &&
                              !(rc2 == 0 && strstr(tree, "journal") != NULL && strstr(tree, "intent-1") != NULL),
                              "journal payload must not be in structure tree");
                }
                {
                    char gcmd[512];
                    (void)snprintf(gcmd, sizeof(gcmd), "grep -q intent-1 %s", head);
                    m6b_check(&g, "planes.log_marker_not_in_git",
                              m6b_git_capture(gitrepo, gcmd, out, sizeof(out)) != 0,
                              "journal marker must not appear in structure commit");
                    (void)snprintf(gcmd, sizeof(gcmd), "grep -q cache-bytes-7c1e %s", head);
                    m6b_check(&g, "planes.cache_marker_not_in_git",
                              m6b_git_capture(gitrepo, gcmd, out, sizeof(out)) != 0,
                              "cache marker must not appear in structure commit");
                }
            }
        }

        /* ---------------- reopen persistence ---------------- */
        memset(&diag, 0, sizeof(diag));
        err = ops->close(s, &diag);
        m6b_check(&g, "close.posix", err == LV_OK, "close err=%d", (int)err);
        s = NULL;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&s, root, NULL, 0u, LV_AT0_CONTEXT, &diag);
        m6b_check(&g, "reopen.posix", err == LV_OK && s != NULL, "reopen err=%d", (int)err);
        if (err == LV_OK) {
            uint8_t buf[16];
            size_t olen = 0;
            lv_log_record recs[8];
            uint8_t pbuf[128];
            lv_store_log_scan_result sr;
            lv_cache_info ci;
            uint8_t cbuf[64];
            size_t clen = 0;
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_read(s, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin", NULL,
                                 NULL, buf, sizeof(buf), &olen, NULL, &diag);
            m6b_check(&g, "reopen.object_persisted",
                      err == LV_OK && olen == 5 && memcmp(buf, "hello", 5) == 0,
                      "reopen object err=%d len=%zu", (int)err, olen);
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_scan_log(s, 42, 0, recs, 8, pbuf, sizeof(pbuf), &sr, &diag);
            m6b_check(&g, "reopen.journal_persisted",
                      err == LV_OK && sr.records_read == 3, "reopen journal err=%d n=%u",
                      (int)err, sr.records_read);
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_cache_get(s, 0x1001, 1, 0xAA55, m6bv_fnv1a64("cache-bytes-7c1e", 16),
                                      0x77, cbuf, sizeof(cbuf), &clen, &ci, &diag);
            m6b_check(&g, "reopen.cache_persisted", err == LV_OK && clen == 16,
                      "reopen cache err=%d len=%zu", (int)err, clen);
            err = ops->close(s, &diag);
            s = NULL;
        }
    }

    /* ---------------- read-only open ---------------- */
    {
        lv_store *ro = NULL;
        memset(&diag, 0, sizeof(diag));
        err = m6b_open_store(&ro, root, NULL, LV_STORE_OPEN_FLAG_READ_ONLY, LV_AT0_CONTEXT, &diag);
        m6b_check(&g, "readonly.open", err == LV_OK && ro != NULL, "ro open err=%d", (int)err);
        if (err == LV_OK) {
            lv_store_info info;
            lv_store_write_result w;
            lv_store_log_append_result lr;
            uint8_t buf[16];
            size_t olen = 0;
            memset(&info, 0, sizeof(info));
            info.struct_size = (uint32_t)sizeof(info);
            err = ops->info(ro, &info, &diag);
            m6b_check(&g, "readonly.info", err == LV_OK && (info.flags & LV_STORE_INFO_FLAG_READ_ONLY) != 0,
                      "flags=0x%x", info.flags);
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_read(ro, LV_STORE_AREA_STRUCTURE, "cfg", "obj.bin", NULL,
                                 NULL, buf, sizeof(buf), &olen, NULL, &diag);
            m6b_check(&g, "readonly.read_ok", err == LV_OK && olen == 5, "read err=%d", (int)err);
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_publish(ro, LV_STORE_AREA_STRUCTURE, "cfg", "new.bin",
                                    "x", 1, NULL, LV_AT3_REPO_COMMIT, &w, &diag);
            ck_err("readonly.publish_rejected", err, &diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "store.read_only");
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_append_log(ro, 1, LV_LOG_KIND_INTENT, m6b_op_id(2),
                                       m6b_cell_id(1, 1), "x", 1, LV_AT1_ATOMIC_REPLACE, &lr, &diag);
            ck_err("readonly.append_rejected", err, &diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "store.read_only");
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_cache_put(ro, 0x1001, 1, 0xAA55, 0x77, "x", 1,
                                      LV_AT1_ATOMIC_REPLACE, &w, &diag);
            ck_err("readonly.cache_put_rejected", err, &diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   "store.read_only");
            err = ops->close(ro, &diag);
            m6b_check(&g, "readonly.close", err == LV_OK, "close err=%d", (int)err);
        }
    }

    (void)m6b_scratch_rm(base);
    return m6b_finish(&g);
}