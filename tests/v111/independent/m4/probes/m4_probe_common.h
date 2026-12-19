/* M4 independent verification probe helper (V lane, task-45).
 *
 * Emits one JSON object per case and a final summary, matching
 * tests/v111/independent/m4/scripts/m4v_common.py. Probes include only public
 * lvmps headers plus local probe headers.
 */
#ifndef M4_PROBE_COMMON_H
#define M4_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M4_MAX_CASES 400
#define M4_DETAIL_MAX 640

typedef struct m4_case {
    char name[128];
    char status[16];
    int expected;
    int checked;
    char detail[M4_DETAIL_MAX];
} m4_case;

typedef struct m4_ctx {
    const char *probe;
    const char *backend;
    m4_case cases[M4_MAX_CASES];
    int count;
} m4_ctx;

void m4_init(m4_ctx *ctx, const char *probe, const char *backend);
void m4_check(m4_ctx *ctx, const char *name, bool ok, const char *fmt, ...);
void m4_blocked(m4_ctx *ctx, const char *name, const char *fmt, ...);
int m4_finish(m4_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* M4_PROBE_COMMON_H */
