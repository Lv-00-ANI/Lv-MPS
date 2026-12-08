/* tests/negative/neg_schema_shape_rules.c -- B2-b 必失败样例：形状/类型类检查
 *
 * 被禁止的行为：
 *   1) 自由文本字段（title/description）是映射/序列仍判 LEGAL；
 *   2) protocols 不是序列、protocols 元素不是映射仍判 LEGAL；
 *   3) module protocols 元素含未列字段被降格判 PROBLEM（应 UNDECIDABLE，§11.7 精神 + 语料 G10）；
 *   4) implements/requires/provides 不是序列、conflicts 不是序列、integration_note 非标量仍判 LEGAL；
 *   5) 可选键的显式空值（params: / namespace:）被误判 PROBLEM（应按缺省处理）。
 *
 * 判据：§11.3 取值域、§11.4 取值域、§11.7 未列字段 -> 无法判定、D-007。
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

#define H64 "c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92"
#define HEAD "id: hello_plugin\nversion: 1.0\ninterface_hash: " H64 "\nhandover_class: stateless\n"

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

int main(void)
{
    /* 1) 自由文本不是标量 -> PROBLEM（规格无码，code=NULL） */
    forbid_tri("title is a mapping",
               "module: m\ntitle:\n  nested: x\n", LV_MANIFEST_MODULE, NULL, TRI_LEGAL);
    forbid_tri("description is a sequence",
               "module: m\ndescription:\n  - x\n", LV_MANIFEST_MODULE, NULL, TRI_LEGAL);
    /* 2) protocols 形状 / 元素形状 */
    forbid_tri("protocols is not a sequence",
               "module: m\nprotocols: nope\n", LV_MANIFEST_MODULE, NULL, TRI_LEGAL);
    forbid_tri("protocols element is not a mapping",
               "module: m\nprotocols:\n  - scalar\n", LV_MANIFEST_MODULE, NULL, TRI_LEGAL);
    /* 3) module protocols 元素未列字段 -> 必须 UNDECIDABLE，不能是 PROBLEM */
    forbid_tri("unlisted protocol element key judged PROBLEM",
               "module: m\nprotocols:\n  - id: a.b\n    version: 1.0\n"
               "    interface_hash: " H64 "\n    bogus: 1\n",
               LV_MANIFEST_MODULE, NULL, TRI_PROBLEM);
    /* 4) 引用列表 / conflicts / note 形状 */
    forbid_tri("implements is not a sequence", HEAD "implements: nope\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("requires is a mapping", HEAD "requires: {}\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("provides is not a sequence", HEAD "provides: nope\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("conflicts is not a sequence", HEAD "conflicts: nope\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    forbid_tri("integration_note is a mapping",
               HEAD "integration: standalone\nintegration_note:\n  a: 1\n",
               LV_MANIFEST_PLUGIN, NULL, TRI_LEGAL);
    /* 5) 显式空值按缺省处理：不得判 PROBLEM */
    forbid_tri("params null judged PROBLEM", HEAD "params:\n", LV_MANIFEST_PLUGIN,
               NULL, TRI_PROBLEM);
    forbid_tri("namespace null judged PROBLEM", "module: m\nnamespace:\n",
               LV_MANIFEST_MODULE, NULL, TRI_PROBLEM);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_schema_shape_rules: FAIL (%d forbidden outcome(s) observed)\n",
                      g_violation);
        return EXIT_SUCCESS;   /* 禁止行为发生 -> make negative 报 FAIL（变红） */
    }
    (void)fprintf(stderr,
                  "neg_schema_shape_rules: prohibited behaviour rejected; this sample"
                  " asserts the forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
