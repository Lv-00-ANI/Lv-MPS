/* M8 independent verification: probe-local JSONL case/reporting support.
 * Probes include only public lvmps headers plus probe-local headers. */
#ifndef M8V_COMMON_H
#define M8V_COMMON_H

#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

static int m8v_expected = 0;
static int m8v_checked = 0;
static int m8v_passes = 0;
static int m8v_failures = 0;
static int m8v_blocked = 0;
static const char *m8v_probe = "M8-P??";

static inline void m8v_json_str(const char *s)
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

static inline void m8v_case(const char *id, const char *desc, int ok,
                            const char *expected, const char *actual_fmt, ...)
{
    char actual[1024];
    va_list ap;
    va_start(ap, actual_fmt);
    (void)vsnprintf(actual, sizeof(actual), actual_fmt, ap);
    va_end(ap);
    m8v_expected += 1;
    m8v_checked += 1;
    if (ok) { m8v_passes += 1; } else { m8v_failures += 1; }
    fputs("{\"case\":", stdout); m8v_json_str(id);
    fputs(",\"probe\":", stdout); m8v_json_str(m8v_probe);
    fputs(",\"ok\":", stdout); fputs(ok ? "true" : "false", stdout);
    fputs(",\"expected\":", stdout); m8v_json_str(expected);
    fputs(",\"actual\":", stdout); m8v_json_str(actual);
    fputs(",\"desc\":", stdout); m8v_json_str(desc);
    fputs("}\n", stdout);
    fflush(stdout);
}

static inline void m8v_block(const char *id, const char *desc, const char *reason)
{
    m8v_expected += 1;
    m8v_blocked += 1;
    fputs("{\"case\":", stdout); m8v_json_str(id);
    fputs(",\"probe\":", stdout); m8v_json_str(m8v_probe);
    fputs(",\"blocked\":true,\"desc\":", stdout); m8v_json_str(desc);
    fputs(",\"reason\":", stdout); m8v_json_str(reason);
    fputs("}\n", stdout);
    fflush(stdout);
}

/* Emit a non-scored observation line (for raw evidence/inspection only). */
static inline void m8v_observe(const char *key, const char *value)
{
    fputs("{\"observe\":true,\"probe\":", stdout); m8v_json_str(m8v_probe);
    fputs(",\"key\":", stdout); m8v_json_str(key);
    fputs(",\"value\":", stdout); m8v_json_str(value);
    fputs("}\n", stdout);
    fflush(stdout);
}

static inline int m8v_finish(void)
{
    int verdict_pass = (m8v_failures == 0 && m8v_blocked == 0 && m8v_checked > 0 &&
                        m8v_checked == m8v_passes + m8v_failures &&
                        m8v_expected == m8v_checked + m8v_blocked);
    printf("{\"summary\":true,\"probe\":\"%s\",\"verdict\":\"%s\",\"expected\":%d,"
           "\"checked\":%d,\"passes\":%d,\"failures\":%d,\"blocked\":%d}\n",
           m8v_probe, verdict_pass ? "pass" : (m8v_failures > 0 ? "fail" : "blocked"),
           m8v_expected, m8v_checked, m8v_passes, m8v_failures, m8v_blocked);
    fflush(stdout);
    return (m8v_failures == 0 && m8v_blocked == 0 && m8v_checked > 0) ? 0 : 1;
}

#endif /* M8V_COMMON_H */
