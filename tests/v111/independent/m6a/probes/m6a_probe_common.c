/* M6a independent verification probe helper implementation. */
#include "m6a_probe_common.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void m6a_escape(const char *in, char *out, size_t cap) {
    size_t j = 0;
    if (in == NULL) {
        in = "";
    }
    for (size_t i = 0; in[i] != '\0' && j + 2 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '"' || c == '\\') {
            if (j + 3 >= cap) {
                break;
            }
            out[j++] = '\\';
            out[j++] = (char)c;
        } else if (c == '\n' || c == '\r' || c == '\t') {
            out[j++] = ' ';
        } else if (c < 0x20 || c > 0x7e) {
            out[j++] = '?';
        } else {
            out[j++] = (char)c;
        }
    }
    out[j] = '\0';
}

static void m6a_vdetail(char *dst, size_t cap, const char *fmt, va_list ap) {
    if (fmt == NULL) {
        dst[0] = '\0';
        return;
    }
    (void)vsnprintf(dst, cap, fmt, ap);
}

void m6a_init(m6a_ctx *ctx, const char *probe, const char *backend) {
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->probe = probe;
    ctx->backend = backend;
}

static void m6a_add(m6a_ctx *ctx, const char *name, const char *status,
                    int expected, int checked, const char *detail) {
    if (ctx == NULL || ctx->count >= M6A_MAX_CASES) {
        return;
    }
    m6a_case *c = &ctx->cases[ctx->count++];
    (void)snprintf(c->name, sizeof(c->name), "%s", name != NULL ? name : "unnamed");
    (void)snprintf(c->status, sizeof(c->status), "%s", status);
    c->expected = expected;
    c->checked = checked;
    (void)snprintf(c->detail, sizeof(c->detail), "%s", detail != NULL ? detail : "");
}

void m6a_check(m6a_ctx *ctx, const char *name, bool ok, const char *fmt, ...) {
    char detail[M6A_DETAIL_MAX];
    char esc[M6A_DETAIL_MAX * 2];
    va_list ap;
    va_start(ap, fmt);
    m6a_vdetail(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    const char *status = ok ? "pass" : "fail";
    m6a_add(ctx, name, status, 1, 1, detail);
    m6a_escape(detail, esc, sizeof(esc));
    (void)printf("{\"probe\": \"%s\", \"case\": \"%s\", \"status\": \"%s\", "
                 "\"expected\": 1, \"checked\": 1, \"detail\": \"%s\"}\n",
                 ctx != NULL ? ctx->probe : "?", name != NULL ? name : "unnamed",
                 status, esc);
    (void)fflush(stdout);
}

void m6a_blocked(m6a_ctx *ctx, const char *name, const char *fmt, ...) {
    char detail[M6A_DETAIL_MAX];
    char esc[M6A_DETAIL_MAX * 2];
    va_list ap;
    va_start(ap, fmt);
    m6a_vdetail(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    m6a_add(ctx, name, "blocked", 1, 0, detail);
    m6a_escape(detail, esc, sizeof(esc));
    (void)printf("{\"probe\": \"%s\", \"case\": \"%s\", \"status\": \"blocked\", "
                 "\"expected\": 1, \"checked\": 0, \"detail\": \"%s\"}\n",
                 ctx != NULL ? ctx->probe : "?", name != NULL ? name : "unnamed", esc);
    (void)fflush(stdout);
}

int m6a_finish(m6a_ctx *ctx) {
    int expected = 0, checked = 0, passes = 0, failures = 0, blocked = 0;
    if (ctx != NULL) {
        for (int i = 0; i < ctx->count; i++) {
            const m6a_case *c = &ctx->cases[i];
            expected += c->expected;
            checked += c->checked;
            if (strcmp(c->status, "pass") == 0) {
                passes++;
            } else if (strcmp(c->status, "fail") == 0 || strcmp(c->status, "error") == 0) {
                failures++;
            } else if (strcmp(c->status, "blocked") == 0) {
                blocked++;
            }
        }
    }
    bool formula_ok = (checked == passes + failures) && (expected == checked + blocked);
    const char *verdict;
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
                 "\"expected\": %d, \"checked\": %d, \"passes\": %d, \"failures\": %d, "
                 "\"blocked\": %d, \"count_formula_ok\": %s, \"verdict\": \"%s\"}\n",
                 ctx != NULL ? ctx->probe : "?", ctx != NULL ? ctx->backend : "real-abi",
                 expected, checked, passes, failures, blocked,
                 formula_ok ? "true" : "false", verdict);
    (void)fflush(stdout);
    if (strcmp(verdict, "pass") == 0) {
        return 0;
    }
    return strcmp(verdict, "blocked") == 0 ? 2 : 1;
}
