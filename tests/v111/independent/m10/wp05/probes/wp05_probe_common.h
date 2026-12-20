/* WP-05 independent probe common local header. Public headers + this local
 * header only; no implementation internal state is read. */
#ifndef WP05_PROBE_COMMON_H
#define WP05_PROBE_COMMON_H

#include <stdint.h>
#include <stddef.h>

typedef struct wp05_ctx {
    const char *probe;
    const char *domain;
    int seq;
    int expected;
    int checked;
    int passes;
    int failures;
    int unknowns;
    int blocked;
} wp05_ctx;

void wp05_init(wp05_ctx *c, const char *probe, const char *domain);
void wp05_check(wp05_ctx *c, const char *name, int ok, const char *src,
                const char *object, const char *fail_reason, const char *detail_fmt, ...)
    __attribute__((format(printf, 7, 8)));
void wp05_block(wp05_ctx *c, const char *name, const char *src,
                const char *object, const char *reason, const char *detail);
int wp05_finish(wp05_ctx *c);

#endif
