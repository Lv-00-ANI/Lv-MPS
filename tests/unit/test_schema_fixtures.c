/* tests/unit/test_schema_fixtures.c -- B2-b 校验器验收驱动
 *
 * 判据：tests/fixtures/README.md 的期望结论表（49 份样例，7 LEGAL / 37 PROBLEM / 5 UNDECIDABLE）
 * 语境：tests/fixtures/context.md 的 CTX-1（硬编码进本测试，与语料同版本）
 *
 * 逐份：读文件 -> lv_schema_validate_text -> 与期望结论/违反码比对。
 * 49/49 必须对上；任何一条不符即失败，输出「文件 / 期望 / 实际」。
 *
 * 另含两项 README §6 要求的回归：
 *   1) 语境为空回归：bad_implements_unknown_protocol / bad_requires_unknown /
 *      bad_implements_major_mismatch 必须变 UNDECIDABLE（不得仍判 PROBLEM）；
 *   2) plugin/full.yaml 与 plugin/json-equivalent.json 必须解析成同一棵文档树
 *      （D-004「JSON ⊂ YAML」的可执行证据）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "manifest/schema.h"

static unsigned g_failures = 0u;

#define HASH_STORAGE "content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a"
#define HASH_AUDIT   "content:e49a8f55bebaa92613ed202697d1743f431863e2b606abd1f85b4f0222597dac"
#define HASH_RUNTIME "content:2a1e7ef9f5525386626a6e14348ce67a1c35f64807d200d16fd44678cf4a5b2c"

typedef struct {
    const char    *path;    /* 仓库根相对路径 */
    lv_manifest_kind kind;
    lv_tri         expect;
    const char    *code;    /* NULL = 该行「违反码」为「—」，不断言码 */
} fixture;

/* 期望结论表：逐行对应 tests/fixtures/README.md §2。 */
static const fixture k_fixtures[] = {
    /* ---- module：LEGAL 3 ---- */
    { "tests/fixtures/manifests/module/minimal.yaml", LV_MANIFEST_MODULE, TRI_LEGAL, NULL },
    { "tests/fixtures/manifests/module/full.yaml", LV_MANIFEST_MODULE, TRI_LEGAL, NULL },
    { "tests/fixtures/manifests/module/boundary-64-protocols.yaml", LV_MANIFEST_MODULE, TRI_LEGAL, NULL },
    /* ---- module：PROBLEM 10 ---- */
    { "tests/fixtures/manifests/module/bad_missing_module.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, "mod_name" },
    { "tests/fixtures/manifests/module/bad_module_empty.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, "mod_name" },
    { "tests/fixtures/manifests/module/bad_module_uppercase.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, "mod_name" },
    { "tests/fixtures/manifests/module/bad_namespace_uppercase.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, "ns_form" },
    { "tests/fixtures/manifests/module/bad_protocol_id_form.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, "proto_id" },
    { "tests/fixtures/manifests/module/bad_protocol_dup.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, "proto_dup" },
    { "tests/fixtures/manifests/module/bad_protocol_version_four_segments.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, NULL },
    { "tests/fixtures/manifests/module/bad_requires_cycle.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, "dep_cycle" },
    { "tests/fixtures/manifests/module/bad_requires_unknown.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, "dep_unknown" },
    { "tests/fixtures/manifests/module/bad_protocols_65.yaml", LV_MANIFEST_MODULE, TRI_PROBLEM, NULL },
    /* ---- module：UNDECIDABLE 1 ---- */
    { "tests/fixtures/manifests/module/undecidable_upgrade_value.yaml", LV_MANIFEST_MODULE, TRI_UNDECIDABLE, NULL },
    /* ---- plugin：LEGAL 4 ---- */
    { "tests/fixtures/manifests/plugin/minimal.yaml", LV_MANIFEST_PLUGIN, TRI_LEGAL, NULL },
    { "tests/fixtures/manifests/plugin/full.yaml", LV_MANIFEST_PLUGIN, TRI_LEGAL, NULL },
    { "tests/fixtures/manifests/plugin/standalone-with-note.yaml", LV_MANIFEST_PLUGIN, TRI_LEGAL, NULL },
    { "tests/fixtures/manifests/plugin/json-equivalent.json", LV_MANIFEST_PLUGIN, TRI_LEGAL, NULL },
    /* ---- plugin：PROBLEM 27 ---- */
    { "tests/fixtures/manifests/plugin/bad_id_uppercase.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "req_id" },
    { "tests/fixtures/manifests/plugin/bad_id_too_long.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "req_id" },
    { "tests/fixtures/manifests/plugin/bad_id_empty.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "req_id" },
    { "tests/fixtures/manifests/plugin/bad_id_missing.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "req_id" },
    { "tests/fixtures/manifests/plugin/bad_version_four_segments.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "req_version" },
    { "tests/fixtures/manifests/plugin/bad_version_non_numeric.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "req_version" },
    { "tests/fixtures/manifests/plugin/bad_version_empty.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "req_version" },
    { "tests/fixtures/manifests/plugin/bad_version_missing.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "req_version" },
    { "tests/fixtures/manifests/plugin/bad_interface_hash_short.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "iface_hash" },
    { "tests/fixtures/manifests/plugin/bad_interface_hash_non_hex.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "iface_hash" },
    { "tests/fixtures/manifests/plugin/bad_interface_hash_missing.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "iface_hash" },
    { "tests/fixtures/manifests/plugin/bad_handover_class_enum.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "handover_class" },
    { "tests/fixtures/manifests/plugin/bad_handover_class_missing.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "handover_class" },
    { "tests/fixtures/manifests/plugin/bad_realm_form.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "realm_form" },
    { "tests/fixtures/manifests/plugin/bad_realm_too_long.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "realm_form" },
    { "tests/fixtures/manifests/plugin/bad_priority_range.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "priority_range" },
    { "tests/fixtures/manifests/plugin/bad_capability_bits.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "capability_bits" },
    { "tests/fixtures/manifests/plugin/bad_params_not_mapping.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "param_spec" },
    { "tests/fixtures/manifests/plugin/bad_files_parent_dir.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "files_path" },
    { "tests/fixtures/manifests/plugin/bad_entry_missing.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "entry_missing" },
    { "tests/fixtures/manifests/plugin/bad_integration_standalone_note_missing.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "integration_note_missing" },
    { "tests/fixtures/manifests/plugin/bad_implements_unknown_protocol.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "bad_ref" },
    { "tests/fixtures/manifests/plugin/bad_implements_duplicate.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "dup_impl" },
    { "tests/fixtures/manifests/plugin/bad_implements_alias_only.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "bad_ref" },
    { "tests/fixtures/manifests/plugin/bad_implements_major_mismatch.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "bad_ref" },
    { "tests/fixtures/manifests/plugin/bad_requires_self_req.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "self_req" },
    { "tests/fixtures/manifests/plugin/bad_dup_provides.yaml", LV_MANIFEST_PLUGIN, TRI_PROBLEM, "dup_provides" },
    /* ---- plugin：UNDECIDABLE 4 ---- */
    { "tests/fixtures/manifests/plugin/undecidable_scope_value.yaml", LV_MANIFEST_PLUGIN, TRI_UNDECIDABLE, NULL },
    { "tests/fixtures/manifests/plugin/undecidable_integration_value.yaml", LV_MANIFEST_PLUGIN, TRI_UNDECIDABLE, NULL },
    { "tests/fixtures/manifests/plugin/undecidable_unlisted_key.yaml", LV_MANIFEST_PLUGIN, TRI_UNDECIDABLE, "plugin_unlisted" },
    { "tests/fixtures/manifests/plugin/undecidable_non_utf8.yaml", LV_MANIFEST_PLUGIN, TRI_UNDECIDABLE, NULL }
};

#define FIXTURE_TOTAL (sizeof k_fixtures / sizeof k_fixtures[0])

/* 读文件（二进制，保留非法 UTF-8 字节）。找不到时尝试从仓库根的上级目录解析
 * （允许从 build/ 或其它工作目录运行）。返回 NULL 表示读不到。 */
static char *read_file(const char *path, size_t *out_len)
{
    static const char *const k_prefix[] = { "", "../", "../../" };
    size_t p;
    char joined[512];
    FILE *fp = NULL;

    for (p = 0u; p < sizeof k_prefix / sizeof k_prefix[0]; ++p) {
        if (strlen(k_prefix[p]) + strlen(path) + 1u > sizeof joined) {
            continue;
        }
        (void)snprintf(joined, sizeof joined, "%s%s", k_prefix[p], path);
        fp = fopen(joined, "rb");
        if (fp != NULL) {
            break;
        }
    }
    if (fp == NULL) {
        return NULL;
    }
    {
        long sz;
        char *buf;
        size_t n;

        if (fseek(fp, 0, SEEK_END) != 0) {
            (void)fclose(fp);
            return NULL;
        }
        sz = ftell(fp);
        if (sz < 0) {
            (void)fclose(fp);
            return NULL;
        }
        if (fseek(fp, 0, SEEK_SET) != 0) {
            (void)fclose(fp);
            return NULL;
        }
        buf = (char *)malloc((size_t)sz + 1u);
        if (buf == NULL) {
            (void)fclose(fp);
            return NULL;
        }
        n = fread(buf, 1u, (size_t)sz, fp);
        (void)fclose(fp);
        buf[n] = '\0';
        *out_len = n;
        return buf;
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
    if (lv_ctx_add_protocol(c, "demo.storage@1.0", HASH_STORAGE) != LV_OK) {
        return NULL;
    }
    if (lv_ctx_add_protocol(c, "demo.audit@1.0", HASH_AUDIT) != LV_OK) {
        return NULL;
    }
    if (lv_ctx_add_protocol(c, "demo.runtime@1.0", HASH_RUNTIME) != LV_OK) {
        return NULL;
    }
    return c;
}

static int run_fixture(const fixture *f, unsigned index, const lv_ctx *ctx)
{
    size_t len = 0u;
    char *bytes = read_file(f->path, &len);
    lv_arena *a;
    lv_schema_result r;
    lv_tri got;
    int bad = 0;

    if (bytes == NULL) {
        ++g_failures;
        (void)printf("[%2u/%u] MISMATCH %s\n        期望=%s  实际=无法读取文件\n",
                     index, (unsigned)FIXTURE_TOTAL, f->path, lv_tri_name(f->expect));
        return 1;
    }
    a = lv_arena_create(1u << 21);
    if (a == NULL) {
        free(bytes);
        ++g_failures;
        return 1;
    }
    got = lv_schema_validate_text(a, bytes, len, f->kind, ctx, &r);

    if (got != f->expect) {
        bad = 1;
    }
    if (f->code != NULL && (r.code == NULL || strcmp(r.code, f->code) != 0)) {
        bad = 1;
    }
    /* 记账不变量：规则级计数必须自洽；解析直通（非 UTF-8）不进入规则检查。 */
    if (r.report.expected != 0u) {
        if (r.report.checked != r.report.expected) {
            bad = 1;
        }
        if (r.report.checked
            != (uint32_t)(r.report.passes + r.report.failures + r.report.unknowns)) {
            bad = 1;
        }
        if (got == TRI_PROBLEM && r.report.failures == 0u) {
            bad = 1;
        }
        if (got == TRI_UNDECIDABLE
            && (r.report.failures != 0u || r.report.unknowns == 0u)) {
            bad = 1;
        }
        if (got == TRI_LEGAL
            && (r.report.failures != 0u || r.report.unknowns != 0u)) {
            bad = 1;
        }
    } else if (got == TRI_LEGAL) {
        bad = 1;
    }

    if (bad) {
        ++g_failures;
        (void)printf("[%2u/%u] MISMATCH %s\n"
                     "        期望=%s code=%s  实际=%s code=%s rule=%s pos=%u:%u"
                     " report(checked=%u expected=%u pass=%u fail=%u unknown=%u)\n",
                     index, (unsigned)FIXTURE_TOTAL, f->path,
                     lv_tri_name(f->expect), f->code != NULL ? f->code : "-",
                     lv_tri_name(got), r.code != NULL ? r.code : "-",
                     r.rule != NULL ? r.rule : "-", r.pos.line, r.pos.col,
                     r.report.checked, r.report.expected, r.report.passes,
                     r.report.failures, r.report.unknowns);
    } else {
        (void)printf("[%2u/%u] OK %-62s %-11s code=%-22s checked=%u (p=%u f=%u u=%u)\n",
                     index, (unsigned)FIXTURE_TOTAL, f->path, lv_tri_name(got),
                     r.code != NULL ? r.code : "-", r.report.checked,
                     r.report.passes, r.report.failures, r.report.unknowns);
    }
    lv_arena_destroy(a);
    free(bytes);
    return bad;
}

/* ------------------------------------------------------------------ 语境为空回归 */

static void check_empty_context_regression(const lv_ctx *empty)
{
    static const struct {
        const char *path;
        lv_manifest_kind kind;
        const char *code_with_ctx;
    } k_cases[] = {
        { "tests/fixtures/manifests/plugin/bad_implements_unknown_protocol.yaml",
          LV_MANIFEST_PLUGIN, "bad_ref" },
        { "tests/fixtures/manifests/module/bad_requires_unknown.yaml",
          LV_MANIFEST_MODULE, "dep_unknown" },
        { "tests/fixtures/manifests/plugin/bad_implements_major_mismatch.yaml",
          LV_MANIFEST_PLUGIN, "bad_ref" }
    };
    size_t i;

    for (i = 0u; i < sizeof k_cases / sizeof k_cases[0]; ++i) {
        size_t len = 0u;
        char *bytes = read_file(k_cases[i].path, &len);
        lv_arena *a;
        lv_schema_result r;
        lv_tri got;

        if (bytes == NULL) {
            ++g_failures;
            (void)printf("[ctx-empty] MISMATCH %s 无法读取\n", k_cases[i].path);
            continue;
        }
        a = lv_arena_create(1u << 21);
        if (a == NULL) {
            free(bytes);
            ++g_failures;
            continue;
        }
        got = lv_schema_validate_text(a, bytes, len, k_cases[i].kind, empty, &r);
        if (got != TRI_UNDECIDABLE) {
            ++g_failures;
            (void)printf("[ctx-empty] MISMATCH %s 期望=UNDECIDABLE 实际=%s code=%s\n",
                         k_cases[i].path, lv_tri_name(got),
                         r.code != NULL ? r.code : "-");
        } else {
            (void)printf("[ctx-empty] OK %-62s UNDECIDABLE（语境为空不降格）\n",
                         k_cases[i].path);
        }
        lv_arena_destroy(a);
        free(bytes);
    }
}

/* ------------------------------------------------------------------ JSON 等价性 */

static bool scalar_equal(const lv_doc *a, const lv_doc *b)
{
    const char *sa = NULL;
    const char *sb = NULL;
    size_t la = 0u;
    size_t lb = 0u;
    uint64_t ua = 0u;
    uint64_t ub = 0u;
    bool ba = false;
    bool bb = false;

    if (lv_doc_as_str(a, &sa, &la) && lv_doc_as_str(b, &sb, &lb)) {
        return la == lb && memcmp(sa, sb, la) == 0;
    }
    if (lv_doc_as_u64(a, &ua) && lv_doc_as_u64(b, &ub)) {
        return ua == ub;
    }
    if (lv_doc_as_bool(a, &ba) && lv_doc_as_bool(b, &bb)) {
        return ba == bb;
    }
    return false;
}

static bool tree_equal(const lv_doc *a, const lv_doc *b)
{
    if (lv_doc_kind(a) != lv_doc_kind(b)) {
        return false;
    }
    if (lv_doc_kind(a) == NODE_NULL) {
        return true;
    }
    if (lv_doc_kind(a) == NODE_SCALAR) {
        return scalar_equal(a, b);
    }
    if (lv_doc_kind(a) == NODE_SEQ) {
        uint32_t i;
        uint32_t n = lv_doc_count(a);
        if (n != lv_doc_count(b)) {
            return false;
        }
        for (i = 0u; i < n; ++i) {
            if (!tree_equal(lv_doc_at(a, i), lv_doc_at(b, i))) {
                return false;
            }
        }
        return true;
    }
    {
        uint32_t i;
        uint32_t n = lv_doc_count(a);
        if (n != lv_doc_count(b)) {
            return false;
        }
        for (i = 0u; i < n; ++i) {
            const char *key = lv_doc_key_at(a, i);
            if (key == NULL || !tree_equal(lv_doc_get(a, key), lv_doc_get(b, key))) {
                return false;
            }
        }
        return true;
    }
}

static void check_json_equivalence(void)
{
    static const char *const k_a = "tests/fixtures/manifests/plugin/full.yaml";
    static const char *const k_b = "tests/fixtures/manifests/plugin/json-equivalent.json";
    size_t la = 0u;
    size_t lb = 0u;
    char *ba = read_file(k_a, &la);
    char *bb = read_file(k_b, &lb);
    lv_arena *arena = lv_arena_create(1u << 21);
    lv_doc *da = NULL;
    lv_doc *db = NULL;
    lv_pos pa;
    lv_pos pb;
    const char *ma = NULL;
    const char *mb = NULL;
    lv_tri ta;
    lv_tri tb;

    pa.line = 0u; pa.col = 0u;
    pb.line = 0u; pb.col = 0u;
    if (ba == NULL || bb == NULL || arena == NULL) {
        ++g_failures;
        (void)printf("[json-eq] MISMATCH 无法读取文件或分配 arena\n");
        free(ba);
        free(bb);
        if (arena != NULL) {
            lv_arena_destroy(arena);
        }
        return;
    }
    ta = lv_doc_parse(arena, ba, la, &da, &pa, &ma);
    tb = lv_doc_parse(arena, bb, lb, &db, &pb, &mb);
    if (ta != TRI_LEGAL || tb != TRI_LEGAL) {
        ++g_failures;
        (void)printf("[json-eq] MISMATCH yaml=%s json=%s\n",
                     lv_tri_name(ta), lv_tri_name(tb));
    } else if (tree_equal(da, db)) {
        (void)printf("[json-eq] OK full.yaml 与 json-equivalent.json 同树（SAME_TREE）\n");
    } else {
        ++g_failures;
        (void)printf("[json-eq] MISMATCH full.yaml 与 json-equivalent.json 不同树\n");
    }
    lv_arena_destroy(arena);
    free(ba);
    free(bb);
}

/* ------------------------------------------------------------------ main */

int main(void)
{
    lv_arena *ctx_arena = lv_arena_create(1u << 18);
    lv_ctx *ctx;
    lv_ctx *empty;
    size_t i;

    if (ctx_arena == NULL) {
        (void)fprintf(stderr, "FATAL: arena create failed\n");
        return 1;
    }
    ctx = build_ctx(ctx_arena);
    empty = lv_ctx_create(ctx_arena);
    if (ctx == NULL || empty == NULL) {
        (void)fprintf(stderr, "FATAL: context setup failed\n");
        lv_arena_destroy(ctx_arena);
        return 1;
    }
    (void)printf("schema fixtures: %u 份，语境 CTX-1（modules=2, protocols=3）\n",
                 (unsigned)FIXTURE_TOTAL);
    for (i = 0u; i < FIXTURE_TOTAL; ++i) {
        (void)run_fixture(&k_fixtures[i], (unsigned)(i + 1u), ctx);
    }

    check_empty_context_regression(empty);
    check_json_equivalence();

    if (g_failures == 0u) {
        (void)printf("schema fixtures: %u/%u 对齐（期望表逐行一致）\n",
                     (unsigned)FIXTURE_TOTAL, (unsigned)FIXTURE_TOTAL);
        (void)printf("RESULT: PASS\n");
    } else {
        (void)printf("schema fixtures: %u 条不符（共 %u 份）\n", g_failures,
                     (unsigned)FIXTURE_TOTAL);
        (void)fprintf(stderr, "RESULT: FAIL\n");
    }
    lv_arena_destroy(ctx_arena);
    return g_failures == 0u ? 0 : 1;
}
