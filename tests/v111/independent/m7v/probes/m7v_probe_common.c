/* M7V probe case emitter. ASCII-only JSON. */
#include "m7v_probe_common.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void m7v_escape(const char *in, char *out, size_t cap)
{
    size_t j = 0u;

    if (in == NULL) {
        in = "";
    }
    for (size_t i = 0u; in[i] != '\0' && j + 2u < cap; ++i) {
        unsigned char ch = (unsigned char)in[i];
        if (ch == '"' || ch == '\\') {
            if (j + 3u >= cap) {
                break;
            }
            out[j++] = '\\';
            out[j++] = (char)ch;
        } else if (ch == '\n' || ch == '\r' || ch == '\t') {
            out[j++] = ' ';
        } else if (ch < 0x20u || ch > 0x7eu) {
            out[j++] = '?';
        } else {
            out[j++] = (char)ch;
        }
    }
    out[j] = '\0';
}

void m7v_init(m7v_ctx *ctx, const char *probe, const char *backend)
{
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->probe = probe;
    ctx->backend = backend;
}

static void m7v_add(m7v_ctx *ctx, const char *name, const char *status,
                    int expected, int checked, const char *detail)
{
    m7v_case *c;

    if (ctx == NULL || ctx->count >= M7V_MAX_CASES) {
        return;
    }
    c = &ctx->cases[ctx->count++];
    (void)snprintf(c->name, sizeof(c->name), "%s", name != NULL ? name : "unnamed");
    (void)snprintf(c->status, sizeof(c->status), "%s", status);
    c->expected = expected;
    c->checked = checked;
    (void)snprintf(c->detail, sizeof(c->detail), "%s", detail != NULL ? detail : "");
}

void m7v_check(m7v_ctx *ctx, const char *name, bool ok, const char *fmt, ...)
{
    char detail[M7V_DETAIL_MAX];
    char esc[M7V_DETAIL_MAX * 2];
    va_list ap;

    detail[0] = '\0';
    va_start(ap, fmt);
    if (fmt != NULL) {
        (void)vsnprintf(detail, sizeof(detail), fmt, ap);
    }
    va_end(ap);
    m7v_add(ctx, name, ok ? "pass" : "fail", 1, 1, detail);
    m7v_escape(detail, esc, sizeof(esc));
    (void)printf("{\"probe\": \"%s\", \"case\": \"%s\", \"status\": \"%s\", "
                 "\"expected\": 1, \"checked\": 1, \"detail\": \"%s\"}\n",
                 ctx != NULL ? ctx->probe : "?",
                 name != NULL ? name : "unnamed", ok ? "pass" : "fail", esc);
    (void)fflush(stdout);
}

void m7v_blocked(m7v_ctx *ctx, const char *name, const char *fmt, ...)
{
    char detail[M7V_DETAIL_MAX];
    char esc[M7V_DETAIL_MAX * 2];
    va_list ap;

    detail[0] = '\0';
    va_start(ap, fmt);
    if (fmt != NULL) {
        (void)vsnprintf(detail, sizeof(detail), fmt, ap);
    }
    va_end(ap);
    m7v_add(ctx, name, "blocked", 1, 0, detail);
    m7v_escape(detail, esc, sizeof(esc));
    (void)printf("{\"probe\": \"%s\", \"case\": \"%s\", \"status\": \"blocked\", "
                 "\"expected\": 1, \"checked\": 0, \"detail\": \"%s\"}\n",
                 ctx != NULL ? ctx->probe : "?",
                 name != NULL ? name : "unnamed", esc);
    (void)fflush(stdout);
}

int m7v_finish(m7v_ctx *ctx)
{
    int expected = 0, checked = 0, passes = 0, failures = 0, blocked = 0;
    bool formula_ok;
    const char *verdict;

    if (ctx != NULL) {
        for (int i = 0; i < ctx->count; ++i) {
            const m7v_case *c = &ctx->cases[i];
            expected += c->expected;
            checked += c->checked;
            if (strcmp(c->status, "pass") == 0) {
                passes += 1;
            } else if (strcmp(c->status, "fail") == 0 ||
                       strcmp(c->status, "error") == 0) {
                failures += 1;
            } else if (strcmp(c->status, "blocked") == 0) {
                blocked += 1;
            }
        }
    }
    formula_ok = (checked == passes + failures) && (expected == checked + blocked);
    if (expected == 0) {
        verdict = "fail";
    } else if (failures > 0 || !formula_ok) {
        verdict = "fail";
    } else if (blocked > 0) {
        verdict = "blocked";
    } else if (checked == 0) {
        verdict = "fail";
    } else {
        verdict = "pass";
    }
    (void)printf("{\"probe\": \"%s\", \"summary\": true, \"backend\": \"%s\", "
                 "\"expected\": %d, \"checked\": %d, \"passes\": %d, "
                 "\"failures\": %d, \"blocked\": %d, "
                 "\"count_formula_ok\": %s, \"verdict\": \"%s\"}\n",
                 ctx != NULL ? ctx->probe : "?",
                 ctx != NULL ? ctx->backend : "real-abi", expected, checked,
                 passes, failures, blocked, formula_ok ? "true" : "false",
                 verdict);
    (void)fflush(stdout);
    if (strcmp(verdict, "pass") == 0) {
        return 0;
    }
    return strcmp(verdict, "blocked") == 0 ? 2 : 1;
}
