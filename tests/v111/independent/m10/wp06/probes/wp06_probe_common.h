/* WP-06 independent verification probe case helper.
 * Independent of implementation tests and expected tables; one JSON line per
 * case plus a final summary line. */
#ifndef WP06_PROBE_COMMON_H
#define WP06_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WP06_MAX_CASES 600
#define WP06_DETAIL_MAX 700

typedef struct wp06_case {
    char name[180];
    char status[16];
    int expected;
    int checked;
    char detail[WP06_DETAIL_MAX];
} wp06_case;

typedef struct wp06_ctx {
    const char *probe;
    const char *backend;
    wp06_case cases[WP06_MAX_CASES];
    int count;
} wp06_ctx;

void wp06_init(wp06_ctx *ctx, const char *probe, const char *backend);
void wp06_check(wp06_ctx *ctx, const char *name, bool ok, const char *fmt, ...);
void wp06_blocked(wp06_ctx *ctx, const char *name, const char *fmt, ...);
int wp06_finish(wp06_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* WP06_PROBE_COMMON_H */
