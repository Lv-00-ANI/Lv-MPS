/* tests/negative/neg_schema_proto_dup.c -- B2-b 必失败样例：协议重复与基数
 *
 * 被禁止的行为：protocols 内 id+version 重复 / 基数 65 仍判 LEGAL。
 * 判据：§11.3 protocols「基数 0-64」+ 违反码 proto_dup；基数违反码规格未给（语料 G8）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "manifest/schema.h"

#if defined(__GNUC__)
#define NEG_UNUSED __attribute__((unused))
#else
#define NEG_UNUSED
#endif

static int g_violation = 0;

static lv_tri run(const char *text, lv_manifest_kind kind, const lv_ctx *ctx,
                  lv_schema_result *out)
{
    lv_arena *a = lv_arena_create(1u << 18);
    lv_tri got = TRI_UNDECIDABLE;

    if (out != NULL) {
        lv_schema_result_init(out);
    }
    if (a == NULL) {
        return TRI_UNDECIDABLE;
    }
    got = lv_schema_validate_text(a, text, strlen(text), kind, ctx, out);
    lv_arena_destroy(a);
    return got;
}

/* 被禁止的结局：该输入被判成 forbidden。 */
static void forbid_tri(const char *label, const char *text, lv_manifest_kind kind,
                       const lv_ctx *ctx, lv_tri forbidden)
{
    lv_schema_result r;
    lv_tri got = run(text, kind, ctx, &r);

    if (got == forbidden) {
        ++g_violation;
        (void)printf("VIOLATION: %s -> %s (forbidden), rule=%s code=%s\n",
                     label, lv_tri_name(got),
                     r.rule != NULL ? r.rule : "-",
                     r.code != NULL ? r.code : "-");
    }
}

/* 记账不变量（I-R3 / §13.1 预期基数 / §13.0 投影）被破坏即违规。 */
static void NEG_UNUSED forbid_bad_accounting(const char *label, const char *text,
                                  lv_manifest_kind kind, const lv_ctx *ctx)
{
    lv_schema_result r;
    lv_tri got = run(text, kind, ctx, &r);

    if (r.report.checked
        != (uint32_t)(r.report.passes + r.report.failures + r.report.unknowns)) {
        ++g_violation;
        (void)printf("VIOLATION: %s breaks I-R3 (checked=%u pass=%u fail=%u unknown=%u)\n",
                     label, r.report.checked, r.report.passes, r.report.failures,
                     r.report.unknowns);
    }
    if (r.report.checked != r.report.expected) {
        ++g_violation;
        (void)printf("VIOLATION: %s breaks expected cardinality (checked=%u expected=%u)\n",
                     label, r.report.checked, r.report.expected);
    }
    if (got == TRI_PROBLEM && r.report.failures == 0u) {
        ++g_violation;
        (void)printf("VIOLATION: %s PROBLEM without failures\n", label);
    }
    if (got == TRI_UNDECIDABLE && r.report.unknowns == 0u) {
        ++g_violation;
        (void)printf("VIOLATION: %s UNDECIDABLE without unknowns\n", label);
    }
}

int main(void)
{
    forbid_tri("duplicate protocol",
                "module: m\nprotocols:\n"
                "  - id: a.b\n    version: 1.0\n    interface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\n"
                "  - id: a.b\n    version: 1.0\n    interface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\n",
                LV_MANIFEST_MODULE, NULL, TRI_LEGAL);
    forbid_tri("same id different version is not a duplicate",
                "module: m\nprotocols:\n"
                "  - id: a.b\n    version: 1.0\n    interface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\n"
                "  - id: a.b\n    version: 1.1\n    interface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\n",
                LV_MANIFEST_MODULE, NULL, TRI_PROBLEM);
    {
        /* 65 条互不重复的协议：构造最小文本，只探测「超基数被判 LEGAL」 */
        char buf[8192];
        size_t off = 0u;
        unsigned i;
        off += (size_t)snprintf(buf + off, sizeof buf - off, "module: m\nprotocols:\n");
        for (i = 0u; i < 65u && off < sizeof buf; ++i) {
            off += (size_t)snprintf(buf + off, sizeof buf - off,
                                    "  - id: a.p%u\n    version: 1.0\n"
                                    "    interface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\n", i);
        }
        forbid_tri("65 protocols", buf, LV_MANIFEST_MODULE, NULL, TRI_LEGAL);
    }
    if (g_violation != 0) {
        (void)fprintf(stderr, "%s: FAIL (%d forbidden outcome(s) observed)\n",
                      "neg_schema_proto_dup", g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_proto_dup: prohibited behaviour rejected; this sample asserts the"
                  " forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
