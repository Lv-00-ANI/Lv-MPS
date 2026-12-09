/* tests/unit/test_parse.c -- B2-a 受限 YAML/JSON 解析器单测
 *
 * 覆盖：lv_doc_parse（空文档/CRLF/块 map/块 seq/flow JSON/reject/深度/arena 耗尽）
 *       lv_doc_root / lv_doc_get / lv_doc_at / lv_doc_count / lv_doc_key_at /
 *       lv_doc_kind / lv_doc_pos / lv_doc_as_str / lv_doc_as_u64 / lv_doc_as_bool
 * 每条检查配 negative 样例（tests/negative/neg_parse_*.c）。
 * 纪律：负例不用 assert（NDEBUG 下会消失）；这里用显式 CHECK 宏累计失败数。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "manifest.h"

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;
static const char *g_case = "?";

#define CHECK_TRUE(cond)                                                        \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_failures;                                                       \
            (void)fprintf(stderr, "FAIL [%s] %s:%d  %s\n", g_case, __FILE__,   \
                          __LINE__, #cond);                                     \
        }                                                                       \
    } while (0)

typedef struct {
    lv_arena *arena;
    lv_doc *doc;
    lv_tri tri;
    lv_pos pos;
    const char *msg;
} parsed;

static parsed parse_n(const char *bytes, size_t len)
{
    parsed r;
    r.arena = lv_arena_create(1u << 20);
    r.doc = NULL;
    r.tri = TRI_UNDECIDABLE;
    r.pos.line = 0u;
    r.pos.col = 0u;
    r.msg = NULL;
    if (r.arena == NULL) {
        return r;
    }
    r.tri = lv_doc_parse(r.arena, bytes, len, &r.doc, &r.pos, &r.msg);
    return r;
}

static parsed parse(const char *text)
{
    return parse_n(text, strlen(text));
}

static void parsed_drop(parsed *r)
{
    if (r->arena != NULL) {
        lv_arena_destroy(r->arena);
    }
    r->arena = NULL;
    r->doc = NULL;
}

static void expect_legal(const parsed *r)
{
    CHECK_TRUE(r->tri == TRI_LEGAL);
    CHECK_TRUE(r->doc != NULL);
}

static void expect_problem(const parsed *r)
{
    CHECK_TRUE(r->tri == TRI_PROBLEM);
    CHECK_TRUE(r->doc == NULL);
    CHECK_TRUE(r->msg != NULL);
}

static void expect_undecidable(const parsed *r)
{
    CHECK_TRUE(r->tri == TRI_UNDECIDABLE);
    CHECK_TRUE(r->doc == NULL);
    CHECK_TRUE(r->msg != NULL);
}

static void check_pos(const lv_doc *node, uint32_t line, uint32_t col)
{
    lv_pos p = lv_doc_pos(node);
    CHECK_TRUE(p.line == line && p.col == col);
}

static bool node_is_str(const lv_doc *node, const char *expect)
{
    const char *s = NULL;
    size_t len = 0u;
    size_t want;
    if (!lv_doc_as_str(node, &s, &len)) {
        return false;
    }
    want = strlen(expect);
    return len == want && memcmp(s, expect, len) == 0;
}

static bool node_is_str_len(const lv_doc *node, const char *expect, size_t want)
{
    const char *s = NULL;
    size_t len = 0u;
    if (!lv_doc_as_str(node, &s, &len)) {
        return false;
    }
    return len == want && memcmp(s, expect, len) == 0;
}

static bool node_is_u64(const lv_doc *node, uint64_t expect)
{
    uint64_t v = 0u;
    return lv_doc_as_u64(node, &v) && v == expect;
}

static bool node_is_bool(const lv_doc *node, bool expect)
{
    bool v = false;
    return lv_doc_as_bool(node, &v) && v == expect;
}

static void check_msg_contains(const parsed *r, const char *needle)
{
    CHECK_TRUE(r->msg != NULL);
    if (r->msg != NULL) {
        CHECK_TRUE(strstr(r->msg, needle) != NULL);
    }
}

/* ---------- 空文档 / 只有注释 ---------- */

static void test_empty_and_comment_only_documents(void)
{
    parsed r = parse("");

    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_NULL);
    CHECK_TRUE(lv_doc_count(r.doc) == 0u);
    CHECK_TRUE(lv_doc_root(r.doc) == r.doc);
    lv_pos p = lv_doc_pos(r.doc);
    CHECK_TRUE(p.line == 1u && p.col == 1u);
    parsed_drop(&r);

    r = parse("\n\n  \n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_NULL);
    parsed_drop(&r);

    r = parse("# only a comment\n# another: one\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_NULL);
    parsed_drop(&r);

    r = parse("   # indented comment");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_NULL);
    parsed_drop(&r);

    r = parse("#\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_NULL);
    parsed_drop(&r);
}

/* ---------- CRLF / CR 换行 ---------- */

static void test_crlf_and_cr_line_endings(void)
{
    parsed r = parse("a: 1\r\nb: 2\r\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_MAP);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "b"), 2u));
    check_pos(lv_doc_get(r.doc, "b"), 2u, 4u);
    parsed_drop(&r);

    r = parse("a: 1\rb: 2");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "b"), 2u));
    parsed_drop(&r);

    r = parse("# c\r\n\r\nx: 1\r\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 1u);
    check_pos(lv_doc_get(r.doc, "x"), 3u, 4u);
    parsed_drop(&r);
}

/* ---------- 根标量 ---------- */

static void test_root_scalars(void)
{
    parsed r = parse("hello");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SCALAR);
    CHECK_TRUE(node_is_str(r.doc, "hello"));
    parsed_drop(&r);

    r = parse("hello world");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "hello world"));
    parsed_drop(&r);

    r = parse("hello # comment");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "hello"));
    parsed_drop(&r);

    r = parse("a#b");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "a#b"));
    parsed_drop(&r);

    r = parse("true");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SCALAR);
    CHECK_TRUE(node_is_bool(r.doc, true));
    CHECK_TRUE(!lv_doc_as_u64(r.doc, &(uint64_t){0u}));
    parsed_drop(&r);

    r = parse("false");
    expect_legal(&r);
    CHECK_TRUE(node_is_bool(r.doc, false));
    parsed_drop(&r);

    r = parse("null");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_NULL);
    parsed_drop(&r);

    r = parse("\"null\"");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SCALAR);
    CHECK_TRUE(node_is_str(r.doc, "null"));
    parsed_drop(&r);

    r = parse("42");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(r.doc, 42u));
    parsed_drop(&r);

    r = parse("0");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(r.doc, 0u));
    parsed_drop(&r);

    r = parse("007");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(r.doc, 7u));
    parsed_drop(&r);

    r = parse("18446744073709551615");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(r.doc, UINT64_MAX));
    parsed_drop(&r);

    r = parse("18446744073709551616");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SCALAR);
    CHECK_TRUE(node_is_str(r.doc, "18446744073709551616"));
    CHECK_TRUE(!lv_doc_as_u64(r.doc, &(uint64_t){0u}));
    parsed_drop(&r);

    r = parse("-5");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "-5"));
    parsed_drop(&r);

    r = parse("+5");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "+5"));
    parsed_drop(&r);

    r = parse("1.5");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "1.5"));
    parsed_drop(&r);

    r = parse("True");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "True"));
    parsed_drop(&r);

    r = parse("~");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "~"));
    parsed_drop(&r);

    r = parse("\"42\"");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "42"));
    CHECK_TRUE(!lv_doc_as_u64(r.doc, &(uint64_t){0u}));
    parsed_drop(&r);

    r = parse("''");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SCALAR);
    CHECK_TRUE(node_is_str_len(r.doc, "", 0u));
    parsed_drop(&r);

    r = parse("\"\"");
    expect_legal(&r);
    CHECK_TRUE(node_is_str_len(r.doc, "", 0u));
    parsed_drop(&r);

    r = parse("http://example.com/x");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "http://example.com/x"));
    parsed_drop(&r);

    r = parse("a:b");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "a:b"));
    parsed_drop(&r);
}
/* ---------- 块状映射 ---------- */

static void test_block_map_basic(void)
{
    parsed r = parse("name: demo\ncount: 3\nflag: true\nempty: null\nratio: 1.5\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_MAP);
    CHECK_TRUE(lv_doc_count(r.doc) == 5u);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "name"), "demo"));
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "count"), 3u));
    CHECK_TRUE(node_is_bool(lv_doc_get(r.doc, "flag"), true));
    CHECK_TRUE(lv_doc_kind(lv_doc_get(r.doc, "empty")) == NODE_NULL);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "ratio"), "1.5"));
    CHECK_TRUE(lv_doc_get(r.doc, "missing") == NULL);
    parsed_drop(&r);
}

static void test_block_map_preserves_key_order(void)
{
    parsed r = parse("c: 3\na: 1\nb: 2\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 3u);
    CHECK_TRUE(strcmp(lv_doc_key_at(r.doc, 0u), "c") == 0);
    CHECK_TRUE(strcmp(lv_doc_key_at(r.doc, 1u), "a") == 0);
    CHECK_TRUE(strcmp(lv_doc_key_at(r.doc, 2u), "b") == 0);
    CHECK_TRUE(lv_doc_key_at(r.doc, 3u) == NULL);
    parsed_drop(&r);
}

static void test_block_map_implicit_null_and_nested(void)
{
    parsed r = parse("a:\nb: 2\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(lv_doc_kind(lv_doc_get(r.doc, "a")) == NODE_NULL);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "b"), 2u));
    parsed_drop(&r);

    r = parse("a:   # comment as empty value\nb: 2\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(lv_doc_get(r.doc, "a")) == NODE_NULL);
    parsed_drop(&r);

    r = parse("nested:\n  a: 1\n  b: 2\n");
    expect_legal(&r);
    const lv_doc *nested = lv_doc_get(r.doc, "nested");
    CHECK_TRUE(lv_doc_kind(nested) == NODE_MAP);
    CHECK_TRUE(lv_doc_count(nested) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(nested, "a"), 1u));
    CHECK_TRUE(node_is_u64(lv_doc_get(nested, "b"), 2u));
    parsed_drop(&r);

    r = parse("a:\n  b:\n    c:\n      d: 4\n");
    expect_legal(&r);
    const lv_doc *b = lv_doc_get(lv_doc_get(r.doc, "a"), "b");
    const lv_doc *c = lv_doc_get(b, "c");
    CHECK_TRUE(node_is_u64(lv_doc_get(c, "d"), 4u));
    parsed_drop(&r);

    /* 值在下一行的纯量（单行） */
    r = parse("a:\n  hello\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "a"), "hello"));
    parsed_drop(&r);

    /* 值在下一行的引号标量 */
    r = parse("a:\n  \"hello world\"\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "a"), "hello world"));
    parsed_drop(&r);
}

static void test_block_map_quoted_and_tricky_keys(void)
{
    parsed r = parse("\"a b\": 1\n'k': 2\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a b"), 1u));
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "k"), 2u));
    parsed_drop(&r);

    r = parse("\"a\\tb\": 1\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a\tb"), 1u));
    parsed_drop(&r);

    r = parse("key with spaces: 1\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "key with spaces"), 1u));
    parsed_drop(&r);

    r = parse("a:b: 1\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a:b"), 1u));
    parsed_drop(&r);

    r = parse("a : 1\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    parsed_drop(&r);
}

static void test_block_map_comments_and_values(void)
{
    parsed r = parse("# head\na: 1 # tail\n# middle\nb: x#y\nc: x #y\nd: b:c\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 4u);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "b"), "x#y"));
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "c"), "x"));
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "d"), "b:c"));
    parsed_drop(&r);

    r = parse("a:   1   \n");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    parsed_drop(&r);

    r = parse("a: \"\"\nb: ''\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "a"), "", 0u));
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "b"), "", 0u));
    parsed_drop(&r);

    r = parse("version: 1.0\nquoted: \"1.0\"\nbig: 18446744073709551615\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "version"), "1.0"));
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "quoted"), "1.0"));
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "big"), UINT64_MAX));
    parsed_drop(&r);
}

static void test_block_map_double_quoted_escapes(void)
{
    parsed r = parse("a: \"x\\ny\"\nb: \"tab\\there\"\nc: \"q\\\"q\"\nd: 'it''s'\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "a"), "x\ny", 3u));
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "b"), "tab\there", 8u));
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "c"), "q\"q", 3u));
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "d"), "it's"));
    parsed_drop(&r);

    r = parse("u: \"\\u0041\"\ns: \"\\uD83D\\uDE00\"\nU: \"\\U0001F600\"\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "u"), "A"));
    const char *s = NULL;
    size_t len = 0u;
    CHECK_TRUE(lv_doc_as_str(lv_doc_get(r.doc, "s"), &s, &len));
    CHECK_TRUE(len == 4u);
    CHECK_TRUE((unsigned char)s[0] == 0xF0u && (unsigned char)s[1] == 0x9Fu
               && (unsigned char)s[2] == 0x98u && (unsigned char)s[3] == 0x80u);
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "U"), s, 4u));
    parsed_drop(&r);

    /* 中文值（UTF-8）与中文键 */
    r = parse("键: 值\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "键"), "值"));
    parsed_drop(&r);
}
/* ---------- 块状序列 ---------- */

static void test_block_seq_basic(void)
{
    parsed r = parse("- one\n- two\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SEQ);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 0u), "one"));
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 1u), "two"));
    CHECK_TRUE(lv_doc_at(r.doc, 2u) == NULL);
    CHECK_TRUE(lv_doc_get(r.doc, "one") == NULL);
    parsed_drop(&r);

    r = parse("- 1\n- 2\n- 18446744073709551615\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_at(r.doc, 0u), 1u));
    CHECK_TRUE(node_is_u64(lv_doc_at(r.doc, 2u), UINT64_MAX));
    parsed_drop(&r);

    r = parse("list:\n  - one\n  - two\n");
    expect_legal(&r);
    const lv_doc *list = lv_doc_get(r.doc, "list");
    CHECK_TRUE(lv_doc_kind(list) == NODE_SEQ);
    CHECK_TRUE(lv_doc_count(list) == 2u);
    CHECK_TRUE(node_is_str(lv_doc_at(list, 1u), "two"));
    parsed_drop(&r);

    r = parse("-x\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "-x"));
    parsed_drop(&r);

    r = parse("-\n- x\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SEQ);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(lv_doc_kind(lv_doc_at(r.doc, 0u)) == NODE_NULL);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 1u), "x"));
    parsed_drop(&r);

    r = parse("- # comment\n- x\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(lv_doc_at(r.doc, 0u)) == NODE_NULL);
    parsed_drop(&r);
}

static void test_block_seq_of_maps(void)
{
    parsed r = parse("objects:\n"
                     "  - id: p1\n"
                     "    version: \"1.0\"\n"
                     "  - id: p2\n"
                     "    version: \"2.0\"\n");
    expect_legal(&r);
    const lv_doc *objects = lv_doc_get(r.doc, "objects");
    CHECK_TRUE(lv_doc_kind(objects) == NODE_SEQ);
    CHECK_TRUE(lv_doc_count(objects) == 2u);
    const lv_doc *first = lv_doc_at(objects, 0u);
    CHECK_TRUE(lv_doc_kind(first) == NODE_MAP);
    CHECK_TRUE(node_is_str(lv_doc_get(first, "id"), "p1"));
    CHECK_TRUE(node_is_str(lv_doc_get(first, "version"), "1.0"));
    CHECK_TRUE(lv_doc_count(first) == 2u);
    CHECK_TRUE(node_is_str(lv_doc_get(lv_doc_at(objects, 1u), "id"), "p2"));
    parsed_drop(&r);

    /* 顶层紧凑 map 序列 */
    r = parse("- a: 1\n  b: 2\n- a: 3\n  b: 4\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(lv_doc_at(r.doc, 0u), "b"), 2u));
    CHECK_TRUE(node_is_u64(lv_doc_get(lv_doc_at(r.doc, 1u), "a"), 3u));
    parsed_drop(&r);

    /* 序列条目的 map 内再嵌套 map */
    r = parse("- a:\n    b: 1\n  c: 2\n");
    expect_legal(&r);
    const lv_doc *item = lv_doc_at(r.doc, 0u);
    CHECK_TRUE(lv_doc_count(item) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(lv_doc_get(item, "a"), "b"), 1u));
    CHECK_TRUE(node_is_u64(lv_doc_get(item, "c"), 2u));
    parsed_drop(&r);

    /* 协议条目：与派单示例同形 */
    r = parse("protocols:\n"
              "  - id: demo.storage\n"
              "    version: 1.0\n"
              "    interface_hash: 0123456789abcdef\n");
    expect_legal(&r);
    const lv_doc *protocols = lv_doc_get(r.doc, "protocols");
    CHECK_TRUE(lv_doc_count(protocols) == 1u);
    const lv_doc *p0 = lv_doc_at(protocols, 0u);
    CHECK_TRUE(node_is_str(lv_doc_get(p0, "id"), "demo.storage"));
    CHECK_TRUE(node_is_str(lv_doc_get(p0, "version"), "1.0"));
    CHECK_TRUE(node_is_str(lv_doc_get(p0, "interface_hash"), "0123456789abcdef"));
    parsed_drop(&r);
}

static void test_block_seq_nested(void)
{
    parsed r = parse("- - 1\n  - 2\n- 3\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    const lv_doc *inner = lv_doc_at(r.doc, 0u);
    CHECK_TRUE(lv_doc_kind(inner) == NODE_SEQ);
    CHECK_TRUE(lv_doc_count(inner) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_at(inner, 0u), 1u));
    CHECK_TRUE(node_is_u64(lv_doc_at(inner, 1u), 2u));
    CHECK_TRUE(node_is_u64(lv_doc_at(r.doc, 1u), 3u));
    parsed_drop(&r);

    r = parse("a:\n  - - 1\n    - 2\n  - 3\n");
    expect_legal(&r);
    const lv_doc *a = lv_doc_get(r.doc, "a");
    CHECK_TRUE(lv_doc_count(a) == 2u);
    CHECK_TRUE(lv_doc_kind(lv_doc_at(a, 0u)) == NODE_SEQ);
    parsed_drop(&r);
}

static void test_block_seq_quoted_and_flow_items(void)
{
    parsed r = parse("- \"a b\"\n- 'c d'\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 0u), "a b"));
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 1u), "c d"));
    parsed_drop(&r);

    r = parse("- [1, 2]\n- {a: 1}\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(lv_doc_at(r.doc, 0u)) == NODE_SEQ);
    CHECK_TRUE(lv_doc_kind(lv_doc_at(r.doc, 1u)) == NODE_MAP);
    parsed_drop(&r);
}
/* ---------- JSON / flow ---------- */

static void test_json_document(void)
{
    parsed r = parse("{\"a\": 1, \"b\": [1,2]}");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_MAP);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    const lv_doc *b = lv_doc_get(r.doc, "b");
    CHECK_TRUE(lv_doc_kind(b) == NODE_SEQ);
    CHECK_TRUE(lv_doc_count(b) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_at(b, 0u), 1u));
    CHECK_TRUE(node_is_u64(lv_doc_at(b, 1u), 2u));
    parsed_drop(&r);

    r = parse("  {\"a\": 1}  ");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    parsed_drop(&r);

    r = parse("{\"a\": {\"b\": [true, false, null]}}");
    expect_legal(&r);
    const lv_doc *ab = lv_doc_get(lv_doc_get(r.doc, "a"), "b");
    CHECK_TRUE(node_is_bool(lv_doc_at(ab, 0u), true));
    CHECK_TRUE(node_is_bool(lv_doc_at(ab, 1u), false));
    CHECK_TRUE(lv_doc_kind(lv_doc_at(ab, 2u)) == NODE_NULL);
    parsed_drop(&r);

    r = parse("{}");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_MAP);
    CHECK_TRUE(lv_doc_count(r.doc) == 0u);
    parsed_drop(&r);

    r = parse("[]");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SEQ);
    CHECK_TRUE(lv_doc_count(r.doc) == 0u);
    parsed_drop(&r);

    /* JSON 跨行 + flow 内 tab 作为空白 */
    r = parse("{\n\t\"a\": 1,\n\t\"b\": [\n\t\t1,\n\t\t2\n\t]\n}\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    CHECK_TRUE(lv_doc_count(lv_doc_get(r.doc, "b")) == 2u);
    parsed_drop(&r);
}

static void test_json_strings(void)
{
    parsed r = parse("{\"s\": \"a\\\\b\", \"n\": \"x\\ny\", \"q\": \"\\\"q\\\"\"}");
    expect_legal(&r);
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "s"), "a\\b", 3u));
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "n"), "x\ny", 3u));
    CHECK_TRUE(node_is_str_len(lv_doc_get(r.doc, "q"), "\"q\"", 3u));
    parsed_drop(&r);

    r = parse("{\"u\": \"\\u0041\", \"sur\": \"\\uD83D\\uDE00\"}");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "u"), "A"));
    const char *s = NULL;
    size_t len = 0u;
    CHECK_TRUE(lv_doc_as_str(lv_doc_get(r.doc, "sur"), &s, &len));
    CHECK_TRUE(len == 4u);
    parsed_drop(&r);

    r = parse("{\"key with spaces\": 1}");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "key with spaces"), 1u));
    parsed_drop(&r);
}

static void test_flow_bare_scalars_and_unquoted_keys(void)
{
    parsed r = parse("[read, write]");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SEQ);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 0u), "read"));
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 1u), "write"));
    parsed_drop(&r);

    r = parse("{a: 1}");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_MAP);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    parsed_drop(&r);

    r = parse("[read, \"write\", 3, true, null, 1.5]");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 0u), "read"));
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 1u), "write"));
    CHECK_TRUE(node_is_u64(lv_doc_at(r.doc, 2u), 3u));
    CHECK_TRUE(node_is_bool(lv_doc_at(r.doc, 3u), true));
    CHECK_TRUE(lv_doc_kind(lv_doc_at(r.doc, 4u)) == NODE_NULL);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 5u), "1.5"));
    parsed_drop(&r);

    r = parse("{url: http://example.com/x}");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "url"), "http://example.com/x"));
    parsed_drop(&r);

    r = parse("provides: [read, write]\nconflicts: []\nparams: {}\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 3u);
    CHECK_TRUE(lv_doc_count(lv_doc_get(r.doc, "provides")) == 2u);
    CHECK_TRUE(lv_doc_count(lv_doc_get(r.doc, "conflicts")) == 0u);
    CHECK_TRUE(lv_doc_count(lv_doc_get(r.doc, "params")) == 0u);
    parsed_drop(&r);

    r = parse("a: {\"x\": [1, 2]}\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(lv_doc_get(lv_doc_get(r.doc, "a"), "x")) == 2u);
    parsed_drop(&r);
}

static void test_flow_numbers_and_typing(void)
{
    parsed r = parse("[1, 1.5, -3, 1e3, 007, 18446744073709551616]");
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_at(r.doc, 0u), 1u));
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 1u), "1.5"));
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 2u), "-3"));
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 3u), "1e3"));
    CHECK_TRUE(node_is_u64(lv_doc_at(r.doc, 4u), 7u));
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 5u), "18446744073709551616"));
    parsed_drop(&r);
}

static void test_flow_nested_and_block_mix(void)
{
    parsed r = parse("{\"a\": [{\"b\": 1}, [2, 3]]}");
    expect_legal(&r);
    const lv_doc *a = lv_doc_get(r.doc, "a");
    CHECK_TRUE(node_is_u64(lv_doc_get(lv_doc_at(a, 0u), "b"), 1u));
    CHECK_TRUE(node_is_u64(lv_doc_at(lv_doc_at(a, 1u), 0u), 2u));
    parsed_drop(&r);

    r = parse("outer:\n  inner: [1, 2]\n  map: {a: 1}\n");
    expect_legal(&r);
    const lv_doc *o = lv_doc_get(r.doc, "outer");
    CHECK_TRUE(lv_doc_count(lv_doc_get(o, "inner")) == 2u);
    CHECK_TRUE(node_is_u64(lv_doc_get(lv_doc_get(o, "map"), "a"), 1u));
    parsed_drop(&r);

    r = parse("- {\"id\": \"p1\"}\n- {\"id\": \"p2\"}\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(lv_doc_at(r.doc, 0u), "id"), "p1"));
    CHECK_TRUE(node_is_str(lv_doc_get(lv_doc_at(r.doc, 1u), "id"), "p2"));
    parsed_drop(&r);
}

static void test_flow_errors(void)
{
    parsed r = parse("{\"a\": 1, \"a\": 2}");
    expect_problem(&r);
    check_msg_contains(&r, "duplicate");
    parsed_drop(&r);

    r = parse("[1,]");
    expect_problem(&r);
    check_msg_contains(&r, "trailing comma");
    parsed_drop(&r);

    r = parse("{\"a\": 1,}");
    expect_problem(&r);
    parsed_drop(&r);

    r = parse("[1, 2");
    expect_problem(&r);
    check_msg_contains(&r, "unterminated flow sequence");
    parsed_drop(&r);

    r = parse("{\"a\": 1");
    expect_problem(&r);
    check_msg_contains(&r, "unterminated flow mapping");
    parsed_drop(&r);

    r = parse("{a: }");
    expect_problem(&r);
    check_msg_contains(&r, "missing flow mapping value");
    parsed_drop(&r);

    r = parse("[a # comment\n]");
    expect_problem(&r);
    check_msg_contains(&r, "comments are not supported");
    parsed_drop(&r);

    r = parse("['x']");
    expect_problem(&r);
    check_msg_contains(&r, "single-quoted");
    parsed_drop(&r);

    /* flow 内裸标量允许空格与无空格的冒号（YAML 纯量语义） */
    r = parse("[1 2]");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 1u);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 0u), "1 2"));
    parsed_drop(&r);

    r = parse("[a:b]");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 0u), "a:b"));
    parsed_drop(&r);

    r = parse("[a/]");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_at(r.doc, 0u), "a/"));
    parsed_drop(&r);

    r = parse("{\"a\": 1 \"b\": 2}");
    expect_problem(&r);
    parsed_drop(&r);

    r = parse("{a b} ");
    expect_problem(&r);
    parsed_drop(&r);

    r = parse("[- 1]");
    expect_problem(&r);
    check_msg_contains(&r, "block sequence indicator");
    parsed_drop(&r);
}
/* ---------- 拒绝路径：tab ---------- */

static void test_reject_tab_indentation(void)
{
    parsed r = parse("a:\n\tb: 1\n");
    expect_problem(&r);
    check_msg_contains(&r, "tab");
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("\ta: 1\n");
    expect_problem(&r);
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("a: 1\n\t\nb: 2\n");
    expect_problem(&r);
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("a:\tb\n");
    expect_problem(&r);
    check_msg_contains(&r, "tab");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 3u);
    parsed_drop(&r);

    r = parse("- \tb\n");
    expect_problem(&r);
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 3u);
    parsed_drop(&r);
}

/* ---------- 拒绝路径：锚点 / 别名 ---------- */

static void test_reject_anchors_and_aliases(void)
{
    parsed r = parse("a: &x 1\n");
    expect_problem(&r);
    check_msg_contains(&r, "anchor");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse("a: *x\n");
    expect_problem(&r);
    check_msg_contains(&r, "alias");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse("a:\n  &x 1\n");
    expect_problem(&r);
    check_msg_contains(&r, "anchor");
    parsed_drop(&r);

    r = parse("[&x 1]");
    expect_problem(&r);
    check_msg_contains(&r, "anchor");
    parsed_drop(&r);

    r = parse("- *x\n");
    expect_problem(&r);
    check_msg_contains(&r, "alias");
    parsed_drop(&r);

    r = parse("&x: 1\n");
    expect_problem(&r);
    check_msg_contains(&r, "anchor");
    parsed_drop(&r);
}

/* ---------- 拒绝路径：多文档与指令 ---------- */

static void test_reject_multi_document(void)
{
    parsed r = parse("a: 1\n---\nb: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "multi-document");
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("---\na: 1\n");
    expect_problem(&r);
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("a: 1\n...\n");
    expect_problem(&r);
    check_msg_contains(&r, "document end marker");
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("%YAML 1.2\na: 1\n");
    expect_problem(&r);
    check_msg_contains(&r, "directive");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 1u);
    parsed_drop(&r);

    /* 列 1 的 '---' 是文档标记；作为值出现则按纯量 */
    r = parse("a: ---\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "a"), "---"));
    parsed_drop(&r);
}

/* ---------- 拒绝路径：缩进不齐（报文必须给两个位置） ---------- */

static void test_reject_inconsistent_indentation(void)
{
    parsed r = parse("a: 1\n  b: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "inconsistent indentation");
    check_msg_contains(&r, "1:1");
    check_msg_contains(&r, "2:3");
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 3u);
    parsed_drop(&r);

    r = parse("m:\n  a: 1\n    b: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "2:3");
    check_msg_contains(&r, "3:5");
    CHECK_TRUE(r.pos.line == 3u && r.pos.col == 5u);
    parsed_drop(&r);

    r = parse("- a\n   - b\n");
    expect_problem(&r);
    check_msg_contains(&r, "inconsistent indentation");
    check_msg_contains(&r, "1:1");
    check_msg_contains(&r, "2:4");
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse("a:\n  b: 1\n c: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "inconsistent indentation");
    parsed_drop(&r);

    r = parse("a: one\n  two\n");
    expect_problem(&r);
    check_msg_contains(&r, "inconsistent indentation");
    parsed_drop(&r);
}

/* ---------- 拒绝路径：未终止引号 ---------- */

static void test_reject_unterminated_quotes(void)
{
    parsed r = parse("a: \"x\n");
    expect_problem(&r);
    check_msg_contains(&r, "unterminated");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse("a: 'x\n");
    expect_problem(&r);
    check_msg_contains(&r, "unterminated");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse("a: \"x\ny\"\n");
    expect_problem(&r);
    check_msg_contains(&r, "unterminated");
    parsed_drop(&r);

    r = parse("\"abc");
    expect_problem(&r);
    check_msg_contains(&r, "unterminated");
    parsed_drop(&r);

    r = parse("'abc");
    expect_problem(&r);
    check_msg_contains(&r, "unterminated");
    parsed_drop(&r);

    r = parse("a: \"x\\");
    expect_problem(&r);
    check_msg_contains(&r, "unterminated");
    parsed_drop(&r);
}

/* ---------- 拒绝路径：非 UTF-8 与裸控制字符 ---------- */

static void test_reject_non_utf8(void)
{
    static const char k_ff[] = { 'a', ':', ' ', (char)0xFF };
    static const char k_cont[] = { 'a', ':', ' ', (char)0x80 };
    static const char k_trunc[] = { 'a', ':', ' ', (char)0xE4, (char)0xB8 };
    static const char k_overlong[] = { (char)0xC0, (char)0xAF };
    static const char k_surrogate[] = { (char)0xED, (char)0xA0, (char)0x80 };
    static const char k_badlead[] = { (char)0xF5, (char)0x80, (char)0x80, (char)0x80 };
    parsed r;

    r = parse_n(k_ff, sizeof k_ff);
    expect_undecidable(&r);
    check_msg_contains(&r, "UTF-8");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse_n(k_cont, sizeof k_cont);
    expect_undecidable(&r);
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse_n(k_trunc, sizeof k_trunc);
    expect_undecidable(&r);
    check_msg_contains(&r, "truncated");
    parsed_drop(&r);

    r = parse_n(k_overlong, sizeof k_overlong);
    expect_undecidable(&r);
    parsed_drop(&r);

    r = parse_n(k_surrogate, sizeof k_surrogate);
    expect_undecidable(&r);
    parsed_drop(&r);

    r = parse_n(k_badlead, sizeof k_badlead);
    expect_undecidable(&r);
    parsed_drop(&r);

    /* 合法多字节 UTF-8 不误报 */
    r = parse("键: 值\n");
    expect_legal(&r);
    parsed_drop(&r);
}

static void test_reject_control_characters(void)
{
    static const char k_ctrl[] = { 'a', ':', ' ', 0x01 };
    static const char k_nul[] = { 'a', 0x00, ':', ' ', '1' };
    static const char k_del_ok[] = { 'a', ':', ' ', 0x7F };
    parsed r;

    r = parse_n(k_ctrl, sizeof k_ctrl);
    expect_problem(&r);
    check_msg_contains(&r, "control");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse_n(k_nul, sizeof k_nul);
    expect_problem(&r);
    check_msg_contains(&r, "control");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 2u);
    parsed_drop(&r);

    /* DEL(0x7F) 不属于被拒绝的 C0 控制字符（实现边界，见报告） */
    r = parse_n(k_del_ok, sizeof k_del_ok);
    expect_legal(&r);
    parsed_drop(&r);
}
/* ---------- 拒绝路径：块标量 / tag / 复杂键 / 保留指示符 ---------- */

static void test_reject_unsupported_syntax(void)
{
    parsed r = parse("a: |\n  x\n");
    expect_problem(&r);
    check_msg_contains(&r, "block scalars");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse("a: >\n  x\n");
    expect_problem(&r);
    check_msg_contains(&r, "block scalars");
    parsed_drop(&r);

    r = parse("|\n");
    expect_problem(&r);
    check_msg_contains(&r, "block scalars");
    parsed_drop(&r);

    r = parse("a: !str x\n");
    expect_problem(&r);
    check_msg_contains(&r, "tags");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse("a: ! x\n");
    expect_problem(&r);
    check_msg_contains(&r, "tags");
    parsed_drop(&r);

    r = parse("? a\n: b\n");
    expect_problem(&r);
    check_msg_contains(&r, "complex mapping keys");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("a: @x\n");
    expect_problem(&r);
    check_msg_contains(&r, "reserved indicator");
    parsed_drop(&r);

    r = parse("a: \x60x\n");
    expect_problem(&r);
    check_msg_contains(&r, "reserved indicator");
    parsed_drop(&r);

    r = parse("a: : x\n");
    expect_problem(&r);
    parsed_drop(&r);

    /* ':x' 不是指示符，按纯量接受 */
    r = parse("a: :x\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "a"), ":x"));
    parsed_drop(&r);

    r = parse("a: - 1\n");
    expect_problem(&r);
    check_msg_contains(&r, "own line");
    CHECK_TRUE(r.pos.line == 1u && r.pos.col == 4u);
    parsed_drop(&r);

    r = parse("a: -1\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(lv_doc_get(r.doc, "a"), "-1"));
    parsed_drop(&r);
}

/* ---------- 拒绝路径：重复键 ---------- */

static void test_reject_duplicate_keys(void)
{
    parsed r = parse("a: 1\na: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "duplicate key");
    check_msg_contains(&r, "1:1");
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("m:\n  k: 1\n  k: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "duplicate key");
    CHECK_TRUE(r.pos.line == 3u && r.pos.col == 3u);
    parsed_drop(&r);

    r = parse("\"a\": 1\na: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "duplicate key");
    parsed_drop(&r);

    r = parse("a: 1\nb: 2\na: 3\n");
    expect_problem(&r);
    CHECK_TRUE(r.pos.line == 3u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("- k: 1\n  k: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "duplicate key");
    parsed_drop(&r);

    r = parse("{\"a\": 1, \"a\": 2}");
    expect_problem(&r);
    check_msg_contains(&r, "duplicate key");
    parsed_drop(&r);
}

/* ---------- 拒绝路径：尾随内容 / 缺冒号 / 多根节点 ---------- */

static void test_reject_trailing_and_malformed(void)
{
    parsed r = parse("a: \"x\" junk\n");
    expect_problem(&r);
    check_msg_contains(&r, "unexpected trailing content");
    parsed_drop(&r);

    r = parse("a: [1] junk\n");
    expect_problem(&r);
    check_msg_contains(&r, "unexpected trailing content");
    parsed_drop(&r);

    r = parse("a: 1: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "unexpected trailing content");
    parsed_drop(&r);

    r = parse("a: b: c\n");
    expect_problem(&r);
    parsed_drop(&r);

    r = parse("a: 1\nfoo\n");
    expect_problem(&r);
    check_msg_contains(&r, "expected a colon");
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 1u);
    parsed_drop(&r);

    r = parse("a: 1\nb\nc: 2\n");
    expect_problem(&r);
    check_msg_contains(&r, "expected a colon");
    CHECK_TRUE(r.pos.line == 2u && r.pos.col == 1u);
    parsed_drop(&r);

    /* '#' 前是空白：注释从 '#' 开始，因此 a #x: 1 是标量 "a" + 注释 */
    r = parse("a #x: 1\n");
    expect_legal(&r);
    CHECK_TRUE(node_is_str(r.doc, "a"));
    parsed_drop(&r);

    r = parse("hello\nworld\n");
    expect_problem(&r);
    check_msg_contains(&r, "unexpected content");
    parsed_drop(&r);

    r = parse("{}\nx: 1\n");
    expect_problem(&r);
    check_msg_contains(&r, "unexpected content");
    parsed_drop(&r);

    r = parse("a: 1\n\n\nb: 2\n");
    expect_legal(&r);
    CHECK_TRUE(lv_doc_count(r.doc) == 2u);
    parsed_drop(&r);
}

/* ---------- 深度上限 64 ---------- */

static void build_nested_maps(char *buf, size_t cap, unsigned levels)
{
    size_t used = 0u;
    unsigned i;
    for (i = 0u; i + 1u < levels; i++) {
        int n = snprintf(buf + used, cap - used, "%*sa:\n", (int)(2u * i), "");
        if (n <= 0 || (size_t)n >= cap - used) {
            return;
        }
        used += (size_t)n;
    }
    (void)snprintf(buf + used, cap - used, "%*sa: 1\n", (int)(2u * (levels - 1u)), "");
}

static void build_nested_seq_inline(char *buf, size_t cap, unsigned levels)
{
    size_t used = 0u;
    unsigned i;
    for (i = 0u; i < levels; i++) {
        if (used + 3u >= cap) {
            return;
        }
        buf[used++] = '-';
        buf[used++] = ' ';
    }
    if (used + 3u < cap) {
        buf[used++] = 'x';
        buf[used++] = '\n';
        buf[used] = '\0';
    }
}

static void build_nested_flow(char *buf, size_t cap, unsigned levels)
{
    size_t used = 0u;
    unsigned i;
    for (i = 0u; i < levels; i++) {
        if (used + 2u >= cap) {
            return;
        }
        buf[used++] = '[';
    }
    if (used + 3u < cap) {
        buf[used++] = '1';
        buf[used++] = ']';
    }
    for (i = 0u; i + 1u < levels; i++) {
        if (used + 2u >= cap) {
            return;
        }
        buf[used++] = ']';
    }
    if (used + 2u < cap) {
        buf[used++] = '\n';
        buf[used] = '\0';
    }
}

static void test_depth_limit(void)
{
    char buf[8192];
    parsed r;

    build_nested_maps(buf, sizeof buf, 64u);
    r = parse(buf);
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_MAP);
    parsed_drop(&r);

    build_nested_maps(buf, sizeof buf, 65u);
    r = parse(buf);
    expect_problem(&r);
    check_msg_contains(&r, "container nesting depth");
    parsed_drop(&r);

    build_nested_seq_inline(buf, sizeof buf, 64u);
    r = parse(buf);
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SEQ);
    parsed_drop(&r);

    build_nested_seq_inline(buf, sizeof buf, 65u);
    r = parse(buf);
    expect_problem(&r);
    check_msg_contains(&r, "container nesting depth");
    parsed_drop(&r);

    build_nested_flow(buf, sizeof buf, 64u);
    r = parse(buf);
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_SEQ);
    parsed_drop(&r);

    build_nested_flow(buf, sizeof buf, 65u);
    r = parse(buf);
    expect_problem(&r);
    check_msg_contains(&r, "container nesting depth");
    parsed_drop(&r);

    /* 混合嵌套：块 map 62 层 + flow 序列 3 层 = 65 层 -> 拒绝 */
    build_nested_maps(buf, sizeof buf, 62u);
    {
        size_t len = strlen(buf);
        size_t room = sizeof buf - len;
        if (room > 32u) {
            (void)snprintf(buf + len, room, "%*sa: [[[1]]]\n", (int)(2u * 61u), "");
        }
    }
    r = parse(buf);
    expect_problem(&r);
    check_msg_contains(&r, "container nesting depth");
    parsed_drop(&r);
}
/* ---------- API 健壮性：arena 耗尽 / 空指针 / BOM ---------- */

static void test_api_arguments_and_arena_exhaustion(void)
{
    lv_arena *small = lv_arena_create(8u);
    lv_doc *doc = NULL;
    lv_pos pos;
    const char *msg = NULL;
    CHECK_TRUE(small != NULL);
    CHECK_TRUE(lv_doc_parse(small, "a: 1", 4u, &doc, &pos, &msg) == TRI_UNDECIDABLE);
    CHECK_TRUE(doc == NULL);
    CHECK_TRUE(msg != NULL);
    lv_arena_destroy(small);

    lv_arena *a = lv_arena_create(1u << 16);
    CHECK_TRUE(a != NULL);
    doc = NULL;
    msg = NULL;
    CHECK_TRUE(lv_doc_parse(NULL, "a: 1", 4u, &doc, &pos, &msg) == TRI_UNDECIDABLE);
    CHECK_TRUE(msg != NULL);
    msg = NULL;
    CHECK_TRUE(lv_doc_parse(a, NULL, 0u, &doc, &pos, &msg) == TRI_UNDECIDABLE);
    CHECK_TRUE(msg != NULL);
    msg = NULL;
    CHECK_TRUE(lv_doc_parse(a, "a: 1", 4u, NULL, &pos, &msg) == TRI_UNDECIDABLE);
    CHECK_TRUE(msg != NULL);
    lv_arena_destroy(a);

    /* pos/msg 允许为 NULL */
    a = lv_arena_create(1u << 16);
    doc = NULL;
    CHECK_TRUE(lv_doc_parse(a, "a: 1", 4u, &doc, NULL, NULL) == TRI_LEGAL);
    CHECK_TRUE(doc != NULL);
    lv_arena_destroy(a);

    a = lv_arena_create(1u << 16);
    doc = NULL;
    CHECK_TRUE(lv_doc_parse(a, "a: [", 4u, &doc, NULL, NULL) == TRI_PROBLEM);
    CHECK_TRUE(doc == NULL);
    lv_arena_destroy(a);

    /* UTF-8 BOM：跳过且首字符位置仍是 1:1 */
    static const char k_bom[] = { (char)0xEF, (char)0xBB, (char)0xBF, 'a', ':', ' ', '1', '\n' };
    parsed r = parse_n(k_bom, sizeof k_bom);
    expect_legal(&r);
    CHECK_TRUE(node_is_u64(lv_doc_get(r.doc, "a"), 1u));
    check_pos(lv_doc_get(r.doc, "a"), 1u, 4u);
    check_pos(r.doc, 1u, 1u);
    parsed_drop(&r);

    /* 只有 BOM 的输入按空文档处理 */
    static const char k_bom_only[] = { (char)0xEF, (char)0xBB, (char)0xBF };
    r = parse_n(k_bom_only, sizeof k_bom_only);
    expect_legal(&r);
    CHECK_TRUE(lv_doc_kind(r.doc) == NODE_NULL);
    parsed_drop(&r);
}

/* ---------- 导航与类型访问器 ---------- */

static void test_accessors(void)
{
    parsed r = parse("m:\n"
                     "  k: v\n"
                     "s:\n"
                     "  - a\n"
                     "  - b\n"
                     "num: 7\n"
                     "flag: false\n"
                     "nullv: null\n");
    expect_legal(&r);
    const lv_doc *root = lv_doc_root(r.doc);
    const lv_doc *m = lv_doc_get(root, "m");
    const lv_doc *s = lv_doc_get(root, "s");
    const lv_doc *num = lv_doc_get(root, "num");
    const lv_doc *flag = lv_doc_get(root, "flag");
    const lv_doc *nullv = lv_doc_get(root, "nullv");

    CHECK_TRUE(root == r.doc);
    CHECK_TRUE(lv_doc_kind(root) == NODE_MAP);
    CHECK_TRUE(lv_doc_kind(m) == NODE_MAP);
    CHECK_TRUE(lv_doc_kind(s) == NODE_SEQ);
    CHECK_TRUE(lv_doc_kind(num) == NODE_SCALAR);
    CHECK_TRUE(lv_doc_kind(nullv) == NODE_NULL);
    CHECK_TRUE(lv_doc_count(root) == 5u);
    CHECK_TRUE(lv_doc_count(m) == 1u);
    CHECK_TRUE(lv_doc_count(s) == 2u);
    CHECK_TRUE(lv_doc_count(num) == 0u);
    CHECK_TRUE(lv_doc_count(NULL) == 0u);

    CHECK_TRUE(r.doc != NULL);
    CHECK_TRUE(lv_doc_get(root, "missing") == NULL);
    CHECK_TRUE(lv_doc_get(root, NULL) == NULL);
    CHECK_TRUE(lv_doc_get(NULL, "m") == NULL);
    CHECK_TRUE(lv_doc_get(s, "a") == NULL);
    CHECK_TRUE(lv_doc_get(num, "x") == NULL);

    CHECK_TRUE(lv_doc_at(s, 0u) != NULL);
    CHECK_TRUE(node_is_str(lv_doc_at(s, 0u), "a"));
    CHECK_TRUE(node_is_str(lv_doc_at(s, 1u), "b"));
    CHECK_TRUE(lv_doc_at(s, 2u) == NULL);
    CHECK_TRUE(lv_doc_at(m, 0u) == NULL);
    CHECK_TRUE(lv_doc_at(NULL, 0u) == NULL);

    CHECK_TRUE(strcmp(lv_doc_key_at(root, 0u), "m") == 0);
    CHECK_TRUE(strcmp(lv_doc_key_at(root, 1u), "s") == 0);
    CHECK_TRUE(strcmp(lv_doc_key_at(root, 4u), "nullv") == 0);
    CHECK_TRUE(lv_doc_key_at(root, 5u) == NULL);
    CHECK_TRUE(lv_doc_key_at(s, 0u) == NULL);
    CHECK_TRUE(lv_doc_key_at(NULL, 0u) == NULL);

    lv_pos p = lv_doc_pos(NULL);
    CHECK_TRUE(p.line == 0u && p.col == 0u);
    check_pos(root, 1u, 1u);
    check_pos(m, 2u, 3u);
    check_pos(lv_doc_get(m, "k"), 2u, 6u);
    check_pos(num, 6u, 6u);
    check_pos(lv_doc_at(s, 0u), 4u, 5u);
    lv_pos q = lv_doc_pos(r.doc);
    CHECK_TRUE(q.line == 1u && q.col == 1u);

    /* as_str / as_u64 / as_bool：类型不符返回 false 且不修改输出 */
    const char *str = NULL;
    size_t len = 0u;
    uint64_t u = 123u;
    bool b = true;

    CHECK_TRUE(lv_doc_as_str(lv_doc_get(m, "k"), &str, &len));
    CHECK_TRUE(len == 1u && memcmp(str, "v", 1u) == 0);
    CHECK_TRUE(!lv_doc_as_str(num, &str, &len));
    CHECK_TRUE(!lv_doc_as_str(flag, &str, &len));
    CHECK_TRUE(!lv_doc_as_str(nullv, &str, &len));
    CHECK_TRUE(!lv_doc_as_str(NULL, &str, &len));
    CHECK_TRUE(!lv_doc_as_str(num, NULL, &len));
    CHECK_TRUE(!lv_doc_as_str(num, &str, NULL));

    CHECK_TRUE(lv_doc_as_u64(num, &u));
    CHECK_TRUE(u == 7u);
    u = 123u;
    CHECK_TRUE(!lv_doc_as_u64(lv_doc_get(m, "k"), &u));
    CHECK_TRUE(u == 123u);
    CHECK_TRUE(!lv_doc_as_u64(NULL, &u));
    CHECK_TRUE(!lv_doc_as_u64(num, NULL));

    CHECK_TRUE(lv_doc_as_bool(flag, &b));
    CHECK_TRUE(b == false);
    b = true;
    CHECK_TRUE(!lv_doc_as_bool(num, &b));
    CHECK_TRUE(b == true);
    CHECK_TRUE(!lv_doc_as_bool(NULL, &b));
    CHECK_TRUE(!lv_doc_as_bool(flag, NULL));

    CHECK_TRUE(lv_doc_kind(NULL) == NODE_NULL);
    parsed_drop(&r);
}
/* ---------- 性质：任意字节串不崩溃且三态取值合法 ---------- */

static uint32_t g_rng = 2463534242u;

static uint32_t rnd_next(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static void test_fuzz_never_crashes_and_reports_tri(void)
{
    static const char alphabet[] = " -\t:[]{}\"'#&*!|?@\x60,abc019.\n\\";
    char buf[64];
    unsigned i;

    for (i = 0u; i < 600u; i++) {
        size_t len = (size_t)(rnd_next() % 48u);
        size_t k;
        parsed r;
        for (k = 0u; k < len; k++) {
            buf[k] = alphabet[rnd_next() % (sizeof alphabet - 1u)];
        }
        r = parse_n(buf, len);
        CHECK_TRUE(r.tri == TRI_LEGAL || r.tri == TRI_PROBLEM || r.tri == TRI_UNDECIDABLE);
        if (r.tri == TRI_LEGAL) {
            CHECK_TRUE(r.doc != NULL);
        } else {
            CHECK_TRUE(r.doc == NULL);
            CHECK_TRUE(r.msg != NULL);
        }
        parsed_drop(&r);
    }
}

/* ---------- 负例的反向自检：证明负例断言的是假命题 ---------- */

static void test_negative_expectations_are_false(void)
{
    static const char k_ff[] = { 'a', ':', ' ', (char)0xFF };
    char buf[8192];
    parsed r;

    /* neg_parse_tab_indent.c：断言 tab 缩进被接受 */
    r = parse("a:\n\tb: 1\n");
    CHECK_TRUE(r.tri != TRI_LEGAL);
    parsed_drop(&r);

    /* neg_parse_anchor_alias.c：断言锚点/别名被接受 */
    r = parse("a: &x 1\n");
    CHECK_TRUE(r.tri != TRI_LEGAL);
    parsed_drop(&r);
    r = parse("a: *x\n");
    CHECK_TRUE(r.tri != TRI_LEGAL);
    parsed_drop(&r);

    /* neg_parse_multi_doc.c：断言多文档被接受 */
    r = parse("a: 1\n---\nb: 2\n");
    CHECK_TRUE(r.tri != TRI_LEGAL);
    parsed_drop(&r);

    /* neg_parse_indent_mismatch.c：断言缩进不齐被接受 */
    r = parse("a: 1\n  b: 2\n");
    CHECK_TRUE(r.tri != TRI_LEGAL);
    parsed_drop(&r);

    /* neg_parse_non_utf8.c：断言非法 UTF-8 被当成字符串接受 */
    r = parse_n(k_ff, sizeof k_ff);
    CHECK_TRUE(r.tri != TRI_LEGAL);
    CHECK_TRUE(r.tri == TRI_UNDECIDABLE);
    parsed_drop(&r);

    /* neg_parse_unterminated_quote.c：断言未终止引号被接受 */
    r = parse("a: \"x\n");
    CHECK_TRUE(r.tri != TRI_LEGAL);
    parsed_drop(&r);

    /* neg_parse_duplicate_key.c：断言重复键后者覆盖前者 */
    r = parse("a: 1\na: 2\n");
    CHECK_TRUE(r.tri != TRI_LEGAL);
    parsed_drop(&r);

    /* neg_parse_depth.c：断言 65 层嵌套被接受 */
    build_nested_maps(buf, sizeof buf, 65u);
    r = parse(buf);
    CHECK_TRUE(r.tri != TRI_LEGAL);
    parsed_drop(&r);
}

typedef void (*test_fn)(void);

static const struct {
    const char *name;
    test_fn fn;
} k_tests[] = {
    { "empty", test_empty_and_comment_only_documents },
    { "crlf", test_crlf_and_cr_line_endings },
    { "root_scalars", test_root_scalars },
    { "map_basic", test_block_map_basic },
    { "map_order", test_block_map_preserves_key_order },
    { "map_nested", test_block_map_implicit_null_and_nested },
    { "map_quoted_keys", test_block_map_quoted_and_tricky_keys },
    { "map_comments", test_block_map_comments_and_values },
    { "map_escapes", test_block_map_double_quoted_escapes },
    { "seq_basic", test_block_seq_basic },
    { "seq_of_maps", test_block_seq_of_maps },
    { "seq_nested", test_block_seq_nested },
    { "seq_quoted_flow", test_block_seq_quoted_and_flow_items },
    { "json_doc", test_json_document },
    { "json_strings", test_json_strings },
    { "flow_bare", test_flow_bare_scalars_and_unquoted_keys },
    { "flow_numbers", test_flow_numbers_and_typing },
    { "flow_nested", test_flow_nested_and_block_mix },
    { "flow_errors", test_flow_errors },
    { "rej_tab", test_reject_tab_indentation },
    { "rej_anchor", test_reject_anchors_and_aliases },
    { "rej_multidoc", test_reject_multi_document },
    { "rej_indent", test_reject_inconsistent_indentation },
    { "rej_quote", test_reject_unterminated_quotes },
    { "rej_utf8", test_reject_non_utf8 },
    { "rej_ctrl", test_reject_control_characters },
    { "rej_syntax", test_reject_unsupported_syntax },
    { "rej_dup", test_reject_duplicate_keys },
    { "rej_trailing", test_reject_trailing_and_malformed },
    { "depth", test_depth_limit },
    { "api", test_api_arguments_and_arena_exhaustion },
    { "accessors", test_accessors },
    { "fuzz", test_fuzz_never_crashes_and_reports_tri },
    { "antibody", test_negative_expectations_are_false }
};

int main(void)
{
    size_t i;
    for (i = 0u; i < sizeof k_tests / sizeof k_tests[0]; i++) {
        g_case = k_tests[i].name;
        k_tests[i].fn();
    }

    (void)printf("unit test_parse: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}







