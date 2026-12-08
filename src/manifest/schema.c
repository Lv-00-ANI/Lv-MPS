/* src/manifest/schema.c -- B2-b 清单 Schema 校验器（规格 §11.3 / §11.4 / §11.5 / §11.7 / §13.0）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 三态与记账：
 *   - 每条规则恰好产生一条 lv_report 记录（pass / fail / unknown），
 *     checked == passes + failures + unknowns（I-R3，由 kernel/report.c 维护）。
 *   - 结果 verdict 由 lv_report_project 投影：失败非空 -> PROBLEM；
 *     否则未知非空 -> UNDECIDABLE；否则 LEGAL（§13.0）。失败吸收未知只在投影时发生。
 *   - 「无法判定」不得降格：语境缺失、规格未列全的取值、未列字段一律记 UNKNOWN。
 *
 * 判定输入是「清单 + 语境」（D-007，见 tests/fixtures/context.md 的 CTX-1）：
 *   - 引用类检查（requires_modules / implements / requires）离不开语境；
 *   - 语境对应域为空（模块集为空 / 协议集为空）时，存在性与版本兼容记 UNKNOWN；
 *   - 形态类检查（大小写、版本段数、哈希形态等）不依赖语境，照常判定。
 *
 * 规格未给违反码的检查（如 protocols 基数、协议版本段数、只带别名缺内容地址的
 * 内容形态等）仍然给结论，但 code 为 NULL —— 不发明规格没有的码。
 *
 * 无动态分配：校验器不调用 malloc，语境从传入 arena 分配；热路径零系统调用（§1.2）。
 */
#include "schema.h"

#include <string.h>

/* ------------------------------------------------------------------ 常数 */
#define LV_CTX_INITIAL_CAP   4u
#define LV_HASH_HEX_LEN      64u
#define LV_CONTENT_PREFIX    "content:"
#define LV_CONTENT_PREFIX_N  8u
#define LV_SEG_LIMIT         1000000u  /* §11.5 单段上限 */
#define LV_VERSION_MAX_SEG   3u        /* §11.5 最大段数 */
#define LV_ID_MAX_LEN        64u       /* §11.4 键 1：id <= 64 字符 */
#define LV_REALM_MAX_LEN     32u       /* §11.4 键 9：realm <= 32 字符 */
#define LV_PROTO_MAX_COUNT   64u       /* §11.3 protocols 基数 0-64 */
#define LV_LIST_WORK_LIMIT   256u      /* 重复/交叉检查的可判定规模上限（超出记 UNKNOWN） */

/* ------------------------------------------------------------------ 基础字符 */
static bool ch_lower(char c)
{
    return c >= 'a' && c <= 'z';
}

static bool ch_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool ch_ident_tail(char c)
{
    return ch_lower(c) || ch_digit(c) || c == '_';
}

/* 小写标识：^[a-z][a-z0-9_]*$（§11.3 module / §11.4 id；§11.5 命名空间与成员同形） */
static bool text_ident(const char *s, size_t n)
{
    size_t i;

    if (s == NULL || n == 0u || !ch_lower(s[0])) {
        return false;
    }
    for (i = 1u; i < n; ++i) {
        if (!ch_ident_tail(s[i])) {
            return false;
        }
    }
    return true;
}

static bool text_eq(const char *a, size_t alen, const char *b, size_t blen)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    return alen == blen && (alen == 0u || memcmp(a, b, alen) == 0);
}

/* 64 位小写十六进制（§11.4 键 18 interface_hash / §11.5 content_hash） */
static bool text_hex64_lower(const char *s, size_t n)
{
    size_t i;

    if (s == NULL || n != (size_t)LV_HASH_HEX_LEN) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        if (!(ch_digit(s[i]) || (s[i] >= 'a' && s[i] <= 'f'))) {
            return false;
        }
    }
    return true;
}

/* 内容地址：content:<64 位小写十六进制>（§5.6 / §11.5） */
static bool text_content_addr(const char *s, size_t n)
{
    if (s == NULL || n != (size_t)(LV_CONTENT_PREFIX_N + LV_HASH_HEX_LEN)) {
        return false;
    }
    if (memcmp(s, LV_CONTENT_PREFIX, LV_CONTENT_PREFIX_N) != 0) {
        return false;
    }
    return text_hex64_lower(s + LV_CONTENT_PREFIX_N, LV_HASH_HEX_LEN);
}

/* ------------------------------------------------------------------ 版本 */
typedef struct {
    uint32_t seg[LV_VERSION_MAX_SEG];  /* 1-3 段；wildcard 时为 0 段 */
    uint32_t nseg;
    bool     wildcard;                 /* 仅协议引用允许的显式通配 '*'（§11.5） */
} lv_ver;

/* 纯数字点分，1-3 段，每段 <= 1000000。 */
static bool parse_version_text(const char *s, size_t len, lv_ver *out)
{
    size_t i = 0u;
    uint32_t nseg = 0u;

    if (s == NULL || len == 0u) {
        return false;
    }
    out->wildcard = false;
    while (i < len) {
        size_t start = i;
        uint64_t v = 0u;

        if (nseg >= LV_VERSION_MAX_SEG) {
            return false;
        }
        while (i < len && ch_digit(s[i])) {
            v = v * 10u + (uint64_t)(s[i] - '0');
            if (v > (uint64_t)LV_SEG_LIMIT) {
                return false;
            }
            i += 1u;
        }
        if (i == start) {
            return false;  /* 空段（如 "1..2" / ".1" / "1."） */
        }
        out->seg[nseg] = (uint32_t)v;
        nseg += 1u;
        if (i < len) {
            if (s[i] != '.') {
                return false;
            }
            i += 1u;
            if (i == len) {
                return false;  /* 尾点 */
            }
        }
    }
    if (nseg == 0u) {
        return false;
    }
    out->nseg = nseg;
    return true;
}

static bool parse_version_node(const lv_doc *node, lv_ver *out)
{
    const char *s = NULL;
    size_t len = 0u;
    uint64_t u = 0u;

    if (node == NULL) {
        return false;
    }
    if (lv_doc_as_str(node, &s, &len)) {
        return parse_version_text(s, len, out);
    }
    /* 纯数字单段会被解析器分类为 u64（如 version: 1）；等价于单段版本。 */
    if (lv_doc_as_u64(node, &u)) {
        if (u > (uint64_t)LV_SEG_LIMIT) {
            return false;
        }
        out->seg[0] = (uint32_t)u;
        out->seg[1] = 0u;
        out->seg[2] = 0u;
        out->nseg = 1u;
        out->wildcard = false;
        return true;
    }
    return false;
}

static uint32_t ver_seg(const lv_ver *v, uint32_t i)
{
    return i < v->nseg ? v->seg[i] : 0u;
}

static bool ver_equal(const lv_ver *a, const lv_ver *b)
{
    return ver_seg(a, 0u) == ver_seg(b, 0u)
        && ver_seg(a, 1u) == ver_seg(b, 1u)
        && ver_seg(a, 2u) == ver_seg(b, 2u);
}

/* ------------------------------------------------------------------ 协议引用 */
typedef struct {
    const char *base;      /* 指向文档文本或语境字符串（不拥有） */
    size_t      base_len;
    lv_ver      ver;       /* 省略版本时 = 1.0（§11.5：默认值不是通配） */
} lv_ref;

/* 别名 <命名空间>.<成员>：恰好一个点，两段都是小写标识。 */
static bool parse_alias(const char *s, size_t n)
{
    size_t dot = n;
    size_t i;

    for (i = 0u; i < n; ++i) {
        if (s[i] == '.') {
            if (dot != n) {
                return false;  /* 多于一个点 */
            }
            dot = i;
        }
    }
    if (dot == n || dot == 0u || dot + 1u == n) {
        return false;
    }
    return text_ident(s, dot) && text_ident(s + dot + 1u, n - dot - 1u);
}

/* 引用 id：<ns>.<member>[@<主>[.<次>[.<修订>]]]；版本缺省 = 1.0；'@*' = 唯一显式通配。 */
static bool parse_ref_text(const char *s, size_t len, lv_ref *out)
{
    size_t at = len;
    size_t i;

    if (s == NULL || len == 0u) {
        return false;
    }
    for (i = 0u; i < len; ++i) {
        if (s[i] == '@') {
            at = i;
            break;
        }
    }
    if (!parse_alias(s, at)) {
        return false;
    }
    out->base = s;
    out->base_len = at;
    out->ver.wildcard = false;
    out->ver.nseg = 2u;
    out->ver.seg[0] = 1u;   /* 省版本默认 1.0（§11.5） */
    out->ver.seg[1] = 0u;
    out->ver.seg[2] = 0u;
    if (at == len) {
        return true;
    }
    if (len - at - 1u == 1u && s[at + 1u] == '*') {
        out->ver.wildcard = true;
        out->ver.nseg = 0u;
        return true;
    }
    return parse_version_text(s + at + 1u, len - at - 1u, &out->ver);
}

static bool parse_ref_node(const lv_doc *node, lv_ref *out)
{
    const char *s = NULL;
    size_t len = 0u;

    return lv_doc_as_str(node, &s, &len) && parse_ref_text(s, len, out);
}

/* 同一引用（用于重复检查）：别名与版本都相同；通配只与通配相同。 */
static bool ref_same_ref(const lv_ref *a, const lv_ref *b)
{
    if (!text_eq(a->base, a->base_len, b->base, b->base_len)) {
        return false;
    }
    if (a->ver.wildcard || b->ver.wildcard) {
        return a->ver.wildcard && b->ver.wildcard;
    }
    return ver_equal(&a->ver, &b->ver);
}

/* 「requires 引用自身 implements 的协议」：通配覆盖任一实现版本（G15 的解释）。 */
static bool ref_covers(const lv_ref *req, const lv_ref *impl)
{
    if (!text_eq(req->base, req->base_len, impl->base, impl->base_len)) {
        return false;
    }
    if (req->ver.wildcard || impl->ver.wildcard) {
        return true;
    }
    return ver_equal(&req->ver, &impl->ver);
}

/* ------------------------------------------------------------------ 语境 */
typedef struct {
    const char *id;       /* 原样字符串（arena 内） */
    const char *content;  /* 原样字符串（arena 内） */
    const char *base;     /* 别名部分（arena 内拷贝） */
    size_t      base_len;
    uint32_t    major;
    uint32_t    minor;
} lv_ctx_proto;

struct lv_ctx {
    lv_arena      *arena;
    uint32_t       module_count;
    uint32_t       module_cap;
    const char   **modules;
    uint32_t       protocol_count;
    uint32_t       protocol_cap;
    lv_ctx_proto  *protocols;
};

static bool ctx_grow_modules(lv_ctx *c)
{
    uint32_t cap;
    const char **arr;

    if (c->module_cap > (UINT32_MAX / 2u)) {
        return false;
    }
    cap = c->module_cap == 0u ? LV_CTX_INITIAL_CAP : c->module_cap * 2u;
    arr = (const char **)lv_arena_alloc(c->arena, (size_t)cap * sizeof *arr, 8u);
    if (arr == NULL) {
        return false;
    }
    if (c->module_count > 0u) {
        memcpy(arr, c->modules, (size_t)c->module_count * sizeof *arr);
    }
    c->modules = arr;
    c->module_cap = cap;
    return true;
}

static bool ctx_grow_protocols(lv_ctx *c)
{
    uint32_t cap;
    lv_ctx_proto *arr;

    if (c->protocol_cap > (UINT32_MAX / 2u)) {
        return false;
    }
    cap = c->protocol_cap == 0u ? LV_CTX_INITIAL_CAP : c->protocol_cap * 2u;
    arr = (lv_ctx_proto *)lv_arena_alloc(c->arena, (size_t)cap * sizeof *arr, 8u);
    if (arr == NULL) {
        return false;
    }
    if (c->protocol_count > 0u) {
        memcpy(arr, c->protocols, (size_t)c->protocol_count * sizeof *arr);
    }
    c->protocols = arr;
    c->protocol_cap = cap;
    return true;
}

lv_ctx *lv_ctx_create(lv_arena *a)
{
    lv_ctx *c;

    if (a == NULL) {
        return NULL;
    }
    c = (lv_ctx *)lv_arena_alloc(a, sizeof *c, 8u);
    if (c == NULL) {
        return NULL;
    }
    memset(c, 0, sizeof *c);
    c->arena = a;
    return c;
}

lv_err lv_ctx_add_module(lv_ctx *c, const char *name)
{
    char *copy;
    size_t n;
    uint32_t i;

    if (c == NULL || name == NULL) {
        return E_INTERNAL;
    }
    n = strlen(name);
    if (!text_ident(name, n)) {
        return E_INTERNAL;  /* 语境自身必须自洽（README 验收步骤 1） */
    }
    for (i = 0u; i < c->module_count; ++i) {
        if (text_eq(c->modules[i], strlen(c->modules[i]), name, n)) {
            return LV_OK;   /* 集合语义：重复追加不报错 */
        }
    }
    if (c->module_count == c->module_cap && !ctx_grow_modules(c)) {
        return E_ARENA_FULL;
    }
    copy = (char *)lv_arena_alloc(c->arena, n + 1u, 1u);
    if (copy == NULL) {
        return E_ARENA_FULL;
    }
    memcpy(copy, name, n);
    copy[n] = '\0';
    c->modules[c->module_count] = copy;
    c->module_count += 1u;
    return LV_OK;
}

lv_err lv_ctx_add_protocol(lv_ctx *c, const char *id, const char *content)
{
    lv_ref r;
    char *id_copy;
    char *base_copy;
    char *content_copy;
    size_t id_len;
    size_t content_len;
    size_t base_len;
    uint32_t i;

    if (c == NULL || id == NULL || content == NULL) {
        return E_INTERNAL;
    }
    id_len = strlen(id);
    content_len = strlen(content);
    if (!parse_ref_text(id, id_len, &r) || r.ver.wildcard) {
        return E_INTERNAL;
    }
    if (!text_content_addr(content, content_len)) {
        return E_INTERNAL;
    }
    for (i = 0u; i < c->protocol_count; ++i) {
        lv_ref old;
        if (!parse_ref_text(c->protocols[i].id, strlen(c->protocols[i].id), &old)) {
            continue;
        }
        if (ref_same_ref(&r, &old)) {
            return LV_OK;   /* 集合语义 */
        }
    }
    if (c->protocol_count == c->protocol_cap && !ctx_grow_protocols(c)) {
        return E_ARENA_FULL;
    }
    base_len = r.base_len;
    id_copy = (char *)lv_arena_alloc(c->arena, id_len + 1u, 1u);
    base_copy = (char *)lv_arena_alloc(c->arena, base_len + 1u, 1u);
    content_copy = (char *)lv_arena_alloc(c->arena, content_len + 1u, 1u);
    if (id_copy == NULL || base_copy == NULL || content_copy == NULL) {
        return E_ARENA_FULL;
    }
    memcpy(id_copy, id, id_len);
    id_copy[id_len] = '\0';
    memcpy(base_copy, r.base, base_len);
    base_copy[base_len] = '\0';
    memcpy(content_copy, content, content_len);
    content_copy[content_len] = '\0';
    c->protocols[c->protocol_count].id = id_copy;
    c->protocols[c->protocol_count].content = content_copy;
    c->protocols[c->protocol_count].base = base_copy;
    c->protocols[c->protocol_count].base_len = base_len;
    c->protocols[c->protocol_count].major = ver_seg(&r.ver, 0u);
    c->protocols[c->protocol_count].minor = ver_seg(&r.ver, 1u);
    c->protocol_count += 1u;
    return LV_OK;
}

bool lv_ctx_is_empty(const lv_ctx *c)
{
    return c == NULL || (c->module_count == 0u && c->protocol_count == 0u);
}

uint32_t lv_ctx_module_count(const lv_ctx *c)
{
    return c == NULL ? 0u : c->module_count;
}

uint32_t lv_ctx_protocol_count(const lv_ctx *c)
{
    return c == NULL ? 0u : c->protocol_count;
}

/* 语境存在性：主版本相同即兼容（§11.5）；通配匹配任意主版本。 */
static bool ctx_has_module(const lv_ctx *c, const char *name, size_t n)
{
    uint32_t i;

    if (c == NULL) {
        return false;
    }
    for (i = 0u; i < c->module_count; ++i) {
        if (text_eq(c->modules[i], strlen(c->modules[i]), name, n)) {
            return true;
        }
    }
    return false;
}

static bool ctx_has_protocol(const lv_ctx *c, const lv_ref *r)
{
    uint32_t i;

    if (c == NULL) {
        return false;
    }
    for (i = 0u; i < c->protocol_count; ++i) {
        if (!text_eq(c->protocols[i].base, c->protocols[i].base_len, r->base, r->base_len)) {
            continue;
        }
        if (r->ver.wildcard || ver_seg(&r->ver, 0u) == c->protocols[i].major) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ 结果与记账 */
typedef struct {
    lv_report   rep;
    bool        have_fail;
    const char *fail_code;
    const char *fail_rule;
    lv_pos      fail_pos;
    bool        have_unknown;
    const char *unk_code;
    const char *unk_rule;
    lv_pos      unk_pos;
} vstate;

static void v_pass(vstate *v)
{
    lv_report_pass(&v->rep);
}

static void v_fail(vstate *v, const char *rule, const char *code, lv_pos pos)
{
    lv_report_fail(&v->rep);
    if (!v->have_fail) {
        v->have_fail = true;
        v->fail_rule = rule;
        v->fail_code = code;
        v->fail_pos = pos;
    }
}

static void v_unknown(vstate *v, const char *rule, const char *code, lv_pos pos)
{
    lv_report_unknown(&v->rep);
    if (!v->have_unknown) {
        v->have_unknown = true;
        v->unk_rule = rule;
        v->unk_code = code;
        v->unk_pos = pos;
    }
}

void lv_schema_result_init(lv_schema_result *r)
{
    if (r == NULL) {
        return;
    }
    memset(r, 0, sizeof *r);
    r->verdict = TRI_UNDECIDABLE;  /* 缺输入的默认值；绝不以 LEGAL 兜底 */
    lv_report_init(&r->report, 0u);
}

const char *lv_manifest_kind_name(lv_manifest_kind k)
{
    switch (k) {
    case LV_MANIFEST_MODULE:        return "module";
    case LV_MANIFEST_PLUGIN:        return "plugin";
    case LV_MANIFEST_KIND__COUNT:   break;
    }
    return "invalid";
}

/* ------------------------------------------------------------------ 通用访问 */
static const lv_doc *field(const lv_doc *map, const char *key)
{
    const lv_doc *n;

    if (map == NULL || lv_doc_kind(map) != NODE_MAP) {
        return NULL;
    }
    n = lv_doc_get(map, key);
    if (n != NULL && lv_doc_kind(n) == NODE_NULL) {
        return NULL;  /* 显式空值按缺省处理（默认值列的语义） */
    }
    return n;
}

static bool as_string(const lv_doc *n, const char **s, size_t *len)
{
    return lv_doc_as_str(n, s, len);
}

static lv_pos pos_or(const lv_doc *n, lv_pos fallback)
{
    return n != NULL ? lv_doc_pos(n) : fallback;
}

static lv_pos root_pos(const lv_doc *root)
{
    return lv_doc_pos(root);
}

/* seq 元素数；不是序列返回 0（元素级规则因此计 0 条）。 */
static uint32_t seq_count(const lv_doc *root, const char *key)
{
    const lv_doc *n = field(root, key);

    if (n == NULL || lv_doc_kind(n) != NODE_SEQ) {
        return 0u;
    }
    return lv_doc_count(n);
}

/* 根键集合检查：allowed 中不含该键 -> 记一次 UNKNOWN（整个扫描合并为一条规则记录）。 */
static void check_keys(const lv_doc *root, const char *const *allowed, uint32_t allowed_n,
                       const char *rule, const char *code, vstate *v)
{
    uint32_t i;
    uint32_t n = lv_doc_kind(root) == NODE_MAP ? lv_doc_count(root) : 0u;

    for (i = 0u; i < n; ++i) {
        const char *key = lv_doc_key_at(root, i);
        uint32_t k;
        bool known = false;

        if (key == NULL) {
            continue;
        }
        for (k = 0u; k < allowed_n; ++k) {
            if (strcmp(key, allowed[k]) == 0) {
                known = true;
                break;
            }
        }
        if (!known) {
            v_unknown(v, rule, code, lv_doc_pos(lv_doc_get(root, key)));
            return;
        }
    }
    v_pass(v);
}

/* ------------------------------------------------------------------ §11.3 模块组清单 */
static const char *const k_module_keys[] = {
    "module", "namespace", "title", "description",
    "protocols", "upgrade", "requires_modules"
};

static const char *const k_module_protocol_keys[] = {
    "id", "version", "interface_hash", "capabilities", "deterministic", "budget"
};

static uint64_t module_expected(const lv_doc *root)
{
    uint64_t p = (uint64_t)seq_count(root, "protocols");
    uint64_t r = (uint64_t)seq_count(root, "requires_modules");

    /* 10 条清单级/列表级规则 + 每协议 5 条 + 每依赖 3 条 */
    return 10u + 5u * p + 3u * r;
}

/* 模块协议身份：id（别名）+ version（版本）。两者都可解析才成立。 */
static bool module_proto_identity(const lv_doc *el, const char **base, size_t *base_len, lv_ver *ver)
{
    const char *s = NULL;
    size_t len = 0u;

    if (el == NULL || lv_doc_kind(el) != NODE_MAP) {
        return false;
    }
    if (!as_string(field(el, "id"), &s, &len) || !parse_alias(s, len)) {
        return false;
    }
    if (!parse_version_node(field(el, "version"), ver)) {
        return false;
    }
    *base = s;
    *base_len = len;
    return true;
}

static void check_module_protocols(const lv_doc *root, vstate *v)
{
    const lv_doc *seq = field(root, "protocols");
    uint32_t n;
    uint32_t i;

    /* 基数规则（§11.3：0-64；规格未给违反码 -> code = NULL） */
    if (seq == NULL) {
        v_pass(v);
    } else if (lv_doc_kind(seq) != NODE_SEQ) {
        v_unknown(v, "module.protocols.count", NULL, lv_doc_pos(seq));
    } else if (lv_doc_count(seq) > (uint32_t)LV_PROTO_MAX_COUNT) {
        v_fail(v, "module.protocols.count", NULL, lv_doc_pos(seq));
    } else {
        v_pass(v);
    }

    if (seq == NULL) {
        v_pass(v);   /* 列表不存在 -> 无重复，元素级规则不适用 */
        return;
    }
    if (lv_doc_kind(seq) != NODE_SEQ) {
        v_unknown(v, "module.protocols.dup", NULL, lv_doc_pos(seq));
        return;  /* 元素级规则不适用（expected 计数为 0） */
    }
    n = lv_doc_count(seq);
    for (i = 0u; i < n; ++i) {
        const lv_doc *el = lv_doc_at(seq, i);
        const char *s = NULL;
        size_t len = 0u;
        lv_ver ver;
        lv_pos ep;

        if (lv_doc_kind(el) != NODE_MAP) {
            v_fail(v, "module.protocols.elem.map", NULL, lv_doc_pos(el));
            v_unknown(v, "module.protocols.elem.keys", NULL, lv_doc_pos(el));
            v_unknown(v, "module.protocols.id", NULL, lv_doc_pos(el));
            v_unknown(v, "module.protocols.version", NULL, lv_doc_pos(el));
            v_unknown(v, "module.protocols.hash", NULL, lv_doc_pos(el));
            continue;
        }
        ep = lv_doc_pos(el);
        v_pass(v);  /* elem.map */

        if (as_string(field(el, "id"), &s, &len) && parse_alias(s, len)) {
            v_pass(v);
        } else {
            v_fail(v, "module.protocols.id", "proto_id",
                   pos_or(field(el, "id"), ep));
        }

        if (parse_version_node(field(el, "version"), &ver)) {
            v_pass(v);
        } else {
            v_fail(v, "module.protocols.version", NULL,
                   pos_or(field(el, "version"), ep));
        }

        if (as_string(field(el, "interface_hash"), &s, &len)
            && text_hex64_lower(s, len)) {
            v_pass(v);
        } else {
            v_fail(v, "module.protocols.hash", NULL,
                   pos_or(field(el, "interface_hash"), ep));
        }

        check_keys(el, k_module_protocol_keys,
                   (uint32_t)(sizeof k_module_protocol_keys / sizeof k_module_protocol_keys[0]),
                   "module.protocols.elem.keys", NULL, v);
    }

    /* 列表内重复：id+version 相同（§11.3 proto_dup） */
    if (n > (uint32_t)LV_PROTO_MAX_COUNT) {
        /* 已超基数上界；重复性不判（避免无界 O(n^2)），保留明确失败。 */
        v_unknown(v, "module.protocols.dup", NULL, lv_doc_pos(seq));
        return;
    }
    {
        const char *bases[LV_PROTO_MAX_COUNT];
        size_t base_lens[LV_PROTO_MAX_COUNT];
        lv_ver vers[LV_PROTO_MAX_COUNT];
        uint32_t j;

        for (i = 0u; i < n; ++i) {
            if (!module_proto_identity(lv_doc_at(seq, i), &bases[i], &base_lens[i], &vers[i])) {
                v_unknown(v, "module.protocols.dup", NULL, lv_doc_pos(seq));
                return;
            }
        }
        for (i = 0u; i < n; ++i) {
            for (j = 0u; j < i; ++j) {
                if (text_eq(bases[i], base_lens[i], bases[j], base_lens[j])
                    && ver_equal(&vers[i], &vers[j])) {
                    v_fail(v, "module.protocols.dup", "proto_dup",
                           lv_doc_pos(lv_doc_at(seq, i)));
                    return;
                }
            }
        }
        v_pass(v);
    }
}

static void check_module_requires(const lv_doc *root, const lv_ctx *ctx, vstate *v)
{
    const lv_doc *seq = field(root, "requires_modules");
    const lv_doc *mod = field(root, "module");
    const char *ms = NULL;
    size_t ml = 0u;
    bool module_known;
    uint32_t n;
    uint32_t i;

    module_known = as_string(mod, &ms, &ml);

    if (seq == NULL) {
        v_pass(v);  /* requires.shape */
        return;
    }
    if (lv_doc_kind(seq) != NODE_SEQ) {
        v_fail(v, "module.requires.shape", NULL, lv_doc_pos(seq));
        return;
    }
    v_pass(v);  /* requires.shape */

    n = lv_doc_count(seq);
    for (i = 0u; i < n; ++i) {
        const lv_doc *el = lv_doc_at(seq, i);
        const char *s = NULL;
        size_t len = 0u;
        bool well = as_string(el, &s, &len) && text_ident(s, len);

        if (well) {
            v_pass(v);  /* requires.item */
        } else {
            v_fail(v, "module.requires.item", NULL, lv_doc_pos(el));
        }

        if (!well) {
            v_unknown(v, "module.requires.exist", NULL, lv_doc_pos(el));
        } else if (ctx == NULL || ctx->module_count == 0u) {
            v_unknown(v, "module.requires.exist", NULL, lv_doc_pos(el));
        } else if (ctx_has_module(ctx, s, len)) {
            v_pass(v);
        } else {
            v_fail(v, "module.requires.exist", "dep_unknown", lv_doc_pos(el));
        }

        if (!well || !module_known) {
            v_unknown(v, "module.requires.cycle", NULL, lv_doc_pos(el));
        } else if (text_eq(s, len, ms, ml)) {
            v_fail(v, "module.requires.cycle", "dep_cycle", lv_doc_pos(el));
        } else {
            v_pass(v);
        }
    }
}

static void validate_module(const lv_doc *root, const lv_ctx *ctx, vstate *v)
{
    const lv_doc *n;
    const char *s = NULL;
    size_t len = 0u;
    lv_pos rp = root_pos(root);

    check_keys(root, k_module_keys,
               (uint32_t)(sizeof k_module_keys / sizeof k_module_keys[0]),
               "module.keys", NULL, v);

    /* module：必填、小写标识（mod_name） */
    n = field(root, "module");
    if (as_string(n, &s, &len) && text_ident(s, len)) {
        v_pass(v);
    } else {
        v_fail(v, "module.module", "mod_name", pos_or(n, rp));
    }

    /* namespace：可选；小写标识（ns_form） */
    n = field(root, "namespace");
    if (n == NULL) {
        v_pass(v);
    } else if (as_string(n, &s, &len) && text_ident(s, len)) {
        v_pass(v);
    } else {
        v_fail(v, "module.namespace", "ns_form", lv_doc_pos(n));
    }

    /* title / description：可选、自由文本（标量）；规格未给违反码 -> code = NULL */
    n = field(root, "title");
    if (n == NULL || lv_doc_kind(n) == NODE_SCALAR) {
        v_pass(v);
    } else {
        v_fail(v, "module.title", NULL, lv_doc_pos(n));
    }
    n = field(root, "description");
    if (n == NULL || lv_doc_kind(n) == NODE_SCALAR) {
        v_pass(v);
    } else {
        v_fail(v, "module.description", NULL, lv_doc_pos(n));
    }

    /* protocols：形状 -> 元素级 -> 列表内重复（列表级规则在 check_module_protocols 内） */
    n = field(root, "protocols");
    if (n == NULL || lv_doc_kind(n) == NODE_SEQ) {
        v_pass(v);
    } else {
        v_fail(v, "module.protocols.shape", NULL, lv_doc_pos(n));
    }
    check_module_protocols(root, v);

    /* upgrade：语义化版本通过；其余 UNDECIDABLE（G3 / D-007） */
    n = field(root, "upgrade");
    {
        lv_ver ver;
        if (n == NULL || parse_version_node(n, &ver)) {
            v_pass(v);
        } else {
            v_unknown(v, "module.upgrade", NULL, lv_doc_pos(n));
        }
    }

    check_module_requires(root, ctx, v);
}

/* ------------------------------------------------------------------ §11.4 插件清单 */
static const char *const k_plugin_keys[] = {
    "id", "version", "implements", "requires", "conflicts", "params", "files",
    "entry", "realm", "priority", "scope", "provides", "description",
    "depends_on", "slots", "integration", "integration_note", "interface_hash",
    "capabilities", "handover_class"
};

static uint64_t plugin_expected(const lv_doc *root)
{
    uint64_t i = (uint64_t)seq_count(root, "implements");
    uint64_t r = (uint64_t)seq_count(root, "requires");
    uint64_t p = (uint64_t)seq_count(root, "provides");

    /* 25 条清单级/列表级规则 + 每 implements 2 条 + 每 requires 3 条 + 每 provides 1 条 */
    return 25u + 2u * i + 3u * r + 1u * p;
}

/* 引用元素完整形态：map + 可解析 id + 合法 content（D-006）。 */
static bool plugin_ref_complete(const lv_doc *el, lv_ref *out)
{
    const char *s = NULL;
    size_t len = 0u;
    const char *cs = NULL;
    size_t cl = 0u;

    if (!parse_ref_node(field(el, "id"), out)) {
        return false;
    }
    if (!as_string(field(el, "content"), &cs, &cl) || !text_content_addr(cs, cl)) {
        return false;
    }
    (void)s;
    (void)len;
    return true;
}

/* implements / requires 的逐元素检查：ref 形态 + 语境存在性。 */
static void check_plugin_ref_list(const lv_doc *root, const char *key,
                                  const char *ref_rule, const char *exist_rule,
                                  const lv_ctx *ctx, vstate *v)
{
    const lv_doc *seq = field(root, key);
    uint32_t n;
    uint32_t i;

    if (seq == NULL || lv_doc_kind(seq) != NODE_SEQ) {
        return;
    }
    n = lv_doc_count(seq);
    for (i = 0u; i < n; ++i) {
        const lv_doc *el = lv_doc_at(seq, i);
        lv_ref r;
        bool id_ok = parse_ref_node(field(el, "id"), &r);
        bool full_ok = plugin_ref_complete(el, &r);

        if (full_ok) {
            v_pass(v);
        } else {
            v_fail(v, ref_rule, "bad_ref", lv_doc_pos(el));
        }

        if (!id_ok) {
            v_unknown(v, exist_rule, NULL, lv_doc_pos(el));
        } else if (ctx == NULL || ctx->protocol_count == 0u) {
            v_unknown(v, exist_rule, NULL, lv_doc_pos(el));
        } else if (ctx_has_protocol(ctx, &r)) {
            v_pass(v);
        } else {
            v_fail(v, exist_rule, "bad_ref", lv_doc_pos(el));
        }
    }
}

/* 列表内重复引用（同一引用出现两次）。 */
static void check_ref_dup(const lv_doc *root, const char *key,
                          const char *rule, const char *code, vstate *v)
{
    const lv_doc *seq = field(root, key);
    uint32_t n;
    uint32_t i;
    uint32_t j;

    if (seq == NULL) {
        v_pass(v);
        return;
    }
    if (lv_doc_kind(seq) != NODE_SEQ) {
        v_unknown(v, rule, NULL, lv_doc_pos(seq));
        return;
    }
    n = lv_doc_count(seq);
    if (n > (uint32_t)LV_LIST_WORK_LIMIT) {
        v_unknown(v, rule, NULL, lv_doc_pos(seq));
        return;
    }
    for (i = 0u; i < n; ++i) {
        lv_ref probe;
        if (!parse_ref_node(field(lv_doc_at(seq, i), "id"), &probe)) {
            v_unknown(v, rule, NULL, lv_doc_pos(seq));
            return;
        }
    }
    for (i = 0u; i < n; ++i) {
        lv_ref a;
        (void)parse_ref_node(field(lv_doc_at(seq, i), "id"), &a);
        for (j = 0u; j < i; ++j) {
            lv_ref b;
            (void)parse_ref_node(field(lv_doc_at(seq, j), "id"), &b);
            if (ref_same_ref(&a, &b)) {
                v_fail(v, rule, code, lv_doc_pos(lv_doc_at(seq, i)));
                return;
            }
        }
    }
    v_pass(v);
}

/* requires 自依赖：requires 引用了自身 implements 的协议（G15 解释）。 */
static void check_requires_self(const lv_doc *root, const lv_doc *el, bool id_ok,
                                const lv_ref *req, vstate *v)
{
    const lv_doc *impl = field(root, "implements");
    uint32_t n;
    uint32_t i;
    bool unknown = false;

    if (!id_ok) {
        v_unknown(v, "plugin.requires.self", NULL, lv_doc_pos(el));
        return;
    }
    if (impl == NULL) {
        v_pass(v);  /* 没有 implements -> 无自依赖 */
        return;
    }
    if (lv_doc_kind(impl) != NODE_SEQ) {
        v_unknown(v, "plugin.requires.self", NULL, lv_doc_pos(el));
        return;
    }
    n = lv_doc_count(impl);
    if (n > (uint32_t)LV_LIST_WORK_LIMIT) {
        v_unknown(v, "plugin.requires.self", NULL, lv_doc_pos(el));
        return;
    }
    for (i = 0u; i < n; ++i) {
        lv_ref other;
        if (!parse_ref_node(field(lv_doc_at(impl, i), "id"), &other)) {
            unknown = true;
            continue;
        }
        if (ref_covers(req, &other)) {
            v_fail(v, "plugin.requires.self", "self_req", lv_doc_pos(el));
            return;
        }
    }
    if (unknown) {
        v_unknown(v, "plugin.requires.self", NULL, lv_doc_pos(el));
    } else {
        v_pass(v);
    }
}

static void check_plugin_requires(const lv_doc *root, const lv_ctx *ctx, vstate *v)
{
    const lv_doc *seq = field(root, "requires");
    uint32_t n;
    uint32_t i;

    if (seq == NULL || lv_doc_kind(seq) != NODE_SEQ) {
        return;
    }
    n = lv_doc_count(seq);
    for (i = 0u; i < n; ++i) {
        const lv_doc *el = lv_doc_at(seq, i);
        lv_ref r;
        bool id_ok = parse_ref_node(field(el, "id"), &r);
        bool full_ok = plugin_ref_complete(el, &r);

        if (full_ok) {
            v_pass(v);
        } else {
            v_fail(v, "plugin.requires.ref", "bad_ref", lv_doc_pos(el));
        }
        if (!id_ok) {
            v_unknown(v, "plugin.requires.exist", NULL, lv_doc_pos(el));
        } else if (ctx == NULL || ctx->protocol_count == 0u) {
            v_unknown(v, "plugin.requires.exist", NULL, lv_doc_pos(el));
        } else if (ctx_has_protocol(ctx, &r)) {
            v_pass(v);
        } else {
            v_fail(v, "plugin.requires.exist", "bad_ref", lv_doc_pos(el));
        }
        check_requires_self(root, el, id_ok, &r, v);
    }
}

/* conflicts：空通过；非空元素域未定义（G11）-> UNDECIDABLE。 */
static void check_conflicts(const lv_doc *root, vstate *v)
{
    const lv_doc *n = field(root, "conflicts");

    if (n == NULL) {
        v_pass(v);
    } else if (lv_doc_kind(n) != NODE_SEQ) {
        v_fail(v, "plugin.conflicts", NULL, lv_doc_pos(n));
    } else if (lv_doc_count(n) == 0u) {
        v_pass(v);
    } else {
        v_unknown(v, "plugin.conflicts", NULL, lv_doc_pos(n));
    }
}

/* files：序列；相对路径且不含上级目录段（files_path）。 */
static void check_files(const lv_doc *root, vstate *v)
{
    const lv_doc *seq = field(root, "files");
    uint32_t n;
    uint32_t i;
    bool parent = false;
    bool bad_elem = false;
    lv_pos bad_pos = root_pos(root);

    if (seq == NULL) {
        v_pass(v);
        return;
    }
    if (lv_doc_kind(seq) != NODE_SEQ) {
        v_fail(v, "plugin.files", NULL, lv_doc_pos(seq));
        return;
    }
    n = lv_doc_count(seq);
    for (i = 0u; i < n; ++i) {
        const lv_doc *el = lv_doc_at(seq, i);
        const char *s = NULL;
        size_t len = 0u;

        if (!as_string(el, &s, &len) || len == 0u) {
            bad_elem = true;
            bad_pos = lv_doc_pos(el);
            continue;
        }
        {
            size_t start = 0u;
            size_t k;
            for (k = 0u; k <= len; ++k) {
                if (k == len || s[k] == '/') {
                    if (k - start == 2u && s[start] == '.' && s[start + 1u] == '.') {
                        parent = true;
                        bad_pos = lv_doc_pos(el);
                        break;
                    }
                    start = k + 1u;
                }
            }
        }
    }
    if (parent || bad_elem) {
        v_fail(v, "plugin.files", "files_path", bad_pos);
    } else {
        v_pass(v);
    }
}

static void check_entry(const lv_doc *root, vstate *v)
{
    const lv_doc *files = field(root, "files");
    const lv_doc *entry = field(root, "entry");

    /* 条件必填：files 非空 -> entry 必填（entry_missing） */
    if (files == NULL) {
        v_pass(v);
    } else if (lv_doc_kind(files) != NODE_SEQ) {
        v_unknown(v, "plugin.entry.required", NULL, lv_doc_pos(files));
    } else if (lv_doc_count(files) == 0u) {
        v_pass(v);
    } else if (entry == NULL) {
        v_fail(v, "plugin.entry.required", "entry_missing", lv_doc_pos(files));
    } else {
        v_pass(v);
    }

    /* entry 形态：D-007 视为不透明字符串、不校验语法；非字符串是否算
     * entry_form 未裁决（语料 G18）-> UNDECIDABLE，不降格为 PROBLEM。 */
    if (entry == NULL) {
        v_pass(v);
    } else {
        const char *s = NULL;
        size_t len = 0u;
        if (as_string(entry, &s, &len)) {
            v_pass(v);
        } else {
            v_unknown(v, "plugin.entry.type", NULL, lv_doc_pos(entry));
        }
    }
}

/* priority：整数且在 -1000..1000（priority_range）。 */
static bool parse_priority_text(const char *s, size_t len, int64_t *out)
{
    size_t i = 0u;
    bool neg = false;
    int64_t v = 0;

    if (s == NULL || len == 0u) {
        return false;
    }
    if (s[0] == '-' || s[0] == '+') {
        neg = s[0] == '-';
        i = 1u;
        if (i == len) {
            return false;
        }
    }
    for (; i < len; ++i) {
        if (!ch_digit(s[i])) {
            return false;
        }
        v = v * 10 + (int64_t)(s[i] - '0');
        if (v > 1000000000) {
            return false;  /* 远超定义域即可判违规，避免溢出 */
        }
    }
    *out = neg ? -v : v;
    return true;
}

static void check_priority(const lv_doc *root, vstate *v)
{
    const lv_doc *n = field(root, "priority");
    uint64_t u = 0u;
    const char *s = NULL;
    size_t len = 0u;
    int64_t val = 0;

    if (n == NULL) {
        v_pass(v);
        return;
    }
    if (lv_doc_as_u64(n, &u)) {
        if (u <= 1000u) {
            v_pass(v);
        } else {
            v_fail(v, "plugin.priority", "priority_range", lv_doc_pos(n));
        }
        return;
    }
    if (as_string(n, &s, &len) && parse_priority_text(s, len, &val)
        && val >= -1000 && val <= 1000) {
        v_pass(v);
        return;
    }
    v_fail(v, "plugin.priority", "priority_range", lv_doc_pos(n));
}

/* provides：与 implements 同域（D-006）；只判形态与重复（dup_provides，G13）。 */
static void check_provides(const lv_doc *root, vstate *v)
{
    const lv_doc *seq = field(root, "provides");
    uint32_t n;
    uint32_t i;
    uint32_t j;

    if (seq == NULL) {
        v_pass(v);  /* provides.shape */
        v_pass(v);  /* provides.dup */
        return;
    }
    if (lv_doc_kind(seq) != NODE_SEQ) {
        v_fail(v, "plugin.provides.shape", NULL, lv_doc_pos(seq));
        v_unknown(v, "plugin.provides.dup", NULL, lv_doc_pos(seq));
        return;
    }
    v_pass(v);  /* provides.shape */

    n = lv_doc_count(seq);
    for (i = 0u; i < n; ++i) {
        const lv_doc *el = lv_doc_at(seq, i);
        lv_ref r;
        if (plugin_ref_complete(el, &r)) {
            v_pass(v);
        } else {
            v_fail(v, "plugin.provides.ref", NULL, lv_doc_pos(el));
        }
    }

    if (n > (uint32_t)LV_LIST_WORK_LIMIT) {
        v_unknown(v, "plugin.provides.dup", NULL, lv_doc_pos(seq));
        return;
    }
    for (i = 0u; i < n; ++i) {
        lv_ref probe;
        if (!parse_ref_node(field(lv_doc_at(seq, i), "id"), &probe)) {
            v_unknown(v, "plugin.provides.dup", NULL, lv_doc_pos(seq));
            return;
        }
    }
    for (i = 0u; i < n; ++i) {
        lv_ref a;
        (void)parse_ref_node(field(lv_doc_at(seq, i), "id"), &a);
        for (j = 0u; j < i; ++j) {
            lv_ref b;
            (void)parse_ref_node(field(lv_doc_at(seq, j), "id"), &b);
            if (ref_same_ref(&a, &b)) {
                v_fail(v, "plugin.provides.dup", "dup_provides",
                       lv_doc_pos(lv_doc_at(seq, i)));
                return;
            }
        }
    }
    v_pass(v);
}

/* depends_on：插件标识列表；存在性无判据（G12），只判形态。 */
static void check_depends_on(const lv_doc *root, vstate *v)
{
    const lv_doc *seq = field(root, "depends_on");
    uint32_t n;
    uint32_t i;

    if (seq == NULL) {
        v_pass(v);
        return;
    }
    if (lv_doc_kind(seq) != NODE_SEQ) {
        v_fail(v, "plugin.depends_on", NULL, lv_doc_pos(seq));
        return;
    }
    n = lv_doc_count(seq);
    for (i = 0u; i < n; ++i) {
        const lv_doc *el = lv_doc_at(seq, i);
        const char *s = NULL;
        size_t len = 0u;
        if (!as_string(el, &s, &len) || !text_ident(s, len) || len > (size_t)LV_ID_MAX_LEN) {
            v_fail(v, "plugin.depends_on", NULL, lv_doc_pos(el));
            return;
        }
    }
    v_pass(v);
}

static void validate_plugin(const lv_doc *root, const lv_ctx *ctx, vstate *v)
{
    const lv_doc *n;
    const char *s = NULL;
    size_t len = 0u;
    lv_pos rp = root_pos(root);

    check_keys(root, k_plugin_keys,
               (uint32_t)(sizeof k_plugin_keys / sizeof k_plugin_keys[0]),
               "plugin.keys", "plugin_unlisted", v);

    /* 1 id：必填、小写标识、<=64（req_id） */
    n = field(root, "id");
    if (as_string(n, &s, &len) && text_ident(s, len) && len <= (size_t)LV_ID_MAX_LEN) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.id", "req_id", pos_or(n, rp));
    }

    /* 2 version：必填、纯数字点分 1-3 段（req_version） */
    n = field(root, "version");
    {
        lv_ver ver;
        if (parse_version_node(n, &ver)) {
            v_pass(v);
        } else {
            v_fail(v, "plugin.version", "req_version", pos_or(n, rp));
        }
    }

    /* 3 implements：列表形状 -> 逐元素 ref/exist -> 重复 */
    n = field(root, "implements");
    if (n == NULL || lv_doc_kind(n) == NODE_SEQ) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.implements.shape", NULL, lv_doc_pos(n));
    }
    check_plugin_ref_list(root, "implements", "plugin.implements.ref",
                          "plugin.implements.exist", ctx, v);
    check_ref_dup(root, "implements", "plugin.implements.dup", "dup_impl", v);

    /* 4 requires：列表形状 -> 逐元素 ref/exist/self -> 重复 */
    n = field(root, "requires");
    if (n == NULL || lv_doc_kind(n) == NODE_SEQ) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.requires.shape", NULL, lv_doc_pos(n));
    }
    check_plugin_requires(root, ctx, v);
    check_ref_dup(root, "requires", "plugin.requires.dup", "dup_impl", v);

    /* 5 conflicts */
    check_conflicts(root, v);

    /* 6 params：必须是映射（param_spec）；内层不校验（G7） */
    n = field(root, "params");
    if (n == NULL || lv_doc_kind(n) == NODE_MAP) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.params", "param_spec", lv_doc_pos(n));
    }

    /* 7 files */
    check_files(root, v);

    /* 8 entry：条件必填 + 类型（不校验语法） */
    check_entry(root, v);

    /* 9 realm：小写标识、<=32（realm_form） */
    n = field(root, "realm");
    if (n == NULL) {
        v_pass(v);
    } else if (as_string(n, &s, &len) && text_ident(s, len)
               && len <= (size_t)LV_REALM_MAX_LEN) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.realm", "realm_form", lv_doc_pos(n));
    }

    /* 10 priority：-1000..1000（priority_range） */
    check_priority(root, v);

    /* 11 scope：三枚举未列全；只确认 project，其余 UNDECIDABLE（G3 / D-007） */
    n = field(root, "scope");
    if (n == NULL) {
        v_pass(v);
    } else if (as_string(n, &s, &len) && text_eq(s, len, "project", 7u)) {
        v_pass(v);
    } else {
        v_unknown(v, "plugin.scope", NULL, lv_doc_pos(n));
    }

    /* 12 provides */
    check_provides(root, v);

    /* 13 description：自由文本 */
    n = field(root, "description");
    if (n == NULL || lv_doc_kind(n) == NODE_SCALAR) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.description", NULL, lv_doc_pos(n));
    }

    /* 14 depends_on */
    check_depends_on(root, v);

    /* 15 slots：必须是映射；内层不校验（G7）。规格违反码列写「槽位规则」，
     * 没有可用的具名码 -> code = NULL。 */
    n = field(root, "slots");
    if (n == NULL || lv_doc_kind(n) == NODE_MAP) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.slots", NULL, lv_doc_pos(n));
    }

    /* 16 integration：只确认 unlinked / standalone，其余 UNDECIDABLE（G4 / D-007） */
    n = field(root, "integration");
    if (n == NULL) {
        v_pass(v);
    } else if (as_string(n, &s, &len)
               && (text_eq(s, len, "unlinked", 8u) || text_eq(s, len, "standalone", 10u))) {
        v_pass(v);
    } else {
        v_unknown(v, "plugin.integration", NULL, lv_doc_pos(n));
    }

    /* 17 integration_note：standalone 时必填（integration_note_missing） */
    {
        const lv_doc *note = field(root, "integration_note");
        const lv_doc *integ = field(root, "integration");
        bool standalone = false;
        if (as_string(integ, &s, &len) && text_eq(s, len, "standalone", 10u)) {
            standalone = true;
        }
        if (note == NULL) {
            if (standalone) {
                v_fail(v, "plugin.integration_note", "integration_note_missing",
                       pos_or(integ, rp));
            } else {
                v_pass(v);
            }
        } else if (lv_doc_kind(note) == NODE_SCALAR) {
            v_pass(v);
        } else {
            v_fail(v, "plugin.integration_note", NULL, lv_doc_pos(note));
        }
    }

    /* 18 interface_hash：必填、64 位小写十六进制（iface_hash） */
    n = field(root, "interface_hash");
    if (as_string(n, &s, &len) && text_hex64_lower(s, len)) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.interface_hash", "iface_hash", pos_or(n, rp));
    }

    /* 19 capabilities：非负整数位域（capability_bits）；位宽/位含义未定义（G14） */
    n = field(root, "capabilities");
    if (n == NULL) {
        v_pass(v);
    } else {
        uint64_t u = 0u;
        if (lv_doc_as_u64(n, &u)) {
            v_pass(v);
        } else {
            v_fail(v, "plugin.capabilities", "capability_bits", lv_doc_pos(n));
        }
    }

    /* 20 handover_class：三枚举规格已全列，未知值判 PROBLEM（handover_class） */
    n = field(root, "handover_class");
    if (n != NULL && as_string(n, &s, &len)
        && (text_eq(s, len, "stateless", 9u)
            || text_eq(s, len, "serializable", 12u)
            || text_eq(s, len, "reinit_only", 11u))) {
        v_pass(v);
    } else {
        v_fail(v, "plugin.handover_class", "handover_class", pos_or(n, rp));
    }
}

/* ------------------------------------------------------------------ 入口 */
lv_tri lv_schema_validate_doc(const lv_doc *root, lv_manifest_kind kind,
                              const lv_ctx *ctx, lv_schema_result *out)
{
    vstate v;
    uint64_t expected = 0u;

    if (out == NULL) {
        return TRI_UNDECIDABLE;
    }
    lv_schema_result_init(out);
    if (root == NULL) {
        out->rule = "schema.input";
        return out->verdict;
    }
    switch (kind) {
    case LV_MANIFEST_MODULE:
        expected = module_expected(root);
        break;
    case LV_MANIFEST_PLUGIN:
        expected = plugin_expected(root);
        break;
    case LV_MANIFEST_KIND__COUNT:
        out->rule = "schema.kind";
        return out->verdict;
    }
    memset(&v, 0, sizeof v);
    lv_report_init(&v.rep, (uint32_t)(expected > (uint64_t)UINT32_MAX ? UINT32_MAX : expected));

    switch (kind) {
    case LV_MANIFEST_MODULE:
        validate_module(root, ctx, &v);
        break;
    case LV_MANIFEST_PLUGIN:
        validate_plugin(root, ctx, &v);
        break;
    case LV_MANIFEST_KIND__COUNT:
        break;
    }

    out->report = v.rep;
    out->verdict = lv_report_project(&out->report);
    if (v.have_fail) {
        out->rule = v.fail_rule;
        out->code = v.fail_code;
        out->pos = v.fail_pos;
    } else if (v.have_unknown) {
        out->rule = v.unk_rule;
        out->code = v.unk_code;
        out->pos = v.unk_pos;
    }
    /* 错误量的自检：expected 与 checked 必须一致（§13.1 预期基数）。
     * 不一致说明规则表有漏记/重记，是明确违反，绝不返回 LEGAL。 */
    if (out->report.checked != out->report.expected) {
        out->verdict = TRI_PROBLEM;
        out->rule = "schema.internal";
        out->code = NULL;
    }
    return out->verdict;
}

lv_tri lv_schema_validate_text(lv_arena *a, const char *text, size_t len,
                               lv_manifest_kind kind, const lv_ctx *ctx,
                               lv_schema_result *out)
{
    lv_doc *doc = NULL;
    lv_pos pos;
    const char *msg = NULL;
    lv_tri t;

    pos.line = 0u;
    pos.col = 0u;
    if (out == NULL) {
        return TRI_UNDECIDABLE;
    }
    lv_schema_result_init(out);
    if (a == NULL || (text == NULL && len != 0u)) {
        out->rule = "schema.input";
        return out->verdict;
    }
    if (text == NULL) {
        text = "";
    }
    t = lv_doc_parse(a, text, len, &doc, &pos, &msg);
    if (t != TRI_LEGAL || doc == NULL) {
        out->verdict = t == TRI_LEGAL ? TRI_UNDECIDABLE : t;
        out->rule = "parse";
        out->pos = pos;
        return out->verdict;
    }
    return lv_schema_validate_doc(doc, kind, ctx, out);
}
