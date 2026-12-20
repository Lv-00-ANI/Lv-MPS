/* M10 WP-08 independent probe common (public headers only; V lane).
 * Emits one JSON object per case and a final summary line. */
#ifndef WP08_COMMON_H
#define WP08_COMMON_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define WP08_MAX_CASES 256
#define WP08_DETAIL_MAX 700
typedef struct wp08_case {
    char name[180];
    char status[16];
    int expected;
    int checked;
    char detail[WP08_DETAIL_MAX];
} wp08_case;
typedef struct wp08_ctx {
    const char *probe;
    const char *backend;
    wp08_case cases[WP08_MAX_CASES];
    int count;
} wp08_ctx;
void wp08_init(wp08_ctx *ctx, const char *probe);
void wp08_check(wp08_ctx *ctx, const char *name, bool ok, const char *fmt, ...);
void wp08_blocked(wp08_ctx *ctx, const char *name, const char *fmt, ...);
int wp08_finish(wp08_ctx *ctx);
#ifdef __cplusplus
}
#endif
#endif
