/* M6a independent verification probe helper (V lane, task-63).
 *
 * Emits one JSON object per case and a final summary. Probes include only
 * public lvmps headers plus local probe headers; no implementation internals.
 */
#ifndef M6A_PROBE_COMMON_H
#define M6A_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M6A_MAX_CASES 400
#define M6A_DETAIL_MAX 600

typedef struct m6a_case {
    char name[160];
    char status[16];
    int expected;
    int checked;
    char detail[M6A_DETAIL_MAX];
} m6a_case;

typedef struct m6a_ctx {
    const char *probe;
    const char *backend;
    m6a_case cases[M6A_MAX_CASES];
    int count;
} m6a_ctx;

void m6a_init(m6a_ctx *ctx, const char *probe, const char *backend);
void m6a_check(m6a_ctx *ctx, const char *name, bool ok, const char *fmt, ...);
void m6a_blocked(m6a_ctx *ctx, const char *name, const char *fmt, ...);
int m6a_finish(m6a_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* M6A_PROBE_COMMON_H */
