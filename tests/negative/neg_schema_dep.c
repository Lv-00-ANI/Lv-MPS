/* tests/negative/neg_schema_dep.c -- B2-b 必失败样例：requires_modules 引用类检查
 *
 * 被禁止的行为：语境非空时未知模块 / 自引用成环 / 非标识的模块名 仍判 LEGAL。
 * 判据：§11.3 requires_modules「已定义模块组名」+ 违反码 dep_unknown / dep_cycle。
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

static lv_ctx *build_ctx(lv_arena *a)
{
    lv_ctx *c = lv_ctx_create(a);
    if (c == NULL) {
        return NULL;
    }
    if (lv_ctx_add_module(c, "basic_core") != LV_OK) {
        return NULL;
    }
    if (lv_ctx_add_module(c, "demo_cycle") != LV_OK) {
        return NULL;
    }
    return c;
}

int main(void)
{
    lv_arena *arena = lv_arena_create(1u << 16);
    lv_ctx *ctx = arena != NULL ? build_ctx(arena) : NULL;

    if (ctx == NULL) {
        (void)fprintf(stderr, "neg_schema_dep: context setup failed\n");
        return EXIT_SUCCESS;   /* 环境失败按「禁止行为可能发生」处理，不产生假绿 */
    }
    forbid_tri("unknown module in non-empty context",
               "module: demo_dep\nrequires_modules:\n  - ghost_core\n",
               LV_MANIFEST_MODULE, ctx, TRI_LEGAL);
    forbid_tri("self cycle",
               "module: demo_cycle\nrequires_modules:\n  - demo_cycle\n",
               LV_MANIFEST_MODULE, ctx, TRI_LEGAL);
    forbid_tri("malformed module name",
               "module: demo_dep\nrequires_modules:\n  - Bad_Name\n",
               LV_MANIFEST_MODULE, ctx, TRI_LEGAL);
    lv_arena_destroy(arena);
    if (g_violation != 0) {
        (void)fprintf(stderr, "%s: FAIL (%d forbidden outcome(s) observed)\n",
                      "neg_schema_dep", g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_dep: prohibited behaviour rejected; this sample asserts the"
                  " forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
