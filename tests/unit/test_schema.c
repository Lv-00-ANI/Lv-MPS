/* tests/unit/test_schema.c -- B2-b 清单 Schema 校验器单测
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 覆盖：
 *   语境 API（lv_ctx_create / add_module / add_protocol / is_empty / counts）
 *   §11.3 模块组七键：每条规则有 通过 / 明确违反 / 无法判定 三类用例
 *   §11.4 插件二十键：同上
 *   §11.5 协议标识与版本、§11.7 未列字段、§13.0 三态与投影、§13.1 预期基数
 *   D-007：语境为空时引用类检查判 UNDECIDABLE（不得降格）
 *
 * 纪律：负例不用 assert（NDEBUG 下会消失）；用显式 CHECK 宏累计失败数。
 * 每条检查在 tests/negative/neg_schema_*.c 另有必须失败的违规样例。
 */
#include <stdio.h>
#include <string.h>

#include "manifest/schema.h"

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;
static const char *g_case = "?";

#define CHECK_TRUE(cond)                                                          \
    do {                                                                          \
        ++g_checks;                                                               \
        if (!(cond)) {                                                            \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL [%s] %s:%d  %s\n", g_case, __FILE__,     \
                          __LINE__, #cond);                                       \
        }                                                                         \
    } while (0)

#define CHECK_STR_EQ(actual, expected)                                            \
    do {                                                                          \
        const char *a_ = (actual);                                                \
        const char *x_ = (expected);                                              \
        ++g_checks;                                                               \
        if (a_ == NULL || strcmp(a_, x_) != 0) {                                  \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL [%s] %s:%d  \"%s\" != \"%s\"\n",       \
                          g_case, __FILE__, __LINE__, a_ ? a_ : "(null)", x_);    \
        }                                                                         \
    } while (0)

#define NULL_CODE_IS(code) ((code) == NULL)

/* ------------------------------------------------------------------ 语境 */
static lv_arena *g_ctx_arena;
static lv_ctx   *g_ctx;       /* CTX-1（tests/fixtures/context.md） */
static lv_ctx   *g_ctx_empty;

#define HASH_STORAGE "content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a"
#define HASH_AUDIT   "content:e49a8f55bebaa92613ed202697d1743f431863e2b606abd1f85b4f0222597dac"
#define HASH_RUNTIME "content:2a1e7ef9f5525386626a6e14348ce67a1c35f64807d200d16fd44678cf4a5b2c"
#define H64          "c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92"

static void build_contexts(void)
{
    g_ctx_arena = lv_arena_create(1u << 18);
    g_ctx = lv_ctx_create(g_ctx_arena);
    g_ctx_empty = lv_ctx_create(g_ctx_arena);
    if (g_ctx == NULL || g_ctx_empty == NULL) {
        return;
    }
    (void)lv_ctx_add_module(g_ctx, "basic_core");
    (void)lv_ctx_add_module(g_ctx, "demo_cycle");
    (void)lv_ctx_add_protocol(g_ctx, "demo.storage@1.0", HASH_STORAGE);
    (void)lv_ctx_add_protocol(g_ctx, "demo.audit@1.0", HASH_AUDIT);
    (void)lv_ctx_add_protocol(g_ctx, "demo.runtime@1.0", HASH_RUNTIME);
}

/* 校验一段文本；arena 用完即销毁（结果里的 rule/code 都是静态串，pos 是值）。 */
static lv_schema_result sv(const char *text, lv_manifest_kind kind, const lv_ctx *ctx)
{
    lv_arena *a = lv_arena_create(1u << 20);
    lv_schema_result r;

    lv_schema_result_init(&r);
    if (a == NULL) {
        return r;
    }
    (void)lv_schema_validate_text(a, text, strlen(text), kind, ctx, &r);
    lv_arena_destroy(a);
    return r;
}

/* 断言三态 + 具名违反码 + 记账不变量（I-R3 / §13.1 预期基数） */
static lv_schema_result expect(const char *text, lv_manifest_kind kind,
                               const lv_ctx *ctx, lv_tri want, const char *want_code)
{
    lv_schema_result r = sv(text, kind, ctx);

    CHECK_TRUE(r.verdict == want);
    if (want_code != NULL) {
        CHECK_TRUE(r.code != NULL && strcmp(r.code, want_code) == 0);
    }
    /* 规则级记账：checked == expected == passes + failures + unknowns */
    CHECK_TRUE(r.report.checked == r.report.expected);
    CHECK_TRUE(r.report.checked
               == (uint32_t)(r.report.passes + r.report.failures + r.report.unknowns));
    if (want == TRI_PROBLEM) {
        CHECK_TRUE(r.report.failures != 0u);
        CHECK_TRUE(r.rule != NULL);
    } else if (want == TRI_UNDECIDABLE) {
        CHECK_TRUE(r.report.failures == 0u);
        CHECK_TRUE(r.report.unknowns != 0u);
        CHECK_TRUE(r.rule != NULL);
    } else {
        CHECK_TRUE(r.report.failures == 0u);
        CHECK_TRUE(r.report.unknowns == 0u);
        CHECK_TRUE(r.code == NULL);
    }
    return r;
}

/* 解析层失败直通：不进入规则检查，report 预期基数为 0。 */
static lv_schema_result expect_parse_fail(const char *bytes, size_t len,
                                          lv_manifest_kind kind, lv_tri want)
{
    lv_arena *a = lv_arena_create(1u << 18);
    lv_schema_result r;

    lv_schema_result_init(&r);
    if (a != NULL) {
        (void)lv_schema_validate_text(a, bytes, len, kind, g_ctx, &r);
        lv_arena_destroy(a);
    }
    CHECK_TRUE(r.verdict == want);
    CHECK_TRUE(r.report.expected == 0u);
    CHECK_TRUE(r.report.checked == 0u);
    return r;
}

/* 便于内联拼装的最小合法前缀 */
#define PLUGIN_HEAD "id: hello_plugin\nversion: 1.0\ninterface_hash: " H64 "\nhandover_class: stateless\n"

/* ------------------------------------------------------------------ 结果对象与种类名 */

static void test_result_init_and_kind_names(void)
{
    lv_schema_result r;

    g_case = "result_init";
    memset(&r, 0xA5, sizeof r);
    lv_schema_result_init(&r);
    CHECK_TRUE(r.verdict == TRI_UNDECIDABLE);   /* 缺输入的默认：绝不以 LEGAL 兜底 */
    CHECK_TRUE(r.code == NULL);
    CHECK_TRUE(r.rule == NULL);
    CHECK_TRUE(r.pos.line == 0u && r.pos.col == 0u);
    CHECK_TRUE(r.report.checked == 0u);
    CHECK_TRUE(r.report.expected == 0u);
    CHECK_TRUE(r.report.passes == 0u);
    CHECK_TRUE(r.report.failures == 0u);
    CHECK_TRUE(r.report.unknowns == 0u);
    lv_schema_result_init(NULL);                /* NULL 容忍 */

    CHECK_STR_EQ(lv_manifest_kind_name(LV_MANIFEST_MODULE), "module");
    CHECK_STR_EQ(lv_manifest_kind_name(LV_MANIFEST_PLUGIN), "plugin");
    CHECK_STR_EQ(lv_manifest_kind_name(LV_MANIFEST_KIND__COUNT), "invalid");
    CHECK_STR_EQ(lv_manifest_kind_name((lv_manifest_kind)99), "invalid");
}

/* ------------------------------------------------------------------ 语境 API */

static void test_context_api(void)
{
    lv_arena *a;
    lv_ctx *c;

    g_case = "ctx_api";
    CHECK_TRUE(lv_ctx_create(NULL) == NULL);
    CHECK_TRUE(lv_ctx_is_empty(NULL));
    CHECK_TRUE(lv_ctx_module_count(NULL) == 0u);
    CHECK_TRUE(lv_ctx_protocol_count(NULL) == 0u);

    a = lv_arena_create(1u << 16);
    CHECK_TRUE(a != NULL);
    if (a == NULL) {
        return;
    }
    c = lv_ctx_create(a);
    CHECK_TRUE(c != NULL);
    CHECK_TRUE(lv_ctx_is_empty(c));
    CHECK_TRUE(lv_ctx_add_module(c, NULL) == E_INTERNAL);
    CHECK_TRUE(lv_ctx_add_module(c, "") == E_INTERNAL);
    CHECK_TRUE(lv_ctx_add_module(c, "Basic_Core") == E_INTERNAL);
    CHECK_TRUE(lv_ctx_add_module(c, "basic_core") == LV_OK);
    CHECK_TRUE(lv_ctx_add_module(c, "basic_core") == LV_OK);   /* 集合语义 */
    CHECK_TRUE(lv_ctx_module_count(c) == 1u);
    CHECK_TRUE(!lv_ctx_is_empty(c));

    CHECK_TRUE(lv_ctx_add_protocol(c, NULL, HASH_STORAGE) == E_INTERNAL);
    CHECK_TRUE(lv_ctx_add_protocol(c, "demo.storage@1.0", NULL) == E_INTERNAL);
    /* 省版本默认 1.0（§11.5）：「demo.storage」等价于「demo.storage@1.0」 */
    CHECK_TRUE(lv_ctx_add_protocol(c, "demo.storage", HASH_STORAGE) == LV_OK);
    CHECK_TRUE(lv_ctx_add_protocol(c, "demo..storage@1.0", HASH_STORAGE) == E_INTERNAL);
    CHECK_TRUE(lv_ctx_add_protocol(c, "demo.storage@1.0", "content:zz") == E_INTERNAL);
    CHECK_TRUE(lv_ctx_add_protocol(c, "demo.storage@1.0", HASH_STORAGE) == LV_OK);
    CHECK_TRUE(lv_ctx_add_protocol(c, "demo.storage@1.0", HASH_STORAGE) == LV_OK);
    CHECK_TRUE(lv_ctx_protocol_count(c) == 1u);

    /* 扩容：初始容量 4，加 10 个模块 */
    {
        char buf[32];
        uint32_t i;
        for (i = 0u; i < 10u; ++i) {
            (void)snprintf(buf, sizeof buf, "mod_%u", (unsigned)i);
            CHECK_TRUE(lv_ctx_add_module(c, buf) == LV_OK);
        }
        CHECK_TRUE(lv_ctx_module_count(c) == 11u);
    }
    lv_arena_destroy(a);
}

/* ------------------------------------------------------------------ 入口与解析直通 */

static void test_entry_points_and_parse_passthrough(void)
{
    lv_arena *a = lv_arena_create(1u << 16);
    lv_schema_result r;
    static const char k_bad_utf8[] = { 'i', 'd', ':', ' ', (char)0xFF, '\n' };

    g_case = "entry";
    CHECK_TRUE(lv_schema_validate_doc(NULL, LV_MANIFEST_MODULE, g_ctx, &r) == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_schema_validate_doc(NULL, LV_MANIFEST_MODULE, g_ctx, NULL) == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_schema_validate_text(NULL, "module: a", 10u, LV_MANIFEST_MODULE, g_ctx, &r)
               == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_schema_validate_text(a, NULL, 1u, LV_MANIFEST_MODULE, g_ctx, &r)
               == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_schema_validate_text(a, "", 0u, LV_MANIFEST_KIND__COUNT, g_ctx, &r)
               == TRI_UNDECIDABLE);

    (void)expect_parse_fail(k_bad_utf8, sizeof k_bad_utf8, LV_MANIFEST_PLUGIN,
                            TRI_UNDECIDABLE);
    (void)expect_parse_fail("module: [\n", 10u, LV_MANIFEST_MODULE, TRI_PROBLEM);
    lv_arena_destroy(a);

    /* 空文档：模块缺必填键 -> PROBLEM mod_name（不是 LEGAL） */
    (void)expect("", LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "mod_name");
}

/* ------------------------------------------------------------------ §11.3 module */

static void test_module_legal_smoke(void)
{
    lv_schema_result r;

    g_case = "module_legal";
    r = expect("module: basic_core\n", LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
    CHECK_TRUE(r.report.checked == 10u);
    CHECK_TRUE(r.report.passes == 10u);

    r = expect("module: demo_core\n"
               "namespace: demo\n"
               "title: Demo core module group\n"
               "description: free text\n"
               "protocols:\n"
               "  - id: demo.storage\n"
               "    version: 1.0\n"
               "    interface_hash: 9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a\n"
               "upgrade: 1.2.3\n"
               "requires_modules:\n"
               "  - basic_core\n",
               LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
    CHECK_TRUE(r.report.checked == 10u + 5u + 3u);

    /* 版本单段（解析器给 u64）也合法；多余点段数超限 */
    (void)expect("module: m1\nprotocols:\n  - id: m1.x\n    version: 1\n"
                 "    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
}

static void test_module_module_and_namespace_rules(void)
{
    g_case = "module_name";
    (void)expect("namespace: demo\n", LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "mod_name");
    (void)expect("module: \"\"\n", LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "mod_name");
    (void)expect("module: Demo_Core\n", LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "mod_name");
    (void)expect("module: 42\n", LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "mod_name");
    (void)expect("module: m\n", LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
    {
        lv_schema_result r = expect("module: Demo\n", LV_MANIFEST_MODULE, g_ctx,
                                    TRI_PROBLEM, "mod_name");
        CHECK_TRUE(r.pos.line == 1u);
        CHECK_STR_EQ(r.rule, "module.module");
    }

    g_case = "module_namespace";
    (void)expect("module: demo_ns\nnamespace: Demo\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_PROBLEM, "ns_form");
    (void)expect("module: demo_ns\nnamespace: \"\"\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_PROBLEM, "ns_form");
    (void)expect("module: demo_ns\nnamespace: 7\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_PROBLEM, "ns_form");
    (void)expect("module: demo_ns\nnamespace: demo\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_LEGAL, NULL);
}

static void test_module_text_and_key_rules(void)
{
    g_case = "module_text";
    /* 自由文本：标量可接受（含数字标量），映射/序列不是文本 -> PROBLEM 但规格无码 */
    (void)expect("module: m\ntitle: 2026\n", LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
    (void)expect("module: m\ntitle:\n  nested: x\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_PROBLEM, NULL);
    (void)expect("module: m\ndescription:\n  - x\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_PROBLEM, NULL);

    g_case = "module_unlisted";
    /* §11.7 只规范插件；module 清单未列字段的行为规格未写（语料 G10）-> UNDECIDABLE */
    (void)expect("module: m\nfrobnicator: 1\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_UNDECIDABLE, NULL);
}

static void test_module_protocols_rules(void)
{
    lv_schema_result r;

    g_case = "module_protocols_shape";
    (void)expect("module: m\nprotocols: nope\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_PROBLEM, NULL);
    (void)expect("module: m\nprotocols: []\n", LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);

    g_case = "module_protocols_element";
    (void)expect("module: m\nprotocols:\n  - scalar\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_PROBLEM, NULL);
    (void)expect("module: m\nprotocols:\n  - version: 1.0\n    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "proto_id");
    (void)expect("module: m\nprotocols:\n  - id: no_member\n    version: 1.0\n"
                 "    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "proto_id");
    (void)expect("module: m\nprotocols:\n  - id: a.b.c\n    version: 1.0\n"
                 "    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "proto_id");
    (void)expect("module: m\nprotocols:\n  - id: a.B\n    version: 1.0\n"
                 "    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "proto_id");
    (void)expect("module: m\nprotocols:\n  - id: a.b\n    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, NULL);
    (void)expect("module: m\nprotocols:\n  - id: a.b\n    version: 1.2.3.4\n"
                 "    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, NULL);
    (void)expect("module: m\nprotocols:\n  - id: a.b\n    version: 1.0\n"
                 "    interface_hash: short\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, NULL);
    (void)expect("module: m\nprotocols:\n  - id: a.b\n    version: 1.0\n"
                 "    interface_hash: " H64 "\n    bogus: 1\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_UNDECIDABLE, NULL);
    r = expect("module: m\nprotocols:\n  - id: no_member\n    version: 1.0\n"
               "    interface_hash: " H64 "\n",
               LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "proto_id");
    CHECK_STR_EQ(r.rule, "module.protocols.id");

    g_case = "module_protocols_dup";
    (void)expect("module: m\nprotocols:\n"
                 "  - id: a.b\n    version: 1.0\n    interface_hash: " H64 "\n"
                 "  - id: a.b\n    version: 1.0\n    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "proto_dup");
    /* 同 id 不同 version 不是重复 */
    (void)expect("module: m\nprotocols:\n"
                 "  - id: a.b\n    version: 1.0\n    interface_hash: " H64 "\n"
                 "  - id: a.b\n    version: 1.1\n    interface_hash: " H64 "\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
}

static void test_module_upgrade_and_requires_rules(void)
{
    lv_schema_result r;

    g_case = "module_upgrade";
    (void)expect("module: m\nupgrade: 1.2.3\n", LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
    (void)expect("module: m\nupgrade: 2\n", LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
    /* 「锁定」表示法未定义（G3）：其余值一律 UNDECIDABLE，不降格 */
    (void)expect("module: m\nupgrade: nightly\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_UNDECIDABLE, NULL);
    (void)expect("module: m\nupgrade: 1.2.3.4\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_UNDECIDABLE, NULL);

    g_case = "module_requires";
    (void)expect("module: m\nrequires_modules: basic_core\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_PROBLEM, NULL);
    (void)expect("module: m\nrequires_modules:\n  - basic_core\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_LEGAL, NULL);
    (void)expect("module: m\nrequires_modules: []\n", LV_MANIFEST_MODULE, g_ctx,
                 TRI_LEGAL, NULL);
    (void)expect("module: m\nrequires_modules:\n  - ghost\n", LV_MANIFEST_MODULE,
                 g_ctx, TRI_PROBLEM, "dep_unknown");
    (void)expect("module: demo_cycle\nrequires_modules:\n  - demo_cycle\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "dep_cycle");
    (void)expect("module: m\nrequires_modules:\n  - Bad_Name\n", LV_MANIFEST_MODULE,
                 g_ctx, TRI_PROBLEM, NULL);
    r = expect("module: m\nrequires_modules:\n  - ghost\n", LV_MANIFEST_MODULE,
               g_ctx, TRI_PROBLEM, "dep_unknown");
    CHECK_STR_EQ(r.rule, "module.requires.exist");
}

/* ------------------------------------------------------------------ §11.4 plugin */

static void test_plugin_legal_smoke(void)
{
    lv_schema_result r;

    g_case = "plugin_legal";
    r = expect(PLUGIN_HEAD, LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    CHECK_TRUE(r.report.checked == 25u);
    CHECK_TRUE(r.report.passes == 25u);

    /* full 形态：二十键全给（与 plugin/full.yaml 同构的文本形态） */
    r = expect("id: demo_plugin\n"
               "version: 1.2.3\n"
               "implements:\n"
               "  - id: demo.storage@1.0\n    content: " HASH_STORAGE "\n"
               "  - id: demo.audit@1.0\n    content: " HASH_AUDIT "\n"
               "requires:\n"
               "  - id: demo.runtime@1.0\n    content: " HASH_RUNTIME "\n"
               "conflicts: []\n"
               "params: {}\n"
               "files:\n  - src/plugin_full.c\n"
               "entry: demo_plugin_full_entry\n"
               "realm: mainline\n"
               "priority: 0\n"
               "scope: project\n"
               "provides: []\n"
               "description: demo\n"
               "depends_on: []\n"
               "slots: {}\n"
               "integration: unlinked\n"
               "integration_note: \"\"\n"
               "interface_hash: b07bde97a8effbdc6bef467fc06f81e2ab08507509916e03ddd1909bac9faf66\n"
               "capabilities: 0\n"
               "handover_class: stateless\n",
               LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    CHECK_TRUE(r.report.checked == 25u + 2u * 2u + 3u * 1u);
}

static void test_plugin_required_keys(void)
{
    g_case = "plugin_id";
    (void)expect("version: 1.0\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "req_id");
    (void)expect("id: \"\"\nversion: 1.0\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "req_id");
    (void)expect("id: Hello\nversion: 1.0\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "req_id");
    (void)expect("id: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
                 "version: 1.0\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "req_id");

    g_case = "plugin_version";
    (void)expect("id: p\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "req_version");
    (void)expect("id: p\nversion: \"\"\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "req_version");
    (void)expect("id: p\nversion: 1.2.3.4\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "req_version");
    (void)expect("id: p\nversion: 1.0.beta\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "req_version");
    (void)expect("id: p\nversion: 1\ninterface_hash: " H64 "\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);

    g_case = "plugin_interface_hash";
    (void)expect("id: p\nversion: 1.0\nhandover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "iface_hash");
    (void)expect("id: p\nversion: 1.0\ninterface_hash: "
                 "c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b9\n"
                 "handover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "iface_hash");
    (void)expect("id: p\nversion: 1.0\ninterface_hash: "
                 "C377370924B12C044FB2D205CBE99EEF7025CD6C82DE982827552BF9CA373B92\n"
                 "handover_class: stateless\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "iface_hash");

    g_case = "plugin_handover";
    (void)expect("id: p\nversion: 1.0\ninterface_hash: " H64 "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "handover_class");
    (void)expect("id: p\nversion: 1.0\ninterface_hash: " H64 "\nhandover_class: hybrid\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "handover_class");
    (void)expect("id: p\nversion: 1.0\ninterface_hash: " H64 "\nhandover_class: serializable\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect("id: p\nversion: 1.0\ninterface_hash: " H64 "\nhandover_class: reinit_only\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
}

static void test_plugin_ref_rules(void)
{
    g_case = "plugin_implements";
    (void)expect(PLUGIN_HEAD "implements: []\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "implements: nope\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, NULL);
    (void)expect(PLUGIN_HEAD "implements:\n  - scalar\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "bad_ref");
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage@1.0\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "bad_ref");
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage@1.0\n    content: nope\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "bad_ref");
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.ghost@1.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "bad_ref");
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage@2.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "bad_ref");
    /* 次版本不参与兼容（§11.5）：@1.9 与语境 @1.0 兼容 */
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage@1.9\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    /* 省版本默认 1.0；显式通配 '*' 覆盖任意主版本 */
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage@*\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "implements:\n"
                 "  - id: demo.storage@1.0\n    content: " HASH_STORAGE "\n"
                 "  - id: demo.storage@1.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "dup_impl");

    g_case = "plugin_requires";
    (void)expect(PLUGIN_HEAD "requires:\n  - id: demo.ghost@1.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "bad_ref");
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage@1.0\n    content: " HASH_STORAGE "\n"
                 "requires:\n  - id: demo.storage@1.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "self_req");
    /* 省版本默认 1.0 -> 与 implements 的 1.0 是同一协议（自依赖） */
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage@1.0\n    content: " HASH_STORAGE "\n"
                 "requires:\n  - id: demo.storage\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "self_req");
    (void)expect(PLUGIN_HEAD "requires:\n"
                 "  - id: demo.storage@1.0\n    content: " HASH_STORAGE "\n"
                 "  - id: demo.storage@1.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "dup_impl");
    (void)expect(PLUGIN_HEAD "requires: {}\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, NULL);
}

static void test_plugin_conflicts_params_slots(void)
{
    g_case = "plugin_conflicts";
    (void)expect(PLUGIN_HEAD "conflicts: []\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    /* 元素域未定义（G11）-> UNDECIDABLE，不判 PROBLEM */
    (void)expect(PLUGIN_HEAD "conflicts:\n  - demo.x\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_UNDECIDABLE, NULL);
    (void)expect(PLUGIN_HEAD "conflicts: nope\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, NULL);

    g_case = "plugin_params_slots";
    (void)expect(PLUGIN_HEAD "params: {}\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "params:\n  retry: 3\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_LEGAL, NULL);  /* 内层不校验（G7） */
    (void)expect(PLUGIN_HEAD "params:\n  - retry\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "param_spec");
    (void)expect(PLUGIN_HEAD "params: nope\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "param_spec");
    (void)expect(PLUGIN_HEAD "slots: {}\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "slots:\n  - x\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, NULL);
    (void)expect(PLUGIN_HEAD "slots:\n  a:\n    anything: x\n", LV_MANIFEST_PLUGIN,
                 g_ctx, TRI_LEGAL, NULL);
}

static void test_plugin_files_and_entry(void)
{
    g_case = "plugin_files";
    (void)expect(PLUGIN_HEAD "files: []\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "files: nope\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, NULL);
    (void)expect(PLUGIN_HEAD "files:\n  - src/a.c\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "entry_missing");
    (void)expect(PLUGIN_HEAD "files:\n  - src/../escape.c\nentry: x\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "files_path");
    (void)expect(PLUGIN_HEAD "files:\n  - ..\nentry: x\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "files_path");
    (void)expect(PLUGIN_HEAD "files:\n  - src/a.c\nentry: x\n", LV_MANIFEST_PLUGIN,
                 g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "files:\n  - \"\"\nentry: x\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "files_path");
    (void)expect(PLUGIN_HEAD "files:\n  - 7\nentry: x\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "files_path");
    /* 绝对路径 / 反斜杠细则未定义（G17）：不判 */
    (void)expect(PLUGIN_HEAD "files:\n  - /etc/passwd\nentry: x\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "files:\n  - src\\a.c\nentry: x\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);

    g_case = "plugin_entry";
    (void)expect(PLUGIN_HEAD "entry: x\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "files: []\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "files:\n  - a\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "entry_missing");
    (void)expect(PLUGIN_HEAD "files:\n  - a\nentry:\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "entry_missing");
    (void)expect(PLUGIN_HEAD "files:\n  - a\nentry: \"\"\n", LV_MANIFEST_PLUGIN,
                 g_ctx, TRI_LEGAL, NULL);  /* 不校验语法（D-007） */
    /* 非字符串 entry 是否算 entry_form 未裁决（语料 G18）-> UNDECIDABLE */
    (void)expect(PLUGIN_HEAD "files:\n  - a\nentry: 7\n", LV_MANIFEST_PLUGIN,
                 g_ctx, TRI_UNDECIDABLE, NULL);
    (void)expect(PLUGIN_HEAD "files:\n  - a\nentry:\n  x: 1\n", LV_MANIFEST_PLUGIN,
                 g_ctx, TRI_UNDECIDABLE, NULL);
}

static void test_plugin_realm_priority_capabilities(void)
{
    g_case = "plugin_realm";
    (void)expect(PLUGIN_HEAD "realm: mainline\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "realm: MainLine\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "realm_form");
    (void)expect(PLUGIN_HEAD "realm: rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "realm_form");
    (void)expect(PLUGIN_HEAD "realm: rrrrrrrrrrrrrrrrrrrrrrrrrrrrrrrr\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);  /* 32 字符上界 */

    g_case = "plugin_priority";
    (void)expect(PLUGIN_HEAD "priority: 0\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "priority: 1000\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "priority: 1001\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "priority_range");
    /* 负数是解析器的字符串（manifest.h 无 as_i64），校验器必须自解析 */
    (void)expect(PLUGIN_HEAD "priority: -1000\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "priority: -1001\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "priority_range");
    (void)expect(PLUGIN_HEAD "priority: +5\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "priority: high\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "priority_range");
    (void)expect(PLUGIN_HEAD "priority: true\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "priority_range");

    g_case = "plugin_capabilities";
    (void)expect(PLUGIN_HEAD "capabilities: 0\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "capabilities: 18446744073709551615\n", LV_MANIFEST_PLUGIN,
                 g_ctx, TRI_LEGAL, NULL);  /* 位宽未定义（G14）：不判上界 */
    (void)expect(PLUGIN_HEAD "capabilities: high\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "capability_bits");
    (void)expect(PLUGIN_HEAD "capabilities: true\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "capability_bits");
    (void)expect(PLUGIN_HEAD "capabilities: -1\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "capability_bits");
}

static void test_plugin_enum_gaps_and_text(void)
{
    g_case = "plugin_scope";
    (void)expect(PLUGIN_HEAD "scope: project\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    /* 三枚举未列全（G3）-> UNDECIDABLE */
    (void)expect(PLUGIN_HEAD "scope: galaxy\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_UNDECIDABLE, NULL);
    (void)expect(PLUGIN_HEAD "scope: 7\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_UNDECIDABLE, NULL);

    g_case = "plugin_integration";
    (void)expect(PLUGIN_HEAD "integration: unlinked\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "integration: standalone\nintegration_note: n\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "integration: standalone\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, "integration_note_missing");
    /* 条件必填只判「是否给」；空串是给了（默认值列「空」），语法不校验 */
    (void)expect(PLUGIN_HEAD "integration: standalone\nintegration_note: \"\"\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "integration: standalone\nintegration_note:\n  a: 1\n",
                 LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, NULL);
    /* 只确认 unlinked / standalone；其余 UNDECIDABLE（G4） */
    (void)expect(PLUGIN_HEAD "integration: banana\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_UNDECIDABLE, NULL);

    g_case = "plugin_description_depends";
    (void)expect(PLUGIN_HEAD "description: 2026\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "description:\n  - x\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, NULL);
    (void)expect(PLUGIN_HEAD "depends_on: []\n", LV_MANIFEST_PLUGIN, g_ctx, TRI_LEGAL, NULL);
    (void)expect(PLUGIN_HEAD "depends_on:\n  - other_plugin\n", LV_MANIFEST_PLUGIN,
                 g_ctx, TRI_LEGAL, NULL);  /* 跨清单存在性无判据（G12） */
    (void)expect(PLUGIN_HEAD "depends_on: nope\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, NULL);
    (void)expect(PLUGIN_HEAD "depends_on:\n  - Bad\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_PROBLEM, NULL);

    g_case = "plugin_unlisted";
    (void)expect(PLUGIN_HEAD "frobnicator: 7\n", LV_MANIFEST_PLUGIN, g_ctx,
                 TRI_UNDECIDABLE, "plugin_unlisted");
    {
        lv_schema_result r = expect(PLUGIN_HEAD "frobnicator: 7\n", LV_MANIFEST_PLUGIN,
                                    g_ctx, TRI_UNDECIDABLE, "plugin_unlisted");
        CHECK_STR_EQ(r.rule, "plugin.keys");
    }
}

/* ------------------------------------------------------------------ D-007 语境回归 */

static void test_context_empty_regression(void)
{
    lv_schema_result r;

    g_case = "ctx_regression";
    /* 语境非空：三个引用类负例是 PROBLEM（语料期望表） */
    r = expect(PLUGIN_HEAD "implements:\n  - id: demo.ghost@1.0\n    content: " HASH_STORAGE "\n",
               LV_MANIFEST_PLUGIN, g_ctx, TRI_PROBLEM, "bad_ref");
    CHECK_TRUE(r.report.failures != 0u);
    (void)expect("module: demo_dep\nrequires_modules:\n  - ghost_core\n",
                 LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "dep_unknown");

    /* 语境为空：同一输入必须 UNDECIDABLE，不得降格成 PROBLEM（D-007 / §13.0） */
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.ghost@1.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx_empty, TRI_UNDECIDABLE, NULL);
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.storage@2.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, g_ctx_empty, TRI_UNDECIDABLE, NULL);
    (void)expect("module: demo_dep\nrequires_modules:\n  - ghost_core\n",
                 LV_MANIFEST_MODULE, g_ctx_empty, TRI_UNDECIDABLE, NULL);
    /* NULL 语境等价于空语境 */
    (void)expect(PLUGIN_HEAD "implements:\n  - id: demo.ghost@1.0\n    content: " HASH_STORAGE "\n",
                 LV_MANIFEST_PLUGIN, NULL, TRI_UNDECIDABLE, NULL);
    /* 非引用类检查不受语境影响：最小清单仍 LEGAL */
    (void)expect(PLUGIN_HEAD, LV_MANIFEST_PLUGIN, g_ctx_empty, TRI_LEGAL, NULL);
    (void)expect("module: m\n", LV_MANIFEST_MODULE, g_ctx_empty, TRI_LEGAL, NULL);
    /* 明确形态违反 + 未知同时存在：投影按失败吸收未知 -> PROBLEM（§13.0 纪律 1） */
    r = expect("module: m\nrequires_modules:\n  - ghost_core\nupgrade: nightly\n",
               LV_MANIFEST_MODULE, g_ctx, TRI_PROBLEM, "dep_unknown");
    CHECK_TRUE(r.report.unknowns != 0u);   /* 明细保留：未知不因失败被丢弃 */
    CHECK_TRUE(r.report.failures != 0u);
}

/* ------------------------------------------------------------------ 负例反向自检（抗体） */

static void test_negative_expectations_are_false(void)
{
    g_case = "antibody";
    /* neg_schema_module_rules.c：缺 module / 大写 module / 大写 namespace 被判 LEGAL */
    CHECK_TRUE(sv("namespace: demo\n", LV_MANIFEST_MODULE, g_ctx).verdict != TRI_LEGAL);
    CHECK_TRUE(sv("module: Demo\n", LV_MANIFEST_MODULE, g_ctx).verdict != TRI_LEGAL);
    CHECK_TRUE(sv("module: m\nnamespace: Demo\n", LV_MANIFEST_MODULE, g_ctx).verdict != TRI_LEGAL);

    /* neg_schema_protocol_rules.c：重复协议 / 65 条 / 四段版本 / 短哈希被判 LEGAL */
    CHECK_TRUE(sv("module: m\nprotocols:\n"
                  "  - id: a.b\n    version: 1.0\n    interface_hash: " H64 "\n"
                  "  - id: a.b\n    version: 1.0\n    interface_hash: " H64 "\n",
                  LV_MANIFEST_MODULE, g_ctx).verdict != TRI_LEGAL);
    CHECK_TRUE(sv("module: m\nprotocols:\n  - id: a.b\n    version: 1.2.3.4\n"
                  "    interface_hash: " H64 "\n",
                  LV_MANIFEST_MODULE, g_ctx).verdict != TRI_LEGAL);

    /* neg_schema_plugin_rules.c：未知 handover / 非整数 capabilities / 出界 priority 被判 LEGAL */
    CHECK_TRUE(sv(PLUGIN_HEAD "handover_class: hybrid\n", LV_MANIFEST_PLUGIN,
                  g_ctx).verdict != TRI_LEGAL);
    CHECK_TRUE(sv(PLUGIN_HEAD "capabilities: high\n", LV_MANIFEST_PLUGIN,
                  g_ctx).verdict != TRI_LEGAL);
    CHECK_TRUE(sv(PLUGIN_HEAD "priority: 1001\n", LV_MANIFEST_PLUGIN,
                  g_ctx).verdict != TRI_LEGAL);

    /* neg_schema_ref_rules.c：语境已知时未知协议 / 主版本不符 / 自依赖 被判 LEGAL */
    CHECK_TRUE(sv(PLUGIN_HEAD "implements:\n  - id: demo.ghost@1.0\n    content: " HASH_STORAGE "\n",
                  LV_MANIFEST_PLUGIN, g_ctx).verdict != TRI_LEGAL);
    CHECK_TRUE(sv(PLUGIN_HEAD "implements:\n  - id: demo.storage@2.0\n    content: " HASH_STORAGE "\n",
                  LV_MANIFEST_PLUGIN, g_ctx).verdict != TRI_LEGAL);

    /* neg_schema_context_regression.c：空语境下未知协议被判 PROBLEM（降格） */
    CHECK_TRUE(sv(PLUGIN_HEAD "implements:\n  - id: demo.ghost@1.0\n    content: " HASH_STORAGE "\n",
                  LV_MANIFEST_PLUGIN, g_ctx_empty).verdict != TRI_PROBLEM);

    /* neg_schema_unlisted_and_gaps.c：未列字段被判 PROBLEM；scope 未知值被判 PROBLEM */
    CHECK_TRUE(sv(PLUGIN_HEAD "frobnicator: 7\n", LV_MANIFEST_PLUGIN,
                  g_ctx).verdict != TRI_PROBLEM);
    CHECK_TRUE(sv(PLUGIN_HEAD "scope: galaxy\n", LV_MANIFEST_PLUGIN,
                  g_ctx).verdict != TRI_PROBLEM);

    /* neg_schema_files_entry.c：../ 路径 / files 非空缺 entry 被判 LEGAL */
    CHECK_TRUE(sv(PLUGIN_HEAD "files:\n  - ../x\nentry: e\n", LV_MANIFEST_PLUGIN,
                  g_ctx).verdict != TRI_LEGAL);
    CHECK_TRUE(sv(PLUGIN_HEAD "files:\n  - a.c\n", LV_MANIFEST_PLUGIN,
                  g_ctx).verdict != TRI_LEGAL);

    /* neg_schema_three_state.c：未知不降格、失败不静默、空报告不当通过 */
    {
        lv_schema_result r = sv("module: m\nupgrade: nightly\n", LV_MANIFEST_MODULE, g_ctx);
        CHECK_TRUE(r.verdict != TRI_PROBLEM);           /* 不得降格 */
        CHECK_TRUE(r.verdict != TRI_LEGAL);             /* 不得放行 */
        CHECK_TRUE(r.verdict == TRI_UNDECIDABLE);
    }

    /* neg_schema_parse_passthrough.c：非 UTF-8 被判 LEGAL，或语法错误被判 LEGAL/UNDECIDABLE */
    {
        static const char k_bad[] = { (char)0xFF, '\n' };
        lv_schema_result r = sv(k_bad, LV_MANIFEST_PLUGIN, g_ctx);
        CHECK_TRUE(r.verdict != TRI_LEGAL);
    }
}

/* ------------------------------------------------------------------ main */

int main(void)
{
    build_contexts();
    if (g_ctx == NULL || g_ctx_empty == NULL || g_ctx_arena == NULL) {
        (void)fprintf(stderr, "FATAL: context setup failed\n");
        return 1;
    }

    test_result_init_and_kind_names();
    test_context_api();
    test_entry_points_and_parse_passthrough();
    test_module_legal_smoke();
    test_module_module_and_namespace_rules();
    test_module_text_and_key_rules();
    test_module_protocols_rules();
    test_module_upgrade_and_requires_rules();
    test_plugin_legal_smoke();
    test_plugin_required_keys();
    test_plugin_ref_rules();
    test_plugin_conflicts_params_slots();
    test_plugin_files_and_entry();
    test_plugin_realm_priority_capabilities();
    test_plugin_enum_gaps_and_text();
    test_context_empty_regression();
    test_negative_expectations_are_false();

    lv_arena_destroy(g_ctx_arena);

    (void)printf("unit test_schema: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}
