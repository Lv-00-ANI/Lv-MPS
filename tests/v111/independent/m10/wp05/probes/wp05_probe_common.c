#include "wp05_probe_common.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void jesc(char *dst, size_t cap, const char *src) {
    size_t j = 0;
    if (cap == 0u) return;
    if (src == NULL) src = "";
    for (size_t i = 0; src[i] != '\0' && j + 1u < cap; i++) {
        unsigned char ch = (unsigned char)src[i];
        if (ch == '"' || ch == '\\') {
            if (j + 2u >= cap) break;
            dst[j++] = '\\';
            dst[j++] = (char)ch;
        } else if (ch == '\n' || ch == '\r' || ch == '\t') {
            dst[j++] = ' ';
        } else if (ch < 0x20u) {
            if (j + 1u < cap) dst[j++] = '?';
        } else {
            dst[j++] = (char)ch;
        }
    }
    dst[j] = '\0';
}

void wp05_init(wp05_ctx *c, const char *probe, const char *domain) {
    memset(c, 0, sizeof(*c));
    c->probe = probe;
    c->domain = domain;
}

static void emit_case(wp05_ctx *c, const char *name, const char *status,
                      int expected, int checked, const char *src,
                      const char *object, const char *reason,
                      const char *disposition, const char *detail) {
    char d[1024];
    char s[256];
    char o[128];
    jesc(d, sizeof(d), detail);
    jesc(s, sizeof(s), src);
    jesc(o, sizeof(o), object);
    c->seq++;
    printf("{\"probe\":\"%s\",\"case\":\"%s\",\"status\":\"%s\","
           "\"object\":\"%s\",\"version\":\"wp05.v1\",\"domain\":\"%s\","
           "\"expected\":%d,\"expected_source\":\"%s\",\"checked\":%d,"
           "\"warnings\":[],\"reason\":\"%s\",\"disposition\":\"%s\","
           "\"op\":\"op:%s:%d\",\"target\":\"public-abi\",\"detail\":\"%s\"}\n",
           c->probe, name, status, o, c->domain, expected, s, checked,
           reason, disposition, c->probe, c->seq, d);
    fflush(stdout);
}

void wp05_check(wp05_ctx *c, const char *name, int ok, const char *src,
                const char *object, const char *fail_reason, const char *detail_fmt, ...) {
    char detail[768];
    va_list ap;
    detail[0] = '\0';
    if (detail_fmt != NULL) {
        va_start(ap, detail_fmt);
        (void)vsnprintf(detail, sizeof(detail), detail_fmt, ap);
        va_end(ap);
    }
    c->expected += 1;
    c->checked += 1;
    if (ok) {
        c->passes += 1;
        emit_case(c, name, "pass", 1, 1, src, object, "ok", "record", detail);
    } else {
        c->failures += 1;
        emit_case(c, name, "fail", 1, 1, src, object,
                  fail_reason != NULL ? fail_reason : "check_failed", "fail", detail);
    }
}

void wp05_block(wp05_ctx *c, const char *name, const char *src,
                const char *object, const char *reason, const char *detail) {
    c->expected += 1;
    c->blocked += 1;
    emit_case(c, name, "blocked", 1, 0, src, object, reason, "none", detail);
}

int wp05_finish(wp05_ctx *c) {
    int formula = (c->checked == c->passes + c->failures + c->unknowns) &&
                  (c->expected == c->checked + c->blocked);
    const char *verdict = "fail";
    int code = 1;
    if (c->failures > 0 || !formula) {
        verdict = "fail"; code = 1;
    } else if (c->unknowns > 0 || c->blocked > 0) {
        verdict = "blocked"; code = 2;
    } else if (c->checked == 0) {
        verdict = "fail"; code = 1;
    } else {
        verdict = "pass"; code = 0;
    }
    printf("{\"probe\":\"%s\",\"summary\":true,\"kind\":\"probe\",\"expected\":%d,"
           "\"checked\":%d,\"passes\":%d,\"failures\":%d,\"unknowns\":%d,"
           "\"blocked\":%d,\"warnings\":[],\"count_formula_ok\":%s,"
           "\"overflow\":false,\"verdict\":\"%s\",\"exit_code\":%d}\n",
           c->probe, c->expected, c->checked, c->passes, c->failures, c->unknowns,
           c->blocked, formula ? "true" : "false", verdict, code);
    fflush(stdout);
    return code;
}
