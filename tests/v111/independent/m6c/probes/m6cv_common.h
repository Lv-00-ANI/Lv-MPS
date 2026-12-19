/* M6c independent verification: probe-local JSONL case/reporting support.
 * Only public lvmps headers + local probe headers are included by probes. */
#ifndef M6CV_COMMON_H
#define M6CV_COMMON_H

#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

static int m6cv_expected = 0;
static int m6cv_checked = 0;
static int m6cv_passes = 0;
static int m6cv_failures = 0;
static int m6cv_blocked = 0;
static const char *m6cv_probe = "M6c-P??";

static inline void m6cv_json_str(const char *s)
{
    const unsigned char *p = (const unsigned char *)(s != NULL ? s : "");
    putchar('"');
    for (; *p != 0; ++p) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') { putchar('\\'); putchar((int)c); }
        else if (c == '\n') { fputs("\\n", stdout); }
        else if (c == '\r') { fputs("\\r", stdout); }
        else if (c == '\t') { fputs("\\t", stdout); }
        else if (c < 0x20u) { printf("\\u%04x", (unsigned)c); }
        else { putchar((int)c); }
    }
    putchar('"');
}

/* One oracle criterion. ok != 0 means the observed black-box result satisfied
 * the oracle. expected/actual are prose for the log reader. */
static inline void m6cv_case(const char *id, const char *desc, int ok,
                      const char *expected, const char *actual_fmt, ...)
{
    char actual[768];
    va_list ap;
    va_start(ap, actual_fmt);
    (void)vsnprintf(actual, sizeof(actual), actual_fmt, ap);
    va_end(ap);
    m6cv_expected += 1;
    m6cv_checked += 1;
    if (ok) { m6cv_passes += 1; } else { m6cv_failures += 1; }
    fputs("{\"case\":", stdout); m6cv_json_str(id);
    fputs(",\"probe\":", stdout); m6cv_json_str(m6cv_probe);
    fputs(",\"ok\":", stdout); fputs(ok ? "true" : "false", stdout);
    fputs(",\"expected\":", stdout); m6cv_json_str(expected);
    fputs(",\"actual\":", stdout); m6cv_json_str(actual);
    fputs(",\"desc\":", stdout); m6cv_json_str(desc);
    fputs("}\n", stdout);
    fflush(stdout);
}

/* A criterion the probe could not execute (missing dependency). Counts in
 * expected and blocked, never in checked/passes. */
static inline void m6cv_block(const char *id, const char *desc, const char *reason)
{
    m6cv_expected += 1;
    m6cv_blocked += 1;
    fputs("{\"case\":", stdout); m6cv_json_str(id);
    fputs(",\"probe\":", stdout); m6cv_json_str(m6cv_probe);
    fputs(",\"blocked\":true,\"desc\":", stdout); m6cv_json_str(desc);
    fputs(",\"reason\":", stdout); m6cv_json_str(reason);
    fputs("}\n", stdout);
    fflush(stdout);
}

static inline int m6cv_finish(void)
{
    int verdict_pass = (m6cv_failures == 0 && m6cv_blocked == 0 && m6cv_checked > 0 &&
                        m6cv_checked == m6cv_passes + m6cv_failures &&
                        m6cv_expected == m6cv_checked + m6cv_blocked);
    printf("{\"summary\":true,\"probe\":\"%s\",\"verdict\":\"%s\",\"expected\":%d,"
           "\"checked\":%d,\"passes\":%d,\"failures\":%d,\"blocked\":%d}\n",
           m6cv_probe, verdict_pass ? "pass" : (m6cv_failures > 0 ? "fail" : "blocked"),
           m6cv_expected, m6cv_checked, m6cv_passes, m6cv_failures, m6cv_blocked);
    fflush(stdout);
    return (m6cv_failures == 0 && m6cv_blocked == 0 && m6cv_checked > 0) ? 0 : 1;
}

#endif /* M6CV_COMMON_H */