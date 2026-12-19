/* Probe-local helpers for independent C user-plugin fixtures. */
#ifndef M2_USER_COMMON_H
#define M2_USER_COMMON_H

#include <lvmps/common.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline uint64_t m2v_fnv1a64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static inline void m2v_trace(const char *fmt, ...) {
    const char *path = getenv("M2V_USER_TRACE");
    char buf[256];
    va_list ap;
    FILE *f;
    if (path == NULL || path[0] == '\0') return;
    va_start(ap, fmt);
    (void)vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    f = fopen(path, "a");
    if (f != NULL) {
        (void)fprintf(f, "%s\n", buf);
        (void)fclose(f);
    }
}

static inline void m2v_read_verdict(char *out, size_t cap) {
    const char *path = getenv("M2V_USER_VERDICT_FILE");
    FILE *f;
    out[0] = '\0';
    if (path == NULL) return;
    f = fopen(path, "r");
    if (f == NULL) return;
    if (fgets(out, (int)cap, f) == NULL) out[0] = '\0';
    (void)fclose(f);
    /* strip newline */
    for (size_t i = 0; out[i] != '\0'; i++) {
        if (out[i] == '\n' || out[i] == '\r') { out[i] = '\0'; break; }
    }
}

static inline uint64_t m2v_env_u64(const char *name, uint64_t dflt) {
    const char *s = getenv(name);
    if (s == NULL || s[0] == '\0') return dflt;
    return strtoull(s, NULL, 0);
}

#endif /* M2_USER_COMMON_H */