/* M10 WP-11/12 independent probe common. */
#define _POSIX_C_SOURCE 200809L
#include "wp10_probe_common.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void m10_esc(char *dst, size_t cap, const char *src) {
    size_t j = 0;
    if (src == NULL) src = "";
    for (size_t i = 0; src[i] != '\0' && j + 2 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = (char)c; }
        else if (c == '\n') { dst[j++] = '\\'; dst[j++] = 'n'; }
        else if (c == '\r') { dst[j++] = '\\'; dst[j++] = 'r'; }
        else if (c == '\t') { dst[j++] = '\\'; dst[j++] = 't'; }
        else if (c < 0x20) { j += (size_t)snprintf(dst + j, cap - j, "\\u%04x", c); }
        else dst[j++] = (char)c;
    }
    dst[j] = '\0';
}

void m10_init(m10_ctx *ctx, const char *probe, const char *backend) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->probe = probe;
    ctx->backend = backend;
}

static void m10_add(m10_ctx *ctx, const char *name, const char *status,
                    int expected, int checked, const char *fmt, va_list ap) {
    char *detail;
    char esc[M10_DETAIL_MAX * 2];
    m10_case *c;
    if (ctx->count >= M10_MAX_CASES) return;
    c = &ctx->cases[ctx->count++];
    memset(c, 0, sizeof(*c));
    (void)snprintf(c->name, sizeof(c->name), "%s", name);
    (void)snprintf(c->status, sizeof(c->status), "%s", status);
    c->expected = expected;
    c->checked = checked;
    detail = c->detail;
    detail[0] = '\0';
    if (fmt != NULL) (void)vsnprintf(detail, M10_DETAIL_MAX, fmt, ap);
    m10_esc(esc, sizeof(esc), detail);
    printf("{\"probe\":\"%s\",\"case\":\"%s\",\"status\":\"%s\","
           "\"expected\":%d,\"checked\":%d,\"detail\":\"%s\"}\n",
           ctx->probe, c->name, c->status, expected, checked, esc);
}

void m10_check(m10_ctx *ctx, const char *name, bool ok, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    m10_add(ctx, name, ok ? "pass" : "fail", 1, 1, fmt, ap);
    va_end(ap);
}

void m10_blocked(m10_ctx *ctx, const char *name, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    m10_add(ctx, name, "blocked", 1, 0, fmt, ap);
    va_end(ap);
}

int m10_finish(m10_ctx *ctx) {
    int pass = 0, fail = 0, blocked = 0;
    for (int i = 0; i < ctx->count; i++) {
        if (strcmp(ctx->cases[i].status, "pass") == 0) pass++;
        else if (strcmp(ctx->cases[i].status, "blocked") == 0) blocked++;
        else fail++;
    }
    printf("{\"summary\":true,\"probe\":\"%s\",\"backend\":\"%s\","
           "\"expected\":%d,\"checked\":%d,\"passes\":%d,\"failures\":%d,"
           "\"blocked\":%d,\"total_cases\":%d}\n",
           ctx->probe, ctx->backend, ctx->count, pass + fail, pass, fail, blocked,
           ctx->count);
    fflush(stdout);
    if (fail > 0) return 1;
    if (blocked > 0) return 2;
    return 0;
}