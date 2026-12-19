/* M5 independent verification probe helper (task-64, m5-verifier).
 * Emits one JSON object per case and a final summary; probes include only
 * public lvmps headers plus local probe headers; no implementation internals. */
#ifndef M5_PROBE_COMMON_H
#define M5_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M5_MAX_CASES 400
#define M5_DETAIL_MAX 600

typedef struct m5_case {
    char name[160];
    char status[16];
    int expected;
    int checked;
    char detail[M5_DETAIL_MAX];
} m5_case;

typedef struct m5_ctx {
    const char *probe;
    const char *backend;
    m5_case cases[M5_MAX_CASES];
    int count;
} m5_ctx;

void m5_init(m5_ctx *ctx, const char *probe, const char *backend);
void m5_check(m5_ctx *ctx, const char *name, bool ok, const char *fmt, ...);
void m5_blocked(m5_ctx *ctx, const char *name, const char *fmt, ...);
int m5_finish(m5_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* M5_PROBE_COMMON_H */
