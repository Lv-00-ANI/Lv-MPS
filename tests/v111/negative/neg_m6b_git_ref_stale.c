/* LVMPS-NEG: reason=E_STALE_HANDLE exit=1 side_effect=0 */
/* A direct-object commit with a stale expected_old fails CAS and never moves
 * the ref or rewrites history. */
#include <lvmps/common.h>
#include <lvmps/kernel/git.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_root[512];
static void make_root(const char *tag)
{
    snprintf(g_root, sizeof(g_root), "/var/tmp/lvmps-m6b-neg-%s-XXXXXX", tag);
    if (mkdtemp(g_root) == NULL) { fprintf(stderr, "mkdtemp failed\n"); exit(3); }
}
static void cleanup_root(void)
{
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_root);
    if (system(cmd) != 0) { fprintf(stderr, "warning: cleanup failed\n"); }
}

int main(void)
{
    char repo[600];
    lv_diag diag;
    lv_git_identity id;
    lv_git_file_change ch;
    lv_git_commit_request req;
    lv_git_commit_result cr;
    lv_git_commit_result cr2;
    lv_git_oid head;
    lv_err err;

    make_root("git");
    snprintf(repo, sizeof(repo), "%s/repo", g_root);
    if (lvmps_git_create_repo(repo, "main", 0u, &diag) != LV_OK) {
        cleanup_root();
        return 3;
    }
    memset(&id, 0, sizeof(id));
    id.name = "Negative";
    id.email = "neg@example.test";
    id.when_seconds = 1700000000;
    memset(&ch, 0, sizeof(ch));
    ch.struct_size = sizeof(ch);
    ch.path = "a.txt";
    ch.data.ptr = (const uint8_t *)"one";
    ch.data.len = 3u;
    memset(&req, 0, sizeof(req));
    req.struct_size = sizeof(req);
    req.repo_path = repo;
    req.ref = "refs/heads/main";
    req.message = "root";
    req.author = id;
    req.committer = id;
    req.changes = &ch;
    req.change_count = 1u;
    memset(&cr, 0, sizeof(cr));
    if (lvmps_git_commit(repo, &req, &cr, &diag) != LV_OK) {
        cleanup_root();
        return 3;
    }
    /* advance the ref to a second commit */
    req.expected_old = cr.commit.hex;
    req.message = "second";
    memset(&cr2, 0, sizeof(cr2));
    if (lvmps_git_commit(repo, &req, &cr2, &diag) != LV_OK) {
        cleanup_root();
        return 3;
    }
    /* third commit claims the old root as expected_old: CAS must reject it */
    req.expected_old = cr.commit.hex;
    req.message = "stale";
    memset(&cr, 0, sizeof(cr));
    err = lvmps_git_commit(repo, &req, &cr, &diag);
    if (err != LV_E_STALE_HANDLE || diag.reason != LV_REASON_HANDLE_STALE ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_GIT_DETAIL_REF_STALE) != 0 ||
        cr.commit.hex[0] != '\0') {
        cleanup_root();
        return 3;
    }
    if (lvmps_git_resolve(repo, "refs/heads/main", &head, &diag) != LV_OK ||
        strcmp(head.hex, cr2.commit.hex) != 0) {
        cleanup_root();
        return 3;
    }
    cleanup_root();
    printf("LVMPS-NEG-RESULT exit=1 reason=E_STALE_HANDLE side_effect=0\n");
    return 1;
}
