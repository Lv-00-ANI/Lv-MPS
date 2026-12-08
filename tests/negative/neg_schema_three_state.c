/* tests/negative/neg_schema_three_state.c -- B2-b 必失败样例：三态投影与记账
 *
 * 被禁止的行为：
 *   1) 全部判据通过的清单被判成 PROBLEM / UNDECIDABLE；
 *   2) 同时存在明确违反与未知时，投影成 UNDECIDABLE（失败必须吸收未知）；
 *   3) 记账破坏 I-R3 或预期基数（checked != passes+failures+unknowns / expected）。
 * 判据：§13.0 投影规则 + §13.1 预期基数 + lv_mps.h I-R3。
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
    forbid_tri("all criteria pass judged UNDECIDABLE",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\n", LV_MANIFEST_PLUGIN, NULL, TRI_UNDECIDABLE);
    forbid_tri("all criteria pass judged PROBLEM",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\n", LV_MANIFEST_PLUGIN, NULL, TRI_PROBLEM);
    /* 明确违反（handover_class=hybrid）+ 未知（scope=galaxy）-> 必须是 PROBLEM */
    forbid_tri("failure + unknown projected as UNDECIDABLE",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nhandover_class: hybrid\nscope: galaxy\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_UNDECIDABLE);
    forbid_tri("failure + unknown projected as LEGAL",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nhandover_class: hybrid\nscope: galaxy\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    /* 记账不变量：不得出现「判了 LEGAL 但 failures/unknowns 非零」或计数漂移 */
    forbid_bad_accounting("plugin minimal", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\n", LV_MANIFEST_PLUGIN, NULL);
    forbid_bad_accounting("module minimal", "module: m\n", LV_MANIFEST_MODULE, NULL);
    forbid_bad_accounting("plugin full-ish",
                          "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.storage@1.0\n"
                          "    content: content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a\n",
                          LV_MANIFEST_PLUGIN, NULL);
    if (g_violation != 0) {
        (void)fprintf(stderr, "%s: FAIL (%d forbidden outcome(s) observed)\n",
                      "neg_schema_three_state", g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_three_state: prohibited behaviour rejected; this sample asserts the"
                  " forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
