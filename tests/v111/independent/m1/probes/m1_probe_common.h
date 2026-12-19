/* M1 independent verification probe helper (V lane, task-19).
 *
 * Emits one JSON object per case and a final summary, matching
 * tests/v111/independent/m1/scripts/m1v_common.py. Probes include only public
 * lvmps headers plus this local header.
 */
#ifndef M1_PROBE_COMMON_H
#define M1_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M1_MAX_CASES 256
#define M1_DETAIL_MAX 512

typedef struct m1_case {
    char name[96];
    char status[16];
    int expected;
    int checked;
    char detail[M1_DETAIL_MAX];
} m1_case;

typedef struct m1_ctx {
    const char *probe;
    const char *backend;
    m1_case cases[M1_MAX_CASES];
    int count;
} m1_ctx;

void m1_init(m1_ctx *ctx, const char *probe, const char *backend);

/* Record a pass/fail case. detail may be NULL. */
void m1_check(m1_ctx *ctx, const char *name, bool ok, const char *fmt, ...);

/* Record a blocked case (expected=1, checked=0). */
void m1_blocked(m1_ctx *ctx, const char *name, const char *fmt, ...);

/* Emit the summary and return process exit code: 0 pass, 2 blocked, 1 fail. */
int m1_finish(m1_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* M1_PROBE_COMMON_H */
