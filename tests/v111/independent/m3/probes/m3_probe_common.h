/* M3 independent verification probe helper (V lane, task-41).
 *
 * Emits one JSON object per case and a final summary, matching
 * tests/v111/independent/m3/scripts/m3v_common.py. Probes include only public
 * lvmps headers plus this local header.
 */
#ifndef M3_PROBE_COMMON_H
#define M3_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M3_MAX_CASES 256
#define M3_DETAIL_MAX 512

typedef struct m3_case {
    char name[96];
    char status[16];
    int expected;
    int checked;
    char detail[M3_DETAIL_MAX];
} m3_case;

typedef struct m3_ctx {
    const char *probe;
    const char *backend;
    m3_case cases[M3_MAX_CASES];
    int count;
} m3_ctx;

void m3_init(m3_ctx *ctx, const char *probe, const char *backend);

/* Record a pass/fail case. detail may be NULL. */
void m3_check(m3_ctx *ctx, const char *name, bool ok, const char *fmt, ...);

/* Record a blocked case (expected=1, checked=0). */
void m3_blocked(m3_ctx *ctx, const char *name, const char *fmt, ...);

/* Emit the summary and return process exit code: 0 pass, 2 blocked, 1 fail. */
int m3_finish(m3_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* M3_PROBE_COMMON_H */
