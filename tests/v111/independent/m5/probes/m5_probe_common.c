/* M5 independent verification probe helper implementation. */
#include "m5_probe_common.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void m5_escape(const char *in, char *out, size_t cap) {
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

static void m5_vdetail(char *dst, size_t cap, const char *fmt, va_list ap) {
    if (fmt == NULL) {
        dst[0] = '\0';
        return;
    }
    (void)vsnprintf(dst, cap, fmt, ap);
}

void m5_init(m5_ctx *ctx, const char *probe, const char *backend) {
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->probe = probe;
    ctx->backend = backend;
}

void m5_check(m5_ctx *ctx, const char *name, bool ok, const char *fmt, ...) {
    char detail[M5_DETAIL_MAX];
    char esc[M5_DETAIL_MAX * 2];
    va_list ap;
    if (ctx == NULL || ctx->count >= M5_MAX_CASES) {
        return;
    }
    va_start(ap, fmt);
    m5_vdetail(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    {
        m5_case *c = &ctx->cases[ctx->count++];
        (void)snprintf(c->name, sizeof(c->name), "%s", name != NULL ? name : "unnamed");
        (void)snprintf(c->status, sizeof(c->status), "%s", ok ? "pass" : "fail");
        c->expected = 1;
        c->checked = 1;
        (void)snprintf(c->detail, sizeof(c->detail), "%s", detail);
    }
    m5_escape(detail, esc, sizeof(esc));
    (void)printf("{\"probe\": \"%s\", \"case\": \"%s\", \"status\": \"%s\", "
                 "\"expected\": 1, \"checked\": 1, \"detail\": \"%s\"}\n",
                 ctx->probe != NULL ? ctx->probe : "?", name != NULL ? name : "unnamed",
                 ok ? "pass" : "fail", esc);
    (void)fflush(stdout);
}

void m5_blocked(m5_ctx *ctx, const char *name, const char *fmt, ...) {
    char detail[M5_DETAIL_MAX];
    char esc[M5_DETAIL_MAX * 2];
    va_list ap;
    if (ctx == NULL || ctx->count >= M5_MAX_CASES) {
        return;
    }
    va_start(ap, fmt);
    m5_vdetail(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    {
        m5_case *c = &ctx->cases[ctx->count++];
        (void)snprintf(c->name, sizeof(c->name), "%s", name != NULL ? name : "unnamed");
        (void)snprintf(c->status, sizeof(c->status), "%s", "blocked");
        c->expected = 1;
        c->checked = 0;
        (void)snprintf(c->detail, sizeof(c->detail), "%s", detail);
    }
    m5_escape(detail, esc, sizeof(esc));
    (void)printf("{\"probe\": \"%s\", \"case\": \"%s\", \"status\": \"blocked\", "
                 "\"expected\": 1, \"checked\": 0, \"detail\": \"%s\"}\n",
                 ctx->probe != NULL ? ctx->probe : "?", name != NULL ? name : "unnamed", esc);
    (void)fflush(stdout);
}

int m5_finish(m5_ctx *ctx) {
    int expected = 0, checked = 0, passes = 0, failures = 0, blocked = 0;
    if (ctx != NULL) {
        for (int i = 0; i < ctx->count; i++) {
            const m5_case *c = &ctx->cases[i];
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
    {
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
}
