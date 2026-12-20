/* M10 WP-11/12 independent probe common (public headers only).
 * Emits one JSON object per case and a final summary line. */
#ifndef M10_PROBE_COMMON_H
#define M10_PROBE_COMMON_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define M10_MAX_CASES 256
#define M10_DETAIL_MAX 640
typedef struct m10_case {
    char name[160];
    char status[16];
    int expected;
    int checked;
    char detail[M10_DETAIL_MAX];
} m10_case;
typedef struct m10_ctx {
    const char *probe;
    const char *backend;
    m10_case cases[M10_MAX_CASES];
    int count;
} m10_ctx;
void m10_init(m10_ctx *ctx, const char *probe, const char *backend);
void m10_check(m10_ctx *ctx, const char *name, bool ok, const char *fmt, ...);
void m10_blocked(m10_ctx *ctx, const char *name, const char *fmt, ...);
int m10_finish(m10_ctx *ctx);
#ifdef __cplusplus
}
#endif
#endif