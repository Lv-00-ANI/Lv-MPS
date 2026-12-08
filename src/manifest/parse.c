/* src/manifest/parse.c -- B2-a: restricted YAML subset parser (JSON-compatible)
 *
 * 判据（派单 + 规格）：
 *   1. 零第三方依赖；全部节点内存取自调用方传入的 lv_arena，本文件不调用 malloc。
 *   2. 嵌套深度上限 64（容器层数，根容器计 1）；超限返回 TRI_PROBLEM 并给位置。
 *   3. 每个节点记录 1-based (line,col)，供校验器报告违规位置。
 *   4. 标量类型：true/false -> bool；null -> NODE_NULL；纯十进制且放得下 u64 -> u64；
 *      其余 -> string。引号标量一律 string（即使内容是 "42"）。
 *   5. 重复键 -> TRI_PROBLEM（清单里重复键是错误，不是后者覆盖）。
 *   6. 输入合法性：非 UTF-8（含截断）-> TRI_UNDECIDABLE；裸控制字符 -> TRI_PROBLEM。
 *
 * 接受的块状语法（缩进只用空格；同一 map/seq 缩进必须一致）：
 *   # 注释（整行或行尾；'#' 位于行首或前面是空白时才开始注释）
 *   key: value            纯量值
 *   key:                  隐式空值（NODE_NULL）；下一内容行更深则解析为嵌套节点
 *     nested: ...         嵌套 map
 *     - item              块序列；"- " 之后的内容列就是该条目的缩进基准
 *   - id: p1              序列条目内的紧凑 map：续键缩进与 "id" 同列
 *     version: "1.0"
 *   引号标量：双引号（支持转义）、单引号（'' 表示一个 '）。引号不得跨行。
 *
 * 接受的 flow 语法（协调者 D-006 裁定：严格 JSON + flow 内裸标量）：
 *   {"a": 1, "b": [1,2]}  严格 JSON 写法
 *   [read, write]         裸标量
 *   {a: 1}                无引号键（值按块状纯量同一套词法分类）
 *   flow 内单引号字符串、注释、块标量、锚点/别名均显式拒绝（TRI_PROBLEM）。
 *
 * 显式拒绝（TRI_PROBLEM，不静默当字符串）：
 *   tab 缩进 / 行首缩进区 tab；锚点 '&'、别名 '*'、tag '!'；
 *   多文档 '---'、文档结束 '...'、指令 '%'（均限列 1）；
 *   同一 map/seq 缩进不齐（报文给两个位置）；未终止引号；块标量 '|'/'>'；
 *   复杂键 '? '；重复键；嵌套超过 64 层；裸控制字符。
 *
 * 位置语义：行列均 1-based；列按 UTF-8 码点计（tab 计 1 列）。
 * 报文 *msg 为 arena 内 NUL 结尾字符串或静态字符串；失败时 *pos 指向违规处。
 */
#include "manifest.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define LV_DOC_MAX_DEPTH 64u
#define LV_DOC_MSG_CAP 512u

/* ------------------------------------------------------------------ 类型 */
typedef enum {
    LV_SC_STRING = 0,
    LV_SC_BOOL = 1,
    LV_SC_U64 = 2
} lv_scalar_class;

struct lv_doc {
    lv_node_kind kind;
    lv_scalar_class sclass;
    bool bval;
    lv_pos pos;
    uint32_t count;
    const lv_doc **child;
    const char **key;
    const char *text;
    size_t text_len;
    uint64_t u64;
};

typedef struct lv_doc_entry {
    const lv_doc *node;
    const char *key;
    lv_pos key_pos;
    struct lv_doc_entry *next;
} lv_doc_entry;

typedef struct {
    lv_doc *node;
    lv_doc_entry *head;
    lv_doc_entry *tail;
    uint32_t n;
} lv_doc_builder;

typedef struct {
    const unsigned char *s;
    size_t len;
    size_t off;
    uint32_t line;
    uint32_t col;
    bool prev_cr;
    lv_arena *a;
    bool has_pending;
    uint32_t pend_indent;
    lv_pos pend_pos;
    lv_tri err;
    lv_pos err_pos;
    const char *msg;
} lv_psr;

/* ------------------------------------------------------------------ 基础字符 */
static bool psr_eof(const lv_psr *p)
{
    return p->off >= p->len;
}

static unsigned char psr_cur(const lv_psr *p)
{
    return p->off < p->len ? p->s[p->off] : 0u;
}

static unsigned char psr_at(const lv_psr *p, size_t k)
{
    return (p->off < p->len && k < p->len - p->off) ? p->s[p->off + k] : 0u;
}

static bool byte_is_sep(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0u;
}

static bool psr_sep_at(const lv_psr *p, size_t k)
{
    return byte_is_sep(psr_at(p, k));
}

static lv_pos psr_here(const lv_psr *p)
{
    lv_pos q;
    q.line = p->line;
    q.col = p->col;
    return q;
}

static void psr_adv(lv_psr *p)
{
    unsigned char c;
    if (p->off >= p->len) {
        return;
    }
    c = p->s[p->off];
    p->off += 1u;
    if (c == '\r') {
        p->line += 1u;
        p->col = 1u;
        p->prev_cr = true;
        return;
    }
    if (c == '\n') {
        if (!p->prev_cr) {
            p->line += 1u;
        }
        p->col = 1u;
        p->prev_cr = false;
        return;
    }
    p->prev_cr = false;
    if ((c & 0xC0u) != 0x80u) {
        p->col += 1u;
    }
}

static void psr_eat_eol(lv_psr *p)
{
    if (psr_eof(p)) {
        return;
    }
    if (psr_cur(p) == '\r') {
        psr_adv(p);
        if (!psr_eof(p) && psr_cur(p) == '\n') {
            psr_adv(p);
        }
        return;
    }
    if (psr_cur(p) == '\n') {
        psr_adv(p);
    }
}

static void psr_skip_comment(lv_psr *p)
{
    while (!psr_eof(p)) {
        unsigned char c = psr_cur(p);
        if (c == '\r' || c == '\n') {
            break;
        }
        psr_adv(p);
    }
}

/* ------------------------------------------------------------------ 诊断 */
static void psr_record_msg(lv_psr *p, const char *buf)
{
    size_t n = strlen(buf) + 1u;
    char *copy = (char *)lv_arena_alloc(p->a, n, 1u);
    if (copy != NULL) {
        memcpy(copy, buf, n);
        p->msg = copy;
    } else {
        p->msg = "arena exhausted while recording diagnostic message";
    }
}

static void psr_set_err(lv_psr *p, lv_tri tri, lv_pos pos, const char *fmt, va_list ap)
{
    char buf[LV_DOC_MSG_CAP];
    if (p->err != TRI_LEGAL) {
        return;
    }
    (void)vsnprintf(buf, sizeof buf, fmt, ap);
    p->err = tri;
    p->err_pos = pos;
    psr_record_msg(p, buf);
}

static void psr_problem(lv_psr *p, lv_pos pos, const char *fmt, ...)
{
    va_list ap;
    if (p->err != TRI_LEGAL) {
        return;
    }
    va_start(ap, fmt);
    psr_set_err(p, TRI_PROBLEM, pos, fmt, ap);
    va_end(ap);
}

static void psr_undecidable(lv_psr *p, lv_pos pos, const char *fmt, ...)
{
    va_list ap;
    if (p->err != TRI_LEGAL) {
        return;
    }
    va_start(ap, fmt);
    psr_set_err(p, TRI_UNDECIDABLE, pos, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ arena */
static void *psr_mem(lv_psr *p, size_t n)
{
    void *m = lv_arena_alloc(p->a, n, 8u);
    if (m == NULL) {
        psr_undecidable(p, psr_here(p),
                        "E_ARENA_FULL: arena exhausted while building document tree");
    }
    return m;
}

static char *psr_str(lv_psr *p, size_t n)
{
    char *m = (char *)lv_arena_alloc(p->a, n, 1u);
    if (m == NULL) {
        psr_undecidable(p, psr_here(p),
                        "E_ARENA_FULL: arena exhausted while building document tree");
    }
    return m;
}

static char *psr_strdup(lv_psr *p, const char *s, size_t len)
{
    char *copy = psr_str(p, len + 1u);
    if (copy == NULL) {
        return NULL;
    }
    if (len > 0u) {
        memcpy(copy, s, len);
    }
    copy[len] = '\0';
    return copy;
}

/* ------------------------------------------------------------------ 节点构造 */
static lv_doc *doc_new(lv_psr *p, lv_node_kind kind, lv_pos pos)
{
    lv_doc *n = (lv_doc *)psr_mem(p, sizeof *n);
    if (n == NULL) {
        return NULL;
    }
    memset(n, 0, sizeof *n);
    n->kind = kind;
    n->pos = pos;
    return n;
}

static lv_doc *doc_string(lv_psr *p, lv_pos pos, const char *s, size_t len)
{
    lv_doc *n = doc_new(p, NODE_SCALAR, pos);
    char *copy;
    if (n == NULL) {
        return NULL;
    }
    copy = psr_strdup(p, s, len);
    if (copy == NULL) {
        return NULL;
    }
    n->sclass = LV_SC_STRING;
    n->text = copy;
    n->text_len = len;
    return n;
}

static lv_doc *doc_bool(lv_psr *p, lv_pos pos, bool value)
{
    lv_doc *n = doc_new(p, NODE_SCALAR, pos);
    if (n != NULL) {
        n->sclass = LV_SC_BOOL;
        n->bval = value;
    }
    return n;
}

static lv_doc *doc_u64(lv_psr *p, lv_pos pos, uint64_t value)
{
    lv_doc *n = doc_new(p, NODE_SCALAR, pos);
    if (n != NULL) {
        n->sclass = LV_SC_U64;
        n->u64 = value;
    }
    return n;
}

static lv_doc *doc_null(lv_psr *p, lv_pos pos)
{
    return doc_new(p, NODE_NULL, pos);
}

/* true/false/null 精确匹配；纯十进制且放得下 u64 的按数值；其余按字符串 */
static lv_doc *doc_from_plain(lv_psr *p, lv_pos pos, const char *s, size_t len)
{
    if (len == 4u && memcmp(s, "true", 4u) == 0) {
        return doc_bool(p, pos, true);
    }
    if (len == 5u && memcmp(s, "false", 5u) == 0) {
        return doc_bool(p, pos, false);
    }
    if (len == 4u && memcmp(s, "null", 4u) == 0) {
        return doc_null(p, pos);
    }
    if (len > 0u) {
        uint64_t value = 0u;
        bool digits_only = true;
        bool overflow = false;
        size_t i;
        for (i = 0u; i < len; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c < '0' || c > '9') {
                digits_only = false;
                break;
            }
            if (value > (UINT64_MAX - (uint64_t)(c - '0')) / 10u) {
                overflow = true;
                break;
            }
            value = value * 10u + (uint64_t)(c - '0');
        }
        if (digits_only && !overflow) {
            return doc_u64(p, pos, value);
        }
    }
    return doc_string(p, pos, s, len);
}
/* ------------------------------------------------------------------ 构建器 */
static bool builder_add(lv_psr *p, lv_doc_builder *b, const char *key,
                        lv_pos key_pos, const lv_doc *child)
{
    lv_doc_entry *e;

    if (child == NULL) {
        return false;
    }
    if (b->node->kind == NODE_MAP) {
        lv_doc_entry *cur;
        for (cur = b->head; cur != NULL; cur = cur->next) {
            if (cur->key != NULL && key != NULL && strcmp(cur->key, key) == 0) {
                psr_problem(p, key_pos,
                            "duplicate key \"%s\" at %u:%u (first occurrence at %u:%u)",
                            key, key_pos.line, key_pos.col,
                            cur->key_pos.line, cur->key_pos.col);
                return false;
            }
        }
    }
    e = (lv_doc_entry *)psr_mem(p, sizeof *e);
    if (e == NULL) {
        return false;
    }
    e->node = child;
    e->key = key;
    e->key_pos = key_pos;
    e->next = NULL;
    if (b->tail != NULL) {
        b->tail->next = e;
    } else {
        b->head = e;
    }
    b->tail = e;
    b->n += 1u;
    return true;
}

/* 把链表压平成数组；空容器 count=0、数组为 NULL */
static bool builder_seal(lv_psr *p, lv_doc_builder *b)
{
    const lv_doc **child;
    const char **keys = NULL;
    lv_doc_entry *e;
    uint32_t i;

    b->node->count = b->n;
    if (b->n == 0u) {
        b->node->child = NULL;
        b->node->key = NULL;
        return true;
    }
    child = (const lv_doc **)psr_mem(p, (size_t)b->n * sizeof *child);
    if (child == NULL) {
        return false;
    }
    if (b->node->kind == NODE_MAP) {
        keys = (const char **)psr_mem(p, (size_t)b->n * sizeof *keys);
        if (keys == NULL) {
            return false;
        }
    }
    i = 0u;
    for (e = b->head; e != NULL; e = e->next) {
        child[i] = e->node;
        if (keys != NULL) {
            keys[i] = e->key;
        }
        i += 1u;
    }
    b->node->child = child;
    b->node->key = keys;
    return true;
}

/* ------------------------------------------------------------------ 前向声明 */
static lv_doc *parse_nested_node(lv_psr *p, uint32_t depth);
static lv_doc *parse_inline_node(lv_psr *p, uint32_t depth);
static lv_doc *parse_flow_value(lv_psr *p, uint32_t depth);
static lv_doc *parse_flow_map(lv_psr *p, uint32_t depth);
static lv_doc *parse_flow_seq(lv_psr *p, uint32_t depth);
static lv_doc *parse_plain_scalar(lv_psr *p);
static lv_doc *parse_quoted_node(lv_psr *p);
static lv_doc *parse_block_map(lv_psr *p, uint32_t indent, uint32_t depth);
static lv_doc *parse_block_seq(lv_psr *p, uint32_t indent, uint32_t depth);
static lv_doc *parse_value_after_colon(lv_psr *p, uint32_t key_indent, uint32_t value_depth);
static bool parse_map_entry(lv_psr *p, uint32_t map_indent, uint32_t value_depth,
                            lv_doc_builder *b);
static bool parse_seq_item(lv_psr *p, uint32_t seq_indent, uint32_t value_depth,
                           lv_doc_builder *b);
static bool read_double_quoted(lv_psr *p, const char **out, size_t *out_len);
static bool read_single_quoted(lv_psr *p, const char **out, size_t *out_len);
static bool read_quoted(lv_psr *p, bool is_double, const char **out, size_t *out_len);
static bool read_bare_flow(lv_psr *p, bool is_key, const char **out, size_t *out_len);
static bool looks_like_map_entry(const lv_psr *p);
static bool scan_line(lv_psr *p);
static bool finish_line(lv_psr *p, const char *what);
static uint32_t take_pending(lv_psr *p, lv_pos *pos);

/* ------------------------------------------------------------------ 输入预检
 * 整份输入先看一遍：合法 UTF-8（无过长编码、无代理区、无越界码点、无截断）
 * -> 否则 TRI_UNDECIDABLE；裸控制字符（TAB/CR/LF 之外）-> TRI_PROBLEM。
 * 位置按码点计列（与解析期同一套语义）。
 */
static lv_tri precheck_input(const unsigned char *s, size_t len,
                             lv_pos *bad, const char **msg)
{
    uint32_t line = 1u;
    uint32_t col = 1u;
    size_t i = 0u;
    bool prev_cr = false;

    while (i < len) {
        unsigned char b = s[i];
        lv_pos pos;
        pos.line = line;
        pos.col = col;
        if (b < 0x80u) {
            if (b == '\r') {
                line += 1u;
                col = 1u;
                prev_cr = true;
                i += 1u;
                continue;
            }
            if (b == '\n') {
                if (!prev_cr) {
                    line += 1u;
                }
                col = 1u;
                prev_cr = false;
                i += 1u;
                continue;
            }
            prev_cr = false;
            if (b < 0x20u && b != '\t') {
                *bad = pos;
                *msg = "raw control character in text (only TAB, CR and LF are allowed)";
                return TRI_PROBLEM;
            }
            col += 1u;
            i += 1u;
            continue;
        }
        {
            uint32_t cp = 0u;
            size_t need = 0u;
            size_t k;
            if (b >= 0xC2u && b <= 0xDFu) {
                need = 1u;
                cp = (uint32_t)(b & 0x1Fu);
            } else if (b >= 0xE0u && b <= 0xEFu) {
                need = 2u;
                cp = (uint32_t)(b & 0x0Fu);
            } else if (b >= 0xF0u && b <= 0xF4u) {
                need = 3u;
                cp = (uint32_t)(b & 0x07u);
            } else {
                *bad = pos;
                *msg = "input is not valid UTF-8 (illegal lead byte)";
                return TRI_UNDECIDABLE;
            }
            if (i + need >= len) {
                *bad = pos;
                *msg = "input is not valid UTF-8 (truncated multi-byte sequence)";
                return TRI_UNDECIDABLE;
            }
            for (k = 1u; k <= need; k++) {
                unsigned char c2 = s[i + k];
                if ((c2 & 0xC0u) != 0x80u) {
                    *bad = pos;
                    *msg = "input is not valid UTF-8 (bad continuation byte)";
                    return TRI_UNDECIDABLE;
                }
                cp = (cp << 6) | (uint32_t)(c2 & 0x3Fu);
            }
            if ((need == 1u && cp < 0x80u)
                || (need == 2u && cp < 0x800u)
                || (need == 3u && cp < 0x10000u)
                || cp > 0x10FFFFu
                || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                *bad = pos;
                *msg = "input is not valid UTF-8 (overlong, surrogate or out-of-range code point)";
                return TRI_UNDECIDABLE;
            }
            prev_cr = false;
            col += 1u;
            i += need + 1u;
        }
    }
    return TRI_LEGAL;
}

/* ------------------------------------------------------------------ 行扫描 */
static bool is_marker_token(const lv_psr *p, const char *token)
{
    size_t n = strlen(token);
    if (p->off + n > p->len) {
        return false;
    }
    if (memcmp(p->s + p->off, token, n) != 0) {
        return false;
    }
    return byte_is_sep(psr_at(p, n));
}

/* 扫描下一个内容行：跳过空行与整行注释，跳过缩进空格。
 * 成功时 has_pending=true、游标停在该行第一个非空白字符。
 * 行首缩进区出现 tab、列 1 出现文档/指令标记 -> TRI_PROBLEM。 */
static bool scan_line(lv_psr *p)
{
    if (p->err != TRI_LEGAL || p->has_pending) {
        return false;
    }
    for (;;) {
        uint32_t indent = 0u;
        while (!psr_eof(p)) {
            unsigned char c = psr_cur(p);
            if (c == ' ') {
                psr_adv(p);
                indent += 1u;
                continue;
            }
            if (c == '\t') {
                psr_problem(p, psr_here(p),
                            "tab character at %u:%u is not allowed as indentation"
                            " (use spaces only)", p->line, p->col);
                return false;
            }
            break;
        }
        if (psr_eof(p)) {
            return false;
        }
        {
            unsigned char c = psr_cur(p);
            if (c == '\r' || c == '\n') {
                psr_eat_eol(p);
                continue;
            }
            if (c == '#') {
                psr_skip_comment(p);
                psr_eat_eol(p);
                continue;
            }
            if (indent == 0u) {
                if (c == '%') {
                    psr_problem(p, psr_here(p),
                                "directive at %u:%u is not supported"
                                " (only a single YAML document is accepted)",
                                p->line, p->col);
                    return false;
                }
                if (is_marker_token(p, "---")) {
                    psr_problem(p, psr_here(p),
                                "multi-document stream marker '---' at %u:%u is not supported"
                                " (exactly one document expected)", p->line, p->col);
                    return false;
                }
                if (is_marker_token(p, "...")) {
                    psr_problem(p, psr_here(p),
                                "document end marker '...' at %u:%u is not supported",
                                p->line, p->col);
                    return false;
                }
            }
        }
        p->has_pending = true;
        p->pend_indent = indent;
        p->pend_pos = psr_here(p);
        return true;
    }
}

/* 消费当前行剩余部分：只允许空白与注释，然后吃掉换行 */
static bool finish_line(lv_psr *p, const char *what)
{
    if (p->err != TRI_LEGAL) {
        return false;
    }
    for (;;) {
        unsigned char c;
        if (psr_eof(p)) {
            return true;
        }
        c = psr_cur(p);
        if (c == ' ' || c == '\t') {
            psr_adv(p);
            continue;
        }
        if (c == '#') {
            psr_skip_comment(p);
            continue;
        }
        if (c == '\r' || c == '\n') {
            psr_eat_eol(p);
            return true;
        }
        psr_problem(p, psr_here(p),
                    "unexpected trailing content after %s at %u:%u",
                    what, p->line, p->col);
        return false;
    }
}

static uint32_t take_pending(lv_psr *p, lv_pos *pos)
{
    uint32_t indent = p->pend_indent;
    p->has_pending = false;
    if (pos != NULL) {
        *pos = p->pend_pos;
    }
    return indent;
}

/* 只前瞻、不消费：判断待用内容行是否是块映射条目（存在不在引号内的 ': '） */
static bool looks_like_map_entry(const lv_psr *p)
{
    size_t i;
    unsigned char c;

    if (p->off >= p->len) {
        return false;
    }
    c = p->s[p->off];
    if (c == '{' || c == '[') {
        return false;
    }
    i = p->off;
    if (c == '"' || c == '\'') {
        unsigned char quote = c;
        i += 1u;
        for (;;) {
            unsigned char q;
            if (i >= p->len) {
                return false;
            }
            q = p->s[i];
            if (q == '\r' || q == '\n') {
                return false;
            }
            if (quote == '"' && q == '\\') {
                i += 2u;
                if (i > p->len) {
                    return false;
                }
                continue;
            }
            if (q == quote) {
                if (quote == '\'' && i + 1u < p->len && p->s[i + 1u] == '\'') {
                    i += 2u;
                    continue;
                }
                i += 1u;
                break;
            }
            i += 1u;
        }
        while (i < p->len && p->s[i] == ' ') {
            i += 1u;
        }
        return i < p->len && p->s[i] == ':';
    }
    {
        bool prev_space = false;
        for (; i < p->len; i++) {
            unsigned char q = p->s[i];
            if (q == '\r' || q == '\n') {
                return false;
            }
            if (q == '#' && prev_space) {
                return false;
            }
            if (q == ':' && byte_is_sep(i + 1u < p->len ? p->s[i + 1u] : 0u)) {
                return true;
            }
            prev_space = (q == ' ' || q == '\t');
        }
    }
    return false;
}
/* ------------------------------------------------------------------ 引号标量 */
static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') {
        return (int)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return (int)(c - 'a') + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return (int)(c - 'A') + 10;
    }
    return -1;
}

static bool read_hex_digits(lv_psr *p, unsigned count, uint32_t *out, lv_pos start)
{
    uint32_t v = 0u;
    unsigned i;
    for (i = 0u; i < count; i++) {
        int d;
        if (psr_eof(p)) {
            psr_problem(p, start, "truncated hexadecimal escape sequence");
            return false;
        }
        d = hex_digit(psr_cur(p));
        if (d < 0) {
            psr_problem(p, psr_here(p), "expected a hexadecimal digit in escape sequence");
            return false;
        }
        v = (v << 4) | (uint32_t)d;
        psr_adv(p);
    }
    *out = v;
    return true;
}

/* 码点写 UTF-8（调用方保证 0<cp<=0x10FFFF 且非代理区） */
static void utf8_encode(char *buf, uint32_t cp, size_t *pos)
{
    size_t i = *pos;
    if (cp < 0x80u) {
        buf[i] = (char)cp;
        i += 1u;
    } else if (cp < 0x800u) {
        buf[i] = (char)(0xC0u | (cp >> 6));
        buf[i + 1u] = (char)(0x80u | (cp & 0x3Fu));
        i += 2u;
    } else if (cp < 0x10000u) {
        buf[i] = (char)(0xE0u | (cp >> 12));
        buf[i + 1u] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[i + 2u] = (char)(0x80u | (cp & 0x3Fu));
        i += 3u;
    } else {
        buf[i] = (char)(0xF0u | (cp >> 18));
        buf[i + 1u] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        buf[i + 2u] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        buf[i + 3u] = (char)(0x80u | (cp & 0x3Fu));
        i += 4u;
    }
    *pos = i;
}

/* 双引号标量：支持常用单字符转义以及 xHH / uHHHH / UHHHHHHHH 码点转义 */
static bool read_double_quoted(lv_psr *p, const char **out, size_t *out_len)
{
    lv_pos open_pos = psr_here(p);
    size_t capacity = p->len - p->off + 1u;
    char *buf = psr_str(p, capacity);
    size_t n = 0u;

    if (buf == NULL) {
        return false;
    }
    psr_adv(p);
    for (;;) {
        unsigned char c;
        if (psr_eof(p)) {
            psr_problem(p, open_pos,
                        "unterminated double-quoted scalar (opened at %u:%u)",
                        open_pos.line, open_pos.col);
            return false;
        }
        c = psr_cur(p);
        if (c == '\r' || c == '\n') {
            psr_problem(p, open_pos,
                        "unterminated double-quoted scalar (opened at %u:%u,"
                        " quoted scalars may not span lines)",
                        open_pos.line, open_pos.col);
            return false;
        }
        if (c == '"') {
            psr_adv(p);
            break;
        }
        if (c != '\\') {
            buf[n] = (char)c;
            n += 1u;
            psr_adv(p);
            continue;
        }
        {
            lv_pos esc_pos = psr_here(p);
            unsigned char e;
            psr_adv(p);
            if (psr_eof(p)) {
                psr_problem(p, open_pos,
                            "unterminated double-quoted scalar (opened at %u:%u)",
                            open_pos.line, open_pos.col);
                return false;
            }
            e = psr_cur(p);
            if (e == '\r' || e == '\n') {
                psr_problem(p, open_pos,
                            "unterminated double-quoted scalar (opened at %u:%u)",
                            open_pos.line, open_pos.col);
                return false;
            }
            if (e == '"' || e == '\\' || e == '/') {
                buf[n] = (char)e;
                n += 1u;
                psr_adv(p);
            } else if (e == 'b') {
                buf[n] = '\b';
                n += 1u;
                psr_adv(p);
            } else if (e == 'f') {
                buf[n] = '\f';
                n += 1u;
                psr_adv(p);
            } else if (e == 'n') {
                buf[n] = '\n';
                n += 1u;
                psr_adv(p);
            } else if (e == 'r') {
                buf[n] = '\r';
                n += 1u;
                psr_adv(p);
            } else if (e == 't') {
                buf[n] = '\t';
                n += 1u;
                psr_adv(p);
            } else if (e == 'x') {
                uint32_t cp = 0u;
                psr_adv(p);
                if (!read_hex_digits(p, 2u, &cp, esc_pos)) {
                    return false;
                }
                if (cp == 0u) {
                    psr_problem(p, esc_pos,
                                "NUL character is not representable (NUL-terminated keys)");
                    return false;
                }
                buf[n] = (char)cp;
                n += 1u;
            } else if (e == 'u') {
                uint32_t cp = 0u;
                psr_adv(p);
                if (!read_hex_digits(p, 4u, &cp, esc_pos)) {
                    return false;
                }
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    uint32_t lo = 0u;
                    if (psr_at(p, 0u) != '\\' || psr_at(p, 1u) != 'u') {
                        psr_problem(p, esc_pos,
                                    "lone high surrogate \\u%04X (expect \\uDC00-\\uDFFF pair)",
                                    (unsigned)cp);
                        return false;
                    }
                    psr_adv(p);
                    psr_adv(p);
                    if (!read_hex_digits(p, 4u, &lo, esc_pos)) {
                        return false;
                    }
                    if (lo < 0xDC00u || lo > 0xDFFFu) {
                        psr_problem(p, esc_pos,
                                    "invalid low surrogate \\u%04X after \\u%04X",
                                    (unsigned)lo, (unsigned)cp);
                        return false;
                    }
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                    psr_problem(p, esc_pos, "lone low surrogate \\u%04X is not valid",
                                (unsigned)cp);
                    return false;
                }
                if (cp == 0u) {
                    psr_problem(p, esc_pos,
                                "NUL character is not representable (NUL-terminated keys)");
                    return false;
                }
                utf8_encode(buf, cp, &n);
            } else if (e == 'U') {
                uint32_t cp = 0u;
                psr_adv(p);
                if (!read_hex_digits(p, 8u, &cp, esc_pos)) {
                    return false;
                }
                if (cp == 0u) {
                    psr_problem(p, esc_pos,
                                "NUL character is not representable (NUL-terminated keys)");
                    return false;
                }
                if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                    psr_problem(p, esc_pos, "escape \\U%08X is not a valid code point",
                                (unsigned)cp);
                    return false;
                }
                utf8_encode(buf, cp, &n);
            } else {
                psr_problem(p, esc_pos,
                            "invalid escape sequence '\\%c' in double-quoted scalar",
                            (char)e);
                return false;
            }
        }
    }
    buf[n] = '\0';
    *out = buf;
    if (out_len != NULL) {
        *out_len = n;
    }
    return true;
}
/* 单引号标量：两个单引号转义为一个单引号字符，不得跨行 */
static bool read_single_quoted(lv_psr *p, const char **out, size_t *out_len)
{
    lv_pos open_pos = psr_here(p);
    size_t capacity = p->len - p->off + 1u;
    char *buf = psr_str(p, capacity);
    size_t n = 0u;

    if (buf == NULL) {
        return false;
    }
    psr_adv(p);
    for (;;) {
        unsigned char c;
        if (psr_eof(p)) {
            psr_problem(p, open_pos,
                        "unterminated single-quoted scalar (opened at %u:%u)",
                        open_pos.line, open_pos.col);
            return false;
        }
        c = psr_cur(p);
        if (c == '\r' || c == '\n') {
            psr_problem(p, open_pos,
                        "unterminated single-quoted scalar (opened at %u:%u,"
                        " quoted scalars may not span lines)",
                        open_pos.line, open_pos.col);
            return false;
        }
        if (c == 0x27) {
            if (psr_at(p, 1u) == 0x27) {
                buf[n] = 0x27;
                n += 1u;
                psr_adv(p);
                psr_adv(p);
                continue;
            }
            psr_adv(p);
            break;
        }
        buf[n] = (char)c;
        n += 1u;
        psr_adv(p);
    }
    buf[n] = '\0';
    *out = buf;
    if (out_len != NULL) {
        *out_len = n;
    }
    return true;
}
static bool read_quoted(lv_psr *p, bool is_double, const char **out, size_t *out_len)
{
    return is_double ? read_double_quoted(p, out, out_len)
                     : read_single_quoted(p, out, out_len);
}

static lv_doc *parse_quoted_node(lv_psr *p)
{
    lv_pos pos = psr_here(p);
    const char *text = NULL;
    size_t len = 0u;
    lv_doc *node;

    if (!read_quoted(p, psr_cur(p) == '"', &text, &len)) {
        return NULL;
    }
    node = doc_new(p, NODE_SCALAR, pos);
    if (node == NULL) {
        return NULL;
    }
    node->sclass = LV_SC_STRING;
    node->text = text;
    node->text_len = len;
    return node;
}

/* ------------------------------------------------------------------ 纯量 */
/* 块状纯量：读到行尾/注释/冒号+空白之前；尾部空白剪掉 */
static lv_doc *parse_plain_scalar(lv_psr *p)
{
    lv_pos pos = psr_here(p);
    const unsigned char *start = p->s + p->off;
    size_t n = 0u;

    while (!psr_eof(p)) {
        unsigned char c = psr_cur(p);
        if (c == '\r' || c == '\n') {
            break;
        }
        if (c == '#' && n > 0u && (start[n - 1u] == ' ' || start[n - 1u] == '\t')) {
            break;
        }
        if (c == ':' && psr_sep_at(p, 1u)) {
            break;
        }
        psr_adv(p);
        n += 1u;
    }
    while (n > 0u && (start[n - 1u] == ' ' || start[n - 1u] == '\t')) {
        n -= 1u;
    }
    if (n == 0u) {
        psr_problem(p, pos, "empty scalar is not allowed here");
        return NULL;
    }
    return doc_from_plain(p, pos, (const char *)start, n);
}

/* flow 裸标量：读到逗号/右方括号/右花括号（键还读到冒号）为止；尾部空白剪掉。
 * flow 内不允许注释；不允许未加引号的冒号+空白（会产生歧义）。 */
static bool read_bare_flow(lv_psr *p, bool is_key, const char **out, size_t *out_len)
{
    size_t start = p->off;
    size_t n = 0u;
    bool prev_ws = false;

    for (;;) {
        unsigned char c;
        if (psr_eof(p)) {
            break;
        }
        c = psr_cur(p);
        if (c == '\r' || c == '\n') {
            break;
        }
        if (c == ',' || c == ']' || c == '}') {
            break;
        }
        if (is_key && c == ':') {
            break;
        }
        if (!is_key && c == ':' && byte_is_sep(psr_at(p, 1u))) {
            psr_problem(p, psr_here(p),
                        "unquoted flow scalar may not contain a colon followed by whitespace");
            return false;
        }
        if (c == '#' && (n == 0u || prev_ws)) {
            psr_problem(p, psr_here(p),
                        "comments are not supported inside flow collections at %u:%u",
                        p->line, p->col);
            return false;
        }
        if (c == '[' || c == '{') {
            psr_problem(p, psr_here(p),
                        "flow indicator '%c' is not allowed inside a plain scalar", (char)c);
            return false;
        }
        psr_adv(p);
        n += 1u;
        prev_ws = (c == ' ' || c == '\t');
    }
    while (n > 0u && (p->s[start + n - 1u] == ' ' || p->s[start + n - 1u] == '\t')) {
        n -= 1u;
    }
    if (n == 0u) {
        psr_problem(p, psr_here(p), "expected a flow scalar at %u:%u", p->line, p->col);
        return false;
    }
    *out = (const char *)(p->s + start);
    if (out_len != NULL) {
        *out_len = n;
    }
    return true;
}

/* 节点起始处的保留字/指示符显式拒绝（不静默当字符串） */
static bool reject_node_start(lv_psr *p, unsigned char c)
{
    lv_pos pos = psr_here(p);
    if (c == '&') {
        psr_problem(p, pos, "anchors are not supported");
        return false;
    }
    if (c == '*') {
        psr_problem(p, pos, "aliases are not supported");
        return false;
    }
    if (c == '!') {
        psr_problem(p, pos, "tags are not supported");
        return false;
    }
    if (c == '|' || c == '>') {
        psr_problem(p, pos, "block scalars ('%c') are not supported", (char)c);
        return false;
    }
    if (c == '@' || c == 0x60) {
        psr_problem(p, pos, "reserved indicator '%c' is not supported", (char)c);
        return false;
    }
    if (c == '?' && psr_sep_at(p, 1u)) {
        psr_problem(p, pos, "complex mapping keys ('? ') are not supported");
        return false;
    }
    if (c == ':' && psr_sep_at(p, 1u)) {
        psr_problem(p, pos, "a plain scalar may not start with a colon followed by whitespace");
        return false;
    }
    return true;
}
/* ------------------------------------------------------------------ flow */
static void skip_flow_ws(lv_psr *p)
{
    while (!psr_eof(p)) {
        unsigned char c = psr_cur(p);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            psr_adv(p);
            continue;
        }
        break;
    }
}

static lv_doc *parse_flow_map(lv_psr *p, uint32_t depth)
{
    lv_pos open_pos = psr_here(p);
    lv_doc *node;
    lv_doc_builder b;

    if (depth > LV_DOC_MAX_DEPTH) {
        psr_problem(p, open_pos,
                    "E_DEPTH_EXCEEDED: container nesting depth %u exceeds limit %u",
                    depth, LV_DOC_MAX_DEPTH);
        return NULL;
    }
    node = doc_new(p, NODE_MAP, open_pos);
    if (node == NULL) {
        return NULL;
    }
    memset(&b, 0, sizeof b);
    b.node = node;
    psr_adv(p);
    skip_flow_ws(p);
    if (psr_eof(p)) {
        psr_problem(p, open_pos, "unterminated flow mapping (opened at %u:%u)",
                    open_pos.line, open_pos.col);
        return NULL;
    }
    if (psr_cur(p) == '}') {
        psr_adv(p);
        return builder_seal(p, &b) ? node : NULL;
    }
    for (;;) {
        lv_pos key_pos;
        const char *key = NULL;
        lv_doc *value;

        skip_flow_ws(p);
        if (psr_eof(p)) {
            psr_problem(p, open_pos, "unterminated flow mapping (opened at %u:%u)",
                        open_pos.line, open_pos.col);
            return NULL;
        }
        if (psr_cur(p) == '}') {
            psr_problem(p, psr_here(p),
                        "trailing comma before close brace is not allowed");
            return NULL;
        }
        if (psr_cur(p) == '#') {
            psr_problem(p, psr_here(p),
                        "comments are not supported inside flow collections at %u:%u",
                        p->line, p->col);
            return NULL;
        }
        key_pos = psr_here(p);
        if (psr_cur(p) == '"') {
            if (!read_double_quoted(p, &key, NULL)) {
                return NULL;
            }
        } else if (psr_cur(p) == 0x27) {
            psr_problem(p, key_pos,
                        "single-quoted scalars are not supported inside flow collections");
            return NULL;
        } else {
            const char *bare = NULL;
            size_t bare_len = 0u;
            if (!reject_node_start(p, psr_cur(p))) {
                return NULL;
            }
            if (!read_bare_flow(p, true, &bare, &bare_len)) {
                return NULL;
            }
            key = psr_strdup(p, bare, bare_len);
            if (key == NULL) {
                return NULL;
            }
        }
        skip_flow_ws(p);
        if (psr_eof(p) || psr_cur(p) != ':') {
            psr_problem(p, psr_here(p),
                        "expected ':' after flow mapping key (key at %u:%u)",
                        key_pos.line, key_pos.col);
            return NULL;
        }
        psr_adv(p);
        skip_flow_ws(p);
        if (psr_eof(p) || psr_cur(p) == ',' || psr_cur(p) == '}' || psr_cur(p) == ']'
            || psr_cur(p) == '#') {
            psr_problem(p, psr_here(p),
                        "missing flow mapping value for key at %u:%u",
                        key_pos.line, key_pos.col);
            return NULL;
        }
        value = parse_flow_value(p, depth + 1u);
        if (value == NULL) {
            return NULL;
        }
        if (!builder_add(p, &b, key, key_pos, value)) {
            return NULL;
        }
        skip_flow_ws(p);
        if (psr_eof(p)) {
            psr_problem(p, open_pos, "unterminated flow mapping (opened at %u:%u)",
                        open_pos.line, open_pos.col);
            return NULL;
        }
        if (psr_cur(p) == ',') {
            psr_adv(p);
            continue;
        }
        if (psr_cur(p) == '}') {
            psr_adv(p);
            break;
        }
        if (psr_cur(p) == '#') {
            psr_problem(p, psr_here(p),
                        "comments are not supported inside flow collections at %u:%u",
                        p->line, p->col);
            return NULL;
        }
        psr_problem(p, psr_here(p),
                    "expected a comma or close brace in flow mapping at %u:%u",
                    p->line, p->col);
        return NULL;
    }
    return builder_seal(p, &b) ? node : NULL;
}
static lv_doc *parse_flow_seq(lv_psr *p, uint32_t depth)
{
    lv_pos open_pos = psr_here(p);
    lv_doc *node;
    lv_doc_builder b;

    if (depth > LV_DOC_MAX_DEPTH) {
        psr_problem(p, open_pos,
                    "E_DEPTH_EXCEEDED: container nesting depth %u exceeds limit %u",
                    depth, LV_DOC_MAX_DEPTH);
        return NULL;
    }
    node = doc_new(p, NODE_SEQ, open_pos);
    if (node == NULL) {
        return NULL;
    }
    memset(&b, 0, sizeof b);
    b.node = node;
    psr_adv(p);
    skip_flow_ws(p);
    if (psr_eof(p)) {
        psr_problem(p, open_pos, "unterminated flow sequence (opened at %u:%u)",
                    open_pos.line, open_pos.col);
        return NULL;
    }
    if (psr_cur(p) == ']') {
        psr_adv(p);
        return builder_seal(p, &b) ? node : NULL;
    }
    for (;;) {
        lv_doc *value;
        lv_pos item_pos;

        skip_flow_ws(p);
        if (psr_eof(p)) {
            psr_problem(p, open_pos, "unterminated flow sequence (opened at %u:%u)",
                        open_pos.line, open_pos.col);
            return NULL;
        }
        if (psr_cur(p) == ']') {
            psr_problem(p, psr_here(p),
                        "trailing comma before close bracket is not allowed");
            return NULL;
        }
        if (psr_cur(p) == '#') {
            psr_problem(p, psr_here(p),
                        "comments are not supported inside flow collections at %u:%u",
                        p->line, p->col);
            return NULL;
        }
        item_pos = psr_here(p);
        value = parse_flow_value(p, depth + 1u);
        if (value == NULL) {
            return NULL;
        }
        if (!builder_add(p, &b, NULL, item_pos, value)) {
            return NULL;
        }
        skip_flow_ws(p);
        if (psr_eof(p)) {
            psr_problem(p, open_pos, "unterminated flow sequence (opened at %u:%u)",
                        open_pos.line, open_pos.col);
            return NULL;
        }
        if (psr_cur(p) == ',') {
            psr_adv(p);
            continue;
        }
        if (psr_cur(p) == ']') {
            psr_adv(p);
            break;
        }
        if (psr_cur(p) == '#') {
            psr_problem(p, psr_here(p),
                        "comments are not supported inside flow collections at %u:%u",
                        p->line, p->col);
            return NULL;
        }
        psr_problem(p, psr_here(p),
                    "expected a comma or close bracket in flow sequence at %u:%u",
                    p->line, p->col);
        return NULL;
    }
    return builder_seal(p, &b) ? node : NULL;
}

static lv_doc *parse_flow_value(lv_psr *p, uint32_t depth)
{
    lv_pos pos;
    unsigned char c;

    skip_flow_ws(p);
    if (psr_eof(p)) {
        psr_problem(p, psr_here(p), "unexpected end of input inside a flow collection");
        return NULL;
    }
    pos = psr_here(p);
    c = psr_cur(p);
    if (c == '{') {
        return parse_flow_map(p, depth);
    }
    if (c == '[') {
        return parse_flow_seq(p, depth);
    }
    if (c == '"') {
        return parse_quoted_node(p);
    }
    if (c == 0x27) {
        psr_problem(p, pos, "single-quoted scalars are not supported inside flow collections");
        return NULL;
    }
    if (c == '#') {
        psr_problem(p, pos, "comments are not supported inside flow collections at %u:%u",
                    pos.line, pos.col);
        return NULL;
    }
    if (c == '-' && psr_sep_at(p, 1u)) {
        psr_problem(p, pos, "block sequence indicator is not allowed inside flow collections");
        return NULL;
    }
    if (c == ':' && psr_sep_at(p, 1u)) {
        psr_problem(p, pos, "a flow scalar may not start with a colon followed by whitespace");
        return NULL;
    }
    if (!reject_node_start(p, c)) {
        return NULL;
    }
    {
        const char *bare = NULL;
        size_t bare_len = 0u;
        if (!read_bare_flow(p, false, &bare, &bare_len)) {
            return NULL;
        }
        return doc_from_plain(p, pos, bare, bare_len);
    }
}
/* ------------------------------------------------------------------ 块状解析 */
/* 值在下一行（或多个下一行）：pending 行缩进必须大于键缩进，本函数据此解析 */
static lv_doc *parse_nested_node(lv_psr *p, uint32_t depth)
{
    uint32_t indent;
    unsigned char c;

    if (p->err != TRI_LEGAL || !p->has_pending) {
        return NULL;
    }
    indent = p->pend_indent;
    c = psr_cur(p);
    if (c == '{' || c == '[') {
        lv_doc *node;
        (void)take_pending(p, NULL);
        node = parse_flow_value(p, depth);
        if (node == NULL) {
            return NULL;
        }
        return finish_line(p, "a flow value") ? node : NULL;
    }
    if (c == '"' || c == 0x27) {
        lv_doc *node;
        (void)take_pending(p, NULL);
        node = parse_quoted_node(p);
        if (node == NULL) {
            return NULL;
        }
        return finish_line(p, "a quoted scalar") ? node : NULL;
    }
    if (c == '-' && psr_sep_at(p, 1u)) {
        return parse_block_seq(p, indent, depth);
    }
    if (!reject_node_start(p, c)) {
        return NULL;
    }
    if (looks_like_map_entry(p)) {
        return parse_block_map(p, indent, depth);
    }
    {
        lv_doc *node;
        (void)take_pending(p, NULL);
        node = parse_plain_scalar(p);
        if (node == NULL) {
            return NULL;
        }
        return finish_line(p, "a scalar value") ? node : NULL;
    }
}

static lv_doc *parse_inline_node(lv_psr *p, uint32_t depth)
{
    lv_pos pos = psr_here(p);
    unsigned char c = psr_cur(p);

    if (c == '"' || c == 0x27) {
        return parse_quoted_node(p);
    }
    if (c == '{') {
        return parse_flow_map(p, depth);
    }
    if (c == '[') {
        return parse_flow_seq(p, depth);
    }
    if (c == '&' || c == '*' || c == '!' || c == '|' || c == '>' || c == '@' || c == 0x60) {
        (void)reject_node_start(p, c);
        return NULL;
    }
    if (c == '?' && psr_sep_at(p, 1u)) {
        (void)reject_node_start(p, c);
        return NULL;
    }
    if (c == ':' && psr_sep_at(p, 1u)) {
        (void)reject_node_start(p, c);
        return NULL;
    }
    if (c == '-' && psr_sep_at(p, 1u)) {
        psr_problem(p, pos,
                    "a block sequence entry must start on its own line,"
                    " not as an inline mapping value");
        return NULL;
    }
    return parse_plain_scalar(p);
}

/* 冒号之后的值：同一行的 inline 值，或下一行更深缩进的嵌套节点，或隐式空值 */
static lv_doc *parse_value_after_colon(lv_psr *p, uint32_t key_indent, uint32_t value_depth)
{
    lv_doc *value;

    while (!psr_eof(p) && psr_cur(p) == ' ') {
        psr_adv(p);
    }
    if (!psr_eof(p) && psr_cur(p) == '\t') {
        psr_problem(p, psr_here(p),
                    "tab character at %u:%u is not allowed as a separator or indentation",
                    p->line, p->col);
        return NULL;
    }
    if (psr_eof(p) || psr_cur(p) == '\r' || psr_cur(p) == '\n' || psr_cur(p) == '#') {
        lv_pos value_pos = psr_here(p);
        if (!finish_line(p, "a mapping value")) {
            return NULL;
        }
        if (!p->has_pending) {
            if (!scan_line(p)) {
                return p->err == TRI_LEGAL ? doc_null(p, value_pos) : NULL;
            }
        }
        if (p->has_pending && p->pend_indent > key_indent) {
            return parse_nested_node(p, value_depth);
        }
        return doc_null(p, value_pos);
    }
    value = parse_inline_node(p, value_depth);
    if (value == NULL) {
        return NULL;
    }
    return finish_line(p, "a mapping value") ? value : NULL;
}

/* 一条 map 条目：键 + 冒号 + 值；把 (键,值) 追加到构建器 */
static bool parse_map_entry(lv_psr *p, uint32_t map_indent, uint32_t value_depth,
                            lv_doc_builder *b)
{
    lv_pos key_pos = psr_here(p);
    const char *key = NULL;
    unsigned char c = psr_cur(p);

    if (c == '"' || c == 0x27) {
        if (!read_quoted(p, c == '"', &key, NULL)) {
            return false;
        }
        while (!psr_eof(p) && psr_cur(p) == ' ') {
            psr_adv(p);
        }
        if (!psr_eof(p) && psr_cur(p) == '\t') {
            psr_problem(p, psr_here(p),
                        "tab character at %u:%u is not allowed as a separator",
                        p->line, p->col);
            return false;
        }
        if (psr_eof(p) || psr_cur(p) != ':') {
            psr_problem(p, psr_here(p),
                        "expected a colon after quoted mapping key at %u:%u",
                        key_pos.line, key_pos.col);
            return false;
        }
    } else {
        const unsigned char *start = p->s + p->off;
        size_t n = 0u;
        char *copy;
        if (!reject_node_start(p, c)) {
            return false;
        }
        for (;;) {
            if (psr_eof(p)) {
                psr_problem(p, key_pos,
                            "expected a colon after mapping key at %u:%u",
                            key_pos.line, key_pos.col);
                return false;
            }
            c = psr_cur(p);
            if (c == '\r' || c == '\n') {
                psr_problem(p, key_pos,
                            "expected a colon after mapping key at %u:%u",
                            key_pos.line, key_pos.col);
                return false;
            }
            if (c == '#' && n > 0u && (start[n - 1u] == ' ' || start[n - 1u] == '\t')) {
                psr_problem(p, key_pos,
                            "expected a colon before comment after mapping key at %u:%u",
                            key_pos.line, key_pos.col);
                return false;
            }
            if (c == ':' && psr_sep_at(p, 1u)) {
                break;
            }
            psr_adv(p);
            n += 1u;
        }
        while (n > 0u && (start[n - 1u] == ' ' || start[n - 1u] == '\t')) {
            n -= 1u;
        }
        if (n == 0u) {
            psr_problem(p, key_pos, "empty mapping key at %u:%u",
                        key_pos.line, key_pos.col);
            return false;
        }
        copy = psr_strdup(p, (const char *)start, n);
        if (copy == NULL) {
            return false;
        }
        key = copy;
    }
    psr_adv(p);
    {
        lv_doc *value = parse_value_after_colon(p, map_indent, value_depth);
        if (value == NULL) {
            return false;
        }
        return builder_add(p, b, key, key_pos, value);
    }
}
static lv_doc *parse_block_map(lv_psr *p, uint32_t indent, uint32_t depth)
{
    lv_doc *node;
    lv_doc_builder b;
    lv_pos first_pos;

    if (p->err != TRI_LEGAL) {
        return NULL;
    }
    if (depth > LV_DOC_MAX_DEPTH) {
        psr_problem(p, p->has_pending ? p->pend_pos : psr_here(p),
                    "E_DEPTH_EXCEEDED: container nesting depth %u exceeds limit %u",
                    depth, LV_DOC_MAX_DEPTH);
        return NULL;
    }
    if (!p->has_pending) {
        psr_undecidable(p, psr_here(p),
                        "internal parser error: block mapping requires a pending line");
        return NULL;
    }
    first_pos = p->pend_pos;
    node = doc_new(p, NODE_MAP, first_pos);
    if (node == NULL) {
        return NULL;
    }
    memset(&b, 0, sizeof b);
    b.node = node;
    (void)take_pending(p, NULL);
    /* 第一条条目就在已扫描的 pending 行上，游标停在键首 */
    if (!parse_map_entry(p, indent, depth + 1u, &b)) {
        return NULL;
    }
    for (;;) {
        if (!p->has_pending) {
            if (!scan_line(p)) {
                break;
            }
        }
        if (p->pend_indent < indent) {
            break;
        }
        if (p->pend_indent > indent) {
            psr_problem(p, p->pend_pos,
                        "inconsistent indentation at %u:%u: expected column %u"
                        " matching first entry at %u:%u, got column %u",
                        p->pend_pos.line, p->pend_pos.col, indent + 1u,
                        first_pos.line, first_pos.col, p->pend_indent + 1u);
            return NULL;
        }
        (void)take_pending(p, NULL);
        if (!parse_map_entry(p, indent, depth + 1u, &b)) {
            return NULL;
        }
    }
    if (p->err != TRI_LEGAL) {
        return NULL;
    }
    return builder_seal(p, &b) ? node : NULL;
}

static lv_doc *parse_block_seq(lv_psr *p, uint32_t indent, uint32_t depth)
{
    lv_doc *node;
    lv_doc_builder b;
    lv_pos first_pos;

    if (p->err != TRI_LEGAL) {
        return NULL;
    }
    if (depth > LV_DOC_MAX_DEPTH) {
        psr_problem(p, p->has_pending ? p->pend_pos : psr_here(p),
                    "E_DEPTH_EXCEEDED: container nesting depth %u exceeds limit %u",
                    depth, LV_DOC_MAX_DEPTH);
        return NULL;
    }
    if (!p->has_pending) {
        psr_undecidable(p, psr_here(p),
                        "internal parser error: block sequence requires a pending line");
        return NULL;
    }
    first_pos = p->pend_pos;
    node = doc_new(p, NODE_SEQ, first_pos);
    if (node == NULL) {
        return NULL;
    }
    memset(&b, 0, sizeof b);
    b.node = node;
    (void)take_pending(p, NULL);
    /* 第一条条目就在已扫描的 pending 行上，游标停在 dash 处 */
    if (!parse_seq_item(p, indent, depth + 1u, &b)) {
        return NULL;
    }
    for (;;) {
        if (!p->has_pending) {
            if (!scan_line(p)) {
                break;
            }
        }
        if (p->pend_indent < indent) {
            break;
        }
        if (p->pend_indent > indent) {
            psr_problem(p, p->pend_pos,
                        "inconsistent indentation at %u:%u: expected column %u"
                        " matching first item at %u:%u, got column %u",
                        p->pend_pos.line, p->pend_pos.col, indent + 1u,
                        first_pos.line, first_pos.col, p->pend_indent + 1u);
            return NULL;
        }
        (void)take_pending(p, NULL);
        if (!parse_seq_item(p, indent, depth + 1u, &b)) {
            return NULL;
        }
    }
    if (p->err != TRI_LEGAL) {
        return NULL;
    }
    return builder_seal(p, &b) ? node : NULL;
}

/* 一条序列条目；value_depth 为该条目值的容器深度（若它会成为容器） */
static bool parse_seq_item(lv_psr *p, uint32_t seq_indent, uint32_t value_depth,
                           lv_doc_builder *b)
{
    lv_pos dash_pos = psr_here(p);
    lv_doc *value = NULL;
    unsigned char c;

    if (psr_cur(p) != '-') {
        psr_problem(p, dash_pos, "expected a sequence item starting with dash");
        return false;
    }
    psr_adv(p);
    while (!psr_eof(p) && psr_cur(p) == ' ') {
        psr_adv(p);
    }
    if (!psr_eof(p) && psr_cur(p) == '\t') {
        psr_problem(p, psr_here(p),
                    "tab character at %u:%u is not allowed as a separator or indentation",
                    p->line, p->col);
        return false;
    }
    if (psr_eof(p) || psr_cur(p) == '\r' || psr_cur(p) == '\n' || psr_cur(p) == '#') {
        lv_pos value_pos = psr_here(p);
        if (!finish_line(p, "a sequence item")) {
            return false;
        }
        if (!p->has_pending) {
            if (!scan_line(p)) {
                value = (p->err == TRI_LEGAL) ? doc_null(p, value_pos) : NULL;
                if (value == NULL) {
                    return false;
                }
                return builder_add(p, b, NULL, dash_pos, value);
            }
        }
        if (p->has_pending && p->pend_indent > seq_indent) {
            value = parse_nested_node(p, value_depth);
            if (value == NULL) {
                return false;
            }
            return builder_add(p, b, NULL, dash_pos, value);
        }
        value = doc_null(p, value_pos);
        if (value == NULL) {
            return false;
        }
        return builder_add(p, b, NULL, dash_pos, value);
    }
    c = psr_cur(p);
    if (c == '-' && psr_sep_at(p, 1u)) {
        uint32_t content_indent = p->col - 1u;
        p->has_pending = true;
        p->pend_indent = content_indent;
        p->pend_pos = psr_here(p);
        value = parse_block_seq(p, content_indent, value_depth);
        if (value == NULL) {
            return false;
        }
        return builder_add(p, b, NULL, dash_pos, value);
    }
    if (looks_like_map_entry(p)) {
        uint32_t content_indent = p->col - 1u;
        p->has_pending = true;
        p->pend_indent = content_indent;
        p->pend_pos = psr_here(p);
        value = parse_block_map(p, content_indent, value_depth);
        if (value == NULL) {
            return false;
        }
        return builder_add(p, b, NULL, dash_pos, value);
    }
    value = parse_inline_node(p, value_depth);
    if (value == NULL) {
        return false;
    }
    if (!finish_line(p, "a sequence item")) {
        return false;
    }
    return builder_add(p, b, NULL, dash_pos, value);
}
/* ------------------------------------------------------------------ 文档入口 */
static bool finish_document_tail(lv_psr *p)
{
    if (!finish_line(p, "the document root")) {
        return false;
    }
    if (scan_line(p)) {
        psr_problem(p, p->pend_pos,
                    "unexpected content at %u:%u: exactly one root node is expected"
                    " (multi-line scalars are not supported)",
                    p->pend_pos.line, p->pend_pos.col);
        return false;
    }
    return p->err == TRI_LEGAL;
}

static lv_doc *parse_document(lv_psr *p)
{
    lv_doc *root;
    unsigned char c;

    if (!scan_line(p)) {
        if (p->err != TRI_LEGAL) {
            return NULL;
        }
        return doc_null(p, psr_here(p)); /* 空文档 / 只有注释：根为 null */
    }
    c = psr_cur(p);
    if (c == '{' || c == '[') {
        (void)take_pending(p, NULL);
        root = parse_flow_value(p, 1u);
        if (root == NULL) {
            return NULL;
        }
        return finish_document_tail(p) ? root : NULL;
    }
    if (c == '-' && psr_sep_at(p, 1u)) {
        uint32_t indent = p->pend_indent;
        root = parse_block_seq(p, indent, 1u);
        if (root == NULL) {
            return NULL;
        }
        return finish_document_tail(p) ? root : NULL;
    }
    if (looks_like_map_entry(p)) {
        uint32_t indent = p->pend_indent;
        root = parse_block_map(p, indent, 1u);
        if (root == NULL) {
            return NULL;
        }
        return finish_document_tail(p) ? root : NULL;
    }
    (void)take_pending(p, NULL);
    root = parse_inline_node(p, 1u);
    if (root == NULL) {
        return NULL;
    }
    return finish_document_tail(p) ? root : NULL;
}

/* ------------------------------------------------------------------ 公共 API */
lv_tri lv_doc_parse(lv_arena *a, const char *text, size_t len,
                    lv_doc **out, lv_pos *pos, const char **msg)
{
    lv_psr p;
    lv_tri pre;
    lv_pos bad;
    const char *pre_msg = NULL;
    lv_doc *root;

    if (pos != NULL) {
        pos->line = 0u;
        pos->col = 0u;
    }
    if (msg != NULL) {
        *msg = NULL;
    }
    if (out == NULL) {
        if (msg != NULL) {
            *msg = "invalid argument: out must be non-NULL";
        }
        return TRI_UNDECIDABLE;
    }
    *out = NULL;
    if (a == NULL || text == NULL) {
        if (msg != NULL) {
            *msg = "invalid argument: arena and text must be non-NULL";
        }
        return TRI_UNDECIDABLE;
    }

    pre = precheck_input((const unsigned char *)text, len, &bad, &pre_msg);
    if (pre != TRI_LEGAL) {
        if (pos != NULL) {
            *pos = bad;
        }
        if (msg != NULL) {
            *msg = pre_msg;
        }
        return pre;
    }

    memset(&p, 0, sizeof p);
    p.s = (const unsigned char *)text;
    p.len = len;
    p.line = 1u;
    p.col = 1u;
    p.a = a;
    p.err = TRI_LEGAL;
    if (len >= 3u && p.s[0] == 0xEFu && p.s[1] == 0xBBu && p.s[2] == 0xBFu) {
        p.off = 3u; /* 跳过 UTF-8 BOM，首字符位置仍为 1:1 */
    }

    root = parse_document(&p);
    if (root == NULL) {
        if (p.err == TRI_LEGAL) {
            p.err = TRI_UNDECIDABLE;
            p.err_pos = psr_here(&p);
            p.msg = "parser stopped without a diagnostic (internal)";
        }
        if (pos != NULL) {
            *pos = p.err_pos;
        }
        if (msg != NULL) {
            *msg = p.msg != NULL ? p.msg : "parse failed";
        }
        return p.err;
    }
    *out = root;
    return TRI_LEGAL;
}

const lv_doc *lv_doc_root(const lv_doc *d)
{
    return d;
}

const lv_doc *lv_doc_get(const lv_doc *node, const char *key)
{
    uint32_t i;
    if (node == NULL || key == NULL || node->kind != NODE_MAP) {
        return NULL;
    }
    for (i = 0u; i < node->count; i++) {
        if (node->key[i] != NULL && strcmp(node->key[i], key) == 0) {
            return node->child[i];
        }
    }
    return NULL;
}

const lv_doc *lv_doc_at(const lv_doc *node, uint32_t index)
{
    if (node == NULL || node->kind != NODE_SEQ || index >= node->count) {
        return NULL;
    }
    return node->child[index];
}

uint32_t lv_doc_count(const lv_doc *node)
{
    if (node == NULL) {
        return 0u;
    }
    if (node->kind != NODE_MAP && node->kind != NODE_SEQ) {
        return 0u;
    }
    return node->count;
}

const char *lv_doc_key_at(const lv_doc *node, uint32_t i)
{
    if (node == NULL || node->kind != NODE_MAP || node->key == NULL || i >= node->count) {
        return NULL;
    }
    return node->key[i];
}

lv_node_kind lv_doc_kind(const lv_doc *node)
{
    return node != NULL ? node->kind : NODE_NULL;
}

lv_pos lv_doc_pos(const lv_doc *node)
{
    lv_pos pos;
    if (node != NULL) {
        return node->pos;
    }
    pos.line = 0u;
    pos.col = 0u;
    return pos;
}

bool lv_doc_as_str(const lv_doc *node, const char **out, size_t *len)
{
    if (node == NULL || out == NULL || len == NULL) {
        return false;
    }
    if (node->kind != NODE_SCALAR || node->sclass != LV_SC_STRING) {
        return false;
    }
    *out = node->text;
    *len = node->text_len;
    return true;
}

bool lv_doc_as_u64(const lv_doc *node, uint64_t *out)
{
    if (node == NULL || out == NULL) {
        return false;
    }
    if (node->kind != NODE_SCALAR || node->sclass != LV_SC_U64) {
        return false;
    }
    *out = node->u64;
    return true;
}

bool lv_doc_as_bool(const lv_doc *node, bool *out)
{
    if (node == NULL || out == NULL) {
        return false;
    }
    if (node->kind != NODE_SCALAR || node->sclass != LV_SC_BOOL) {
        return false;
    }
    *out = node->bval;
    return true;
}









