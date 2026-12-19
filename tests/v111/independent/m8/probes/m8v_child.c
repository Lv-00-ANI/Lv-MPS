/* M8 independent helper executable (NOT linked against lvmps): spawned by the
 * public host API under real OS controls; reports its own syscall attempts to
 * an explicitly inherited stdout pipe, then waits until killed. The probe
 * also reads /proc/<pid> from the parent; child output alone is never treated
 * as sufficient isolation evidence. */
#define _GNU_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static void report(const char *key, long long value, int err)
{
    printf("%s=%lld errno=%d\n", key, value, err);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    int s, rc, e;
    struct rlimit rl;
    (void)argc; (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("child_pid=%lld\n", (long long)getpid());
    printf("uid=%lld euid=%lld gid=%lld egid=%lld\n",
           (long long)getuid(), (long long)geteuid(), (long long)getgid(), (long long)getegid());
    fflush(stdout);
    errno = 0; s = socket(AF_INET, SOCK_STREAM, 0); e = errno;
    report("socket_rc", (long long)s, e);
    if (s >= 0) close(s);
    errno = 0; rc = setuid(0); e = errno;
    report("setuid0_rc", (long long)rc, e);
    errno = 0; rc = open("/etc/shadow", O_RDONLY); e = errno;
    report("open_shadow_rc", (long long)rc, e);
    if (rc >= 0) close(rc);
    errno = 0; rc = open("/etc/passwd", O_RDONLY); e = errno;
    report("open_passwd_rc", (long long)rc, e);
    if (rc >= 0) close(rc);
    errno = 0; rc = open("/tmp/m8v_ro_probe_write", O_CREAT | O_WRONLY, 0600); e = errno;
    report("open_ro_write_rc", (long long)rc, e);
    if (rc >= 0) { close(rc); unlink("/tmp/m8v_ro_probe_write"); }
    errno = 0; rc = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0); e = errno;
    report("child_no_new_privs", (long long)rc, e);
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        printf("rlimit_nofile=%llu hard=%llu\n", (unsigned long long)rl.rlim_cur, (unsigned long long)rl.rlim_max);
    }
    if (getrlimit(RLIMIT_AS, &rl) == 0) {
        printf("rlimit_as=%llu hard=%llu\n", (unsigned long long)rl.rlim_cur, (unsigned long long)rl.rlim_max);
    }
    fflush(stdout);
    printf("READY\n");
    fflush(stdout);
    for (;;) pause();
    return 0;
}
