/* M6b-P08: storage fault injection (publish/sync/commit faults, short write,
 * ENOSPC), and external-dependency premise removal (git unavailable).
 * Independent verification, task-50. Oracle: O8. */
#include "m6b_fixture.h"
#include "m6b_helpers.h"
#include "m6b_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static m6b_ctx g;

static void fault_set(const char *mask) {
    if (mask == NULL) (void)unsetenv("LVMPS_STORE_FAULT");
    else (void)setenv("LVMPS_STORE_FAULT", mask, 1);
}

static void ck_fault_result(const char *name, lv_err err, const lv_store_write_result *wr,
                            uint32_t required, int allow_published) {
    char msg[300] = "";
    int ok = err != LV_OK && err != LV_E_INTERNAL;
    if (wr->persisted != 0u) ok = 0;
    if (wr->outcome != LV_STORE_OUTCOME_NOT_PUBLISHED &&
        wr->outcome != LV_STORE_OUTCOME_PUBLISHED_UNSYNCED &&
        wr->outcome != LV_STORE_OUTCOME_UNKNOWN) ok = 0;
    if (!allow_published && wr->outcome != LV_STORE_OUTCOME_NOT_PUBLISHED) ok = 0;
    (void)snprintf(msg, sizeof(msg), "err=%d outcome=%u achieved=%u persisted=%u required=%u",
                   (int)err, wr->outcome, wr->achieved_durability, wr->persisted, required);
    m6b_check(&g, name, ok, "%s", msg);
}

static lv_err publish_one(lv_store *s, const char *ns, const char *name,
                          const void *data, size_t len, uint32_t area, uint32_t req,
                          lv_store_write_result *wr, lv_diag *diag) {
    memset(wr, 0, sizeof(*wr));
    memset(diag, 0, sizeof(*diag));
    return m6b_store_publish(s, area, ns, name, data, len, NULL, req, wr, diag);
}

int main(void) {
    m6b_init(&g, "M6b-P08", "real-abi");
    char base[512], rp[700];
    lv_diag diag;
    lv_err err;
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store *s = NULL;
    lv_store_write_result wr;

    if (m6b_scratch_create("p08", base, sizeof(base)) != 0 || ops == NULL) {
        m6b_blocked(&g, "scratch_or_ops", "unavailable");
        return m6b_finish(&g);
    }
    (void)snprintf(rp, sizeof(rp), "%s/repo_missing_git", base);

    /* ---------- helper: fresh root + open store with fault mask ---------- */
#define NEW_STORE(TAG, MASK, OUT) do { \
        char r_[700]; \
        (void)snprintf(r_, sizeof(r_), "%s/" TAG, base); \
        (void)m6b_mkdir_p(r_); \
        fault_set(MASK); \
        memset(&diag, 0, sizeof(diag)); \
        err = m6b_open_store(&(OUT), r_, NULL, 0u, LV_AT0_CONTEXT, &diag); \
        fault_set(NULL); \
    } while (0)

    /* ================= atomic publish faults (artifact dev/release = AT1) ================= */
    {
        lv_store *fs2 = NULL;
        /* fsync_file_fail: visible maybe, but never COMPLETED/persisted */
        NEW_STORE("fsync_file", "fsync_file_fail", s);
        m6b_check(&g, "fault.fsync_file.open", s != NULL, "open err=%d", (int)err);
        if (s != NULL) {
            err = publish_one(s, "dev", "a.bin", "fault-data", 10,
                              LV_STORE_AREA_ARTIFACT_DEV, LV_AT1_ATOMIC_REPLACE, &wr, &diag);
            ck_fault_result("fault.fsync_file.publish", err, &wr, LV_AT1_ATOMIC_REPLACE, 1);
            m6b_check(&g, "fault.fsync_file.detail",
                      diag.detail != NULL &&
                      (strcmp(diag.detail, "store.sync_failed") == 0 ||
                       strcmp(diag.detail, "store.sync_unknown") == 0 ||
                       strcmp(diag.detail, "store.io") == 0),
                      "detail=%s", diag.detail ? diag.detail : "NULL");
            m6b_check(&g, "fault.fsync_file.not_completed",
                      wr.outcome != LV_STORE_OUTCOME_COMPLETED, "outcome=%u", wr.outcome);
            (void)ops->close(s, &diag);
            s = NULL;
            /* reopen without fault: state must be deterministic: either old (absent) or
               complete published bytes; never partial */
            {
                char r2[700];
                (void)snprintf(r2, sizeof(r2), "%s/fsync_file", base);
                memset(&diag, 0, sizeof(diag));
                err = m6b_open_store(&fs2, r2, NULL, 0u, LV_AT0_CONTEXT, &diag);
                if (err == LV_OK) {
                    uint8_t buf[32];
                    size_t olen = 0;
                    lv_store_object_info oi;
                    err = m6b_store_read(fs2, LV_STORE_AREA_ARTIFACT_DEV, "dev", "a.bin", NULL,
                                         NULL, buf, sizeof(buf), &olen, &oi, &diag);
                    m6b_check(&g, "fault.fsync_file.reopen_consistent",
                              (err == LV_OK && olen == 10 && memcmp(buf, "fault-data", 10) == 0) ||
                              (err == LV_E_STALE_HANDLE && diag.detail != NULL &&
                               strcmp(diag.detail, "store.object_missing") == 0),
                              "reopen read err=%d len=%zu detail=%s", (int)err, olen,
                              diag.detail ? diag.detail : "NULL");
                    (void)ops->close(fs2, &diag);
                }
            }
        }
    }
    {
        /* rename_fail */
        lv_store *fs = NULL;
        NEW_STORE("rename", "rename_fail", s);
        m6b_check(&g, "fault.rename.open", s != NULL, "open err=%d", (int)err);
        if (s != NULL) {
            err = publish_one(s, "dev", "b.bin", "no-publish", 10,
                              LV_STORE_AREA_ARTIFACT_DEV, LV_AT1_ATOMIC_REPLACE, &wr, &diag);
            ck_fault_result("fault.rename.publish", err, &wr, LV_AT1_ATOMIC_REPLACE, 0);
            (void)ops->close(s, &diag);
            s = NULL;
            {
                char r2[700];
                (void)snprintf(r2, sizeof(r2), "%s/rename", base);
                memset(&diag, 0, sizeof(diag));
                err = m6b_open_store(&fs, r2, NULL, 0u, LV_AT0_CONTEXT, &diag);
                if (err == LV_OK) {
                    uint8_t buf[16];
                    size_t olen = 0;
                    err = m6b_store_read(fs, LV_STORE_AREA_ARTIFACT_DEV, "dev", "b.bin", NULL,
                                         NULL, buf, sizeof(buf), &olen, NULL, &diag);
                    m6b_check(&g, "fault.rename.not_visible",
                              err == LV_E_STALE_HANDLE && diag.detail != NULL &&
                              strcmp(diag.detail, "store.object_missing") == 0,
                              "read err=%d detail=%s", (int)err,
                              diag.detail ? diag.detail : "NULL");
                    (void)ops->close(fs, &diag);
                }
            }
        }
    }
    {
        /* write_fail */
        lv_store *fs = NULL;
        NEW_STORE("write", "write_fail", s);
        if (s != NULL) {
            err = publish_one(s, "dev", "c.bin", "no-write", 8,
                              LV_STORE_AREA_ARTIFACT_DEV, LV_AT1_ATOMIC_REPLACE, &wr, &diag);
            ck_fault_result("fault.write.publish", err, &wr, LV_AT1_ATOMIC_REPLACE, 0);
            (void)ops->close(s, &diag);
            s = NULL;
            {
                char r2[700];
                (void)snprintf(r2, sizeof(r2), "%s/write", base);
                memset(&diag, 0, sizeof(diag));
                err = m6b_open_store(&fs, r2, NULL, 0u, LV_AT0_CONTEXT, &diag);
                if (err == LV_OK) {
                    uint8_t buf[16];
                    size_t olen = 0;
                    err = m6b_store_read(fs, LV_STORE_AREA_ARTIFACT_DEV, "dev", "c.bin", NULL,
                                         NULL, buf, sizeof(buf), &olen, NULL, &diag);
                    m6b_check(&g, "fault.write.not_visible", err == LV_E_STALE_HANDLE,
                              "read err=%d", (int)err);
                    (void)ops->close(fs, &diag);
                }
            }
        } else {
            m6b_blocked(&g, "fault.write.open", "open failed");
        }
    }
    {
        /* enospc: expect store.no_space (E_ARENA_FULL/CAPACITY) or E_NOT_READY */
        NEW_STORE("enospc", "enospc", s);
        if (s != NULL) {
            err = publish_one(s, "dev", "d.bin", "no-space", 8,
                              LV_STORE_AREA_ARTIFACT_DEV, LV_AT1_ATOMIC_REPLACE, &wr, &diag);
            ck_fault_result("fault.enospc.publish", err, &wr, LV_AT1_ATOMIC_REPLACE, 0);
            m6b_check(&g, "fault.enospc.class",
                      diag.detail != NULL &&
                      (strcmp(diag.detail, "store.no_space") == 0 ||
                       strcmp(diag.detail, "store.io") == 0),
                      "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "NULL");
            (void)ops->close(s, &diag);
            s = NULL;
        } else {
            m6b_blocked(&g, "fault.enospc.open", "open failed");
        }
    }
    {
        /* short_write */
        NEW_STORE("short", "short_write", s);
        if (s != NULL) {
            err = publish_one(s, "dev", "e.bin", "short", 5,
                              LV_STORE_AREA_ARTIFACT_DEV, LV_AT1_ATOMIC_REPLACE, &wr, &diag);
            if (err == LV_OK) {
                /* implementation may retry a short write; then the complete,
                   correct object must be readable (no truncated object). */
                uint8_t buf[16];
                size_t olen = 0;
                lv_store_object_info oi;
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_read(s, LV_STORE_AREA_ARTIFACT_DEV, "dev", "e.bin", NULL,
                                     NULL, buf, sizeof(buf), &olen, &oi, &diag);
                m6b_check(&g, "fault.short_write.completed_content_full",
                          err == LV_OK && olen == 5 && memcmp(buf, "short", 5) == 0 &&
                          wr.persisted == 1,
                          "short write handled by retry; full content served (err=%d len=%zu persisted=%u)",
                          (int)err, olen, wr.persisted);
            } else {
                ck_fault_result("fault.short_write.publish", err, &wr, LV_AT1_ATOMIC_REPLACE, 0);
            }
            (void)ops->close(s, &diag);
            s = NULL;
        } else {
            m6b_blocked(&g, "fault.short_write.open", "open failed");
        }
    }

    /* ================= journal append sync faults ================= */
    {
        lv_store_log_append_result lr;
        NEW_STORE("logfsync", "fsync_file_fail", s);
        if (s != NULL) {
            memset(&lr, 0, sizeof(lr));
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_append_log(s, 7, LV_LOG_KIND_INTENT, m6b_op_id(1), m6b_cell_id(1, 1),
                                       "log-fault", 9, LV_AT1_ATOMIC_REPLACE, &lr, &diag);
            m6b_check(&g, "fault.log_fsync.not_completed",
                      err != LV_OK && lr.outcome != LV_STORE_OUTCOME_COMPLETED &&
                      lr.persisted == 0u &&
                      diag.detail != NULL &&
                      (strcmp(diag.detail, "store.sync_failed") == 0 ||
                       strcmp(diag.detail, "store.sync_unknown") == 0),
                      "err=%d outcome=%u persisted=%u detail=%s", (int)err, lr.outcome,
                      lr.persisted, diag.detail ? diag.detail : "NULL");
            (void)ops->close(s, &diag);
            s = NULL;
        } else {
            m6b_blocked(&g, "fault.log_fsync.open", "open failed");
        }
    }
    {
        lv_store_log_append_result lr;
        NEW_STORE("logdirsync", "fsync_dir_fail", s);
        if (s != NULL) {
            memset(&lr, 0, sizeof(lr));
            memset(&diag, 0, sizeof(diag));
            err = m6b_store_append_log(s, 8, LV_LOG_KIND_INTENT, m6b_op_id(1), m6b_cell_id(1, 1),
                                       "log-dir-fault", 13, LV_AT1_ATOMIC_REPLACE, &lr, &diag);
            m6b_check(&g, "fault.log_dir_fsync.not_completed",
                      err != LV_OK && lr.outcome != LV_STORE_OUTCOME_COMPLETED &&
                      lr.persisted == 0u,
                      "err=%d outcome=%u persisted=%u detail=%s", (int)err, lr.outcome,
                      lr.persisted, diag.detail ? diag.detail : "NULL");
            (void)ops->close(s, &diag);
            s = NULL;
        } else {
            m6b_blocked(&g, "fault.log_dir_fsync.open", "open failed");
        }
    }

    /* ================= structure commit fail / unknown ================= */
    {
        char head0[128] = "", head1[128] = "", repo[900];
        lv_store *cs = NULL;
        NEW_STORE("commit_fail", "commit_fail", s);
        if (s != NULL) {
            (void)m6b_find_git_repo(base, repo, sizeof(repo));
            /* capture head via the store's own structure repo if discoverable after open */
            err = publish_one(s, "cfg", "obj.bin", "no-commit", 9,
                              LV_STORE_AREA_STRUCTURE, LV_AT3_REPO_COMMIT, &wr, &diag);
            ck_fault_result("fault.commit_fail.publish", err, &wr, LV_AT3_REPO_COMMIT, 0);
            m6b_check(&g, "fault.commit_fail.detail",
                      diag.detail != NULL &&
                      (strstr(diag.detail, "store.") != NULL || strstr(diag.detail, "git.") != NULL),
                      "detail=%s", diag.detail ? diag.detail : "NULL");
            (void)ops->close(s, &diag);
            s = NULL;
        } else {
            m6b_blocked(&g, "fault.commit_fail.open", "open failed");
        }
        (void)head0; (void)head1; (void)repo; (void)cs;
    }
    {
        NEW_STORE("commit_unknown", "commit_unknown", s);
        if (s != NULL) {
            err = publish_one(s, "cfg", "obj.bin", "unknown-commit", 14,
                              LV_STORE_AREA_STRUCTURE, LV_AT3_REPO_COMMIT, &wr, &diag);
            m6b_check(&g, "fault.commit_unknown.not_success",
                      err == LV_E_NOT_READY && diag.reason == LV_REASON_UNKNOWN_OUTCOME &&
                      diag.detail != NULL && strcmp(diag.detail, "store.sync_unknown") == 0 &&
                      wr.persisted == 0u && wr.outcome == LV_STORE_OUTCOME_UNKNOWN,
                      "err=%d reason=%d detail=%s outcome=%u persisted=%u", (int)err,
                      diag.reason, diag.detail ? diag.detail : "NULL", wr.outcome, wr.persisted);
            (void)ops->close(s, &diag);
            s = NULL;
        } else {
            m6b_blocked(&g, "fault.commit_unknown.open", "open failed");
        }
    }
    {
        /* binding commit unknown: never reported as persisted/completed */
        NEW_STORE("bind_unknown", "commit_unknown", s);
        if (s != NULL) {
            lv_binding_record r;
            m6b_bind_auth_default(&r, M6B_FX_REALM, 0x7001ull, 1u);
            memset(&wr, 0, sizeof(wr));
            memset(&diag, 0, sizeof(diag));
            err = ops->put_binding(s, &r, LV_AT3_REPO_COMMIT, &wr, &diag);
            m6b_check(&g, "fault.binding_commit_unknown",
                      err != LV_OK && wr.persisted == 0u &&
                      wr.outcome != LV_STORE_OUTCOME_COMPLETED,
                      "err=%d outcome=%u persisted=%u detail=%s", (int)err, wr.outcome,
                      wr.persisted, diag.detail ? diag.detail : "NULL");
            (void)ops->close(s, &diag);
            s = NULL;
        } else {
            m6b_blocked(&g, "fault.bind_unknown.open", "open failed");
        }
    }

    /* ================= archive failure: sources retained, no completed claim ================= */
    {
        lv_store_log_append_result lr;
        lv_store_archive_item item;
        lv_store_archive_request req;
        lv_store_archive_result ar;
        NEW_STORE("archive_fault", NULL, s);
        if (s != NULL) {
            for (int i = 0; i < 2; i++) {
                char payload[32];
                (void)snprintf(payload, sizeof(payload), "ARCH-FAULT-REC-%d", i + 1);
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_append_log(s, 60, LV_LOG_KIND_INTENT, m6b_op_id((uint64_t)(i + 1)),
                                           m6b_cell_id(1, 1), payload, strlen(payload),
                                           LV_AT2_MULTI_FILE, &lr, &diag);
            }
            (void)ops->close(s, &diag);
            s = NULL;
            {
                char r2[700];
                (void)snprintf(r2, sizeof(r2), "%s/archive_fault", base);
                fault_set("rename_fail");
                memset(&diag, 0, sizeof(diag));
                err = m6b_open_store(&s, r2, NULL, 0u, LV_AT0_CONTEXT, &diag);
                fault_set(NULL);
                if (err == LV_OK) {
                    memset(&item, 0, sizeof(item));
                    item.struct_size = (uint32_t)sizeof(item);
                    item.flags = LV_STORE_ARCHIVE_ITEM_FLAG_SETTLED;
                    item.area = LV_STORE_AREA_JOURNAL;
                    item.writer_id = 60;
                    item.through_sequence = 2;
                    item.evidence_ref = 0xDDD1ull;
                    memset(&req, 0, sizeof(req));
                    req.struct_size = (uint32_t)sizeof(req);
                    req.archive_name = "arch-fault";
                    req.item_count = 1;
                    req.items = &item;
                    req.required_durability = LV_AT2_MULTI_FILE;
                    memset(&ar, 0, sizeof(ar));
                    memset(&diag, 0, sizeof(diag));
                    err = ops->archive(s, &req, &ar, &diag);
                    m6b_check(&g, "fault.archive.not_completed",
                              err != LV_OK && ar.outcome != LV_STORE_OUTCOME_COMPLETED &&
                              ar.persisted == 0u,
                              "err=%d outcome=%u persisted=%u detail=%s", (int)err, ar.outcome,
                              ar.persisted, diag.detail ? diag.detail : "NULL");
                    {
                        lv_log_record recs[8];
                        uint8_t pbuf[256];
                        lv_store_log_scan_result sr;
                        memset(&diag, 0, sizeof(diag));
                        err = m6b_store_scan_log(s, 60, 0, recs, 8, pbuf, sizeof(pbuf), &sr, &diag);
                        m6b_check(&g, "fault.archive.sources_retained",
                                  err == LV_OK && sr.records_read == 2u,
                                  "source records err=%d n=%u", (int)err, sr.records_read);
                    }
                    (void)ops->close(s, &diag);
                    s = NULL;
                } else {
                    m6b_blocked(&g, "fault.archive.open", "open err=%d", (int)err);
                }
            }
        } else {
            m6b_blocked(&g, "fault.archive.setup", "setup open failed");
        }
    }

    /* ================= external dependency: git unavailable ================= */
    {
        char repo[700];
        lv_git_commit_result res;
        lv_git_file_change ch[1];
        lv_git_commit_request req;
        char head_before[80] = "", head_after[80] = "", cmd[1200];
        (void)snprintf(repo, sizeof(repo), "%s/repo_gitdep", base);
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_create_repo(repo, "main", 0u, &diag);
        m6b_check(&g, "gitdep.create", err == LV_OK, "create err=%d", (int)err);
        if (err == LV_OK) {
            memset(ch, 0, sizeof(ch));
            ch[0].struct_size = (uint32_t)sizeof(ch[0]);
            ch[0].path = "a.txt";
            ch[0].data.ptr = (const uint8_t *)"one";
            ch[0].data.len = 3;
            memset(&req, 0, sizeof(req));
            req.struct_size = (uint32_t)sizeof(req);
            req.repo_path = repo;
            req.ref = "refs/heads/main";
            req.message = "one";
            req.author.name = "M6B"; req.author.email = "m6bv@example.invalid";
            req.author.when_seconds = 1700000000;
            req.committer = req.author;
            req.changes = ch; req.change_count = 1;
            memset(&res, 0, sizeof(res));
            memset(&diag, 0, sizeof(diag));
            err = lvmps_git_commit(repo, &req, &res, &diag);
            m6b_check(&g, "gitdep.commit1", err == LV_OK, "commit err=%d", (int)err);
            (void)snprintf(cmd, sizeof(cmd), "git -C %s rev-parse refs/heads/main", repo);
            if (m6b_run_capture(cmd, head_before, sizeof(head_before)) == 0) {
                size_t n = strlen(head_before);
                while (n > 0 && (head_before[n - 1] == '\n' || head_before[n - 1] == '\r')) head_before[--n] = '\0';
            }
            /* remove git from PATH: commit must fail explicitly, ref must not move */
            req.expected_old = head_before;
            (void)setenv("PATH", "/nonexistent", 1);
            memset(&res, 0, sizeof(res));
            memset(&diag, 0, sizeof(diag));
            ch[0].data.ptr = (const uint8_t *)"two";
            ch[0].data.len = 3;
            err = lvmps_git_commit(repo, &req, &res, &diag);
            (void)setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
            m6b_check(&g, "gitdep.missing_git_explicit_failure",
                      err != LV_OK && err != LV_E_INTERNAL,
                      "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "NULL");
            (void)snprintf(cmd, sizeof(cmd), "git -C %s rev-parse refs/heads/main", repo);
            if (m6b_run_capture(cmd, head_after, sizeof(head_after)) == 0) {
                size_t n = strlen(head_after);
                while (n > 0 && (head_after[n - 1] == '\n' || head_after[n - 1] == '\r')) head_after[--n] = '\0';
            }
            m6b_check(&g, "gitdep.ref_unchanged",
                      head_before[0] != '\0' && strcmp(head_before, head_after) == 0,
                      "head before=%s after=%s", head_before, head_after);
            /* git back -> usable again (premise removal does not poison) */
            memset(&res, 0, sizeof(res));
            memset(&diag, 0, sizeof(diag));
            err = lvmps_git_commit(repo, &req, &res, &diag);
            m6b_check(&g, "gitdep.restored_git_works", err == LV_OK, "err=%d", (int)err);
        }
        {
            /* structure store publish with git absent: no completed claim */
            char r2[700];
            lv_store *gs = NULL;
            (void)snprintf(r2, sizeof(r2), "%s/gitless_store", base);
            (void)m6b_mkdir_p(r2);
            (void)setenv("PATH", "/nonexistent", 1);
            memset(&diag, 0, sizeof(diag));
            err = m6b_open_store(&gs, r2, NULL, 0u, LV_AT0_CONTEXT, &diag);
            if (err == LV_OK && gs != NULL) {
                memset(&wr, 0, sizeof(wr));
                memset(&diag, 0, sizeof(diag));
                err = m6b_store_publish(gs, LV_STORE_AREA_STRUCTURE, "cfg", "x.bin",
                                        "x", 1, NULL, LV_AT3_REPO_COMMIT, &wr, &diag);
                (void)setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
                m6b_check(&g, "gitdep.structure_publish_fails",
                          err != LV_OK && wr.outcome != LV_STORE_OUTCOME_COMPLETED &&
                          wr.persisted == 0u,
                          "err=%d outcome=%u persisted=%u detail=%s", (int)err, wr.outcome,
                          wr.persisted, diag.detail ? diag.detail : "NULL");
                (void)ops->close(gs, &diag);
            } else {
                (void)setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
                m6b_check(&g, "gitdep.structure_open_or_fail",
                          err != LV_OK && gs == NULL,
                          "store open without git failed explicitly (err=%d)", (int)err);
            }
        }
    }

    (void)rp;
    (void)m6b_scratch_rm(base);
    return m6b_finish(&g);
}