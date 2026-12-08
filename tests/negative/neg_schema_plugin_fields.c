/* tests/negative/neg_schema_plugin_fields.c -- B2-b 必失败样例：插件形态字段
 *
 * 被禁止的行为：realm 非小写/超长、priority 越界、capabilities 非整数、
 * params 非映射、slots 非映射、files 含上级目录、files 非空缺 entry、
 * standalone 缺 integration_note、description 非文本、depends_on 非标识 仍判 LEGAL。
 * 判据：§11.4 键 6/7/8/9/10/13/14/15/17/19 及其违反码。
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
    forbid_tri("uppercase realm", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nrealm: MainLine\n",
                LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("33-char realm",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nrealm: rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("priority out of range", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\npriority: 1001\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("negative priority out of range", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\npriority: -1001\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("capabilities not integer", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\ncapabilities: high\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("params not mapping", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nparams:\n  - retry\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("slots not mapping", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nslots:\n  - s\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("files with parent segment",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nfiles:\n  - ../escape.c\nentry: e\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("non-empty files without entry",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nfiles:\n  - src/a.c\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("standalone without note",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nintegration: standalone\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("non-text description", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\ndescription:\n  - x\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("malformed depends_on", "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\ndepends_on:\n  - Bad\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    if (g_violation != 0) {
        (void)fprintf(stderr, "%s: FAIL (%d forbidden outcome(s) observed)\n",
                      "neg_schema_plugin_fields", g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_plugin_fields: prohibited behaviour rejected; this sample asserts the"
                  " forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
