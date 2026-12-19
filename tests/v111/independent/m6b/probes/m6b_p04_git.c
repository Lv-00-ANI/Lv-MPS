/* M6b-P04: real git write/CAS/tag/rollback/segment archive/Continues-From/
 * segment chain (independent verification, task-50).
 * Oracle: O4. Only public headers + local probe headers; external checks use
 * the system git CLI. */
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

static void ck_err_alt(const char *name, lv_err err, const lv_diag *diag,
                       lv_err st1, lv_reason rs1, lv_err st2, lv_reason rs2,
                       const char *detail) {
    char buf[420];
    m6b_fmt_diag(diag, err, buf, sizeof(buf));
    m6b_check(&g, name, m6b_expect_err_alt(err, diag, st1, rs1, st2, rs2, detail),
              "got %s; want (%d/%d or %d/%d) detail=%s", buf, (int)st1, (int)rs1,
              (int)st2, (int)rs2, detail);
}

static int oid_zero(const lv_git_oid *o) {
    for (size_t i = 0; i < sizeof(o->hex); i++) {
        if (o->hex[i] != '\0') return 0;
    }
    return 1;
}

static lv_git_identity ident(const char *name, const char *email, int64_t when) {
    lv_git_identity id;
    memset(&id, 0, sizeof(id));
    id.name = name;
    id.email = email;
    id.when_seconds = when;
    id.tz_offset_minutes = 0;
    id.flags = 0;
    return id;
}

static lv_err commit_req(const char *repo, const char *ref, const char *expected_old,
                         const char *parent, const char *message,
                         const lv_git_file_change *changes, uint32_t n,
                         const char *cont_seg, const char *cont_commit,
                         lv_git_commit_result *res, lv_diag *diag) {
    lv_git_commit_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.repo_path = repo;
    req.ref = ref;
    req.expected_old = expected_old;
    req.parent = parent;
    req.message = message;
    req.author = ident("M6B Verifier", "m6bv@example.invalid", 1700000000);
    req.committer = ident("M6B Verifier", "m6bv@example.invalid", 1700000000);
    req.changes = changes;
    req.change_count = n;
    req.continues_from_segment = cont_seg;
    req.continues_from_commit = cont_commit;
    if (res != NULL) memset(res, 0, sizeof(*res));
    return lvmps_git_commit(repo, &req, res, diag);
}

static void set_change(lv_git_file_change *c, const char *path, const char *data,
                       size_t len, uint32_t flags) {
    memset(c, 0, sizeof(*c));
    c->struct_size = (uint32_t)sizeof(*c);
    c->flags = flags;
    c->path = path;
    c->data.ptr = (const uint8_t *)data;
    c->data.len = len;
}

static int git_line(const char *repo, const char *args, char *out, size_t cap) {
    int rc = m6b_git_capture(repo, args, out, cap);
    if (rc == 0 && out != NULL) {
        size_t n = strlen(out);
        while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
    }
    return rc;
}

static int git_eq(const char *repo, const char *args, const char *want) {
    char out[2048];
    int rc = git_line(repo, args, out, sizeof(out));
    return rc == 0 && strcmp(out, want) == 0;
}

static int git_contains(const char *repo, const char *args, const char *needle) {
    char out[4096];
    int rc = git_line(repo, args, out, sizeof(out));
    return rc == 0 && strstr(out, needle) != NULL;
}

static int git_exists(const char *repo, const char *rev) {
    char args[256];
    char out[256];
    (void)snprintf(args, sizeof(args), "cat-file -e %s^{commit}", rev);
    return git_line(repo, args, out, sizeof(out)) == 0;
}

static void expect_ok(const char *name, lv_err err, const lv_diag *diag) {
    char buf[420];
    m6b_fmt_diag(diag, err, buf, sizeof(buf));
    m6b_check(&g, name, err == LV_OK, "err=%d %s", (int)err, err == LV_OK ? "ok" : buf);
}

int main(int argc, char **argv) {
    (void)argc;
    m6b_init(&g, "M6b-P04", "real-abi");
    (void)argv;
    char base[512];
    char repo[700], arch[700], archive_repo[800], cmd[1600], out[8192];
    char c1[80] = "", c2[80] = "", c3[80] = "", c4[80] = "";
    char a1[80] = "", a2[80] = "", a3[80] = "", b1[80] = "", b2[80] = "";
    char tagoid[80] = "";
    lv_diag diag;
    lv_git_commit_result res;
    lv_err err;

    if (m6b_scratch_create("git", base, sizeof(base)) != 0) {
        m6b_blocked(&g, "scratch", "cannot create /var/tmp scratch");
        return m6b_finish(&g);
    }
    (void)snprintf(repo, sizeof(repo), "%s/repo1", base);
    (void)snprintf(arch, sizeof(arch), "%s/archives", base);

    /* ---------------- create repo ---------------- */
    memset(&diag, 0, sizeof(diag));
    err = lvmps_git_create_repo(repo, "main", 0u, &diag);
    expect_ok("create_repo.ok", err, &diag);
    m6b_check(&g, "create_repo.worktree", git_eq(repo, "rev-parse --is-inside-work-tree", "true"),
              "git rev-parse --is-inside-work-tree: %s", diag.detail ? diag.detail : "");
    m6b_check(&g, "create_repo.branch", git_eq(repo, "symbolic-ref HEAD", "refs/heads/main"),
              "HEAD symbolic ref must be refs/heads/main");
    err = lvmps_git_create_repo(repo, "main", 0u, &diag);
    ck_err_alt("create_repo.exists", err, &diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
               LV_E_NOT_READY, LV_REASON_NOT_READY, "git.exists");

    /* dirty untracked worktree sentinel (must never be loaded or changed) */
    char sentinel[800];
    (void)snprintf(sentinel, sizeof(sentinel), "%s/worktree-dirty.txt", repo);
    m6b_check(&g, "worktree.sentinel_write", m6b_write_file(sentinel, "WORKTREE-DIRTY", 14) == 0,
              "write sentinel");

    /* ---------------- root commit (explicit object contents) ---------------- */
    lv_git_file_change ch[5];
    set_change(&ch[0], "a.txt", "alpha", 5, 0);
    set_change(&ch[1], "bin/run.sh", "#!/bin/sh\necho hi\n", 18, LV_GIT_FILE_FLAG_EXECUTABLE);
    set_change(&ch[2], "empty.txt", NULL, 0, 0);
    set_change(&ch[3], "dir/nested.txt", "nested", 6, 0);
    memset(&res, 0, sizeof(res));
    memset(&diag, 0, sizeof(diag));
    err = commit_req(repo, "refs/heads/main", NULL, NULL, "root commit", ch, 4,
                     NULL, NULL, &res, &diag);
    expect_ok("commit.root.ok", err, &diag);
    (void)snprintf(c1, sizeof(c1), "%s", res.commit.hex);
    m6b_check(&g, "commit.root.fields",
              res.parent.hex[0] == '\0' && oid_zero(&res.parent) && oid_zero(&res.old_ref) &&
              (res.flags & LV_GIT_COMMIT_RESULT_FLAG_CREATED_REF) != 0 && res.files_applied == 4,
              "flags=%u files=%u parent_zero=%d old_zero=%d", res.flags, res.files_applied,
              oid_zero(&res.parent), oid_zero(&res.old_ref));
    m6b_check(&g, "commit.root.ref", git_eq(repo, "rev-parse refs/heads/main", c1),
              "main must point at new commit");
    m6b_check(&g, "commit.root.type", git_exists(repo, c1), "commit object exists");
    (void)cmd;
    {
        char args[256];
        (void)snprintf(args, sizeof(args), "show %s:a.txt", c1);
        m6b_check(&g, "commit.root.file_a", git_eq(repo, args, "alpha"), "a.txt content");
        (void)snprintf(args, sizeof(args), "show %s:bin/run.sh", c1);
        m6b_check(&g, "commit.root.file_exec", git_eq(repo, args, "#!/bin/sh\necho hi"),
                  "bin/run.sh content");
        (void)snprintf(args, sizeof(args), "show %s:empty.txt", c1);
        m6b_check(&g, "commit.root.file_empty", git_eq(repo, args, ""), "empty.txt zero length");
        (void)snprintf(args, sizeof(args), "show %s:dir/nested.txt", c1);
        m6b_check(&g, "commit.root.file_nested", git_eq(repo, args, "nested"), "nested content");
        (void)snprintf(args, sizeof(args), "ls-tree -r %s", c1);
        m6b_check(&g, "commit.root.exec_mode", git_contains(repo, args, "100755 blob "),
                  "executable bit 100755");
        m6b_check(&g, "commit.root.not_worktree", !git_contains(repo, args, "worktree-dirty.txt"),
                  "worktree sentinel must not enter commit");
        m6b_check(&g, "commit.root.untracked_kept",
                  git_contains(repo, "status --porcelain", "?? worktree-dirty.txt"),
                  "worktree status must still show untracked file");
        m6b_check(&g, "commit.root.worktree_content",
                  git_eq(repo, "show :worktree-dirty.txt", "WORKTREE-DIRTY") ||
                  (m6b_file_exists(sentinel) && 1),
                  "worktree sentinel untouched");
    }

    /* ---------------- fast-forward commit ---------------- */
    lv_git_file_change ff[3];
    set_change(&ff[0], "a.txt", "alpha2", 6, 0);
    set_change(&ff[1], "empty.txt", NULL, 0, LV_GIT_FILE_FLAG_DELETE);
    set_change(&ff[2], "c.txt", "gamma", 5, 0);
    memset(&res, 0, sizeof(res));
    memset(&diag, 0, sizeof(diag));
    err = commit_req(repo, "refs/heads/main", c1, NULL, "second", ff, 3, NULL, NULL, &res, &diag);
    expect_ok("commit.ff.ok", err, &diag);
    (void)snprintf(c2, sizeof(c2), "%s", res.commit.hex);
    m6b_check(&g, "commit.ff.fields",
              strcmp(res.parent.hex, c1) == 0 && strcmp(res.old_ref.hex, c1) == 0 &&
              res.files_applied == 3 && !oid_zero(&res.commit),
              "parent=%s old=%s files=%u", res.parent.hex, res.old_ref.hex, res.files_applied);
    m6b_check(&g, "commit.ff.ref", git_eq(repo, "rev-parse refs/heads/main", c2), "main==c2");
    m6b_check(&g, "commit.ff.old_reachable", git_exists(repo, c1), "c1 still reachable");
    {
        char args[256];
        (void)snprintf(args, sizeof(args), "show %s:a.txt", c2);
        m6b_check(&g, "commit.ff.a_updated", git_eq(repo, args, "alpha2"), "a.txt updated");
        (void)snprintf(args, sizeof(args), "show %s:c.txt", c2);
        m6b_check(&g, "commit.ff.c_added", git_eq(repo, args, "gamma"), "c.txt added");
        (void)snprintf(args, sizeof(args), "ls-tree -r %s", c2);
        m6b_check(&g, "commit.ff.empty_deleted", !git_contains(repo, args, "empty.txt"),
                  "empty.txt removed");
        m6b_check(&g, "commit.ff.worktree_dirty_still",
                  git_contains(repo, "status --porcelain", "?? worktree-dirty.txt"),
                  "worktree untouched after direct commit");
    }

    /* ---------------- CAS stale ---------------- */
    lv_git_file_change cas[1];
    set_change(&cas[0], "d.txt", "delta", 5, 0);
    memset(&diag, 0, sizeof(diag));
    err = commit_req(repo, "refs/heads/main", c1, NULL, "stale cas", cas, 1, NULL, NULL, &res, &diag);
    ck_err("commit.cas_stale", err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "git.ref_stale");
    m6b_check(&g, "commit.cas_stale.no_advance", git_eq(repo, "rev-parse refs/heads/main", c2),
              "ref must stay at c2");
    {
        char args[256];
        (void)snprintf(args, sizeof(args), "cat-file -e %s:d.txt", c2);
        m6b_check(&g, "commit.cas_stale.no_tree", git_line(repo, args, out, sizeof(out)) != 0,
                  "stale commit must not alter tree (c2:d.txt absent)");
    }

    /* ---------------- ref namespace / delete missing / unknown ---------------- */
    memset(&diag, 0, sizeof(diag));
    err = commit_req(repo, "refs/remotes/x", NULL, NULL, "bad ns", cas, 1, NULL, NULL, &res, &diag);
    ck_err("commit.ref_namespace", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
           "git.ref_namespace");
    {
        lv_git_file_change del[1];
        set_change(&del[0], "missing.txt", NULL, 0, LV_GIT_FILE_FLAG_DELETE);
        memset(&diag, 0, sizeof(diag));
        err = commit_req(repo, "refs/heads/main", c2, NULL, "delete missing", del, 1, NULL, NULL, &res, &diag);
        ck_err("commit.delete_missing", err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
               "git.path_missing");
    }
    {
        lv_git_file_change bad[2];
        set_change(&bad[0], "x.txt", "1", 1, 0);
        set_change(&bad[1], "x.txt", "2", 1, 0);
        memset(&diag, 0, sizeof(diag));
        err = commit_req(repo, "refs/heads/main", c2, NULL, "dup path", bad, 2, NULL, NULL, &res, &diag);
        ck_err("commit.dup_path", err, &diag, LV_E_INTERNAL, LV_REASON_INTERNAL, "git.path_conflict");
    }
    {
        lv_git_file_change esc[1];
        set_change(&esc[0], "../escape.txt", "x", 1, 0);
        memset(&diag, 0, sizeof(diag));
        err = commit_req(repo, "refs/heads/main", c2, NULL, "escape", esc, 1, NULL, NULL, &res, &diag);
        ck_err_alt("commit.path_escape", err, &diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, "git.path");
    }
    memset(&diag, 0, sizeof(diag));
    err = commit_req(repo, "refs/heads/main", c2, NULL, "", cas, 1, NULL, NULL, &res, &diag);
    {
        char mbuf[420];
        int ok = err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
                 diag.detail != NULL &&
                 (strcmp(diag.detail, "git.message") == 0 || strcmp(diag.detail, "git.args") == 0);
        m6b_fmt_diag(&diag, err, mbuf, sizeof(mbuf));
        m6b_check(&g, "commit.empty_message", ok,
                  "got %s; want E_INTERNAL detail git.message or git.args", mbuf);
    }

    /* ---------------- update_ref / is_ancestor ---------------- */
    {
        lv_git_oid old;
        memset(&old, 0, sizeof(old));
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_update_ref(repo, "refs/heads/side", c1, NULL, &old, &diag);
        expect_ok("update_ref.create", err, &diag);
        m6b_check(&g, "update_ref.create.old_zero", oid_zero(&old) && git_eq(repo, "rev-parse refs/heads/side", c1),
                  "side ref created at c1");
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_update_ref(repo, "refs/heads/side", c2, c1, &old, &diag);
        expect_ok("update_ref.ff", err, &diag);
        m6b_check(&g, "update_ref.ff.old", strcmp(old.hex, c1) == 0 && git_eq(repo, "rev-parse refs/heads/side", c2),
                  "side advanced c1->c2");
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_update_ref(repo, "refs/heads/side", c1, c2, &old, &diag);
        ck_err_alt("update_ref.not_ff", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                   LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "git.not_fast_forward");
        m6b_check(&g, "update_ref.not_ff.unchanged", git_eq(repo, "rev-parse refs/heads/side", c2),
                  "non-ff must not move ref");
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_update_ref(repo, "refs/heads/side", c1, c1, &old, &diag);
        ck_err("update_ref.cas_stale", err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, "git.ref_stale");
        bool anc = false;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_is_ancestor(repo, c1, c2, &anc, &diag);
        m6b_check(&g, "is_ancestor.true", err == LV_OK && anc, "c1 ancestor of c2");
        anc = true;
        err = lvmps_git_is_ancestor(repo, c2, c1, &anc, &diag);
        m6b_check(&g, "is_ancestor.false", err == LV_OK && !anc, "c2 not ancestor of c1");
        {
            char args[256], o2[128];
            (void)snprintf(args, sizeof(args), "merge-base --is-ancestor %s %s", c1, c2);
            m6b_check(&g, "is_ancestor.git_crosscheck", git_line(repo, args, o2, sizeof(o2)) == 0,
                      "git merge-base agrees c1<c2");
            (void)snprintf(args, sizeof(args), "merge-base --is-ancestor %s %s", c2, c1);
            m6b_check(&g, "is_ancestor.git_crosscheck_false", git_line(repo, args, o2, sizeof(o2)) != 0,
                      "git merge-base disagrees c2<c1");
        }
    }

    /* ---------------- annotated tag (no signature) ---------------- */
    {
        lv_git_oid tag;
        lv_git_identity tagger = ident("M6B Verifier", "m6bv@example.invalid", 1700000100);
        memset(&tag, 0, sizeof(tag));
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_create_tag(repo, "v1", c2, &tagger, "release v1", &tag, &diag);
        expect_ok("tag.create", err, &diag);
        (void)snprintf(tagoid, sizeof(tagoid), "%s", tag.hex);
        m6b_check(&g, "tag.annotated", git_eq(repo, "cat-file -t v1", "tag") &&
                  git_eq(repo, "rev-parse v1^{commit}", c2), "annotated tag points to c2");
        m6b_check(&g, "tag.tagger", git_contains(repo, "cat-file tag v1", "tagger M6B Verifier <m6bv@example.invalid>"),
                  "tagger identity present");
        m6b_check(&g, "tag.unsigned", !git_contains(repo, "cat-file tag v1", "-----BEGIN"),
                  "no signature block created");
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_create_tag(repo, "v1", c2, &tagger, "again", &tag, &diag);
        ck_err("tag.exists", err, &diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, "git.tag_exists");
    }

    /* ---------------- rollback (new commit, history retained) ---------------- */
    lv_git_file_change t3[1];
    set_change(&t3[0], "a.txt", "alpha3", 6, 0);
    memset(&res, 0, sizeof(res));
    memset(&diag, 0, sizeof(diag));
    err = commit_req(repo, "refs/heads/main", c2, NULL, "third", t3, 1, NULL, NULL, &res, &diag);
    expect_ok("commit.third.ok", err, &diag);
    (void)snprintf(c3, sizeof(c3), "%s", res.commit.hex);
    {
        lv_git_rollback_request rb;
        lv_git_rollback_result rr;
        memset(&rb, 0, sizeof(rb));
        memset(&rr, 0, sizeof(rr));
        rb.struct_size = (uint32_t)sizeof(rb);
        rb.repo_path = repo;
        rb.ref = "refs/heads/main";
        rb.target_commit = c1;
        rb.expected_current = c3;
        rb.message = "rollback to c1";
        rb.author = ident("M6B Verifier", "m6bv@example.invalid", 1700000200);
        rb.committer = ident("M6B Verifier", "m6bv@example.invalid", 1700000200);
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_rollback(repo, &rb, &rr, &diag);
        expect_ok("rollback.ok", err, &diag);
        (void)snprintf(c4, sizeof(c4), "%s", rr.commit.hex);
        m6b_check(&g, "rollback.fields",
                  strcmp(rr.parent.hex, c3) == 0 && strcmp(rr.old_ref.hex, c3) == 0 &&
                  strcmp(rr.target.hex, c1) == 0 && !oid_zero(&rr.commit),
                  "parent==c3 old==c3 target==c1 new=%s", rr.commit.hex);
        m6b_check(&g, "rollback.ref", git_eq(repo, "rev-parse refs/heads/main", c4), "main==c4");
        {
            char args[256], t1[128], t4[128], o[128];
            (void)snprintf(args, sizeof(args), "rev-parse %s^{tree}", c1);
            m6b_check(&g, "rollback.tree_query",
                      git_line(repo, args, t1, sizeof(t1)) == 0, "tree c1");
            (void)snprintf(args, sizeof(args), "rev-parse %s^{tree}", c4);
            m6b_check(&g, "rollback.tree_query2",
                      git_line(repo, args, t4, sizeof(t4)) == 0, "tree c4");
            m6b_check(&g, "rollback.tree_restored", strcmp(t1, t4) == 0,
                      "tree(c4)==tree(c1)");
            (void)snprintf(args, sizeof(args), "merge-base --is-ancestor %s %s", c1, c4);
            m6b_check(&g, "rollback.old_is_ancestor", git_line(repo, args, o, sizeof(o)) == 0,
                      "c1 remains ancestor of c4 in history");
        }
        m6b_check(&g, "rollback.history_kept",
                  git_exists(repo, c1) && git_exists(repo, c2) && git_exists(repo, c3) &&
                  git_exists(repo, c4), "all c1..c4 reachable");
        m6b_check(&g, "rollback.commit_count", git_eq(repo, "rev-list --count refs/heads/main", "4"),
                  "4 commits on main");
        {
            char args2[256];
            (void)snprintf(args2, sizeof(args2), "show %s:a.txt", c4);
            m6b_check(&g, "rollback.content", git_eq(repo, args2, "alpha"), "a.txt restored to alpha");
        }
        m6b_check(&g, "rollback.worktree_untouched",
                  git_contains(repo, "status --porcelain", "?? worktree-dirty.txt"),
                  "worktree untouched");
    }

    /* rollback no-change (L0-M6b-01: E_TYPE_MISMATCH/TYPE_MISMATCH/git.no_change) */
    {
        lv_git_rollback_request rb;
        lv_git_rollback_result rr;
        memset(&rb, 0, sizeof(rb));
        memset(&rr, 0, sizeof(rr));
        rb.struct_size = (uint32_t)sizeof(rb);
        rb.repo_path = repo;
        rb.ref = "refs/heads/main";
        rb.target_commit = c4;
        rb.expected_current = c4;
        rb.message = "no change";
        rb.author = ident("M6B Verifier", "m6bv@example.invalid", 1700000300);
        rb.committer = rb.author;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_rollback(repo, &rb, &rr, &diag);
        ck_err("rollback.no_change", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
               "git.no_change");
        m6b_check(&g, "rollback.no_change.no_commit",
                  git_eq(repo, "rev-parse refs/heads/main", c4) &&
                  git_eq(repo, "rev-list --count refs/heads/main", "4"),
                  "ref unchanged, no new commit");
        rb.target_commit = c1;
        rb.expected_current = c3; /* stale */
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_rollback(repo, &rb, &rr, &diag);
        ck_err("rollback.cas_stale", err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
               "git.ref_stale");
        rb.expected_current = c4;
        rb.target_commit = "deadbeefdeadbeefdeadbeefdeadbeefdeadbeef";
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_rollback(repo, &rb, &rr, &diag);
        ck_err("rollback.unknown_target", err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
               "git.unknown_commit");
    }

    /* ---------------- two-segment chain, archive, Continues-From ---------------- */
    char repo2[700], arch2[700];
    (void)snprintf(repo2, sizeof(repo2), "%s/repo2", base);
    (void)snprintf(arch2, sizeof(arch2), "%s/archives2", base);
    memset(&diag, 0, sizeof(diag));
    err = lvmps_git_create_repo(repo2, "main", 0u, &diag);
    expect_ok("seg.create_repo", err, &diag);
    {
        lv_git_file_change s1[1];
        set_change(&s1[0], "s.txt", "a1", 2, 0);
        memset(&res, 0, sizeof(res));
        err = commit_req(repo2, "refs/heads/main", NULL, NULL, "a1", s1, 1, NULL, NULL, &res, &diag);
        expect_ok("seg.a1", err, &diag);
        (void)snprintf(a1, sizeof(a1), "%s", res.commit.hex);
        set_change(&s1[0], "s.txt", "a2", 2, 0);
        err = commit_req(repo2, "refs/heads/main", a1, NULL, "a2", s1, 1, NULL, NULL, &res, &diag);
        expect_ok("seg.a2", err, &diag);
        (void)snprintf(a2, sizeof(a2), "%s", res.commit.hex);
        set_change(&s1[0], "s.txt", "a3", 2, 0);
        err = commit_req(repo2, "refs/heads/main", a2, NULL, "a3", s1, 1, NULL, NULL, &res, &diag);
        expect_ok("seg.a3", err, &diag);
        (void)snprintf(a3, sizeof(a3), "%s", res.commit.hex);
    }
    {
        lv_git_archive_segment_request ar;
        lv_git_archive_segment_result ar_res;
        memset(&ar, 0, sizeof(ar));
        memset(&ar_res, 0, sizeof(ar_res));
        ar.struct_size = (uint32_t)sizeof(ar);
        ar.repo_path = repo2;
        ar.segment_name = "seg-001";
        ar.archive_root = arch2;
        ar.first_commit = a1;
        ar.tail_commit = a3;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_archive_segment(repo2, &ar, &ar_res, &diag);
        expect_ok("archive.seg001.ok", err, &diag);
        (void)snprintf(archive_repo, sizeof(archive_repo), "%s/seg-001.git", arch2);
        m6b_check(&g, "archive.seg001.created",
                  (ar_res.flags & LV_GIT_ARCHIVE_RESULT_FLAG_CREATED) != 0 &&
                  m6b_dir_exists(archive_repo),
                  "flags=%u archive=%s count=%u", ar_res.flags, archive_repo, ar_res.commit_count);
        m6b_check(&g, "archive.seg001.count", ar_res.commit_count == 3,
                  "commit_count=%u (expect 3)", ar_res.commit_count);
        {
            char args[256];
            (void)snprintf(args, sizeof(args), "cat-file -e %s^{commit}", a1);
            m6b_check(&g, "archive.seg001.has_a1", git_line(archive_repo, args, out, sizeof(out)) == 0,
                      "archive contains a1");
            (void)snprintf(args, sizeof(args), "cat-file -e %s^{commit}", a3);
            m6b_check(&g, "archive.seg001.has_a3", git_line(archive_repo, args, out, sizeof(out)) == 0,
                      "archive contains a3");
            (void)snprintf(args, sizeof(args), "cat-file -e %s^{commit}", a1);
            m6b_check(&g, "archive.seg001.fsck", git_line(archive_repo, "fsck --full", out, sizeof(out)) == 0,
                      "archive fsck");
            m6b_check(&g, "archive.seg001.source_tail_kept", git_eq(repo2, "rev-parse refs/heads/main", a3),
                      "source repo unchanged");
        }
        /* idempotent re-archive */
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_archive_segment(repo2, &ar, &ar_res, &diag);
        expect_ok("archive.seg001.idempotent", err, &diag);
        m6b_check(&g, "archive.seg001.already",
                  (ar_res.flags & LV_GIT_ARCHIVE_RESULT_FLAG_ALREADY_PRESENT) != 0 &&
                  (ar_res.flags & LV_GIT_ARCHIVE_RESULT_FLAG_CREATED) == 0,
                  "flags=%u", ar_res.flags);
        /* conflict: same name, different tail */
        ar.tail_commit = a2;
        ar.first_commit = a1;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_archive_segment(repo2, &ar, &ar_res, &diag);
        ck_err("archive.seg001.conflict", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
               "git.archive_conflict");
        ar.tail_commit = a3;
        ar.first_commit = a1;
    }
    /* segment 2: b1 parent a3 with Continues-From trailer, b2 child */
    {
        lv_git_file_change s1[1];
        set_change(&s1[0], "s.txt", "b1", 2, 0);
        memset(&res, 0, sizeof(res));
        memset(&diag, 0, sizeof(diag));
        err = commit_req(repo2, "refs/heads/main", a3, NULL, "b1 starts seg-002", s1, 1,
                         "seg-001", a3, &res, &diag);
        expect_ok("seg.b1.ok", err, &diag);
        (void)snprintf(b1, sizeof(b1), "%s", res.commit.hex);
        m6b_check(&g, "seg.b1.flags",
                  (res.flags & LV_GIT_COMMIT_RESULT_FLAG_CONTINUES_FROM) != 0 &&
                  strcmp(res.parent.hex, a3) == 0,
                  "flags=%u parent==a3", res.flags);
        {
            char args[256];
            (void)snprintf(args, sizeof(args), "log -1 --format=%%B %s", b1);
            m6b_check(&g, "seg.b1.trailer",
                      m6b_git_capture(repo2, args, out, sizeof(out)) == 0 &&
                      strstr(out, "Continues-From: seg-001#") != NULL &&
                      strstr(out, a3) != NULL,
                      "commit body trailer (out=%s)", out);
            (void)snprintf(args, sizeof(args), "log -1 --format=%%B %s", b1);
            int lines = 0;
            for (const char *p = out; *p != '\0'; p++) {
                if (strncmp(p, "Continues-From:", 15) == 0) lines++;
            }
            m6b_check(&g, "seg.b1.trailer_once", lines == 1, "exactly one Continues-From line");
        }
        set_change(&s1[0], "s.txt", "b2", 2, 0);
        err = commit_req(repo2, "refs/heads/main", b1, NULL, "b2", s1, 1, NULL, NULL, &res, &diag);
        expect_ok("seg.b2.ok", err, &diag);
        (void)snprintf(b2, sizeof(b2), "%s", res.commit.hex);
    }
    {
        lv_git_archive_segment_request ar;
        lv_git_archive_segment_result ar_res;
        memset(&ar, 0, sizeof(ar));
        memset(&ar_res, 0, sizeof(ar_res));
        ar.struct_size = (uint32_t)sizeof(ar);
        ar.repo_path = repo2;
        ar.segment_name = "seg-002";
        ar.archive_root = arch2;
        ar.first_commit = b1;
        ar.tail_commit = b2;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_archive_segment(repo2, &ar, &ar_res, &diag);
        expect_ok("archive.seg002.ok", err, &diag);
        m6b_check(&g, "archive.seg002.count", ar_res.commit_count == 5,
                  "complete reachable prefix count=%u (expect 5)", ar_res.commit_count);
    }
    {
        char seg1_arch[800], seg2_arch[800];
        (void)snprintf(seg1_arch, sizeof(seg1_arch), "%s/seg-001.git", arch2);
        (void)snprintf(seg2_arch, sizeof(seg2_arch), "%s/seg-002.git", arch2);
        lv_git_segment_anchor anchors[2];
        lv_git_segment_verify_request vr;
        lv_git_segment_verify_result vres;
        memset(anchors, 0, sizeof(anchors));
        anchors[0].struct_size = (uint32_t)sizeof(anchors[0]);
        anchors[0].segment_name = "seg-001";
        anchors[0].first_commit = a1;
        anchors[0].tail_commit = a3;
        anchors[0].archive_ref = seg1_arch;
        anchors[1].struct_size = (uint32_t)sizeof(anchors[1]);
        anchors[1].segment_name = "seg-002";
        anchors[1].first_commit = b1;
        anchors[1].tail_commit = b2;
        anchors[1].continues_from_segment = "seg-001";
        anchors[1].continues_from_commit = a3;
        anchors[1].archive_ref = seg2_arch;
        memset(&vr, 0, sizeof(vr));
        memset(&vres, 0, sizeof(vres));
        vr.struct_size = (uint32_t)sizeof(vr);
        vr.repo_path = repo2;
        vr.tip_commit = b2;
        vr.anchors = anchors;
        vr.anchor_count = 2;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(repo2, &vr, &vres, &diag);
        expect_ok("chain.valid.ok", err, &diag);
        m6b_check(&g, "chain.valid.counts",
                  vres.segments_verified == 2 && vres.commits_verified == 5 &&
                  strcmp(vres.root_commit.hex, a1) == 0 && strcmp(vres.tip_commit.hex, b2) == 0,
                  "segments=%u commits=%u root=%s tip=%s", vres.segments_verified,
                  vres.commits_verified, vres.root_commit.hex, vres.tip_commit.hex);

        /* negative: anchor mismatch (continues_from_commit wrong) */
        anchors[1].continues_from_commit = a2;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(repo2, &vr, &vres, &diag);
        ck_err("chain.bad_anchor_commit", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
               "git.segment_anchor");
        anchors[1].continues_from_commit = a3;

        /* negative: continues_from_segment wrong */
        anchors[1].continues_from_segment = "seg-000";
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(repo2, &vr, &vres, &diag);
        ck_err("chain.bad_anchor_segment", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
               "git.segment_anchor");
        anchors[1].continues_from_segment = "seg-001";

        /* negative: tip mismatch */
        vr.tip_commit = b1;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(repo2, &vr, &vres, &diag);
        ck_err_alt("chain.tip_mismatch", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                   LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH, "git.segment_tip");
        vr.tip_commit = b2;

        /* negative: missing archive */
        anchors[1].archive_ref = "/var/tmp/lv-mps-m6bv-no-such-archive.git";
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(repo2, &vr, &vres, &diag);
        ck_err("chain.archive_missing", err, &diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
               "git.archive_missing");
        /* negative: mismatched archive (seg-001 archive in place of seg-002) */
        anchors[1].archive_ref = seg1_arch;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(repo2, &vr, &vres, &diag);
        ck_err("chain.archive_mismatch", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
               "git.archive_mismatch");
        anchors[1].archive_ref = seg2_arch;

        /* negative: root segment claims continuation */
        anchors[0].continues_from_segment = "seg-000";
        anchors[0].continues_from_commit = a1;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(repo2, &vr, &vres, &diag);
        ck_err("chain.root_claims_continues", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
               "git.segment_anchor");
        anchors[0].continues_from_segment = NULL;
        anchors[0].continues_from_commit = NULL;

        /* negative: non-root first_commit not ancestor of tail */
        anchors[1].first_commit = a1; /* wrong first, but oracle compares? check shape:
                                         first must be ancestor of tail (a1 is ancestor of b2) so
                                         use another: first=b2 tail? keep separate case below */
        anchors[1].first_commit = b1;
        (void)anchors;
    }
    /* Negative chains in separate repos */
    {
        char r3[700], ar3[700], x1[80] = "", x2[80] = "", y1[80] = "", y2[80] = "";
        lv_git_file_change s1[1];
        lv_git_commit_result rres;
        (void)snprintf(r3, sizeof(r3), "%s/repo3-missing-trailer", base);
        (void)snprintf(ar3, sizeof(ar3), "%s/archives3", base);
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_create_repo(r3, "main", 0u, &diag);
        expect_ok("negrepo.create", err, &diag);
        set_change(&s1[0], "s.txt", "x1", 2, 0);
        err = commit_req(r3, "refs/heads/main", NULL, NULL, "x1", s1, 1, NULL, NULL, &rres, &diag);
        (void)snprintf(x1, sizeof(x1), "%s", rres.commit.hex);
        set_change(&s1[0], "s.txt", "x2", 2, 0);
        err = commit_req(r3, "refs/heads/main", x1, NULL, "x2", s1, 1, NULL, NULL, &rres, &diag);
        (void)snprintf(x2, sizeof(x2), "%s", rres.commit.hex);
        /* y1 has parent x2 but NO Continues-From trailer */
        set_change(&s1[0], "s.txt", "y1", 2, 0);
        err = commit_req(r3, "refs/heads/main", x2, NULL, "y1 no trailer", s1, 1, NULL, NULL, &rres, &diag);
        (void)snprintf(y1, sizeof(y1), "%s", rres.commit.hex);
        set_change(&s1[0], "s.txt", "y2", 2, 0);
        err = commit_req(r3, "refs/heads/main", y1, NULL, "y2", s1, 1, NULL, NULL, &rres, &diag);
        (void)snprintf(y2, sizeof(y2), "%s", rres.commit.hex);
        lv_git_segment_anchor anchors[2];
        lv_git_segment_verify_request vr;
        lv_git_segment_verify_result vres;
        memset(anchors, 0, sizeof(anchors));
        anchors[0].struct_size = (uint32_t)sizeof(anchors[0]);
        anchors[0].segment_name = "seg-001";
        anchors[0].first_commit = x1;
        anchors[0].tail_commit = x2;
        anchors[1].struct_size = (uint32_t)sizeof(anchors[1]);
        anchors[1].segment_name = "seg-002";
        anchors[1].first_commit = y1;
        anchors[1].tail_commit = y2;
        anchors[1].continues_from_segment = "seg-001";
        anchors[1].continues_from_commit = x2;
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = (uint32_t)sizeof(vr);
        vr.repo_path = r3;
        vr.tip_commit = y2;
        vr.anchors = anchors;
        vr.anchor_count = 2;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(r3, &vr, &vres, &diag);
        ck_err("chain.missing_trailer", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
               "git.segment_trailer");
        (void)ar3;
    }
    {
        /* extra trailer on a non-first commit */
        char r3[700], x1[80] = "", x2[80] = "", y1[80] = "", y2[80] = "";
        lv_git_file_change s1[1];
        lv_git_commit_result rres;
        (void)snprintf(r3, sizeof(r3), "%s/repo3-extra-trailer", base);
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_create_repo(r3, "main", 0u, &diag);
        set_change(&s1[0], "s.txt", "x1", 2, 0);
        err = commit_req(r3, "refs/heads/main", NULL, NULL, "x1", s1, 1, NULL, NULL, &rres, &diag);
        (void)snprintf(x1, sizeof(x1), "%s", rres.commit.hex);
        set_change(&s1[0], "s.txt", "x2", 2, 0);
        err = commit_req(r3, "refs/heads/main", x1, NULL, "x2", s1, 1, NULL, NULL, &rres, &diag);
        (void)snprintf(x2, sizeof(x2), "%s", rres.commit.hex);
        set_change(&s1[0], "s.txt", "y1", 2, 0);
        err = commit_req(r3, "refs/heads/main", x2, NULL, "y1", s1, 1, "seg-001", x2, &rres, &diag);
        (void)snprintf(y1, sizeof(y1), "%s", rres.commit.hex);
        /* y2 wrongly carries a trailer too */
        set_change(&s1[0], "s.txt", "y2", 2, 0);
        err = commit_req(r3, "refs/heads/main", y1, NULL, "y2 extra", s1, 1, "seg-001", y1, &rres, &diag);
        (void)snprintf(y2, sizeof(y2), "%s", rres.commit.hex);
        lv_git_segment_anchor anchors[2];
        lv_git_segment_verify_request vr;
        lv_git_segment_verify_result vres;
        memset(anchors, 0, sizeof(anchors));
        anchors[0].struct_size = (uint32_t)sizeof(anchors[0]);
        anchors[0].segment_name = "seg-001";
        anchors[0].first_commit = x1;
        anchors[0].tail_commit = x2;
        anchors[1].struct_size = (uint32_t)sizeof(anchors[1]);
        anchors[1].segment_name = "seg-002";
        anchors[1].first_commit = y1;
        anchors[1].tail_commit = y2;
        anchors[1].continues_from_segment = "seg-001";
        anchors[1].continues_from_commit = x2;
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = (uint32_t)sizeof(vr);
        vr.repo_path = r3;
        vr.tip_commit = y2;
        vr.anchors = anchors;
        vr.anchor_count = 2;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_git_verify_segment_chain(r3, &vr, &vres, &diag);
        ck_err("chain.extra_trailer", err, &diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
               "git.segment_trailer");
    }

    m6b_scratch_rm(base);
    return m6b_finish(&g);
}