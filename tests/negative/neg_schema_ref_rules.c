/* tests/negative/neg_schema_ref_rules.c -- B2-b 必失败样例：协议引用（语境非空）
 *
 * 被禁止的行为：只带别名缺内容地址、引用语境中不存在的协议、主版本不兼容、
 * implements 重复、requires 自依赖、provides 重复 仍判 LEGAL。
 * 判据：§11.4 键 3/4/12、§11.5 主版本兼容、§5.6「同时携带两者」、D-006 编码。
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

#define H_STORAGE "content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a"
#define H_AUDIT "content:e49a8f55bebaa92613ed202697d1743f431863e2b606abd1f85b4f0222597dac"

static lv_ctx *build_ctx(lv_arena *a)
{
    lv_ctx *c = lv_ctx_create(a);
    if (c == NULL) {
        return NULL;
    }
    if (lv_ctx_add_protocol(c, "demo.storage@1.0", H_STORAGE) != LV_OK) {
        return NULL;
    }
    if (lv_ctx_add_protocol(c, "demo.audit@1.0", H_AUDIT) != LV_OK) {
        return NULL;
    }
    return c;
}

int main(void)
{
    lv_arena *arena = lv_arena_create(1u << 16);
    lv_ctx *ctx = arena != NULL ? build_ctx(arena) : NULL;

    if (ctx == NULL) {
        (void)fprintf(stderr, "neg_schema_ref_rules: context setup failed\n");
        return EXIT_SUCCESS;
    }
    forbid_tri("alias without content",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.storage@1.0\n",
               LV_MANIFEST_PLUGIN, ctx, TRI_LEGAL);
    forbid_tri("unknown protocol in non-empty context",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.ghost@1.0\n    content: " H_STORAGE "\n",
               LV_MANIFEST_PLUGIN, ctx, TRI_LEGAL);
    forbid_tri("major version mismatch",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.storage@2.0\n    content: " H_STORAGE "\n",
               LV_MANIFEST_PLUGIN, ctx, TRI_LEGAL);
    forbid_tri("duplicate implements",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n"
               "  - id: demo.storage@1.0\n    content: " H_STORAGE "\n"
               "  - id: demo.storage@1.0\n    content: " H_STORAGE "\n",
               LV_MANIFEST_PLUGIN, ctx, TRI_LEGAL);
    forbid_tri("requires self reference",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nimplements:\n  - id: demo.storage@1.0\n    content: " H_STORAGE "\n"
               "requires:\n  - id: demo.storage@1.0\n    content: " H_STORAGE "\n",
               LV_MANIFEST_PLUGIN, ctx, TRI_LEGAL);
    forbid_tri("duplicate provides",
               "id: hello_plugin\nversion: 1.0\ninterface_hash: c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92\nhandover_class: stateless\nprovides:\n"
               "  - id: demo.audit@1.0\n    content: " H_AUDIT "\n"
               "  - id: demo.audit@1.0\n    content: " H_AUDIT "\n",
               LV_MANIFEST_PLUGIN, ctx, TRI_LEGAL);
    lv_arena_destroy(arena);
    if (g_violation != 0) {
        (void)fprintf(stderr, "%s: FAIL (%d forbidden outcome(s) observed)\n",
                      "neg_schema_ref_rules", g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_ref_rules: prohibited behaviour rejected; this sample asserts the"
                  " forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
