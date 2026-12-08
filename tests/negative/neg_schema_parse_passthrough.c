/* tests/negative/neg_schema_parse_passthrough.c -- B2-b 必失败样例：解析三态直通
 *
 * 被禁止的行为：
 *   1) 非 UTF-8 字节被判 LEGAL（编码不合法必须 UNDECIDABLE）或 PROBLEM；
 *   2) 语法错误被判 LEGAL 或 UNDECIDABLE（语法违反必须 PROBLEM）。
 * 判据：manifest.h 的 lv_doc_parse 三态契约 + §13.0 三态不降格。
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
    static const char k_bad_utf8[] = { 'i', 'd', ':', ' ', (char)0xFF, '\n' };
    static const char k_syntax_error[] = "module: [\n";
    char buf[64] = { 0 };

    memcpy(buf, k_bad_utf8, sizeof k_bad_utf8);   /* 0xFF 非 NUL，尾部零由初始化保证 */
    forbid_tri("invalid UTF-8 judged LEGAL", buf, LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("invalid UTF-8 judged PROBLEM", buf, LV_MANIFEST_PLUGIN, NULL, TRI_PROBLEM);
    forbid_tri("syntax error judged LEGAL", k_syntax_error, LV_MANIFEST_MODULE, NULL, TRI_LEGAL);
    forbid_tri("syntax error judged UNDECIDABLE", k_syntax_error, LV_MANIFEST_MODULE, NULL,
               TRI_UNDECIDABLE);
    if (g_violation != 0) {
        (void)fprintf(stderr, "%s: FAIL (%d forbidden outcome(s) observed)\n",
                      "neg_schema_parse_passthrough", g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_parse_passthrough: prohibited behaviour rejected; this sample asserts the"
                  " forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
