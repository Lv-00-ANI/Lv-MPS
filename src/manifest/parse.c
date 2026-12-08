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
/*__SPLIT_2__*/

