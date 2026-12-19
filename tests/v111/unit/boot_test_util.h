/* Shared self-check helpers for the boot/loader/image/git test binaries.
 * Lives under tests/v111/unit (boot_* prefix) and is included by unit,
 * negative and adversarial tests in this lane. Not a public contract. */
#ifndef LVMPS_BOOT_TEST_UTIL_H
#define LVMPS_BOOT_TEST_UTIL_H

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_t_checks;
static int g_t_fails;

#define T_CHECK(cond)                                                         \
    do {                                                                      \
        g_t_checks += 1;                                                      \
        if (!(cond)) {                                                        \
            g_t_fails += 1;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                     \
    } while (0)

#define T_CHECK_EQ_INT(actual, expected)                                      \
    do {                                                                      \
        long long a_ = (long long)(actual);                                   \
        long long e_ = (long long)(expected);                                 \
        g_t_checks += 1;                                                      \
        if (a_ != e_) {                                                       \
            g_t_fails += 1;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %s = %lld\n",  \
                    __FILE__, __LINE__, #actual, a_, #expected, e_);          \
        }                                                                     \
    } while (0)

static inline int t_finish(const char *name)
{
    if (g_t_fails != 0) {
        fprintf(stderr, "FAIL %s: %d checks, %d failed\n", name, g_t_checks,
                g_t_fails);
        return 1;
    }
    printf("ok %s: %d checks\n", name, g_t_checks);
    return 0;
}

static inline const char *t_fixture_dir(void)
{
    const char *env = getenv("LVMPS_V111_FIXTURE_DIR");
    if (env != NULL && env[0] != '\0') {
        return env;
    }
#ifdef LVMPS_V111_FIXTURE_DIR
    return LVMPS_V111_FIXTURE_DIR;
#else
    return "build/linux/v111/tests/fixtures";
#endif
}

static inline int t_fixture_path(char *buf, size_t cap, const char *name)
{
    int n = snprintf(buf, cap, "%s/%s", t_fixture_dir(), name);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static inline int t_read_file(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    size_t n;
    if (f == NULL) {
        return -1;
    }
    n = fread(buf, 1u, cap - 1u, f);
    fclose(f);
    if (n >= cap) {
        return -1;
    }
    buf[n] = '\0';
    return (int)n;
}

static inline int t_write_file(const char *path, const void *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return -1;
    }
    if (len > 0u && fwrite(data, 1u, len, f) != len) {
        fclose(f);
        return -1;
    }
    return fclose(f) == 0 ? 0 : -1;
}

/* Number of lines in path that are exactly 'line'. */
static inline int t_trace_count(const char *path, const char *line)
{
    FILE *f = fopen(path, "rb");
    char buf[512];
    int count = 0;
    if (f == NULL) {
        return 0;
    }
    while (fgets(buf, sizeof(buf), f) != NULL) {
        size_t n = strlen(buf);
        while (n > 0u && (buf[n - 1u] == '\n' || buf[n - 1u] == '\r')) {
            buf[n - 1u] = '\0';
            n -= 1u;
        }
        if (strcmp(buf, line) == 0) {
            count += 1;
        }
    }
    fclose(f);
    return count;
}

static inline int t_mkdtemp(char *buf, size_t cap, const char *prefix)
{
    const char *base = getenv("TMPDIR");
    int n;
    char *made;
    if (base == NULL || base[0] == '\0') {
        base = "/tmp";
    }
    n = snprintf(buf, cap, "%s/lvmps-%s-XXXXXX", base, prefix);
    if (n <= 0 || (size_t)n >= cap) {
        return -1;
    }
    made = mkdtemp(buf);
    return made == NULL ? -1 : 0;
}

static inline int t_rm_rf(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0) {
        return errno == ENOENT ? 0 : -1;
    }
    if (S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) {
        DIR *dir = opendir(path);
        struct dirent *ent;
        if (dir == NULL) {
            return -1;
        }
        while ((ent = readdir(dir)) != NULL) {
            char child[1024];
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            if (snprintf(child, sizeof(child), "%s/%s", path, ent->d_name) >=
                (int)sizeof(child)) {
                closedir(dir);
                return -1;
            }
            if (t_rm_rf(child) != 0) {
                closedir(dir);
                return -1;
            }
        }
        closedir(dir);
        return rmdir(path);
    }
    return unlink(path);
}

/* Run an argv command without a shell (tests only). Returns the exit code, or
 * -1 if the command could not be started/signalled. */
static inline int t_run(char *const argv[])
{
    pid_t pid = fork();
    int status = 0;
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return -1;
        }
    }
    if (!WIFEXITED(status)) {
        return -1;
    }
    return WEXITSTATUS(status);
}


/* Run an argv command and capture its stdout into out (NUL-terminated).
 * Returns the exit code, or -1 on start/signal failure. Tests only. */
static inline int t_run_capture(char *const argv[], char *out, size_t cap)
{
    int fds[2];
    pid_t pid;
    size_t used = 0u;
    int status = 0;
    if (cap == 0u || out == NULL) {
        return -1;
    }
    out[0] = '\0';
    if (pipe(fds) != 0) {
        return -1;
    }
    pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    if (pid == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0) {
            _exit(127);
        }
        close(fds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    for (;;) {
        char chunk[512];
        ssize_t n = read(fds[0], chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        if (used + (size_t)n < cap) {
            memcpy(out + used, chunk, (size_t)n);
            used += (size_t)n;
        }
    }
    close(fds[0]);
    out[used < cap ? used : cap - 1u] = '\0';
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return -1;
        }
    }
    if (!WIFEXITED(status)) {
        return -1;
    }
    return WEXITSTATUS(status);
}

/* Build a fixture path helper for tests that call it often. */
static inline int t_check_fixture_exists(const char *name)
{
    char path[1024];
    if (t_fixture_path(path, sizeof(path), name) != 0) {
        return 0;
    }
    return access(path, R_OK) == 0;
}

#endif /* LVMPS_BOOT_TEST_UTIL_H */