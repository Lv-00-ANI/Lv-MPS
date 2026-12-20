/* M10 WP-08 independent probe common. */
#define _POSIX_C_SOURCE 200809L
#include "wp08_common.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void esc(char *dst, size_t cap, const char *src) {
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

void wp08_init(wp08_ctx *ctx, const char *probe) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->probe = probe;
    ctx->backend = "real-abi";
}

static void add(wp08_ctx *ctx, const char *name, const char *status,
                int expected, int checked, const char *fmt, va_list ap) {
    char detail[WP08_DETAIL_MAX];
    char out[WP08_DETAIL_MAX * 2];
    wp08_case *c;
    if (ctx->count >= WP08_MAX_CASES) return;
    c = &ctx->cases[ctx->count++];
    memset(c, 0, sizeof(*c));
    (void)snprintf(c->name, sizeof(c->name), "%s", name);
    (void)snprintf(c->status, sizeof(c->status), "%s", status);
    c->expected = expected;
    c->checked = checked;
    detail[0] = '\0';
    if (fmt != NULL) (void)vsnprintf(detail, sizeof(detail), fmt, ap);
    esc(out, sizeof(out), detail);
    (void)snprintf(c->detail, sizeof(c->detail), "%s", detail);
    printf("{\"probe\":\"%s\",\"case\":\"%s\",\"status\":\"%s\",\"expected\":%d,\"checked\":%d,\"detail\":\"%s\"}\n",
           ctx->probe, c->name, c->status, expected, checked, out);
}

void wp08_check(wp08_ctx *ctx, const char *name, bool ok, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    add(ctx, name, ok ? "pass" : "fail", 1, 1, fmt, ap);
    va_end(ap);
}

void wp08_blocked(wp08_ctx *ctx, const char *name, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    add(ctx, name, "blocked", 1, 0, fmt, ap);
    va_end(ap);
}

int wp08_finish(wp08_ctx *ctx) {
    int pass = 0, fail = 0, blocked = 0;
    for (int i = 0; i < ctx->count; i++) {
        if (strcmp(ctx->cases[i].status, "pass") == 0) pass++;
        else if (strcmp(ctx->cases[i].status, "blocked") == 0) blocked++;
        else fail++;
    }
    int expected = ctx->count;
    int checked = pass + fail;
    int formula = (expected == pass + fail + blocked) && (checked == pass + fail);
    printf("{\"summary\":true,\"probe\":\"%s\",\"backend\":\"%s\",\"expected\":%d,\"checked\":%d,\"passes\":%d,\"failures\":%d,\"blocked\":%d,\"total_cases\":%d,\"count_formula_ok\":%s,\"verdict\":\"%s\"}\n",
           ctx->probe, ctx->backend, expected, checked, pass, fail, blocked, ctx->count,
           formula ? "true" : "false",
           fail > 0 ? "fail" : (blocked > 0 ? "blocked" : (formula && expected > 0 ? "pass" : "fail")));
    fflush(stdout);
    if (fail > 0) return 1;
    if (blocked > 0) return 2;
    if (!formula || expected <= 0) return 1;
    return 0;
}
