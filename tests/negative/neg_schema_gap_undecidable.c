/* tests/negative/neg_schema_gap_undecidable.c -- B2-b 必失败样例：缺口字段判 UNDECIDABLE
 *
 * 被禁止的行为：按 audit/spec-gaps.md / 语料 G3/G4/G5/G11/G14 未列全或未定义的字段，
 * 被降格判 PROBLEM；或未列字段（§11.7）被放行成 LEGAL。
 * 判据：D-007「规格没写清不得自行发明」+ §13.0「解释不唯一/输入缺失 -> UNDECIDABLE」。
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
    /* §11.7：未列字段状态是「无法判定」，不是失败（也不得静默放行） */
    forbid_tri("unlisted plugin key judged PROBLEM",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nfrobnicator: 7\n", LV_MANIFEST_PLUGIN, NULL, TRI_PROBLEM);
    forbid_tri("unlisted plugin key accepted",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nfrobnicator: 7\n", LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    /* G3：scope 三枚举未列全 */
    forbid_tri("scope unknown value judged PROBLEM",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nscope: galaxy\n", LV_MANIFEST_PLUGIN, NULL, TRI_PROBLEM);
    /* G4：integration 三枚举未列全 */
    forbid_tri("integration unknown value judged PROBLEM",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nintegration: banana\n", LV_MANIFEST_PLUGIN, NULL, TRI_PROBLEM);
    /* G5：upgrade 的「锁定」表示法未定义 */
    forbid_tri("upgrade lock form judged PROBLEM",
               "module: m\nupgrade: nightly\n", LV_MANIFEST_MODULE, NULL, TRI_PROBLEM);
    /* G11：conflicts 元素域未定义（非空列表不可判） */
    forbid_tri("non-empty conflicts judged PROBLEM",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nconflicts:\n  - demo.x\n", LV_MANIFEST_PLUGIN, NULL, TRI_PROBLEM);
    /* G18：entry 非字符串是否算 entry_form 未裁决 */
    forbid_tri("non-string entry judged PROBLEM",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nfiles:\n  - a.c\nentry: 7\n", LV_MANIFEST_PLUGIN, NULL, TRI_PROBLEM);
    if (g_violation != 0) {
        (void)fprintf(stderr, "%s: FAIL (%d forbidden outcome(s) observed)\n",
                      "neg_schema_gap_undecidable", g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_gap_undecidable: prohibited behaviour rejected; this sample asserts the"
                  " forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
