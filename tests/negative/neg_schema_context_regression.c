/* tests/negative/neg_schema_context_regression.c -- B2-b 必失败样例：语境为空不得降格
 *
 * 被禁止的行为：语境为空（单文件判定）时，未知协议 / 未知模块被降格判 PROBLEM；
 * 以及同一输入在空语境下被判 LEGAL。
 * 判据：D-007 + §13.0「外部状态不可得」-> UNDECIDABLE，不得降格成 PROBLEM。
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
    if (lv_ctx_add_protocol(c, "demo.storage@1.0",
                            "content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a")
        != LV_OK) {
        return NULL;
    }
    return c;
}

int main(void)
{
    lv_arena *empty_arena = lv_arena_create(1u << 16);
    lv_arena *full_arena = lv_arena_create(1u << 16);
    lv_ctx *empty = empty_arena != NULL ? lv_ctx_create(empty_arena) : NULL;
    lv_ctx *full = full_arena != NULL ? build_ctx(full_arena) : NULL;

    if (empty == NULL || full == NULL) {
        (void)fprintf(stderr, "neg_schema_context_regression: setup failed\n");
        return EXIT_SUCCESS;
    }
    /* 对照：语境非空时同一输入判 PROBLEM */
    forbid_tri("control: non-empty context must not be UNDECIDABLE",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.ghost@1.0\n"
               "    content: content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a\n",
               LV_MANIFEST_PLUGIN, full, TRI_UNDECIDABLE);
    /* 禁止：空语境把「不知道」降格成「知道」（PROBLEM）或直接放行（LEGAL） */
    forbid_tri("empty context downgraded to PROBLEM",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.ghost@1.0\n"
               "    content: content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a\n",
               LV_MANIFEST_PLUGIN, empty, TRI_PROBLEM);
    forbid_tri("empty context accepted as LEGAL",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.ghost@1.0\n"
               "    content: content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a\n",
               LV_MANIFEST_PLUGIN, empty, TRI_LEGAL);
    forbid_tri("empty context module dep downgraded to PROBLEM",
               "module: demo_dep\nrequires_modules:\n  - ghost_core\n",
               LV_MANIFEST_MODULE, empty, TRI_PROBLEM);
    forbid_tri("NULL context protocol ref downgraded to PROBLEM",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.ghost@1.0\n"
               "    content: content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_PROBLEM);
    lv_arena_destroy(empty_arena);
    lv_arena_destroy(full_arena);
    if (g_violation != 0) {
        (void)fprintf(stderr, "%s: FAIL (%d forbidden outcome(s) observed)\n",
                      "neg_schema_context_regression", g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_context_regression: prohibited behaviour rejected; this sample asserts the"
                  " forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
