/* M6b independent verification probe helper (V lane, task-50).
 *
 * Emits one JSON object per case and a final summary, matching
 * tests/v111/independent/m6b/scripts/m6bv_common.py. Probes include only
 * public lvmps headers plus local probe headers.
 */
#ifndef M6B_PROBE_COMMON_H
#define M6B_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M6B_MAX_CASES 600
#define M6B_DETAIL_MAX 800

typedef struct m6b_case {
    char name[160];
    char status[16];
    int expected;
    int checked;
    char detail[M6B_DETAIL_MAX];
} m6b_case;

typedef struct m6b_ctx {
    const char *probe;
    const char *backend;
    m6b_case cases[M6B_MAX_CASES];
    int count;
} m6b_ctx;

void m6b_init(m6b_ctx *ctx, const char *probe, const char *backend);
void m6b_check(m6b_ctx *ctx, const char *name, bool ok, const char *fmt, ...);
void m6b_blocked(m6b_ctx *ctx, const char *name, const char *fmt, ...);
int m6b_finish(m6b_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* M6B_PROBE_COMMON_H */
