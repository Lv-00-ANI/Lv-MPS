/* M7V probe case emitter (JSONL: one object per case + summary). */
#ifndef M7V_PROBE_COMMON_H
#define M7V_PROBE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M7V_MAX_CASES 400
#define M7V_DETAIL_MAX 900

typedef struct m7v_case {
    char name[160];
    char status[16];
    int expected;
    int checked;
    char detail[M7V_DETAIL_MAX];
} m7v_case;

typedef struct m7v_ctx {
    const char *probe;
    const char *backend;
    m7v_case cases[M7V_MAX_CASES];
    int count;
} m7v_ctx;

void m7v_init(m7v_ctx *ctx, const char *probe, const char *backend);
void m7v_check(m7v_ctx *ctx, const char *name, bool ok, const char *fmt, ...);
void m7v_blocked(m7v_ctx *ctx, const char *name, const char *fmt, ...);
int m7v_finish(m7v_ctx *ctx);

#ifdef __cplusplus
}
#endif

#endif /* M7V_PROBE_COMMON_H */
