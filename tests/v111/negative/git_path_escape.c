/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* Negative: git read_file rejects an escaping path ("a/../b" and absolute
 * paths) before touching the repository; the caller buffer stays untouched
 * (zero side effect). A real temporary repository is created for the probe. */
#include "unit/boot_test_util.h"

#include <lvmps/common.h>
#include <lvmps/kernel/git.h>

int main(void)
{
    char tmp[512];
    char repo[600];
    char path[700];
    char *init_argv[6];
    char *commit_argv[9];
    char *config_argv[8];
    uint8_t buf[32];
    lv_bytes_out out;
    lv_diag diag;
    lv_err err;

    if (t_mkdtemp(tmp, sizeof(tmp), "neg-git-escape") != 0) {
        return 2;
    }
    if (snprintf(repo, sizeof(repo), "%s/repo", tmp) >= (int)sizeof(repo) ||
        mkdir(repo, 0700) != 0) {
        return 2;
    }
    init_argv[0] = "git";
    init_argv[1] = "init";
    init_argv[2] = "-q";
    init_argv[3] = repo;
    init_argv[4] = NULL;
    if (t_run(init_argv) != 0) {
        return 2;
    }
    config_argv[0] = "git";
    config_argv[1] = "-C";
    config_argv[2] = repo;
    config_argv[3] = "config";
    config_argv[4] = "user.email";
    config_argv[5] = "neg@example.invalid";
    config_argv[6] = NULL;
    if (t_run(config_argv) != 0) {
        return 2;
    }
    config_argv[4] = "user.name";
    config_argv[5] = "neg";
    if (t_run(config_argv) != 0) {
        return 2;
    }
    if (snprintf(path, sizeof(path), "%s/a.txt", repo) >= (int)sizeof(path) ||
        t_write_file(path, "hello\n", 6u) != 0) {
        return 2;
    }
    {
        char *add_argv[] = {"git", "-C", repo, "add", "-A", NULL};
        if (t_run(add_argv) != 0) {
            return 2;
        }
    }
    commit_argv[0] = "git";
    commit_argv[1] = "-C";
    commit_argv[2] = repo;
    commit_argv[3] = "commit";
    commit_argv[4] = "-q";
    commit_argv[5] = "-m";
    commit_argv[6] = "initial";
    commit_argv[7] = NULL;
    if (t_run(commit_argv) != 0) {
        return 2;
    }

    memset(buf, 0xAA, sizeof(buf));
    out.buf = buf;
    out.cap = sizeof(buf);
    out.len = 0u;
    err = lvmps_git_read_file(repo, "HEAD", "a/../a.txt", &out, &diag);
    T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.status, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(buf[0], 0xAA);
    T_CHECK_EQ_INT(buf[1], 0xAA);
    T_CHECK_EQ_INT(buf[15], 0xAA);

    memset(buf, 0xAA, sizeof(buf));
    err = lvmps_git_read_file(repo, "HEAD", "/etc/passwd", &out, &diag);
    T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(buf[0], 0xAA);

    err = lvmps_git_read_file(repo, "HEAD", "../outside.txt", &out, &diag);
    T_CHECK_EQ_INT(err, LV_E_OUT_OF_SCOPE);
    T_CHECK_EQ_INT(buf[0], 0xAA);

    /* A control read still succeeds: the rejection was path-specific. */
    {
        lv_git_oid oid;
        T_CHECK_EQ_INT(lvmps_git_resolve(repo, "HEAD", &oid, &diag), LV_OK);
    }

    (void)t_rm_rf(tmp);
    if (g_t_fails != 0) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}