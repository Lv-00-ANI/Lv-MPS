/* Shared helpers for fixed-point unit tests (M0.A1, m0-fp).
 *
 * Unit tests are self-checking executables: exit 0 = all checks passed.
 * Diagnostics go to stderr; a summary line goes to stdout. No temporary files
 * are created; tests run entirely in memory.
 */
#ifndef LVMPS_TESTS_V111_UNIT_FP_TEST_UTIL_H
#define LVMPS_TESTS_V111_UNIT_FP_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int fp_test_checks = 0;
static int fp_test_failures = 0;

#define FP_CHECK(cond, ...)                                                  \
    do {                                                                     \
        fp_test_checks++;                                                    \
        if (!(cond)) {                                                       \
            fp_test_failures++;                                              \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);             \
            fprintf(stderr, __VA_ARGS__);                                    \
            fputc('\n', stderr);                                             \
        }                                                                    \
    } while (0)

static inline void fp_test_on_alarm(int sig)
{
    static const char message[] = "WATCHDOG: fp test timed out (possible deadlock)\n";
    (void)sig;
    (void)!write(STDERR_FILENO, message, sizeof(message) - 1u);
    _exit(124);
}

/* Abort the test with exit code 124 if it has not finished in time. */
static inline void fp_test_watchdog(unsigned seconds)
{
    struct sigaction action;

    memset(&action, 0, sizeof(action));
    action.sa_handler = fp_test_on_alarm;
    sigemptyset(&action.sa_mask);
    (void)sigaction(SIGALRM, &action, NULL);
    alarm(seconds);
}

static inline void fp_test_watchdog_cancel(void)
{
    alarm(0);
}

static inline int fp_test_done(const char *name)
{
    printf("%s: %d checks, %d failures\n", name, fp_test_checks,
           fp_test_failures);
    printf("%s: %s\n", name, fp_test_failures == 0 ? "PASS" : "FAIL");
    fflush(stdout);
    return fp_test_failures == 0 ? 0 : 1;
}

static inline void fp_test_sleep_ms(unsigned ms)
{
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)((ms % 1000u) * 1000000u);
    (void)nanosleep(&ts, NULL);
}

#endif /* LVMPS_TESTS_V111_UNIT_FP_TEST_UTIL_H */
