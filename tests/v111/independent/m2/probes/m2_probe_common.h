/* M2 independent verification probe helper (V lane, task-19).
 *
 * Emits one JSON object per case and a final summary, matching
 * tests/v111/independent/m2/scripts/m2v_common.py. Probes include only public
 * lvmps headers plus this local header.
 */
#ifndef M2_PROBE_COMMON_H
#define M2_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M2_MAX_CASES 256
#define M2_DETAIL_MAX 512

typedef struct m2_case {
    char name[96];
    char status[16];
    int expected;
    int checked;
    char detail[M2_DETAIL_MAX];
} m2_case;

typedef struct m2_ctx {
    const char *probe;
    const char *backend;
    m2_case cases[M2_MAX_CASES];
    int count;
} m2_ctx;

void m2_init(m2_ctx *ctx, const char *probe, const char *backend);

/* Record a pass/fail case. detail may be NULL. */
void m2_check(m2_ctx *ctx, const char *name, bool ok, const char *fmt, ...);

/* Record a blocked case (expected=1, checked=0). */
void m2_blocked(m2_ctx *ctx, const char *name, const char *fmt, ...);

/* Emit the summary and return process exit code: 0 pass, 2 blocked, 1 fail. */
int m2_finish(m2_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* M2_PROBE_COMMON_H */
