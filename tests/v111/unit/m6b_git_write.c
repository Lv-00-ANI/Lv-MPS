/* M6b git write extension: real git plumbing integration test.
 *
 * Exercises repository creation, direct-object commits (no working tree or
 * index), CAS ref updates, annotated tags, ancestry, new-commit rollback,
 * segment archive and segment-chain verification against real repositories
 * under /var/tmp (never the workspace repository).
 */
#include <lvmps/common.h>
#include <lvmps/kernel/git.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static char g_root[512];
static char g_repo[640];
static char g_arch_root[640];

static void run_cmd(const char *cmd, char *out, size_t cap)
{
    FILE *fp = popen(cmd, "r");
    size_t n;
    if (fp == NULL) {
        fprintf(stderr, "popen failed: %s\n", cmd);
        exit(1);
    }
    out[0] = '\0';
    if (fgets(out, (int)cap, fp) == NULL) {
        out[0] = '\0';
    }
    pclose(fp);
    n = strlen(out);
    while (n > 0u && (out[n - 1u] == '\n' || out[n - 1u] == '\r')) {
        out[--n] = '\0';
    }
}

static lv_git_identity ident(const char *name)
{
    lv_git_identity id;
    memset(&id, 0, sizeof(id));
    id.name = name;
    id.email = "dev@example.test";
    id.when_seconds = 1700000000;
    id.tz_offset_minutes = 0;
    return id;
}

static lv_git_file_change change_add(const char *path, const char *text)
{
    lv_git_file_change c;
    memset(&c, 0, sizeof(c));
    c.struct_size = sizeof(c);
    c.path = path;
    c.data.ptr = (const uint8_t *)text;
    c.data.len = strlen(text);
    return c;
}

static lv_git_file_change change_delete(const char *path)
{
    lv_git_file_change c;
    memset(&c, 0, sizeof(c));
    c.struct_size = sizeof(c);
    c.flags = LV_GIT_FILE_FLAG_DELETE;
    c.path = path;
    return c;
}

static lv_err commit_one(const char *ref, const char *expected_old,
                         const char *parent, const char *msg,
                         const lv_git_file_change *ch, uint32_t n,
                         const char *seg, const char *seg_commit,
                         lv_git_commit_result *res, lv_diag *diag)
{
    lv_git_commit_request req;
    lv_git_identity a = ident("Alice");
    lv_git_identity c = ident("Alice");
    memset(&req, 0, sizeof(req));
    req.struct_size = sizeof(req);
    req.repo_path = g_repo;
    req.ref = ref;
    req.expected_old = expected_old;
    req.parent = parent;
    req.message = msg;
    req.author = a;
    req.committer = c;
    req.changes = ch;
    req.change_count = n;
    req.continues_from_segment = seg;
    req.continues_from_commit = seg_commit;
    return lvmps_git_commit(g_repo, &req, res, diag);
}

int main(void)
{
    lv_diag diag;
    lv_err err;
    lv_git_commit_result cr;
    lv_git_commit_result cr2;
    lv_git_commit_result cr3;
    lv_git_commit_result cr4;
    lv_git_oid old_ref;
    lv_git_oid tag_oid;
    lv_git_rollback_result rb;
    lv_git_archive_segment_result ar;
    lv_git_segment_verify_result vr;
    lv_git_file_change ch[2];
    char out[1024];
    char cmd[2048];
    char arch_path[800];
    bool is_anc = false;

    snprintf(g_root, sizeof(g_root), "/var/tmp/lvmps-m6b-git-XXXXXX");
    CHECK(mkdtemp(g_root) != NULL);
    snprintf(g_repo, sizeof(g_repo), "%s/repo", g_root);
    snprintf(g_arch_root, sizeof(g_arch_root), "%s/archives", g_root);
    snprintf(arch_path, sizeof(arch_path), "%s/seg-1.git", g_arch_root);

    /* create_repo: new repo, reject existing/non-empty. */
    err = lvmps_git_create_repo(g_repo, "main", 0u, &diag);
    CHECK(err == LV_OK);
    err = lvmps_git_create_repo(g_repo, "main", 0u, &diag);
    CHECK(err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
          diag.detail != NULL && strcmp(diag.detail, LVMPS_GIT_DETAIL_EXISTS) == 0);
    snprintf(cmd, sizeof(cmd), "git -C %s symbolic-ref --short HEAD 2>/dev/null", g_repo);
    run_cmd(cmd, out, sizeof(out));
    CHECK(strcmp(out, "main") == 0);

    /* Root commit: explicit file contents, working tree untouched. */
    ch[0] = change_add("lib/a.txt", "alpha\n");
    memset(&cr, 0, sizeof(cr));
    err = commit_one("refs/heads/main", NULL, NULL, "root commit", ch, 1u, NULL, NULL,
                     &cr, &diag);
    if (err != LV_OK) { fprintf(stderr, "root commit err=%d reason=%s detail=%s\n", (int)err, lvmps_reason_name(diag.reason), diag.detail ? diag.detail : "(null)"); }
    CHECK(err == LV_OK);
    CHECK((cr.flags & LV_GIT_COMMIT_RESULT_FLAG_CREATED_REF) != 0u);
    CHECK(cr.files_applied == 1u);
    CHECK(cr.parent.hex[0] == '\0');
    CHECK(cr.old_ref.hex[0] == '\0');
    CHECK(strlen(cr.commit.hex) == 40u);
    {
        char wt_path[800];
        snprintf(wt_path, sizeof(wt_path), "%s/lib/a.txt", g_repo);
        CHECK(access(wt_path, F_OK) != 0); /* no working-tree file was created */
        snprintf(wt_path, sizeof(wt_path), "%s/.git/index", g_repo);
        CHECK(access(wt_path, F_OK) != 0); /* repository index untouched */
        snprintf(wt_path, sizeof(wt_path), "%s/refs.txt", g_root);
    }
    snprintf(cmd, sizeof(cmd), "git -C %s cat-file -p HEAD:lib/a.txt", g_repo);
    run_cmd(cmd, out, sizeof(out));
    CHECK(strcmp(out, "alpha") == 0);

    /* Second commit: add, replace, delete explicitly. */
    {
        lv_git_file_change c2[3];
        c2[0] = change_add("lib/b.txt", "beta\n");
        c2[1] = change_add("lib/a.txt", "alpha2\n");
        c2[2] = change_add("bin/run.sh", "#!/bin/sh\n");
        c2[2].flags = LV_GIT_FILE_FLAG_EXECUTABLE;
        memset(&cr2, 0, sizeof(cr2));
        err = commit_one("refs/heads/main", cr.commit.hex, NULL, "second", c2, 3u,
                         NULL, NULL, &cr2, &diag);
        CHECK(err == LV_OK);
        CHECK(strcmp(cr2.parent.hex, cr.commit.hex) == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s cat-file -p HEAD:lib/a.txt", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "alpha2") == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s ls-tree HEAD bin/run.sh | cut -d' ' -f1", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "100755") == 0);
    }

    /* Delete an existing path, then reject deleting a missing path (no advance). */
    ch[0] = change_delete("lib/b.txt");
    memset(&cr3, 0, sizeof(cr3));
    err = commit_one("refs/heads/main", cr2.commit.hex, NULL, "delete b", ch, 1u,
                     NULL, NULL, &cr3, &diag);
    CHECK(err == LV_OK);
    ch[0] = change_delete("lib/missing.txt");
    err = commit_one("refs/heads/main", cr3.commit.hex, NULL, "delete missing", ch, 1u,
                     NULL, NULL, &cr4, &diag);
    CHECK(err == LV_E_STALE_HANDLE && diag.reason == LV_REASON_HANDLE_STALE &&
          diag.detail != NULL && strcmp(diag.detail, LVMPS_GIT_DETAIL_PATH_MISSING) == 0);
    snprintf(cmd, sizeof(cmd), "git -C %s rev-parse refs/heads/main", g_repo);
    run_cmd(cmd, out, sizeof(out));
    CHECK(strcmp(out, cr3.commit.hex) == 0);

    /* CAS mismatch is rejected without moving the ref. */
    {
        lv_git_file_change c2[1];
        c2[0] = change_add("lib/c.txt", "gamma\n");
        err = commit_one("refs/heads/main", cr.commit.hex, NULL, "stale cas", c2, 1u,
                         NULL, NULL, &cr4, &diag);
        CHECK(err == LV_E_STALE_HANDLE && diag.reason == LV_REASON_HANDLE_STALE &&
              diag.detail != NULL && strcmp(diag.detail, LVMPS_GIT_DETAIL_REF_STALE) == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s rev-parse refs/heads/main", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, cr3.commit.hex) == 0);
    }

    /* Duplicate and file-vs-directory path conflicts. */
    {
        lv_git_file_change c2[2];
        c2[0] = change_add("x.txt", "1");
        c2[1] = change_add("x.txt", "2");
        err = commit_one("refs/heads/main", cr3.commit.hex, NULL, "dup", c2, 2u,
                         NULL, NULL, &cr4, &diag);
        CHECK(err == LV_E_INTERNAL && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_GIT_DETAIL_PATH_CONFLICT) == 0);
        c2[0] = change_add("dir", "1");
        c2[1] = change_add("dir/child", "2");
        err = commit_one("refs/heads/main", cr3.commit.hex, NULL, "conflict", c2, 2u,
                         NULL, NULL, &cr4, &diag);
        CHECK(err == LV_E_INTERNAL && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_GIT_DETAIL_PATH_CONFLICT) == 0);
    }

    /* Path escaping and ref namespace are rejected. */
    {
        lv_git_file_change c2[1];
        c2[0] = change_add("../escape", "x");
        err = commit_one("refs/heads/main", cr3.commit.hex, NULL, "escape", c2, 1u,
                         NULL, NULL, &cr4, &diag);
        CHECK(err == LV_E_INTERNAL);
        c2[0] = change_add("ok.txt", "x");
        err = commit_one("refs/other/main", cr3.commit.hex, NULL, "ns", c2, 1u,
                         NULL, NULL, &cr4, &diag);
        CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_GIT_DETAIL_REF_NAMESPACE) == 0);
    }

    /* update_ref: create branch, fast-forward, non-ff rejection, tag create. */
    err = lvmps_git_update_ref(g_repo, "refs/heads/side", cr.commit.hex, NULL,
                               &old_ref, &diag);
    CHECK(err == LV_OK && old_ref.hex[0] == '\0');
    err = lvmps_git_update_ref(g_repo, "refs/heads/side", cr3.commit.hex,
                               cr.commit.hex, &old_ref, &diag);
    CHECK(err == LV_OK && strcmp(old_ref.hex, cr.commit.hex) == 0);
    err = lvmps_git_update_ref(g_repo, "refs/heads/side", cr.commit.hex,
                               cr3.commit.hex, &old_ref, &diag);
    CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
          strcmp(diag.detail, LVMPS_GIT_DETAIL_NOT_FAST_FORWARD) == 0);
    err = lvmps_git_update_ref(g_repo, "refs/tags/light", cr.commit.hex, NULL,
                               &old_ref, &diag);
    CHECK(err == LV_OK);
    err = lvmps_git_update_ref(g_repo, "refs/tags/light", cr.commit.hex, NULL,
                               &old_ref, &diag);
    CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
          strcmp(diag.detail, LVMPS_GIT_DETAIL_TAG_EXISTS) == 0);
    err = lvmps_git_update_ref(g_repo, "refs/remotes/origin/x", cr.commit.hex, NULL,
                               &old_ref, &diag);
    CHECK(err == LV_E_OUT_OF_SCOPE);

    /* Annotated tag (unsigned) pointing at a commit. */
    {
        lv_git_identity tagger = ident("Tagger");
        err = lvmps_git_create_tag(g_repo, "v1.0", cr2.commit.hex, &tagger,
                                   "release v1.0", &tag_oid, &diag);
        CHECK(err == LV_OK);
        snprintf(cmd, sizeof(cmd), "git -C %s cat-file -t refs/tags/v1.0", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "tag") == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s cat-file -p refs/tags/v1.0 | grep -c '^tagger '", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "1") == 0);
        err = lvmps_git_create_tag(g_repo, "v1.0", cr2.commit.hex, &tagger,
                                   "again", &tag_oid, &diag);
        CHECK(err == LV_E_OUT_OF_SCOPE && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_GIT_DETAIL_TAG_EXISTS) == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s cat-file -p refs/tags/v1.0 | grep -c '^gpgsig '", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "0") == 0);
    }

    /* is_ancestor. */
    err = lvmps_git_is_ancestor(g_repo, cr.commit.hex, cr3.commit.hex, &is_anc, &diag);
    CHECK(err == LV_OK && is_anc);
    err = lvmps_git_is_ancestor(g_repo, cr3.commit.hex, cr.commit.hex, &is_anc, &diag);
    CHECK(err == LV_OK && !is_anc);
    err = lvmps_git_is_ancestor(g_repo, "0000000000000000000000000000000000000000",
                                cr3.commit.hex, &is_anc, &diag);
    CHECK(err == LV_E_STALE_HANDLE && diag.detail != NULL &&
          strcmp(diag.detail, LVMPS_GIT_DETAIL_UNKNOWN_COMMIT) == 0);

    /* Rollback: new commit restoring the first commit's tree; history kept. */
    {
        lv_git_rollback_request rq;
        lv_git_identity a = ident("Alice");
        memset(&rq, 0, sizeof(rq));
        rq.struct_size = sizeof(rq);
        rq.repo_path = g_repo;
        rq.ref = "refs/heads/main";
        rq.target_commit = cr.commit.hex;
        rq.expected_current = cr3.commit.hex;
        rq.message = "rollback to root tree";
        rq.author = a;
        rq.committer = a;
        memset(&rb, 0, sizeof(rb));
        err = lvmps_git_rollback(g_repo, &rq, &rb, &diag);
        CHECK(err == LV_OK);
        CHECK(strcmp(rb.parent.hex, cr3.commit.hex) == 0);
        CHECK(strcmp(rb.target.hex, cr.commit.hex) == 0);
        CHECK(strcmp(rb.commit.hex, cr3.commit.hex) != 0);
        snprintf(cmd, sizeof(cmd), "git -C %s rev-parse refs/heads/main", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, rb.commit.hex) == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s cat-file -p HEAD:lib/a.txt", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "alpha") == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s merge-base --is-ancestor %s HEAD && echo yes",
                 g_repo, cr3.commit.hex);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "yes") == 0);
        /* Same tree again -> no_change, no commit. */
        {
            char expected[LVMPS_GIT_OID_HEX_MAX + 1u];
            lv_git_rollback_result rb2;
            memcpy(expected, rb.commit.hex, sizeof(expected));
            rq.expected_current = expected;
            memset(&rb2, 0, sizeof(rb2));
            err = lvmps_git_rollback(g_repo, &rq, &rb2, &diag);
        }
        CHECK(err == LV_E_TYPE_MISMATCH && diag.reason == LV_REASON_TYPE_MISMATCH &&
              diag.detail != NULL && strcmp(diag.detail, LVMPS_GIT_DETAIL_NO_CHANGE) == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s fsck --no-progress --strict 2>&1 | grep -c error", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "0") == 0);
    }

    /* Segment archive and chain verification.
     * seg-1: root -> c2 -> c3. seg-2 starts at c4 with Continues-From trailer. */
    {
        lv_git_file_change c2[1];
        lv_git_commit_result s2a;
        lv_git_commit_result s2b;
        lv_git_commit_result tmp;
        lv_git_archive_segment_request arq;
        lv_git_segment_anchor anchors[2];
        lv_git_segment_verify_request vrq;
        lv_git_oid main_now;

        err = lvmps_git_resolve(g_repo, "refs/heads/main", &main_now, &diag);
        CHECK(err == LV_OK);
        /* Reset the branch via a fresh branch name for clarity. */
        err = lvmps_git_update_ref(g_repo, "refs/heads/seg2", cr3.commit.hex, NULL,
                                   &old_ref, &diag);
        CHECK(err == LV_OK);
        c2[0] = change_add("seg2/a.txt", "s2\n");
        memset(&s2a, 0, sizeof(s2a));
        err = commit_one("refs/heads/seg2", cr3.commit.hex, NULL, "segment two start",
                         c2, 1u, "seg-1", cr3.commit.hex, &s2a, &diag);
        CHECK(err == LV_OK);
        CHECK((s2a.flags & LV_GIT_COMMIT_RESULT_FLAG_CONTINUES_FROM) != 0u);
        snprintf(cmd, sizeof(cmd), "git -C %s show -s --format=%%B refs/heads/seg2 | grep '^Continues-From:'", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strncmp(out, "Continues-From: seg-1#", 22u) == 0);
        /* Trailer is parsed by git's own trailer machinery (interoperable). */
        snprintf(cmd, sizeof(cmd), "git -C %s log -1 --format='%%(trailers:key=Continues-From,valueonly)' refs/heads/seg2", g_repo);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strncmp(out, "seg-1#", 6u) == 0);
        c2[0] = change_add("seg2/b.txt", "s2b\n");
        memset(&s2b, 0, sizeof(s2b));
        err = commit_one("refs/heads/seg2", s2a.commit.hex, NULL, "segment two end",
                         c2, 1u, NULL, NULL, &s2b, &diag);
        CHECK(err == LV_OK);

        /* Archive segment 1 as a self-contained prefix repository. */
        memset(&arq, 0, sizeof(arq));
        arq.struct_size = sizeof(arq);
        arq.repo_path = g_repo;
        arq.segment_name = "seg-1";
        arq.archive_root = g_arch_root;
        arq.first_commit = cr.commit.hex;
        arq.tail_commit = cr3.commit.hex;
        memset(&ar, 0, sizeof(ar));
        err = lvmps_git_archive_segment(g_repo, &arq, &ar, &diag);
        if (err != LV_OK) { fprintf(stderr, "archive err=%d reason=%s detail=%s\n", (int)err, lvmps_reason_name(diag.reason), diag.detail ? diag.detail : "(null)"); }
        CHECK(err == LV_OK);
        CHECK((ar.flags & LV_GIT_ARCHIVE_RESULT_FLAG_CREATED) != 0u);
        CHECK(ar.commit_count == 3u); /* root, second, delete b (tail c3) */
        snprintf(cmd, sizeof(cmd), "git -C %s rev-parse refs/heads/archive", arch_path);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, cr3.commit.hex) == 0);
        snprintf(cmd, sizeof(cmd), "git -C %s fsck --no-progress --strict 2>&1 | grep -c error", arch_path);
        run_cmd(cmd, out, sizeof(out));
        CHECK(strcmp(out, "0") == 0);
        /* Idempotent re-archive: ALREADY_PRESENT. */
        memset(&ar, 0, sizeof(ar));
        err = lvmps_git_archive_segment(g_repo, &arq, &ar, &diag);
        CHECK(err == LV_OK);
        CHECK((ar.flags & LV_GIT_ARCHIVE_RESULT_FLAG_ALREADY_PRESENT) != 0u);
        /* Mismatched existing archive is rejected, never overwritten. */
        {
            lv_git_archive_segment_request bad = arq;
            bad.tail_commit = cr2.commit.hex;
            err = lvmps_git_archive_segment(g_repo, &bad, &ar, &diag);
            CHECK(err == LV_E_TYPE_MISMATCH && diag.detail != NULL &&
                  strcmp(diag.detail, LVMPS_GIT_DETAIL_ARCHIVE_CONFLICT) == 0);
        }

        /* Verify the two-segment chain (seg-1 ends at c3, seg-2 begins at s2a). */
        memset(anchors, 0, sizeof(anchors));
        anchors[0].struct_size = sizeof(anchors[0]);
        anchors[0].segment_name = "seg-1";
        anchors[0].first_commit = cr.commit.hex;
        anchors[0].tail_commit = cr3.commit.hex;
        anchors[0].archive_ref = arch_path;
        anchors[1].struct_size = sizeof(anchors[1]);
        anchors[1].segment_name = "seg-2";
        anchors[1].first_commit = s2a.commit.hex;
        anchors[1].tail_commit = s2b.commit.hex;
        anchors[1].continues_from_segment = "seg-1";
        anchors[1].continues_from_commit = cr3.commit.hex;
        memset(&vrq, 0, sizeof(vrq));
        vrq.struct_size = sizeof(vrq);
        vrq.repo_path = g_repo;
        vrq.tip_commit = s2b.commit.hex;
        vrq.anchors = anchors;
        vrq.anchor_count = 2u;
        memset(&vr, 0, sizeof(vr));
        err = lvmps_git_verify_segment_chain(g_repo, &vrq, &vr, &diag);
        CHECK(err == LV_OK);
        CHECK(vr.segments_verified == 2u);
        CHECK(vr.commits_verified == 5u); /* root, c2, c3, s2a, s2b */
        CHECK(strcmp(vr.root_commit.hex, cr.commit.hex) == 0);
        CHECK(strcmp(vr.tip_commit.hex, s2b.commit.hex) == 0);

        /* Tip mismatch -> segment_tip / VERSION_MISMATCH. */
        vrq.tip_commit = s2a.commit.hex;
        err = lvmps_git_verify_segment_chain(g_repo, &vrq, &vr, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH && diag.reason == LV_REASON_VERSION_MISMATCH &&
              diag.detail != NULL && strcmp(diag.detail, LVMPS_GIT_DETAIL_SEGMENT_TIP) == 0);
        vrq.tip_commit = s2b.commit.hex;

        /* Skipped segment anchor: point seg-2 at the wrong previous tail. */
        anchors[1].continues_from_commit = cr2.commit.hex;
        err = lvmps_git_verify_segment_chain(g_repo, &vrq, &vr, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH && diag.detail != NULL &&
              (strcmp(diag.detail, LVMPS_GIT_DETAIL_SEGMENT_ANCHOR) == 0 ||
               strcmp(diag.detail, LVMPS_GIT_DETAIL_SEGMENT_GAP) == 0 ||
               strcmp(diag.detail, LVMPS_GIT_DETAIL_SEGMENT_TRAILER) == 0));
        anchors[1].continues_from_commit = cr3.commit.hex;

        /* Missing archive copy -> archive_missing. */
        anchors[0].archive_ref = "/var/tmp/lvmps-m6b-does-not-exist.git";
        err = lvmps_git_verify_segment_chain(g_repo, &vrq, &vr, &diag);
        CHECK(err == LV_E_STALE_HANDLE && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_GIT_DETAIL_ARCHIVE_MISSING) == 0);
        anchors[0].archive_ref = arch_path;

        /* A non-root segment first commit without a trailer is rejected. */
        err = lvmps_git_update_ref(g_repo, "refs/heads/broken", cr3.commit.hex, NULL,
                                   &old_ref, &diag);
        CHECK(err == LV_OK);
        c2[0] = change_add("seg3/x", "x");
        memset(&tmp, 0, sizeof(tmp));
        err = commit_one("refs/heads/broken", cr3.commit.hex, NULL, "broken segment start",
                         c2, 1u, NULL, NULL, &tmp, &diag);
        CHECK(err == LV_OK);
        anchors[1].first_commit = tmp.commit.hex;
        anchors[1].tail_commit = tmp.commit.hex;
        vrq.tip_commit = tmp.commit.hex;
        err = lvmps_git_verify_segment_chain(g_repo, &vrq, &vr, &diag);
        CHECK(err == LV_E_TYPE_MISMATCH && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_GIT_DETAIL_SEGMENT_TRAILER) == 0);

        (void)main_now;
    }

    /* Segment chain with a merge commit is rejected as non-linear. */
    {
        char tree[128];
        char c_merge[128];
        char cmd2[2048];
        snprintf(cmd2, sizeof(cmd2), "git -C %s rev-parse HEAD^{tree}", g_repo);
        run_cmd(cmd2, tree, sizeof(tree));
        snprintf(cmd2, sizeof(cmd2),
                 "GIT_AUTHOR_NAME=M GIT_AUTHOR_EMAIL=m@x GIT_COMMITTER_NAME=M "
                 "GIT_COMMITTER_EMAIL=m@x git -C %s commit-tree %s -p %s -p %s -m merge",
                 g_repo, tree, cr.commit.hex, cr2.commit.hex);
        run_cmd(cmd2, c_merge, sizeof(c_merge));
        CHECK(strlen(c_merge) == 40u);
        {
            lv_git_segment_anchor a[2];
            lv_git_segment_verify_request vrq;
            lv_git_segment_verify_result vr2;
            memset(a, 0, sizeof(a));
            a[0].struct_size = sizeof(a[0]);
            a[0].segment_name = "m-1";
            a[0].first_commit = cr.commit.hex;
            a[0].tail_commit = cr2.commit.hex;
            a[1].struct_size = sizeof(a[1]);
            a[1].segment_name = "m-2";
            a[1].first_commit = c_merge;
            a[1].tail_commit = c_merge;
            a[1].continues_from_segment = "m-1";
            a[1].continues_from_commit = cr2.commit.hex;
            memset(&vrq, 0, sizeof(vrq));
            vrq.struct_size = sizeof(vrq);
            vrq.repo_path = g_repo;
            vrq.tip_commit = c_merge;
            vrq.anchors = a;
            vrq.anchor_count = 2u;
            err = lvmps_git_verify_segment_chain(g_repo, &vrq, &vr2, &diag);
            CHECK(err == LV_E_TYPE_MISMATCH);
        }
    }

    /* Not-a-repository and unavailable paths. */
    {
        char bogus[600];
        snprintf(bogus, sizeof(bogus), "%s/not-a-repo", g_root);
        CHECK(mkdir(bogus, 0755) == 0);
        err = lvmps_git_update_ref(bogus, "refs/heads/x", cr.commit.hex, NULL,
                                   &old_ref, &diag);
        CHECK(err == LV_E_STALE_HANDLE && diag.detail != NULL &&
              strcmp(diag.detail, LVMPS_GIT_DETAIL_NOT_REPO) == 0);
    }

    {
        char cleanup[1024];
        snprintf(cleanup, sizeof(cleanup), "rm -rf %s", g_root);
        if (system(cleanup) != 0) {
            fprintf(stderr, "warning: cleanup failed\n");
        }
    }
    printf("M6B GIT WRITE: PASS\n");
    return 0;
}
