/* Read-only git CLI supply primitive unit tests against real temporary git
 * repositories (SHA-1 and SHA-256): repo detection, commit resolve/verify,
 * blob reads at a commit, output-buffer contract, path-escape rejection,
 * option-injection rejection, git-unavailable mapping, and the guarantee that
 * uncommitted working-tree edits/untracked files are never read. */
#include "boot_test_util.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/git.h>

static char g_tmp[512];
static char g_repo[600];
static char g_repo256[600];
static char g_head[80];
static char g_head256[80];
static char g_tree[80];

static int git_simple(const char *repo, const char *a1, const char *a2,
                      const char *a3)
{
    char *argv[8];
    int n = 0;
    argv[n++] = "git";
    if (repo != NULL) {
        argv[n++] = "-C";
        argv[n++] = (char *)repo;
    }
    if (a1 != NULL) {
        argv[n++] = (char *)a1;
    }
    if (a2 != NULL) {
        argv[n++] = (char *)a2;
    }
    if (a3 != NULL) {
        argv[n++] = (char *)a3;
    }
    argv[n] = NULL;
    return t_run(argv);
}

static int git_capture(const char *repo, const char *a1, const char *a2,
                       char *out, size_t cap)
{
    char *argv[8];
    int n = 0;
    argv[n++] = "git";
    argv[n++] = "-C";
    argv[n++] = (char *)repo;
    argv[n++] = (char *)a1;
    if (a2 != NULL) {
        argv[n++] = (char *)a2;
    }
    argv[n] = NULL;
    return t_run_capture(argv, out, cap);
}

static void trim_eol(char *s)
{
    size_t n = strlen(s);
    while (n > 0u && (s[n - 1u] == '\n' || s[n - 1u] == '\r')) {
        s[n - 1u] = '\0';
        n -= 1u;
    }
}

static int setup_repo(const char *repo, int sha256)
{
    char *init_argv[8];
    int n = 0;
    char path[700];
    static const uint8_t binary[] = {0u, 1u, 2u, 255u, 0u, 65u};

    if (mkdir(repo, 0700) != 0 && errno != EEXIST) {
        return -1;
    }
    init_argv[n++] = "git";
    init_argv[n++] = "init";
    init_argv[n++] = "-q";
    if (sha256) {
        init_argv[n++] = "--object-format=sha256";
    }
    init_argv[n++] = (char *)repo;
    init_argv[n] = NULL;
    if (t_run(init_argv) != 0) {
        return -1;
    }
    if (git_simple(repo, "config", "user.email", "boot-test@example.invalid") != 0 ||
        git_simple(repo, "config", "user.name", "boot-test") != 0) {
        return -1;
    }
    /* Parent directories for nested tracked files. */
    {
        static const char *const dirs[] = {"dir with space", "a..b", "nested",
                                           "nested/deep"};
        size_t i;
        for (i = 0u; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
            if (snprintf(path, sizeof(path), "%s/%s", repo, dirs[i]) >=
                    (int)sizeof(path) ||
                mkdir(path, 0700) != 0) {
                return -1;
            }
        }
    }
    if (snprintf(path, sizeof(path), "%s/a.txt", repo) >= (int)sizeof(path) ||
        t_write_file(path, "hello\n", 6u) != 0) {
        return -1;
    }
    if (snprintf(path, sizeof(path), "%s/dir with space/f.txt", repo) >=
            (int)sizeof(path) ||
        t_write_file(path, "spaced\n", 7u) != 0) {
        return -1;
    }
    if (snprintf(path, sizeof(path), "%s/empty.txt", repo) >= (int)sizeof(path) ||
        t_write_file(path, "", 0u) != 0) {
        return -1;
    }
    if (snprintf(path, sizeof(path), "%s/binary.bin", repo) >= (int)sizeof(path) ||
        t_write_file(path, binary, sizeof(binary)) != 0) {
        return -1;
    }
    if (snprintf(path, sizeof(path), "%s/a..b/dotdot.txt", repo) >=
            (int)sizeof(path) ||
        t_write_file(path, "dotdot\n", 7u) != 0) {
        return -1;
    }
    if (snprintf(path, sizeof(path), "%s/nested/deep/x.txt", repo) >=
            (int)sizeof(path) ||
        t_write_file(path, "deep\n", 5u) != 0) {
        return -1;
    }
    if (git_simple(repo, "add", "-A", NULL) != 0) {
        return -1;
    }
    {
        char *commit_argv[] = {"git", "-C", (char *)repo, "commit", "-q", "-m",
                               "initial commit", NULL};
        if (t_run(commit_argv) != 0) {
            return -1;
        }
    }
    return 0;
}

static void test_is_repo(void)
{
    bool is = true;
    lv_diag diag;
    char sub[700];

    T_CHECK_EQ_INT(lvmps_git_is_repo(g_repo, &is, &diag), LV_OK);
    T_CHECK(is == true);
    T_CHECK_EQ_INT(diag.status, LV_OK);

    snprintf(sub, sizeof(sub), "%s/nested", g_repo);
    is = false;
    T_CHECK_EQ_INT(lvmps_git_is_repo(sub, &is, &diag), LV_OK);
    T_CHECK(is == true);

    is = true;
    T_CHECK_EQ_INT(lvmps_git_is_repo(g_tmp, &is, &diag), LV_OK);
    T_CHECK(is == false);
    is = true;
    T_CHECK_EQ_INT(lvmps_git_is_repo("/nonexistent/lvmps/repo", &is, &diag),
                   LV_OK);
    T_CHECK(is == false);
    T_CHECK_EQ_INT(lvmps_git_is_repo(NULL, &is, &diag), LV_E_INTERNAL);
    T_CHECK(is == false);
    T_CHECK_EQ_INT(lvmps_git_is_repo("", &is, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_is_repo(g_repo, NULL, &diag), LV_E_INTERNAL);
}

static void test_git_unavailable(void)
{
    pid_t pid = fork();
    int status = 0;
    if (pid == 0) {
        bool is = true;
        lv_git_oid oid;
        lv_diag diag;
        if (setenv("PATH", "", 1) != 0) {
            _exit(10);
        }
        if (lvmps_git_is_repo(g_repo, &is, &diag) != LV_E_NOT_READY) {
            _exit(11);
        }
        if (is != false) {
            _exit(12);
        }
        if (lvmps_git_resolve(g_repo, "HEAD", &oid, &diag) != LV_E_NOT_READY) {
            _exit(13);
        }
        if (lvmps_git_verify_commit(g_repo, "HEAD", &diag) != LV_E_NOT_READY) {
            _exit(14);
        }
        {
            char buf[8];
            lv_bytes_out out;
            out.buf = (uint8_t *)buf;
            out.cap = sizeof(buf);
            out.len = 0u;
            if (lvmps_git_read_file(g_repo, "HEAD", "a.txt", &out, &diag) !=
                LV_E_NOT_READY) {
                _exit(15);
            }
        }
        _exit(0);
    }
    T_CHECK(pid >= 0);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    T_CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void test_resolve_and_verify(void)
{
    lv_git_oid oid;
    lv_diag diag;

    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "HEAD", &oid, &diag), LV_OK);
    T_CHECK(strcmp(oid.hex, g_head) == 0);
    T_CHECK_EQ_INT(diag.status, LV_OK);

    memset(&oid, 0xAA, sizeof(oid));
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, g_head, &oid, &diag), LV_OK);
    T_CHECK(strcmp(oid.hex, g_head) == 0);

    /* Annotated tag resolves to the tagged commit. */
    {
        char *tag_argv[] = {"git", "-C", g_repo, "tag", "-a", "v1", "-m",
                            "tag message", NULL};
        T_CHECK_EQ_INT(t_run(tag_argv), 0);
    }
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "v1", &oid, &diag), LV_OK);
    T_CHECK(strcmp(oid.hex, g_head) == 0);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "v1^{commit}", &oid, &diag), LV_OK);
    T_CHECK(strcmp(oid.hex, g_head) == 0);

    /* Unknown / non-commit revisions. */
    memset(&oid, 0xAA, sizeof(oid));
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "no-such-ref", &oid, &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_HANDLE_STALE);
    T_CHECK_EQ_INT(oid.hex[0], 0);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "HEAD^{tree}", &oid, &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, g_tree, &oid, &diag),
                   LV_E_STALE_HANDLE);

    /* Option injection attempts are treated as revisions, not options. */
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "--help", &oid, &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "--verify", &oid, &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "-x", &oid, &diag),
                   LV_E_STALE_HANDLE);

    /* Invalid arguments, non-repository. */
    T_CHECK_EQ_INT(lvmps_git_resolve(NULL, "HEAD", &oid, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_resolve("", "HEAD", &oid, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, NULL, &oid, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "", &oid, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "HEAD", NULL, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_tmp, "HEAD", &oid, &diag),
                   LV_E_STALE_HANDLE);

    /* verify_commit. */
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo, g_head, &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo, "HEAD", &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo, "v1", &diag), LV_OK);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo, g_tree, &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_HANDLE_STALE);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo, "no-such-commit", &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo, "--help", &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_tmp, "HEAD", &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(NULL, "HEAD", &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo, NULL, &diag), LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo, "", &diag), LV_E_INTERNAL);
}

static int read_expect(const char *commit, const char *path, const void *want,
                       size_t want_len)
{
    uint8_t buf[128];
    lv_bytes_out out;
    lv_diag diag;
    lv_err err;

    memset(buf, 0xAA, sizeof(buf));
    out.buf = buf;
    out.cap = sizeof(buf);
    out.len = 999u;
    err = lvmps_git_read_file(g_repo, commit, path, &out, &diag);
    if (err != LV_OK) {
        fprintf(stderr, "read %s:%s returned %s (%s)\n", commit, path,
                lvmps_err_name(err), lvmps_reason_name(diag.reason));
        return 0;
    }
    if (out.len != want_len || memcmp(buf, want, want_len) != 0) {
        return 0;
    }
    return diag.status == LV_OK;
}

static void test_read_file(void)
{
    static const uint8_t binary[] = {0u, 1u, 2u, 255u, 0u, 65u};
    uint8_t buf[64];
    lv_bytes_out out;
    lv_diag diag;
    char path[700];

    T_CHECK(read_expect("HEAD", "a.txt", "hello\n", 6u));
    T_CHECK(read_expect(g_head, "a.txt", "hello\n", 6u));
    T_CHECK(read_expect("HEAD", "nested/deep/x.txt", "deep\n", 5u));
    T_CHECK(read_expect("HEAD", "dir with space/f.txt", "spaced\n", 7u));
    T_CHECK(read_expect("HEAD", "a..b/dotdot.txt", "dotdot\n", 7u));
    T_CHECK(read_expect("HEAD", "binary.bin", binary, sizeof(binary)));

    /* Empty file: zero length, success even with no buffer. */
    memset(&out, 0, sizeof(out));
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "empty.txt", &out, &diag),
                   LV_OK);

    /* Insufficient buffer: nothing written, out.len = required, ARENA_FULL. */
    memset(buf, 0xAA, sizeof(buf));
    out.buf = buf;
    out.cap = 4u;
    out.len = 99u;
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "a.txt", &out, &diag),
                   LV_E_ARENA_FULL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_CAPACITY);
    T_CHECK_EQ_INT(out.len, 6u);
    T_CHECK_EQ_INT(buf[0], 0xAA);
    T_CHECK_EQ_INT(buf[1], 0xAA);
    T_CHECK_EQ_INT(buf[2], 0xAA);
    T_CHECK_EQ_INT(buf[3], 0xAA);

    /* NULL buffer with cap 0: reports required size, zero write. */
    out.buf = NULL;
    out.cap = 0u;
    out.len = 0u;
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "a.txt", &out, &diag),
                   LV_E_ARENA_FULL);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_CAPACITY);
    T_CHECK_EQ_INT(out.len, 6u);
    /* NULL buffer with non-zero capacity is an invalid argument. */
    out.buf = NULL;
    out.cap = 8u;
    out.len = 123u;
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "a.txt", &out, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(out.len, 0u);

    /* Exact capacity succeeds. */
    memset(buf, 0, sizeof(buf));
    out.buf = buf;
    out.cap = 6u;
    out.len = 0u;
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "a.txt", &out, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(out.len, 6u);
    T_CHECK(memcmp(buf, "hello\n", 6u) == 0);

    /* NULL output descriptor is rejected. */
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "a.txt", NULL, &diag),
                   LV_E_INTERNAL);

    /* Path escape / absolute path: rejected before reading. */
    memset(buf, 0xAA, sizeof(buf));
    out.buf = buf;
    out.cap = sizeof(buf);
    out.len = 0u;
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "/etc/passwd", &out, &diag),
                   LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(buf[0], 0xAA);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "../outside.txt", &out,
                                       &diag),
                   LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "a/../a.txt", &out, &diag),
                   LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "..", &out, &diag),
                   LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "nested/../../x", &out,
                                       &diag),
                   LV_E_OUT_OF_SCOPE);

    /* Unknown path, directory, unknown commit, non-commit, non-repo. */
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "no-such-file.txt", &out,
                                       &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_HANDLE_STALE);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "nested", &out, &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "no-such-commit", "a.txt", &out,
                                       &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, g_tree, "a.txt", &out, &diag),
                   LV_E_STALE_HANDLE);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_tmp, "HEAD", "a.txt", &out, &diag),
                   LV_E_STALE_HANDLE);

    /* Invalid arguments. */
    T_CHECK_EQ_INT(lvmps_git_read_file(NULL, "HEAD", "a.txt", &out, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, NULL, "a.txt", &out, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", NULL, &out, &diag),
                   LV_E_INTERNAL);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "", &out, &diag),
                   LV_E_INTERNAL);

    /* Uncommitted working-tree edits and untracked files are invisible: every
     * read addresses the immutable commit, never the worktree. */
    if (snprintf(path, sizeof(path), "%s/a.txt", g_repo) < (int)sizeof(path)) {
        T_CHECK(t_write_file(path, "DIRTY WORKTREE\n", 15u) == 0);
    }
    if (snprintf(path, sizeof(path), "%s/untracked.txt", g_repo) <
        (int)sizeof(path)) {
        T_CHECK(t_write_file(path, "untracked\n", 10u) == 0);
    }
    T_CHECK(read_expect("HEAD", "a.txt", "hello\n", 6u));
    out.buf = buf;
    out.cap = sizeof(buf);
    out.len = 0u;
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo, "HEAD", "untracked.txt", &out,
                                       &diag),
                   LV_E_STALE_HANDLE);
    /* Resolve is likewise unaffected by dirty worktree state. */
    {
        lv_git_oid oid;
        T_CHECK_EQ_INT(lvmps_git_resolve(g_repo, "HEAD", &oid, &diag), LV_OK);
        T_CHECK(strcmp(oid.hex, g_head) == 0);
    }
}

static void test_sha256_repo(void)
{
    lv_git_oid oid;
    lv_diag diag;
    uint8_t buf[32];
    lv_bytes_out out;
    bool is = false;

    T_CHECK_EQ_INT(lvmps_git_is_repo(g_repo256, &is, &diag), LV_OK);
    T_CHECK(is == true);
    T_CHECK(strlen(g_head256) == 64u);
    T_CHECK_EQ_INT(lvmps_git_resolve(g_repo256, "HEAD", &oid, &diag), LV_OK);
    T_CHECK(strcmp(oid.hex, g_head256) == 0);
    T_CHECK_EQ_INT(lvmps_git_verify_commit(g_repo256, "HEAD", &diag), LV_OK);
    memset(buf, 0, sizeof(buf));
    out.buf = buf;
    out.cap = sizeof(buf);
    out.len = 0u;
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo256, "HEAD", "a.txt", &out, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(out.len, 6u);
    T_CHECK(memcmp(buf, "hello\n", 6u) == 0);
    T_CHECK_EQ_INT(lvmps_git_read_file(g_repo256, "HEAD", "no.txt", &out, &diag),
                   LV_E_STALE_HANDLE);
}

int main(void)
{
    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "git-readonly") == 0);
    if (snprintf(g_repo, sizeof(g_repo), "%s/repo", g_tmp) >=
            (int)sizeof(g_repo) ||
        snprintf(g_repo256, sizeof(g_repo256), "%s/repo256", g_tmp) >=
            (int)sizeof(g_repo256)) {
        return 1;
    }
    T_CHECK(setup_repo(g_repo, 0) == 0);
    T_CHECK(setup_repo(g_repo256, 1) == 0);
    T_CHECK(git_capture(g_repo, "rev-parse", "HEAD", g_head, sizeof(g_head)) == 0);
    trim_eol(g_head);
    T_CHECK(strlen(g_head) == 40u);
    T_CHECK(git_capture(g_repo, "rev-parse", "HEAD^{tree}", g_tree,
                        sizeof(g_tree)) == 0);
    trim_eol(g_tree);
    T_CHECK(strlen(g_tree) == 40u);
    T_CHECK(git_capture(g_repo256, "rev-parse", "HEAD", g_head256,
                        sizeof(g_head256)) == 0);
    trim_eol(g_head256);
    T_CHECK(strlen(g_head256) == 64u);

    test_is_repo();
    test_resolve_and_verify();
    test_read_file();
    test_sha256_repo();
    test_git_unavailable();

    (void)t_rm_rf(g_tmp);
    return t_finish("git_readonly");
}