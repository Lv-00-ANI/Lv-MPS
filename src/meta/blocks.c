/* src/meta/blocks.c -- B3-b 元协议七块与装载链（规格 §4.1 / §4.2 / §1.5.2）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 七块落地一览：
 *   A 入口与自检：lv_meta_create（登记 arena/handletab/judge 三个机制内核固定点）
 *                 + lv_selfcheck（8 项，逐项 pass/fail/unknown，I-R1/I-R2/I-R3）
 *   B 模块组加载：lv_meta_load_module_group -> 解析(调用方)/校验(schema)/登记(registry+G)
 *   C 插件加载  ：lv_meta_load_plugin（协议先于实现：implements/requires 必须已加载）
 *   D 卸载      ：lv_meta_unload = 逆日志 LIFO 执行 + lv_meta_unwind_to + 快照差异为空
 *   E 激活      ：lv_meta_activate（服务栅栏 + 激活序，不改生命周期态 -> 逆能回到旧值）
 *   F 自举三抓手：lv_boot_serialize / lv_boot_takeover / lv_boot_start_service（+ 逆）
 *   G 域表      ：四个域的容器（固定点/协议/模块组/插件），全部预分配
 *
 * 三条贯穿性纪律（可检查）：
 *   1) 逆在内核（R-2 / I0）：每个效果之前先写逆记录；写不进逆日志则效果不发生。
 *      D 的快照比对只执行逆、绝不从快照回写（回写会让校验恒真，§8.11 细节一）。
 *   2) 热路径零 malloc：所有存储在 lv_meta_create 时从 arena 一次分配；
 *      自检第 1 项断言 arena 用量自 create 后不增长。
 *   3) 三态不降格：装载判定返回 lv_tri；schema 判 UNDECIDABLE 时本层不降格为 PROBLEM。
 */

#include "meta/blocks.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ 常量 */

#define LV_META_MAGIC       0x4C564D42u /* "LVMB" */

/* 规范字节长度（字段级写出，不受内存填充影响）：
 * entry  = id + version + owner + hash + 9*u32 + payload
 * journal= id + target + 13*u32 + u64 + payload */
#define LV_ENTRY_SER_BYTES                                                        (sizeof(((lv_meta_entry *)0)->id) + sizeof(((lv_meta_entry *)0)->version)      + sizeof(((lv_meta_entry *)0)->owner) + sizeof(((lv_meta_entry *)0)->hash)      + 9u * sizeof(uint32_t) + (size_t)LV_META_PAYLOAD_MAX)
#define LV_JOURNAL_SER_BYTES                                                      (sizeof(((lv_inv_record *)0)->id) + sizeof(((lv_inv_record *)0)->target)       + 13u * sizeof(uint32_t) + sizeof(uint64_t) + (size_t)LV_META_PAYLOAD_MAX)
#define LV_META_ABI_VERSION 1u
#define LV_BOOT_MAGIC       0x4C564253u /* "LVBS" */


/* 条目 flags */
#define LV_ENTRY_LIVE    0x1u
#define LV_ENTRY_SERVING 0x2u

/* 固定点检查入口下标（内置三项） */
#define LV_FP_ARENA     0u
#define LV_FP_HANDLETAB 1u
#define LV_FP_JUDGE     2u

/* ------------------------------------------------------------------ 形态 */

/* G 块域条目：所有域共用一种定长条目（协议域多用到 version/owner/hash/major）。
 * 定长 + 创建时清零，使「规范字节」可逐字段写出、不受填充字节影响。 */
typedef struct {
    char     id[LV_META_ID_MAX];      /* 模块组/插件/协议别名/固定点 id */
    char     version[LV_META_VER_MAX];/* 协议：版本串；其余空串 */
    char     owner[LV_META_OWNER_MAX];/* 协议：声明它的模块组 id；其余空串 */
    char     hash[LV_META_HASH_MAX + 1u]; /* 协议：interface_hash（64 位十六进制 + NUL） */
    uint32_t type;                    /* 登记表 type tag（= LV_META_REG_TYPE） */
    uint32_t state;                   /* lv_state（生命周期镜像） */
    uint32_t major;                   /* 协议：主版本号；其余 0 */
    uint32_t load_seq;                /* 加载序 */
    uint32_t act_seq;                 /* 激活序 */
    uint32_t group;                   /* 产生它的动作组号 */
    uint32_t slot;                    /* 服务槽位（0 = 未绑定） */
    uint32_t fn_index;                /* 固定点：检查入口下标 */
    uint32_t flags;                   /* LV_ENTRY_LIVE / LV_ENTRY_SERVING */
    unsigned char payload[LV_META_PAYLOAD_MAX]; /* 受治理状态字节（交接面） */
} lv_meta_entry;

/* 逆日志记录（R-2：描述 + 执行入口 + 作用域由内核持有）。
 * 执行入口是内核静态函数 inv_exec，不是插件私有回调（R-2 判据 2）。 */
typedef struct {
    uint32_t op;                           /* lv_inv_op */
    uint32_t group;                        /* 动作组号（LIFO 边界） */
    char     id[LV_META_ID_MAX];           /* 作用对象 id */
    char     target[LV_META_ID_MAX];       /* INV_SERVICE：原服务者 id */
    uint32_t domain;                       /* 作用域：lv_domain */
    uint32_t slot;                         /* 域槽位 / 服务槽位 */
    uint32_t old_state;                    /* 对象旧状态 */
    uint32_t old_slot;                     /* 对象旧槽位 */
    uint32_t old_serving;                  /* 对象旧服务栅栏 */
    uint32_t old_flags;                    /* 对象旧 flags */
    uint32_t old_act_seq;                  /* 对象旧激活序 */
    uint32_t old_load_seq_next;            /* 旧加载序计数器 */
    uint32_t old_act_seq_next;             /* 旧激活序计数器 */
    uint32_t old_group_next;               /* 旧动作组计数器 */
    uint32_t applied;                      /* 内核记账：效果已完成（1）方可执行逆 */
    uint64_t old_u64;                      /* 保留：旧 64 位值 */
    unsigned char old_payload[LV_META_PAYLOAD_MAX]; /* 旧载荷（回到旧值） */
} lv_inv_record;

typedef struct {
    lv_meta_entry *entries;
    uint32_t       cap;
    uint32_t       count;
} lv_domain_table;

struct lv_meta {
    uint32_t          magic;
    uint16_t          abi_version;
    uint16_t          pad0;
    lv_arena         *arena;
    lv_registry      *reg;
    size_t            arena_watermark;  /* create 后的 arena 用量（加载期零分配判据） */
    lv_meta_config    cfg;
    uint32_t          load_seq_next;
    uint32_t          act_seq_next;
    uint32_t          group_next;
    uint32_t          fp_used;
    lv_domain_table   dom[LV_DOM__COUNT];
    lv_inv_record    *journal;
    uint32_t          journal_len;
    uint32_t          journal_cap;
    lv_meta_check_fn  fp_fn[LV_META_MAX_FIXED_POINTS];
    void             *fp_user[LV_META_MAX_FIXED_POINTS];
};

struct lv_snapshot {
    uint16_t ser_version;
    uint16_t digest_version;
    uint32_t journal_len;                  /* 逆栈边界（unwind 到此为止） */
    uint32_t dom_count[LV_DOM__COUNT];
    uint32_t load_seq_next;
    uint32_t act_seq_next;
    uint32_t reg_active;
    size_t   len;                          /* 规范字节长度 */
    size_t   arena_used;
    uint64_t digest;
    unsigned char bytes[];                 /* 柔性数组：规范字节副本 */
};

/* ------------------------------------------------------------------ 摘要 */

uint64_t lv_meta_digest(const unsigned char *data, size_t len)
{
    uint64_t h = 14695981039346656037ULL; /* FNV offset basis */
    size_t   i;

    if (data == NULL) {
        return h;
    }
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= 1099511628211ULL; /* FNV prime */
    }
    return h;
}

/* ------------------------------------------------------------------ 名称表 */

const char *lv_meta_block_name(lv_meta_block b)
{
    switch (b) {
    case LV_META_A_ENTRY_SELFCHECK: return "A_ENTRY_SELFCHECK";
    case LV_META_B_MODULE_LOAD:     return "B_MODULE_LOAD";
    case LV_META_C_PLUGIN_LOAD:     return "C_PLUGIN_LOAD";
    case LV_META_D_UNLOAD:          return "D_UNLOAD";
    case LV_META_E_ACTIVATE:        return "E_ACTIVATE";
    case LV_META_F_BOOTSTRAP:       return "F_BOOTSTRAP";
    case LV_META_G_DOMAIN:          return "G_DOMAIN";
    case LV_META__COUNT:            break;
    }
    return "INVALID_BLOCK";
}

const char *lv_domain_name(lv_domain d)
{
    switch (d) {
    case LV_DOM_FIXED_POINT: return "FIXED_POINT";
    case LV_DOM_PROTOCOL:    return "PROTOCOL";
    case LV_DOM_MODULE:      return "MODULE";
    case LV_DOM_PLUGIN:      return "PLUGIN";
    case LV_DOM__COUNT:      break;
    }
    return "INVALID_DOMAIN";
}

const char *lv_inv_op_name(lv_inv_op op)
{
    switch (op) {
    case LV_INV_NONE:       return "NONE";
    case LV_INV_SEQ:        return "SEQ";
    case LV_INV_REG_INSERT: return "REG_INSERT";
    case LV_INV_DOM_ADD:    return "DOM_ADD";
    case LV_INV_ACTIVATE:   return "ACTIVATE";
    case LV_INV_PAYLOAD:    return "PAYLOAD";
    case LV_INV_SERVICE:    return "SERVICE";
    case LV_INV__COUNT:     break;
    }
    return "INVALID_INV";
}

const char *lv_load_kind_name(lv_load_kind k)
{
    switch (k) {
    case LV_LOAD_MODULE_GROUP: return "MODULE_GROUP";
    case LV_LOAD_PLUGIN:       return "PLUGIN";
    case LV_LOAD__COUNT:       break;
    }
    return "INVALID_LOAD_KIND";
}

/* ------------------------------------------------------------------ 小工具 */

static bool dom_valid(lv_domain d)
{
    return (unsigned)d < (unsigned)LV_DOM__COUNT;
}

static bool char_lower(char c)
{
    return c >= 'a' && c <= 'z';
}

static bool id_char_ok(char c)
{
    return char_lower(c) || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}

/* id 形态：小写字母开头，长度 1..63，只含 [a-z0-9._-]（登记表 char[64] 留 NUL）。 */
static bool id_ok(const char *id)
{
    size_t n = 0u;
    size_t i;

    if (id == NULL) {
        return false;
    }
    n = strlen(id);
    if (n == 0u || n >= (size_t)LV_META_ID_MAX) {
        return false;
    }
    if (!char_lower(id[0])) {
        return false;
    }
    for (i = 1u; i < n; ++i) {
        if (!id_char_ok(id[i])) {
            return false;
        }
    }
    return true;
}

/* 拷贝 id；超长/缺失返回 false（调用方判 meta.id_fit）。 */
static bool copy_id(char *dst, size_t cap, const char *src)
{
    size_t n;

    if (dst == NULL || src == NULL || cap == 0u) {
        return false;
    }
    n = strlen(src);
    if (n >= cap) {
        return false;
    }
    (void)memcpy(dst, src, n + 1u);
    return true;
}

/* 解析协议引用 "<alias>[@<major>[.<minor>[.<patch>]]]"，省版本默认 1.0。
 * alias 形如 ns.member。返回 false 表示形态不可解析。 */
static bool proto_ref_split(const char *ref, char *alias, size_t alias_cap, uint32_t *major)
{
    const char *at;
    const char *p;
    size_t      n;
    uint64_t    v = 0u;
    bool        any = false;

    if (ref == NULL || alias == NULL || major == NULL || alias_cap == 0u) {
        return false;
    }
    at = strchr(ref, '@');
    n = (at != NULL) ? (size_t)(at - ref) : strlen(ref);
    if (n == 0u || n >= alias_cap) {
        return false;
    }
    (void)memcpy(alias, ref, n);
    alias[n] = '\0';

    p = (at != NULL) ? (at + 1) : "1";
    while (*p >= '0' && *p <= '9') {
        v = v * 10u + (uint64_t)(*p - '0');
        any = true;
        if (v > 1000000ULL) {
            return false;
        }
        ++p;
    }
    if (!any) {
        return false;
    }
    *major = (uint32_t)v;
    return true;
}

/* 解析模块清单里的版本串（"1" / "1.0" / "1.2.3"）-> 主版本。 */
static bool version_major(const char *version, uint32_t *major)
{
    uint64_t v = 0u;
    bool     any = false;
    const char *p = version;

    if (version == NULL || major == NULL) {
        return false;
    }
    while (*p >= '0' && *p <= '9') {
        v = v * 10u + (uint64_t)(*p - '0');
        any = true;
        if (v > 1000000ULL) {
            return false;
        }
        ++p;
    }
    if (!any) {
        return false;
    }
    *major = (uint32_t)v;
    return true;
}

/* ------------------------------------------------------------------ G 块 */
uint32_t lv_meta_domain_count(const lv_meta *m, lv_domain d)
{
    if (m == NULL || m->magic != LV_META_MAGIC || !dom_valid(d)) {
        return 0u;
    }
    return m->dom[d].count;
}

uint32_t lv_meta_domain_capacity(const lv_meta *m, lv_domain d)
{
    if (m == NULL || m->magic != LV_META_MAGIC || !dom_valid(d)) {
        return 0u;
    }
    return m->dom[d].cap;
}

/* 按 id 找存活条目；找不到 -> E_STALE_HANDLE。 */
static lv_err dom_find(const lv_meta *m, lv_domain d, const char *id, uint32_t *out_index)
{
    uint32_t i;

    if (m == NULL || id == NULL || out_index == NULL || !dom_valid(d)) {
        return E_INTERNAL;
    }
    for (i = 0u; i < m->dom[d].cap; ++i) {
        const lv_meta_entry *e = &m->dom[d].entries[i];
        if ((e->flags & LV_ENTRY_LIVE) != 0u && strcmp(e->id, id) == 0) {
            *out_index = i;
            return LV_OK;
        }
    }
    return E_STALE_HANDLE;
}

/* 协议域按 (别名, 主版本) 找：协议身份含主版本（§11.5 主版本不同即不兼容）。 */
static lv_err proto_find(const lv_meta *m, const char *alias, uint32_t major,
                         uint32_t *out_index)
{
    uint32_t i;

    if (m == NULL || alias == NULL || out_index == NULL) {
        return E_INTERNAL;
    }
    for (i = 0u; i < m->dom[LV_DOM_PROTOCOL].cap; ++i) {
        const lv_meta_entry *e = &m->dom[LV_DOM_PROTOCOL].entries[i];
        if ((e->flags & LV_ENTRY_LIVE) != 0u && e->major == major
            && strcmp(e->id, alias) == 0) {
            *out_index = i;
            return LV_OK;
        }
    }
    return E_STALE_HANDLE;
}

static lv_err dom_slot_alloc(const lv_meta *m, lv_domain d, uint32_t *out_slot)
{
    uint32_t i;

    if (m == NULL || out_slot == NULL || !dom_valid(d)) {
        return E_INTERNAL;
    }
    if (m->dom[d].count >= m->dom[d].cap) {
        return E_ARENA_FULL;
    }
    for (i = 0u; i < m->dom[d].cap; ++i) {
        if ((m->dom[d].entries[i].flags & LV_ENTRY_LIVE) == 0u) {
            *out_slot = i;
            return LV_OK;
        }
    }
    return E_ARENA_FULL; /* count<cap 但无空槽：状态自相矛盾 */
}

static void dom_add(lv_meta *m, lv_domain d, uint32_t slot, lv_meta_entry *e)
{
    m->dom[d].entries[slot] = *e;
    m->dom[d].count += 1u;
}

/* 归还槽位：清零（使规范字节确定），并维护计数。 */
static void dom_clear(lv_meta *m, lv_domain d, uint32_t slot)
{
    lv_meta_entry *e;

    if (m == NULL || !dom_valid(d) || slot >= m->dom[d].cap) {
        return;
    }
    e = &m->dom[d].entries[slot];
    if ((e->flags & LV_ENTRY_LIVE) == 0u) {
        return;
    }
    (void)memset(e, 0, sizeof *e);
    if (m->dom[d].count > 0u) {
        m->dom[d].count -= 1u;
    }
}

/* ------------------------------------------------------------------ 视图 */
static void entry_view(const lv_meta_entry *e, lv_domain d, lv_meta_view *out)
{
    (void)memset(out, 0, sizeof *out);
    out->id      = e->id;
    out->version = (d == LV_DOM_PROTOCOL) ? e->version : NULL;
    out->owner   = (d == LV_DOM_PROTOCOL) ? e->owner : NULL;
    out->hash    = (d == LV_DOM_PROTOCOL) ? e->hash : NULL;
    out->type    = e->type;
    out->state   = (lv_state)e->state;
    out->load_seq = e->load_seq;
    out->act_seq  = e->act_seq;
    out->group    = e->group;
    out->slot     = e->slot;
    out->serving  = (e->flags & LV_ENTRY_SERVING) != 0u;
    out->payload  = e->payload;
    out->payload_len = LV_META_PAYLOAD_MAX;
}

lv_err lv_meta_get(const lv_meta *m, lv_domain d, const char *id, lv_meta_view *out)
{
    uint32_t idx;
    lv_err   e;

    if (out == NULL) {
        return E_INTERNAL;
    }
    e = dom_find(m, d, id, &idx);
    if (e != LV_OK) {
        return e;
    }
    entry_view(&m->dom[d].entries[idx], d, out);
    return LV_OK;
}

/* 第 index 个存活条目（槽位序）。 */
lv_err lv_meta_at(const lv_meta *m, lv_domain d, uint32_t index, lv_meta_view *out)
{
    uint32_t i;
    uint32_t seen = 0u;

    if (m == NULL || out == NULL || m->magic != LV_META_MAGIC || !dom_valid(d)) {
        return E_INTERNAL;
    }
    for (i = 0u; i < m->dom[d].cap; ++i) {
        const lv_meta_entry *e = &m->dom[d].entries[i];
        if ((e->flags & LV_ENTRY_LIVE) == 0u) {
            continue;
        }
        if (seen == index) {
            entry_view(e, d, out);
            return LV_OK;
        }
        ++seen;
    }
    return E_STALE_HANDLE;
}

lv_err lv_meta_slot_server(const lv_meta *m, uint32_t slot, char *buf, size_t cap)
{
    uint32_t i;

    if (m == NULL || buf == NULL || cap == 0u || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    for (i = 0u; i < m->dom[LV_DOM_PLUGIN].cap; ++i) {
        const lv_meta_entry *e = &m->dom[LV_DOM_PLUGIN].entries[i];
        if ((e->flags & (LV_ENTRY_LIVE | LV_ENTRY_SERVING)) == (LV_ENTRY_LIVE | LV_ENTRY_SERVING)
            && e->slot == slot) {
            if (strlen(e->id) >= cap) {
                return E_ARENA_FULL;
            }
            (void)strcpy(buf, e->id);
            return LV_OK;
        }
    }
    return E_STALE_HANDLE;
}

/* ------------------------------------------------------------------ 逆日志 */

static void journal_init(lv_inv_record *r, lv_inv_op op, uint32_t group, const char *id)
{
    (void)memset(r, 0, sizeof *r);
    r->op = (uint32_t)op;
    r->group = group;
    if (id != NULL) {
        (void)copy_id(r->id, sizeof r->id, id);
    }
}

/* 写逆记录（先于效果；写不进 -> 效果不得发生，I0）。 */
static lv_err journal_push(lv_meta *m, const lv_inv_record *r)
{
    if (m == NULL || r == NULL || m->journal == NULL) {
        return E_INTERNAL;
    }
    if (m->journal_len >= m->journal_cap) {
        return E_ARENA_FULL;
    }
    m->journal[m->journal_len] = *r;
    m->journal_len += 1u;
    return LV_OK;
}

/* 弹出一条逆记录并清零槽位（残留字节会破坏快照比对，故清零）。 */
static lv_err journal_pop(lv_meta *m, lv_inv_record *out)
{
    if (m == NULL || out == NULL || m->journal_len == 0u) {
        return E_INTERNAL;
    }
    m->journal_len -= 1u;
    *out = m->journal[m->journal_len];
    (void)memset(&m->journal[m->journal_len], 0, sizeof(lv_inv_record));
    return LV_OK;
}

/* 效果完成后标记「逆可执行」。未标记的逆不得执行：否则会撤掉不属于本次效果的状态
 * （典型事故：旁路注册已占用了同一 id，回滚时把别人的登记注销掉）。 */
static void journal_mark_applied(lv_meta *m)
{
    if (m != NULL && m->journal_len > 0u) {
        m->journal[m->journal_len - 1u].applied = 1u;
    }
}

/* 执行一条逆动作。逆必须是幂等的：回滚时可能执行「效果尚未发生」的逆记录。 */
static lv_err inv_exec(lv_meta *m, const lv_inv_record *r)
{
    uint32_t idx;
    lv_domain d;

    if (m == NULL || r == NULL) {
        return E_INTERNAL;
    }
    if (r->applied == 0u) {
        return LV_OK; /* 效果未发生：无逆可执行 */
    }
    d = (lv_domain)r->domain;

    switch ((lv_inv_op)r->op) {
    case LV_INV_SEQ:
        m->load_seq_next = r->old_load_seq_next;
        m->act_seq_next  = r->old_act_seq_next;
        m->group_next    = r->old_group_next;
        return LV_OK;

    case LV_INV_REG_INSERT: {
        lv_end_record rec;
        lv_err e = lv_reg_end(m->reg, r->id, END_RELEASE, &rec);
        /* 回滚路径上可能尚未登记：END 的「未登记」是合法空操作。 */
        if (e == E_STALE_HANDLE) {
            return LV_OK;
        }
        return e;
    }

    case LV_INV_DOM_ADD:
        if (!dom_valid(d)) {
            return E_INTERNAL;
        }
        dom_clear(m, d, r->slot);
        return LV_OK;

    case LV_INV_ACTIVATE:
        if (!dom_valid(d)) {
            return E_INTERNAL;
        }
        if (dom_find(m, d, r->id, &idx) != LV_OK) {
            return LV_OK; /* 对象已不在：幂等空操作 */
        }
        m->dom[d].entries[idx].flags &= ~LV_ENTRY_SERVING;
        m->dom[d].entries[idx].act_seq = 0u;
        m->dom[d].entries[idx].slot = r->old_slot;
        return LV_OK;

    case LV_INV_PAYLOAD:
        if (!dom_valid(d)) {
            return E_INTERNAL;
        }
        if (dom_find(m, d, r->id, &idx) != LV_OK) {
            return LV_OK;
        }
        /* 逆要回到旧值，不是删除（§8.11 细节二）。 */
        (void)memcpy(m->dom[d].entries[idx].payload, r->old_payload,
                     (size_t)LV_META_PAYLOAD_MAX);
        return LV_OK;

    case LV_INV_SERVICE: {
        uint32_t old_idx;
        if (!dom_valid(d)) {
            return E_INTERNAL;
        }
        if (dom_find(m, d, r->id, &idx) == LV_OK) {
            lv_meta_entry *e = &m->dom[d].entries[idx];
            e->flags = r->old_flags;
            e->slot  = r->old_slot;
            e->act_seq = r->old_act_seq;
        }
        if (r->target[0] != '\0' && dom_find(m, d, r->target, &old_idx) == LV_OK) {
            m->dom[d].entries[old_idx].flags |= LV_ENTRY_SERVING; /* 切回原服务者 */
        }
        return LV_OK;
    }

    case LV_INV_NONE:
    case LV_INV__COUNT:
        break;
    }
    return E_INTERNAL;
}

/* 回滚一个动作组（加载/激活/自举失败时）：LIFO 执行该组已登记的逆。 */
static lv_err rollback_group(lv_meta *m, uint32_t group)
{
    lv_err first = LV_OK;

    if (m == NULL) {
        return E_INTERNAL;
    }
    while (m->journal_len > 0u
           && m->journal[m->journal_len - 1u].group == group) {
        lv_inv_record rec;
        lv_err        e = journal_pop(m, &rec);
        if (e != LV_OK) {
            return (first != LV_OK) ? first : e;
        }
        e = inv_exec(m, &rec);
        if (e != LV_OK && first == LV_OK) {
            first = e;
        }
    }
    return first;
}

/* 开启一个动作组：先登记「计数器回滚」的逆，再推计数器（R-2：逆先于效果）。 */
static lv_err group_begin(lv_meta *m, const char *id, uint32_t *out_group)
{
    lv_inv_record rec;
    uint32_t      g;
    lv_err        e;

    if (m == NULL || id == NULL || out_group == NULL) {
        return E_INTERNAL;
    }
    g = m->group_next;
    journal_init(&rec, LV_INV_SEQ, g, id);
    rec.old_load_seq_next = m->load_seq_next;
    rec.old_act_seq_next  = m->act_seq_next;
    rec.old_group_next    = m->group_next;
    e = journal_push(m, &rec);
    if (e != LV_OK) {
        return e;
    }
    m->group_next = g + 1u; /* 效果：动作组推进 */
    journal_mark_applied(m);
    *out_group = g;
    return LV_OK;
}

/* ------------------------------------------------------------------ A 块 */

/* 固定点自检入口：机制内核固定点是在位检查，不是可卸载对象。 */
static lv_tri fp_check_arena(const lv_meta *m, void *user)
{
    (void)user;
    if (m == NULL) {
        return TRI_UNDECIDABLE;
    }
    if (m->arena == NULL || lv_arena_used(m->arena) < m->arena_watermark) {
        return TRI_PROBLEM;
    }
    return TRI_LEGAL;
}

static lv_tri fp_check_handletab(const lv_meta *m, void *user)
{
    lv_state st;
    uint32_t ty;
    lv_err   e;

    (void)user;
    if (m == NULL) {
        return TRI_UNDECIDABLE;
    }
    if (m->reg == NULL) {
        return TRI_PROBLEM;
    }
    /* 探针：未登记 id 必须得到 E_STALE_HANDLE。登记表若答不出来，固定点不在位。 */
    e = lv_reg_lookup(m->reg, "kernel.selfcheck.probe", &st, &ty);
    if (e == E_STALE_HANDLE) {
        return TRI_LEGAL;
    }
    if (e == LV_OK) {
        return TRI_PROBLEM; /* 探针 id 被占用：登记表身份空间不可信 */
    }
    return TRI_UNDECIDABLE;
}

/* 判定器自检：I-R1 的两格必须都成立，否则「零判据返回通过」的路径存在。 */
static lv_tri fp_check_judge(const lv_meta *m, void *user)
{
    lv_report r;

    (void)m;
    (void)user;
    lv_report_init(&r, 0u);
    if (lv_report_project(&r) != TRI_LEGAL) {
        return TRI_PROBLEM; /* 预期为零时通过是合法结局 */
    }
    lv_report_init(&r, 1u);
    if (lv_report_project(&r) != TRI_PROBLEM) {
        return TRI_PROBLEM; /* I-R1：预期非零而检查为零必须非 LEGAL */
    }
    return TRI_LEGAL;
}

lv_err lv_meta_register_fixed_point(lv_meta *m, const char *id, lv_meta_check_fn fn, void *user)
{
    uint32_t idx;
    uint32_t slot;
    lv_meta_entry e;

    if (m == NULL || m->magic != LV_META_MAGIC || id == NULL) {
        return E_INTERNAL;
    }
    if (!id_ok(id)) {
        return E_INTERNAL;
    }
    if (dom_find(m, LV_DOM_FIXED_POINT, id, &idx) == LV_OK) {
        return E_TYPE_MISMATCH; /* 重复登记：id 是身份，不是标签 */
    }
    if (m->fp_used >= LV_META_MAX_FIXED_POINTS) {
        return E_ARENA_FULL;
    }
    if (dom_slot_alloc(m, LV_DOM_FIXED_POINT, &slot) != LV_OK) {
        return E_ARENA_FULL;
    }
    (void)memset(&e, 0, sizeof e);
    (void)copy_id(e.id, sizeof e.id, id);
    e.type = LV_META_REG_TYPE;
    e.state = (uint32_t)ST_READY; /* 固定点在位；生命周期态对它只是占位 */
    e.fn_index = m->fp_used;
    e.flags = LV_ENTRY_LIVE;
    m->fp_fn[m->fp_used] = fn;
    m->fp_user[m->fp_used] = user;
    m->fp_used += 1u;
    dom_add(m, LV_DOM_FIXED_POINT, slot, &e);
    return LV_OK;
}

uint32_t lv_meta_fixed_point_count(const lv_meta *m)
{
    return lv_meta_domain_count(m, LV_DOM_FIXED_POINT);
}

const char *lv_meta_fixed_point_id(const lv_meta *m, uint32_t index)
{
    lv_meta_view v;

    if (lv_meta_at(m, LV_DOM_FIXED_POINT, index, &v) != LV_OK) {
        return NULL;
    }
    return v.id;
}

lv_meta *lv_meta_create(lv_arena *a, lv_registry *reg, const lv_meta_config *cfg)
{
    lv_meta *m;
    size_t   entry_bytes;
    size_t   journal_bytes;
    uint32_t i;

    if (a == NULL || reg == NULL || cfg == NULL) {
        return NULL;
    }
    if (cfg->entry_capacity == 0u || cfg->protocol_capacity == 0u
        || cfg->journal_capacity == 0u) {
        return NULL;
    }
    if (cfg->entry_capacity > LV_META_CAP_MAX || cfg->protocol_capacity > LV_META_CAP_MAX
        || cfg->journal_capacity > LV_META_CAP_MAX) {
        return NULL;
    }

    m = (lv_meta *)lv_arena_alloc(a, sizeof *m, 8u);
    if (m == NULL) {
        return NULL;
    }
    (void)memset(m, 0, sizeof *m);

    m->magic = LV_META_MAGIC;
    m->abi_version = (uint16_t)LV_META_ABI_VERSION;
    m->arena = a;
    m->reg = reg;
    m->cfg = *cfg;

    entry_bytes = sizeof(lv_meta_entry);
    journal_bytes = sizeof(lv_inv_record);

    m->dom[LV_DOM_FIXED_POINT].cap = LV_META_MAX_FIXED_POINTS;
    m->dom[LV_DOM_PROTOCOL].cap = cfg->protocol_capacity;
    m->dom[LV_DOM_MODULE].cap = cfg->entry_capacity;
    m->dom[LV_DOM_PLUGIN].cap = cfg->entry_capacity;

    for (i = 0u; i < (uint32_t)LV_DOM__COUNT; ++i) {
        size_t n = (size_t)m->dom[i].cap * entry_bytes;
        m->dom[i].entries = (lv_meta_entry *)lv_arena_alloc(a, n, 8u);
        if (m->dom[i].entries == NULL) {
            return NULL;
        }
        (void)memset(m->dom[i].entries, 0, n);
    }

    m->journal_cap = cfg->journal_capacity;
    m->journal = (lv_inv_record *)lv_arena_alloc(
        a, (size_t)m->journal_cap * journal_bytes, 8u);
    if (m->journal == NULL) {
        return NULL;
    }
    (void)memset(m->journal, 0, (size_t)m->journal_cap * journal_bytes);

    m->load_seq_next = 1u;
    m->act_seq_next = 1u;
    m->group_next = 1u;

    /* A 块：登记机制内核固定点清单（§1.5.1）。三项都是「不可撤销的固定点」：
     * 撤销 arena/handletab/judge 就没有东西来执行撤销。 */
    if (lv_meta_register_fixed_point(m, "kernel.arena", fp_check_arena, NULL) != LV_OK
        || lv_meta_register_fixed_point(m, "kernel.handletab", fp_check_handletab, NULL) != LV_OK
        || lv_meta_register_fixed_point(m, "kernel.judge", fp_check_judge, NULL) != LV_OK) {
        return NULL;
    }

    m->arena_watermark = lv_arena_used(a);
    return m;
}

/* 自检：8 项，逐项恰好一次 pass/fail/unknown（I-R3）。 */
static void check_identity(const lv_meta *m, lv_report *r)
{
    if (m == NULL) {
        lv_report_unknown(r);
        return;
    }
    if (m->magic != LV_META_MAGIC) {
        lv_report_fail(r);
        return;
    }
    if (m->abi_version != (uint16_t)LV_META_ABI_VERSION || m->arena == NULL || m->reg == NULL) {
        lv_report_fail(r);
        return;
    }
    /* 热路径零分配的可检查判据：create 之后状态 arena 不得再增长。
     * 要求：a 必须是 meta 独占的 arena（契约写在 blocks.h）。 */
    if (lv_arena_used(m->arena) != m->arena_watermark || m->arena_watermark == 0u) {
        lv_report_fail(r);
        return;
    }
    lv_report_pass(r);
}

static void check_fixed_list(const lv_meta *m, lv_report *r)
{
    uint32_t n;
    uint32_t i;
    bool     all_builtin = true;

    if (m == NULL) {
        lv_report_unknown(r);
        return;
    }
    n = m->dom[LV_DOM_FIXED_POINT].count;
    if (n < LV_META_BUILTIN_FIXED_POINTS || n > LV_META_MAX_FIXED_POINTS) {
        lv_report_fail(r);
        return;
    }
    for (i = 0u; i < LV_META_BUILTIN_FIXED_POINTS; ++i) {
        const char *want = (i == LV_FP_ARENA) ? "kernel.arena"
                         : (i == LV_FP_HANDLETAB) ? "kernel.handletab"
                                                 : "kernel.judge";
        uint32_t idx;
        if (dom_find(m, LV_DOM_FIXED_POINT, want, &idx) != LV_OK) {
            all_builtin = false;
        }
    }
    if (all_builtin) {
        lv_report_pass(r);
    } else {
        lv_report_fail(r);
    }
}

static void check_fixed_entries(const lv_meta *m, lv_report *r)
{
    uint32_t i;

    if (m == NULL) {
        lv_report_unknown(r);
        return;
    }
    for (i = 0u; i < m->dom[LV_DOM_FIXED_POINT].cap; ++i) {
        const lv_meta_entry *e = &m->dom[LV_DOM_FIXED_POINT].entries[i];
        if ((e->flags & LV_ENTRY_LIVE) == 0u) {
            continue;
        }
        if (!id_ok(e->id) || e->type != LV_META_REG_TYPE
            || e->fn_index >= m->fp_used || m->fp_fn[e->fn_index] == NULL) {
            lv_report_fail(r);
            return;
        }
    }
    lv_report_pass(r);
}

static void check_fixed_not_plugin(const lv_meta *m, lv_report *r)
{
    uint32_t i;

    if (m == NULL) {
        lv_report_unknown(r);
        return;
    }
    for (i = 0u; i < m->dom[LV_DOM_FIXED_POINT].cap; ++i) {
        const lv_meta_entry *e = &m->dom[LV_DOM_FIXED_POINT].entries[i];
        uint32_t idx;
        if ((e->flags & LV_ENTRY_LIVE) == 0u) {
            continue;
        }
        /* §1.5.1 判据：不能给出逆的组件不得出现在插件清单中。 */
        if (dom_find(m, LV_DOM_PLUGIN, e->id, &idx) == LV_OK) {
            lv_report_fail(r);
            return;
        }
        if (dom_find(m, LV_DOM_MODULE, e->id, &idx) == LV_OK) {
            lv_report_fail(r);
            return;
        }
    }
    lv_report_pass(r);
}

static void check_domain_containers(const lv_meta *m, lv_report *r)
{
    uint32_t d;

    if (m == NULL) {
        lv_report_unknown(r);
        return;
    }
    for (d = 0u; d < (uint32_t)LV_DOM__COUNT; ++d) {
        if (m->dom[d].entries == NULL || m->dom[d].cap == 0u
            || m->dom[d].count > m->dom[d].cap) {
            lv_report_fail(r);
            return;
        }
    }
    lv_report_pass(r);
}

static void check_domain_entries(const lv_meta *m, lv_report *r)
{
    uint32_t d;

    if (m == NULL) {
        lv_report_unknown(r);
        return;
    }
    for (d = 0u; d < (uint32_t)LV_DOM__COUNT; ++d) {
        uint32_t i;
        for (i = 0u; i < m->dom[d].cap; ++i) {
            const lv_meta_entry *e = &m->dom[d].entries[i];
            if ((e->flags & LV_ENTRY_LIVE) == 0u) {
                continue;
            }
            if (!id_ok(e->id) || e->type != LV_META_REG_TYPE
                || (uint32_t)e->state >= (uint32_t)ST__COUNT) {
                lv_report_fail(r);
                return;
            }
            if ((lv_domain)d == LV_DOM_PROTOCOL) {
                uint32_t owner_idx;
                if (e->version[0] == '\0' || e->owner[0] == '\0'
                    || dom_find(m, LV_DOM_MODULE, e->owner, &owner_idx) != LV_OK) {
                    lv_report_fail(r);
                    return;
                }
            } else if ((lv_domain)d == LV_DOM_MODULE || (lv_domain)d == LV_DOM_PLUGIN) {
                lv_state st;
                uint32_t ty;
                lv_err   le = lv_reg_lookup(m->reg, e->id, &st, &ty);
                if (le == E_INTERNAL) {
                    lv_report_unknown(r); /* 登记表答不出来：判不了，不降格 */
                    return;
                }
                if (le != LV_OK || ty != e->type || (uint32_t)st != e->state) {
                    lv_report_fail(r);
                    return;
                }
            }
        }
    }
    lv_report_pass(r);
}

static void check_journal(const lv_meta *m, lv_report *r)
{
    uint32_t i;
    uint32_t d;

    if (m == NULL) {
        lv_report_unknown(r);
        return;
    }
    if (m->journal == NULL || m->journal_len > m->journal_cap) {
        lv_report_fail(r);
        return;
    }
    for (i = 0u; i < m->journal_cap; ++i) {
        uint32_t op = m->journal[i].op;
        if (op == (uint32_t)LV_INV_NONE) {
            if (i < m->journal_len) {
                lv_report_fail(r); /* 活跃区内出现空记录 */
                return;
            }
            continue;
        }
        if (op >= (uint32_t)LV_INV__COUNT) {
            lv_report_fail(r); /* 动作不在闭集 */
            return;
        }
    }
    /* R-2：每个在册的模块组/插件都必须在逆日志里有 REG_INSERT 逆记录。 */
    for (d = (uint32_t)LV_DOM_MODULE; d <= (uint32_t)LV_DOM_PLUGIN; ++d) {
        for (i = 0u; i < m->dom[d].cap; ++i) {
            const lv_meta_entry *e = &m->dom[d].entries[i];
            uint32_t j;
            bool     found = false;
            if ((e->flags & LV_ENTRY_LIVE) == 0u) {
                continue;
            }
            for (j = 0u; j < m->journal_len; ++j) {
                if (m->journal[j].op == (uint32_t)LV_INV_REG_INSERT
                    && strcmp(m->journal[j].id, e->id) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                lv_report_fail(r);
                return;
            }
        }
    }
    lv_report_pass(r);
}

static void check_order_and_service(const lv_meta *m, lv_report *r)
{
    uint32_t d;

    if (m == NULL) {
        lv_report_unknown(r);
        return;
    }
    if (m->load_seq_next == 0u || m->act_seq_next == 0u) {
        lv_report_fail(r);
        return;
    }
    /* 固定点不是加载对象：不参与加载序/激活序判定（它是内核固定点，§1.5.1）。 */
    for (d = (uint32_t)LV_DOM_PROTOCOL; d < (uint32_t)LV_DOM__COUNT; ++d) {
        uint32_t i;
        for (i = 0u; i < m->dom[d].cap; ++i) {
            const lv_meta_entry *e = &m->dom[d].entries[i];
            if ((e->flags & LV_ENTRY_LIVE) == 0u) {
                continue;
            }
            if (e->load_seq == 0u || e->load_seq >= m->load_seq_next) {
                lv_report_fail(r);
                return;
            }
            if (e->act_seq >= m->act_seq_next) {
                lv_report_fail(r);
                return;
            }
            if ((e->flags & LV_ENTRY_SERVING) != 0u) {
                /* 服务栅栏必须由激活产生：服务者必有激活序（激活序与加载序正交，
                 * 但「正在服务」蕴含「曾被激活」）。 */
                if (e->act_seq == 0u) {
                    lv_report_fail(r);
                    return;
                }
                /* I-D：同一槽位至多一个服务者（切换边界恰好一个，见报告降级说明）。 */
                if (e->slot != 0u) {
                    uint32_t j;
                    uint32_t n = 0u;
                    for (j = 0u; j < m->dom[LV_DOM_PLUGIN].cap; ++j) {
                        const lv_meta_entry *o = &m->dom[LV_DOM_PLUGIN].entries[j];
                        if ((o->flags & (LV_ENTRY_LIVE | LV_ENTRY_SERVING))
                                == (LV_ENTRY_LIVE | LV_ENTRY_SERVING)
                            && o->slot == e->slot) {
                            n += 1u;
                        }
                    }
                    if (n != 1u) {
                        lv_report_fail(r);
                        return;
                    }
                }
            }
        }
    }
    lv_report_pass(r);
}

lv_tri lv_selfcheck(const lv_meta *m, lv_report *out)
{
    lv_report r;

    lv_report_init(&r, LV_META_SELFCHECK_CHECKS);
    check_identity(m, &r);
    check_fixed_list(m, &r);
    check_fixed_entries(m, &r);
    check_fixed_not_plugin(m, &r);
    check_domain_containers(m, &r);
    check_domain_entries(m, &r);
    check_journal(m, &r);
    check_order_and_service(m, &r);

    if (out != NULL) {
        *out = r;
    }
    return lv_report_project(&r);
}

/* ------------------------------------------------------------------ 规范字节 */

typedef struct {
    unsigned char *buf;
    size_t         cap;
    size_t         len;
    uint64_t       digest;
} lv_ser_sink;

static void sink_u8(lv_ser_sink *s, uint8_t v)
{
    if (s->buf != NULL && s->len < s->cap) {
        s->buf[s->len] = v;
    }
    s->digest ^= (uint64_t)v;
    s->digest *= 1099511628211ULL;
    s->len += 1u;
}

static void sink_u16(lv_ser_sink *s, uint16_t v)
{
    sink_u8(s, (uint8_t)(v & 0xFFu));
    sink_u8(s, (uint8_t)((v >> 8) & 0xFFu));
}

static void sink_u32(lv_ser_sink *s, uint32_t v)
{
    sink_u8(s, (uint8_t)(v & 0xFFu));
    sink_u8(s, (uint8_t)((v >> 8) & 0xFFu));
    sink_u8(s, (uint8_t)((v >> 16) & 0xFFu));
    sink_u8(s, (uint8_t)((v >> 24) & 0xFFu));
}

static void sink_u64(lv_ser_sink *s, uint64_t v)
{
    sink_u32(s, (uint32_t)(v & 0xFFFFFFFFu));
    sink_u32(s, (uint32_t)((v >> 32) & 0xFFFFFFFFu));
}

static void sink_bytes(lv_ser_sink *s, const unsigned char *p, size_t n)
{
    size_t i;
    for (i = 0u; i < n; ++i) {
        sink_u8(s, p[i]);
    }
}

static void sink_entry(lv_ser_sink *s, const lv_meta_entry *e)
{
    sink_bytes(s, (const unsigned char *)e->id, sizeof e->id);
    sink_bytes(s, (const unsigned char *)e->version, sizeof e->version);
    sink_bytes(s, (const unsigned char *)e->owner, sizeof e->owner);
    sink_bytes(s, (const unsigned char *)e->hash, sizeof e->hash);
    sink_u32(s, e->type);
    sink_u32(s, e->state);
    sink_u32(s, e->major);
    sink_u32(s, e->load_seq);
    sink_u32(s, e->act_seq);
    sink_u32(s, e->group);
    sink_u32(s, e->slot);
    sink_u32(s, e->fn_index);
    sink_u32(s, e->flags);
    sink_bytes(s, e->payload, (size_t)LV_META_PAYLOAD_MAX);
}

static void sink_journal(lv_ser_sink *s, const lv_inv_record *r)
{
    sink_u32(s, r->op);
    sink_u32(s, r->group);
    sink_bytes(s, (const unsigned char *)r->id, sizeof r->id);
    sink_bytes(s, (const unsigned char *)r->target, sizeof r->target);
    sink_u32(s, r->domain);
    sink_u32(s, r->slot);
    sink_u32(s, r->old_state);
    sink_u32(s, r->old_slot);
    sink_u32(s, r->old_serving);
    sink_u32(s, r->old_flags);
    sink_u32(s, r->old_act_seq);
    sink_u32(s, r->old_load_seq_next);
    sink_u32(s, r->old_act_seq_next);
    sink_u32(s, r->old_group_next);
    sink_u32(s, r->applied);
    sink_u64(s, r->old_u64);
    sink_bytes(s, r->old_payload, (size_t)LV_META_PAYLOAD_MAX);
}

static void meta_ser_walk(const lv_meta *m, lv_ser_sink *s)
{
    uint32_t d;
    uint32_t i;

    sink_u32(s, m->magic);
    sink_u16(s, m->abi_version);
    sink_u16(s, (uint16_t)LV_META_SER_VERSION);
    sink_u16(s, (uint16_t)LV_META_DIGEST_VERSION);
    sink_u16(s, 0u);
    sink_u64(s, (uint64_t)m->arena_watermark);
    sink_u32(s, m->load_seq_next);
    sink_u32(s, m->act_seq_next);
    sink_u32(s, m->group_next);
    sink_u32(s, m->journal_len);
    sink_u32(s, m->journal_cap);
    for (d = 0u; d < (uint32_t)LV_DOM__COUNT; ++d) {
        sink_u32(s, m->dom[d].cap);
        sink_u32(s, m->dom[d].count);
    }
    for (d = 0u; d < (uint32_t)LV_DOM__COUNT; ++d) {
        for (i = 0u; i < m->dom[d].cap; ++i) {
            sink_entry(s, &m->dom[d].entries[i]);
        }
    }
    for (i = 0u; i < m->journal_cap; ++i) {
        sink_journal(s, &m->journal[i]);
    }
}

size_t lv_meta_serialized_size(const lv_meta *m)
{
    size_t n;
    uint32_t d;

    if (m == NULL || m->magic != LV_META_MAGIC) {
        return 0u;
    }
    n = 72u; /* 固定头：magic..dom cap/count */
    for (d = 0u; d < (uint32_t)LV_DOM__COUNT; ++d) {
        n += (size_t)m->dom[d].cap * LV_ENTRY_SER_BYTES;
    }
    n += (size_t)m->journal_cap * LV_JOURNAL_SER_BYTES;
    return n;
}

lv_err lv_meta_serialize(const lv_meta *m, unsigned char *buf, size_t cap, size_t *out_len)
{
    lv_ser_sink s;
    size_t      need;

    if (m == NULL || out_len == NULL || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    need = lv_meta_serialized_size(m);
    if (need == 0u) {
        return E_INTERNAL;
    }
    *out_len = need + 8u; /* 末尾 8 字节摘要 */
    if (buf == NULL || cap < need + 8u) {
        return E_ARENA_FULL;
    }
    (void)memset(&s, 0, sizeof s);
    s.buf = buf;
    s.cap = need;
    s.digest = 14695981039346656037ULL;
    meta_ser_walk(m, &s);
    if (s.len != need) {
        return E_INTERNAL;
    }
    sink_u64(&s, s.digest); /* 摘要写在末尾，但不再参与自身计算 */
    return LV_OK;
}

/* 只算规范字节摘要（不落缓冲）：快照比对用，避免分配。 */
static uint64_t meta_ser_digest(const lv_meta *m)
{
    lv_ser_sink s;

    (void)memset(&s, 0, sizeof s);
    s.digest = 14695981039346656037ULL;
    meta_ser_walk(m, &s);
    return s.digest;
}

/* ------------------------------------------------------------------ 快照 */

lv_snapshot *lv_meta_snapshot(lv_meta *m, lv_arena *a)
{
    lv_snapshot *snap;
    lv_ser_sink  s;
    size_t       need;

    if (m == NULL || a == NULL || m->magic != LV_META_MAGIC) {
        return NULL;
    }
    need = lv_meta_serialized_size(m);
    if (need == 0u) {
        return NULL;
    }
    snap = (lv_snapshot *)lv_arena_alloc(a, sizeof *snap + need, 8u);
    if (snap == NULL) {
        return NULL;
    }
    (void)memset(snap, 0, sizeof *snap);

    (void)memset(&s, 0, sizeof s);
    s.buf = snap->bytes;
    s.cap = need;
    s.digest = 14695981039346656037ULL;
    meta_ser_walk(m, &s);
    if (s.len != need) {
        return NULL;
    }

    snap->ser_version = (uint16_t)LV_META_SER_VERSION;
    snap->digest_version = (uint16_t)LV_META_DIGEST_VERSION;
    snap->len = need;
    snap->digest = s.digest;
    snap->journal_len = m->journal_len;
    snap->load_seq_next = m->load_seq_next;
    snap->act_seq_next = m->act_seq_next;
    snap->arena_used = lv_arena_used(m->arena);
    snap->reg_active = lv_reg_active_count(m->reg);
    {
        uint32_t d;
        for (d = 0u; d < (uint32_t)LV_DOM__COUNT; ++d) {
            snap->dom_count[d] = m->dom[d].count;
        }
    }
    return snap;
}

size_t lv_snapshot_len(const lv_snapshot *s)
{
    return s == NULL ? 0u : s->len;
}

uint64_t lv_snapshot_digest(const lv_snapshot *s)
{
    return s == NULL ? 0u : s->digest;
}

const unsigned char *lv_snapshot_bytes(const lv_snapshot *s)
{
    return s == NULL ? NULL : s->bytes;
}

uint32_t lv_snapshot_journal_len(const lv_snapshot *s)
{
    return s == NULL ? 0u : s->journal_len;
}

/* 快照差异：10 项记账（载体形态 + 判法，规格 §14.1）。 */
bool lv_meta_snapshot_equal(const lv_meta *m, const lv_snapshot *snap, lv_report *diff)
{
    lv_report r;
    uint32_t  d;
    bool      ok = true;

    lv_report_init(&r, LV_META_SNAPSHOT_CHECKS);
    if (m == NULL || snap == NULL || m->magic != LV_META_MAGIC) {
        uint32_t i;
        for (i = 0u; i < LV_META_SNAPSHOT_CHECKS; ++i) {
            lv_report_unknown(&r);
        }
        if (diff != NULL) {
            *diff = r;
        }
        return false;
    }

    /* 1) 规范字节长度 */
    if (snap->len == lv_meta_serialized_size(m)) {
        lv_report_pass(&r);
    } else {
        lv_report_fail(&r);
        ok = false;
    }
    /* 2) 规范字节摘要（摘要算法版本必须一致，否则显式失败：不静默重算） */
    if (snap->digest_version == (uint16_t)LV_META_DIGEST_VERSION
        && snap->ser_version == (uint16_t)LV_META_SER_VERSION) {
        if (snap->digest == meta_ser_digest(m)) {
            lv_report_pass(&r);
        } else {
            lv_report_fail(&r);
            ok = false;
        }
    } else {
        lv_report_fail(&r);
        ok = false;
    }
    /* 3) arena 用量（加载期零分配：卸载后必须回到快照值） */
    if (lv_arena_used(m->arena) == snap->arena_used) {
        lv_report_pass(&r);
    } else {
        lv_report_fail(&r);
        ok = false;
    }
    /* 4-7) 逐域登记数 */
    for (d = 0u; d < (uint32_t)LV_DOM__COUNT; ++d) {
        if (m->dom[d].count == snap->dom_count[d]) {
            lv_report_pass(&r);
        } else {
            lv_report_fail(&r);
            ok = false;
        }
    }
    /* 8) 逆日志长度 */
    if (m->journal_len == snap->journal_len) {
        lv_report_pass(&r);
    } else {
        lv_report_fail(&r);
        ok = false;
    }
    /* 9) 序计数器 */
    if (m->load_seq_next == snap->load_seq_next && m->act_seq_next == snap->act_seq_next) {
        lv_report_pass(&r);
    } else {
        lv_report_fail(&r);
        ok = false;
    }
    /* 10) 登记表可服务集合大小 */
    if (lv_reg_active_count(m->reg) == snap->reg_active) {
        lv_report_pass(&r);
    } else {
        lv_report_fail(&r);
        ok = false;
    }

    if (diff != NULL) {
        *diff = r;
    }
    return ok && r.failures == 0u && r.checked == LV_META_SNAPSHOT_CHECKS;
}

lv_err lv_meta_unwind_to(lv_meta *m, const lv_snapshot *snap)
{
    if (m == NULL || snap == NULL || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    if (snap->ser_version != (uint16_t)LV_META_SER_VERSION
        || snap->digest_version != (uint16_t)LV_META_DIGEST_VERSION) {
        return E_TYPE_MISMATCH; /* 版本不符显式失败，不静默重算 */
    }
    if (snap->len != lv_meta_serialized_size(m)) {
        return E_TYPE_MISMATCH;
    }
    if (m->journal_len < snap->journal_len) {
        return E_INTERNAL; /* 快照边界在已弹出的逆之下：不可达 */
    }
    while (m->journal_len > snap->journal_len) {
        lv_inv_record rec;
        lv_err        e = journal_pop(m, &rec);
        if (e != LV_OK) {
            return e;
        }
        e = inv_exec(m, &rec);
        if (e != LV_OK) {
            return e; /* 逆执行失败即停，不掩盖、不跳过 */
        }
    }
    return LV_OK;
}

uint32_t lv_meta_journal_len(const lv_meta *m)
{
    if (m == NULL || m->magic != LV_META_MAGIC) {
        return 0u;
    }
    return m->journal_len;
}

/* ------------------------------------------------------------------ B/C 装载链 */

void lv_load_result_init(lv_load_result *r)
{
    if (r == NULL) {
        return;
    }
    (void)memset(r, 0, sizeof *r);
    r->verdict = TRI_UNDECIDABLE;
    r->err = E_UNJUDGED;
    r->rule = NULL;
    r->pos.line = 0u;
    r->pos.col = 0u;
}

static lv_tri load_fail(lv_load_result *out, lv_tri verdict, lv_err err, const char *rule)
{
    if (out != NULL) {
        out->verdict = verdict;
        out->err = err;
        out->rule = rule;
        out->load_seq = 0u;
        out->group = 0u;
    }
    return verdict;
}

/* 协议声明提取（模块清单 protocols[i]） */
typedef struct {
    char     alias[LV_META_ID_MAX];
    char     version[LV_META_VER_MAX];
    char     hash[LV_META_HASH_MAX + 1u];
    uint32_t major;
} lv_proto_decl;

static bool extract_proto_decl(const lv_doc *elem, lv_proto_decl *out)
{
    const lv_doc *n;
    const char   *s = NULL;
    size_t        len = 0u;

    (void)memset(out, 0, sizeof *out);
    n = lv_doc_get(elem, "id");
    if (!lv_doc_as_str(n, &s, &len) || !copy_id(out->alias, sizeof out->alias, s)) {
        return false;
    }
    n = lv_doc_get(elem, "version");
    if (!lv_doc_as_str(n, &s, &len) || !copy_id(out->version, sizeof out->version, s)) {
        return false;
    }
    if (!version_major(out->version, &out->major)) {
        return false;
    }
    n = lv_doc_get(elem, "interface_hash");
    if (!lv_doc_as_str(n, &s, &len) || !copy_id(out->hash, sizeof out->hash, s)) {
        return false;
    }
    return true;
}

/* 引用提取（插件 implements/requires[i]）：id 是 "<alias>@<major>.<minor>"。 */
static bool extract_proto_ref(const lv_doc *elem, char *alias, size_t alias_cap,
                              uint32_t *major, const char **content)
{
    const lv_doc *n;
    const char   *s = NULL;
    size_t        len = 0u;

    n = lv_doc_get(elem, "id");
    if (!lv_doc_as_str(n, &s, &len) || !proto_ref_split(s, alias, alias_cap, major)) {
        return false;
    }
    n = lv_doc_get(elem, "content");
    if (!lv_doc_as_str(n, &s, &len)) {
        return false;
    }
    if (content != NULL) {
        *content = s;
    }
    return true;
}

/* 逆记录：登记表插入的逆（注销）。 */
static lv_err push_inv_reg(lv_meta *m, uint32_t group, const char *id)
{
    lv_inv_record rec;
    journal_init(&rec, LV_INV_REG_INSERT, group, id);
    rec.domain = (uint32_t)LV_DOM_MODULE;
    return journal_push(m, &rec);
}

/* 逆记录：域表槽位追加的逆（清槽）。 */
static lv_err push_inv_dom(lv_meta *m, uint32_t group, const char *id,
                           lv_domain d, uint32_t slot)
{
    lv_inv_record rec;
    journal_init(&rec, LV_INV_DOM_ADD, group, id);
    rec.domain = (uint32_t)d;
    rec.slot = slot;
    return journal_push(m, &rec);
}

/* 预检：模块组。全部通过才可能发生效果（原子性）。 */
static lv_tri preflight_module(lv_meta *m, const lv_doc *root, lv_load_result *out)
{
    const lv_doc *n;
    const char   *module = NULL;
    size_t        len = 0u;
    char          mid[LV_META_ID_MAX];
    uint32_t      np = 0u;
    uint32_t      i;
    uint32_t      idx;

    n = lv_doc_get(root, "module");
    if (!lv_doc_as_str(n, &module, &len)) {
        return load_fail(out, TRI_UNDECIDABLE, E_INTERNAL, "meta.extract_module");
    }
    if (!copy_id(mid, sizeof mid, module)) {
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.id_fit");
    }
    if (!id_ok(mid)) {
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.id_form");
    }
    if (dom_find(m, LV_DOM_MODULE, mid, &idx) == LV_OK
        || dom_find(m, LV_DOM_PLUGIN, mid, &idx) == LV_OK
        || dom_find(m, LV_DOM_FIXED_POINT, mid, &idx) == LV_OK) {
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.id_dup");
    }

    /* 加载序 1：依赖的模块组必须已加载（拓扑序；成环时必有一端先加载 -> 被拒）。 */
    n = lv_doc_get(root, "requires_modules");
    for (i = 0u; i < (n != NULL ? lv_doc_count(n) : 0u); ++i) {
        const char *dep = NULL;
        size_t      dlen = 0u;
        if (!lv_doc_as_str(lv_doc_at(n, i), &dep, &dlen)) {
            return load_fail(out, TRI_UNDECIDABLE, E_INTERNAL, "meta.extract_requires");
        }
        if (dom_find(m, LV_DOM_MODULE, dep, &idx) != LV_OK) {
            /* 协议/依赖先于实现：加载序硬约束（§4.2） */
            return load_fail(out, TRI_PROBLEM, E_NOT_READY, "meta.load_order");
        }
    }

    /* 协议声明：容量 + 全局唯一（别名+主版本）。 */
    n = lv_doc_get(root, "protocols");
    np = (n != NULL) ? lv_doc_count(n) : 0u;
    if (np > 0u) {
        if (m->dom[LV_DOM_PROTOCOL].count + np > m->dom[LV_DOM_PROTOCOL].cap) {
            return load_fail(out, TRI_PROBLEM, E_ARENA_FULL, "meta.capacity");
        }
        for (i = 0u; i < np; ++i) {
            lv_proto_decl d;
            if (!extract_proto_decl(lv_doc_at(n, i), &d)) {
                return load_fail(out, TRI_UNDECIDABLE, E_INTERNAL, "meta.extract_protocol");
            }
            if (proto_find(m, d.alias, d.major, &idx) == LV_OK) {
                return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.proto_dup");
            }
        }
    }

    /* 条目槽位 + 逆日志容量（np 协议 + SEQ/REG/DOM = np+3）。 */
    if (m->dom[LV_DOM_MODULE].count >= m->dom[LV_DOM_MODULE].cap) {
        return load_fail(out, TRI_PROBLEM, E_ARENA_FULL, "meta.capacity");
    }
    if (m->journal_len + np + 3u > m->journal_cap) {
        return load_fail(out, TRI_PROBLEM, E_ARENA_FULL, "meta.capacity");
    }
    return TRI_LEGAL;
}

static lv_tri commit_module(lv_meta *m, const lv_doc *root, lv_load_result *out)
{
    const lv_doc *n;
    const char   *module = NULL;
    size_t        len = 0u;
    char          mid[LV_META_ID_MAX];
    uint32_t      g = 0u;
    uint32_t      seq;
    uint32_t      i;
    uint32_t      np;
    uint32_t      slot;
    lv_meta_entry e;
    lv_err        err;

    n = lv_doc_get(root, "module");
    (void)lv_doc_as_str(n, &module, &len);
    (void)copy_id(mid, sizeof mid, module);

    err = group_begin(m, mid, &g);
    if (err != LV_OK) {
        return load_fail(out, TRI_PROBLEM, err, "meta.capacity");
    }
    seq = m->load_seq_next; /* 效果：分配加载序 */
    m->load_seq_next = seq + 1u;

    /* 效果 1：登记表插入（逆已先登记）。 */
    err = push_inv_reg(m, g, mid);
    if (err == LV_OK) {
        err = lv_reg_insert(m->reg, mid, LV_META_REG_TYPE);
        if (err == LV_OK) {
            journal_mark_applied(m); /* 登记项已插入：此后失败必须能注销 */
            err = lv_reg_transition(m->reg, mid, ST_LOADING);
        }
        if (err == LV_OK) {
            err = lv_reg_transition(m->reg, mid, ST_READY);
        }
    }

    /* 效果 2..n：协议声明入协议域。 */
    np = (lv_doc_get(root, "protocols") != NULL) ? lv_doc_count(lv_doc_get(root, "protocols")) : 0u;
    for (i = 0u; i < np && err == LV_OK; ++i) {
        lv_proto_decl d;
        if (!extract_proto_decl(lv_doc_at(lv_doc_get(root, "protocols"), i), &d)) {
            err = E_INTERNAL;
            break;
        }
        err = dom_slot_alloc(m, LV_DOM_PROTOCOL, &slot);
        if (err == LV_OK) {
            err = push_inv_dom(m, g, mid, LV_DOM_PROTOCOL, slot);
        }
        if (err != LV_OK) {
            break;
        }
        (void)memset(&e, 0, sizeof e);
        (void)copy_id(e.id, sizeof e.id, d.alias);
        (void)copy_id(e.version, sizeof e.version, d.version);
        (void)copy_id(e.owner, sizeof e.owner, mid);
        (void)copy_id(e.hash, sizeof e.hash, d.hash);
        e.type = LV_META_REG_TYPE;
        e.state = (uint32_t)ST_READY;
        e.major = d.major;
        e.load_seq = seq;
        e.group = g;
        e.flags = LV_ENTRY_LIVE;
        dom_add(m, LV_DOM_PROTOCOL, slot, &e);
        journal_mark_applied(m);
    }

    /* 效果 n+1：模块组入模块域。 */
    if (err == LV_OK) {
        err = dom_slot_alloc(m, LV_DOM_MODULE, &slot);
        if (err == LV_OK) {
            err = push_inv_dom(m, g, mid, LV_DOM_MODULE, slot);
        }
        if (err == LV_OK) {
            (void)memset(&e, 0, sizeof e);
            (void)copy_id(e.id, sizeof e.id, mid);
            e.type = LV_META_REG_TYPE;
            e.state = (uint32_t)ST_READY;
            e.load_seq = seq;
            e.group = g;
            e.flags = LV_ENTRY_LIVE;
            dom_add(m, LV_DOM_MODULE, slot, &e);
            journal_mark_applied(m);
        }
    }

    if (err != LV_OK) {
        (void)rollback_group(m, g);
        return load_fail(out, TRI_PROBLEM, err, "meta.registry");
    }

    out->verdict = TRI_LEGAL;
    out->err = LV_OK;
    out->rule = NULL;
    out->load_seq = seq;
    out->group = g;
    return TRI_LEGAL;
}

static lv_tri preflight_plugin(lv_meta *m, const lv_doc *root, lv_load_result *out)
{
    const lv_doc *n;
    const char   *id = NULL;
    size_t        len = 0u;
    char          pid[LV_META_ID_MAX];
    uint32_t      idx;
    uint32_t      i;
    const char   *keys[2];

    n = lv_doc_get(root, "id");
    if (!lv_doc_as_str(n, &id, &len)) {
        return load_fail(out, TRI_UNDECIDABLE, E_INTERNAL, "meta.extract_id");
    }
    if (!copy_id(pid, sizeof pid, id)) {
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.id_fit");
    }
    if (!id_ok(pid)) {
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.id_form");
    }
    if (dom_find(m, LV_DOM_PLUGIN, pid, &idx) == LV_OK
        || dom_find(m, LV_DOM_MODULE, pid, &idx) == LV_OK
        || dom_find(m, LV_DOM_FIXED_POINT, pid, &idx) == LV_OK) {
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.id_dup");
    }

    /* 加载序 2（协议先于实现，硬约束）：implements / requires 的协议必须已加载。
     * 注意：语境（ctx）只让 schema 能判「协议存在」；装载链还要求「协议先到」。 */
    keys[0] = "implements";
    keys[1] = "requires";
    for (i = 0u; i < 2u; ++i) {
        const lv_doc *seq = lv_doc_get(root, keys[i]);
        uint32_t      k;
        for (k = 0u; k < (seq != NULL ? lv_doc_count(seq) : 0u); ++k) {
            char     alias[LV_META_ID_MAX];
            uint32_t major = 0u;
            if (!extract_proto_ref(lv_doc_at(seq, k), alias, sizeof alias, &major, NULL)) {
                return load_fail(out, TRI_UNDECIDABLE, E_INTERNAL, "meta.extract_proto_ref");
            }
            if (proto_find(m, alias, major, &idx) != LV_OK) {
                return load_fail(out, TRI_PROBLEM, E_NOT_READY, "meta.load_order");
            }
        }
    }

    if (m->dom[LV_DOM_PLUGIN].count >= m->dom[LV_DOM_PLUGIN].cap) {
        return load_fail(out, TRI_PROBLEM, E_ARENA_FULL, "meta.capacity");
    }
    if (m->journal_len + 3u > m->journal_cap) {
        return load_fail(out, TRI_PROBLEM, E_ARENA_FULL, "meta.capacity");
    }
    return TRI_LEGAL;
}

static lv_tri commit_plugin(lv_meta *m, const lv_doc *root, lv_load_result *out)
{
    const char *id = NULL;
    size_t      len = 0u;
    char        pid[LV_META_ID_MAX];
    uint32_t    g = 0u;
    uint32_t    seq;
    uint32_t    slot;
    lv_meta_entry e;
    lv_err      err;

    (void)lv_doc_as_str(lv_doc_get(root, "id"), &id, &len);
    (void)copy_id(pid, sizeof pid, id);

    err = group_begin(m, pid, &g);
    if (err != LV_OK) {
        return load_fail(out, TRI_PROBLEM, err, "meta.capacity");
    }
    seq = m->load_seq_next;
    m->load_seq_next = seq + 1u;

    err = push_inv_reg(m, g, pid);
    if (err == LV_OK) {
        err = lv_reg_insert(m->reg, pid, LV_META_REG_TYPE);
        if (err == LV_OK) {
            journal_mark_applied(m); /* 登记项已插入：此后失败必须能注销 */
            err = lv_reg_transition(m->reg, pid, ST_LOADING);
        }
        if (err == LV_OK) {
            err = lv_reg_transition(m->reg, pid, ST_READY);
        }
    }
    if (err == LV_OK) {
        err = dom_slot_alloc(m, LV_DOM_PLUGIN, &slot);
        if (err == LV_OK) {
            err = push_inv_dom(m, g, pid, LV_DOM_PLUGIN, slot);
        }
        if (err == LV_OK) {
            (void)memset(&e, 0, sizeof e);
            (void)copy_id(e.id, sizeof e.id, pid);
            e.type = LV_META_REG_TYPE;
            e.state = (uint32_t)ST_READY;
            e.load_seq = seq;
            e.group = g;
            e.flags = LV_ENTRY_LIVE;
            dom_add(m, LV_DOM_PLUGIN, slot, &e);
            journal_mark_applied(m);
        }
    }

    if (err != LV_OK) {
        (void)rollback_group(m, g);
        return load_fail(out, TRI_PROBLEM, err, "meta.registry");
    }
    out->verdict = TRI_LEGAL;
    out->err = LV_OK;
    out->rule = NULL;
    out->load_seq = seq;
    out->group = g;
    return TRI_LEGAL;
}

lv_tri lv_meta_load_doc(lv_meta *m, const lv_doc *root, lv_load_kind kind,
                        const lv_ctx *ctx, lv_load_result *out)
{
    lv_manifest_kind mk;
    lv_schema_result sr;
    lv_tri           v;

    if (out != NULL) {
        lv_load_result_init(out);
    }
    if (out == NULL) {
        return TRI_UNDECIDABLE;
    }
    if (m == NULL || root == NULL || m->magic != LV_META_MAGIC) {
        return load_fail(out, TRI_UNDECIDABLE, E_UNJUDGED, "meta.input_missing");
    }

    switch (kind) {
    case LV_LOAD_MODULE_GROUP:
        mk = LV_MANIFEST_MODULE;
        break;
    case LV_LOAD_PLUGIN:
        mk = LV_MANIFEST_PLUGIN;
        break;
    case LV_LOAD__COUNT:
    default:
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.load_kind");
    }

    /* 校验：schema 层（D-007 语境）。UNDECIDABLE 不得降格为 PROBLEM。 */
    lv_schema_result_init(&sr);
    v = lv_schema_validate_doc(root, mk, ctx, &sr);
    out->checks = sr.report.checked;
    if (v == TRI_PROBLEM) {
        out->pos = sr.pos;
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH,
                         (sr.rule != NULL) ? sr.rule : "schema.problem");
    }
    if (v == TRI_UNDECIDABLE) {
        out->pos = sr.pos;
        return load_fail(out, TRI_UNDECIDABLE, E_UNJUDGED,
                         (sr.rule != NULL) ? sr.rule : "schema.undecidable");
    }

    /* 登记：三层同构的第二、三步（预检 -> 效果 + 逆记录）。 */
    switch (kind) {
    case LV_LOAD_MODULE_GROUP:
        v = preflight_module(m, root, out);
        if (v != TRI_LEGAL) {
            return v;
        }
        return commit_module(m, root, out);
    case LV_LOAD_PLUGIN:
        v = preflight_plugin(m, root, out);
        if (v != TRI_LEGAL) {
            return v;
        }
        return commit_plugin(m, root, out);
    case LV_LOAD__COUNT:
    default:
        return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "meta.load_kind");
    }
}

lv_tri lv_meta_load_text(lv_meta *m, lv_arena *scratch, const char *text, size_t len,
                         lv_load_kind kind, const lv_ctx *ctx, lv_load_result *out)
{
    lv_doc *doc = NULL;
    lv_pos  pos;
    const char *msg = NULL;
    lv_tri  t;

    if (out != NULL) {
        lv_load_result_init(out);
    }
    if (out == NULL) {
        return TRI_UNDECIDABLE;
    }
    if (m == NULL || scratch == NULL || text == NULL || m->magic != LV_META_MAGIC) {
        return load_fail(out, TRI_UNDECIDABLE, E_UNJUDGED, "meta.input_missing");
    }
    pos.line = 0u;
    pos.col = 0u;
    t = lv_doc_parse(scratch, text, len, &doc, &pos, &msg);
    if (t != TRI_LEGAL) {
        out->pos = pos;
        if (t == TRI_PROBLEM) {
            return load_fail(out, TRI_PROBLEM, E_TYPE_MISMATCH, "parse");
        }
        return load_fail(out, TRI_UNDECIDABLE, E_UNJUDGED, "parse");
    }
    return lv_meta_load_doc(m, doc, kind, ctx, out);
}

lv_tri lv_meta_load_module_group(lv_meta *m, const lv_doc *root, const lv_ctx *ctx,
                                 lv_load_result *out)
{
    return lv_meta_load_doc(m, root, LV_LOAD_MODULE_GROUP, ctx, out);
}

lv_tri lv_meta_load_plugin(lv_meta *m, const lv_doc *root, const lv_ctx *ctx,
                           lv_load_result *out)
{
    return lv_meta_load_doc(m, root, LV_LOAD_PLUGIN, ctx, out);
}

/* ------------------------------------------------------------------ D 块卸载 */

lv_err lv_meta_unload(lv_meta *m, const char *id)
{
    uint32_t idx;
    lv_domain dom;
    lv_err    e;

    if (m == NULL || id == NULL || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    /* 固定点不可撤销（§1.5.1）；协议声明随所属模块组卸载，不单独卸载。 */
    if (dom_find(m, LV_DOM_FIXED_POINT, id, &idx) == LV_OK) {
        return E_TYPE_MISMATCH;
    }
    if (dom_find(m, LV_DOM_PROTOCOL, id, &idx) == LV_OK) {
        return E_TYPE_MISMATCH;
    }
    if (dom_find(m, LV_DOM_MODULE, id, &idx) == LV_OK) {
        dom = LV_DOM_MODULE;
    } else if (dom_find(m, LV_DOM_PLUGIN, id, &idx) == LV_OK) {
        dom = LV_DOM_PLUGIN;
    } else {
        /* 从未加载或已卸载：第二次卸载返回专用码，不是 0（提炼 §11 的 armed 纪律）。 */
        return E_STALE_HANDLE;
    }

    /* LIFO 纪律：只能卸载「逆栈顶完整动作集合」的实例。
     * 若该 id 还有更早的动作组压在别的实例之下，卸载会撤掉别人的逆 -> 拒绝（原子预检，
     * 不先弹一部分再失败）。 */
    if (m->journal_len == 0u) {
        return E_INTERNAL; /* 在册对象必有逆记录；没有就是逆日志自相矛盾 */
    }
    if (strcmp(m->journal[m->journal_len - 1u].id, id) != 0) {
        return E_NOT_READY;
    }
    {
        uint32_t span_start = m->journal_len;
        uint32_t i;
        while (span_start > 0u
               && strcmp(m->journal[span_start - 1u].id, id) == 0) {
            span_start -= 1u;
        }
        for (i = 0u; i < span_start; ++i) {
            if (strcmp(m->journal[i].id, id) == 0) {
                return E_NOT_READY; /* 被更晚的加载/激活压在下面：不是栈顶 */
            }
        }
        while (m->journal_len > span_start) {
            lv_inv_record rec;
            e = journal_pop(m, &rec);
            if (e != LV_OK) {
                return e;
            }
            e = inv_exec(m, &rec);
            if (e != LV_OK) {
                return e; /* 逆失败即停：不假装卸载成功 */
            }
        }
    }

    /* 逆执行完必须已消失；残留 = 逆不完整，显式报错（不静默）。 */
    if (dom_find(m, dom, id, &idx) == LV_OK) {
        return E_INTERNAL;
    }
    return LV_OK;
}

/* ------------------------------------------------------------------ E 块 */

lv_err lv_meta_activate(lv_meta *m, const char *id)
{
    uint32_t      idx;
    lv_meta_entry *e;
    lv_inv_record rec;
    uint32_t      g = 0u;
    lv_err        err;

    if (m == NULL || id == NULL || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    if (dom_find(m, LV_DOM_MODULE, id, &idx) == LV_OK) {
        return E_TYPE_MISMATCH; /* 模块组是分类器，不是可激活对象（§4.3） */
    }
    if (dom_find(m, LV_DOM_PLUGIN, id, &idx) != LV_OK) {
        return E_STALE_HANDLE;
    }
    e = &m->dom[LV_DOM_PLUGIN].entries[idx];
    if ((e->flags & LV_ENTRY_LIVE) == 0u) {
        return E_STALE_HANDLE;
    }
    if ((e->flags & LV_ENTRY_SERVING) != 0u) {
        return E_NOT_READY; /* 已在服务：重复激活不是幂等成功 */
    }
    if (e->state != (uint32_t)ST_READY) {
        return E_NOT_READY; /* 生命周期闭集：只有 READY 可激活（§7.6） */
    }

    err = group_begin(m, id, &g);
    if (err != LV_OK) {
        return err;
    }
    journal_init(&rec, LV_INV_ACTIVATE, g, id);
    rec.domain = (uint32_t)LV_DOM_PLUGIN;
    rec.old_slot = e->slot;
    rec.old_flags = e->flags;
    rec.old_act_seq = e->act_seq;
    err = journal_push(m, &rec);
    if (err != LV_OK) {
        (void)rollback_group(m, g);
        return err;
    }

    /* 效果：服务栅栏 + 激活序（不改生命周期态，见 blocks.h 说明）。 */
    e->act_seq = m->act_seq_next;
    m->act_seq_next = e->act_seq + 1u;
    e->flags |= LV_ENTRY_SERVING;
    journal_mark_applied(m);
    return LV_OK;
}

/* E 的逆：停服 = 执行激活动作的逆（从逆日志弹出并执行）。
 * 逆要回到旧值：服务栅栏清零、激活序回到 0、序计数器回到激活前（§8.11 细节二）。
 * LIFO 纪律：只能停掉「逆栈顶完整动作集合」的实例，否则 E_NOT_READY。 */
lv_err lv_meta_deactivate(lv_meta *m, const char *id)
{
    uint32_t      idx;
    lv_meta_entry *e;
    lv_inv_record rec;
    lv_err        err;

    if (m == NULL || id == NULL || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    if (dom_find(m, LV_DOM_PLUGIN, id, &idx) != LV_OK) {
        return E_STALE_HANDLE;
    }
    e = &m->dom[LV_DOM_PLUGIN].entries[idx];
    if ((e->flags & LV_ENTRY_SERVING) == 0u) {
        return E_NOT_READY; /* 未在服务：返回专用码，不是 0 */
    }
    if (m->journal_len == 0u
        || m->journal[m->journal_len - 1u].op != (uint32_t)LV_INV_ACTIVATE
        || strcmp(m->journal[m->journal_len - 1u].id, id) != 0) {
        return E_NOT_READY; /* 不是逆栈顶：先撤销更晚的加载/激活 */
    }
    err = journal_pop(m, &rec);
    if (err != LV_OK) {
        return err;
    }
    err = inv_exec(m, &rec);
    if (err != LV_OK) {
        return err;
    }
    /* 同一动作组的计数器逆紧随其后（group_begin 先登记）。 */
    if (m->journal_len > 0u
        && m->journal[m->journal_len - 1u].op == (uint32_t)LV_INV_SEQ
        && strcmp(m->journal[m->journal_len - 1u].id, id) == 0) {
        err = journal_pop(m, &rec);
        if (err != LV_OK) {
            return err;
        }
        err = inv_exec(m, &rec);
        if (err != LV_OK) {
            return err;
        }
    }
    return LV_OK;
}

/* ------------------------------------------------------------------ 受治理状态写入 */

lv_err lv_meta_write_state(lv_meta *m, const char *id,
                           const unsigned char *bytes, size_t len)
{
    uint32_t      idx;
    lv_meta_entry *e;
    lv_inv_record rec;
    uint32_t      g = 0u;
    lv_err        err;

    if (m == NULL || id == NULL || bytes == NULL
        || len != (size_t)LV_META_PAYLOAD_MAX || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    if (dom_find(m, LV_DOM_MODULE, id, &idx) == LV_OK) {
        return E_TYPE_MISMATCH; /* 只有实例有可写状态；分类器没有 */
    }
    if (dom_find(m, LV_DOM_PLUGIN, id, &idx) != LV_OK) {
        return E_STALE_HANDLE;
    }
    e = &m->dom[LV_DOM_PLUGIN].entries[idx];
    if ((e->flags & LV_ENTRY_LIVE) == 0u) {
        return E_STALE_HANDLE;
    }
    err = group_begin(m, id, &g);
    if (err != LV_OK) {
        return err;
    }
    journal_init(&rec, LV_INV_PAYLOAD, g, id);
    rec.domain = (uint32_t)LV_DOM_PLUGIN;
    (void)memcpy(rec.old_payload, e->payload, (size_t)LV_META_PAYLOAD_MAX);
    err = journal_push(m, &rec);
    if (err != LV_OK) {
        (void)rollback_group(m, g);
        return err;
    }
    (void)memcpy(e->payload, bytes, (size_t)LV_META_PAYLOAD_MAX);
    journal_mark_applied(m);
    return LV_OK;
}

/* ------------------------------------------------------------------ F 块自举 */

#define LV_BOOT_HEADER_BYTES 16u  /* magic 4 + ser 2 + digest 2 + len 4 + id_len 4 */
#define LV_BOOT_FIXED_BYTES  20u  /* type/state/load_seq/act_seq/payload_len */
#define LV_BOOT_MIN_BYTES    (LV_BOOT_HEADER_BYTES + LV_BOOT_FIXED_BYTES + LV_META_PAYLOAD_MAX + 8u)

size_t lv_meta_boot_serialized_max(void)
{
    return (size_t)LV_BOOT_HEADER_BYTES + (size_t)LV_META_ID_MAX - 1u
           + (size_t)LV_BOOT_FIXED_BYTES + (size_t)LV_META_PAYLOAD_MAX + 8u;
}

uint16_t lv_meta_boot_ser_version(void)
{
    return (uint16_t)LV_META_BOOT_VERSION;
}

uint16_t lv_meta_digest_version(void)
{
    return (uint16_t)LV_META_DIGEST_VERSION;
}

/* 在栈上按小端写 u32/u64（自举字节只在调用内使用）。 */
static void put_u32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
    p[2] = (unsigned char)((v >> 16) & 0xFFu);
    p[3] = (unsigned char)((v >> 24) & 0xFFu);
}

static uint32_t get_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
           | ((uint32_t)p[3] << 24);
}

static void put_u64(unsigned char *p, uint64_t v)
{
    put_u32(p, (uint32_t)(v & 0xFFFFFFFFu));
    put_u32(p + 4, (uint32_t)((v >> 32) & 0xFFFFFFFFu));
}

static uint64_t get_u64(const unsigned char *p)
{
    return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

lv_err lv_boot_serialize(const lv_meta *m, const char *id,
                         unsigned char *buf, size_t cap, size_t *out_len)
{
    uint32_t       idx;
    const lv_meta_entry *e;
    size_t         id_len;
    size_t         need;
    unsigned char *p;

    if (m == NULL || id == NULL || out_len == NULL || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    if (dom_find(m, LV_DOM_PLUGIN, id, &idx) != LV_OK) {
        if (dom_find(m, LV_DOM_MODULE, id, &idx) == LV_OK) {
            return E_TYPE_MISMATCH; /* 自举抓手作用于插件实例 */
        }
        return E_STALE_HANDLE;
    }
    e = &m->dom[LV_DOM_PLUGIN].entries[idx];
    if ((e->flags & LV_ENTRY_LIVE) == 0u) {
        return E_STALE_HANDLE;
    }
    id_len = strlen(e->id);
    need = (size_t)LV_BOOT_HEADER_BYTES + id_len + (size_t)LV_BOOT_FIXED_BYTES
           + (size_t)LV_META_PAYLOAD_MAX + 8u;
    *out_len = need;
    if (buf == NULL || cap < need) {
        return E_ARENA_FULL;
    }

    p = buf;
    put_u32(p, LV_BOOT_MAGIC); p += 4;
    p[0] = (unsigned char)(LV_META_BOOT_VERSION & 0xFFu);
    p[1] = (unsigned char)((LV_META_BOOT_VERSION >> 8) & 0xFFu);
    p += 2;
    p[0] = (unsigned char)(LV_META_DIGEST_VERSION & 0xFFu);
    p[1] = (unsigned char)((LV_META_DIGEST_VERSION >> 8) & 0xFFu);
    p += 2;
    put_u32(p, (uint32_t)need); p += 4;
    put_u32(p, (uint32_t)id_len); p += 4;
    (void)memcpy(p, e->id, id_len); p += id_len;
    put_u32(p, e->type); p += 4;
    put_u32(p, e->state); p += 4;
    put_u32(p, e->load_seq); p += 4;
    put_u32(p, e->act_seq); p += 4;
    put_u32(p, (uint32_t)LV_META_PAYLOAD_MAX); p += 4;
    (void)memcpy(p, e->payload, (size_t)LV_META_PAYLOAD_MAX); p += LV_META_PAYLOAD_MAX;
    put_u64(p, lv_meta_digest(buf, (size_t)(p - buf)));
    return LV_OK;
}

lv_err lv_boot_takeover(lv_meta *m, const char *id, const unsigned char *buf, size_t len)
{
    uint32_t      idx;
    lv_meta_entry *e;
    uint32_t      magic;
    uint16_t      ser;
    uint16_t      digest_ver;
    uint32_t      total;
    uint32_t      id_len;
    uint32_t      payload_len;
    lv_inv_record rec;
    uint32_t      g = 0u;
    lv_err        err;

    if (m == NULL || id == NULL || buf == NULL || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    if (len < (size_t)LV_BOOT_MIN_BYTES) {
        return E_INTERNAL;
    }
    magic = get_u32(buf);
    if (magic != LV_BOOT_MAGIC) {
        return E_TYPE_MISMATCH;
    }
    ser = (uint16_t)((uint16_t)buf[4] | ((uint16_t)buf[5] << 8));
    digest_ver = (uint16_t)((uint16_t)buf[6] | ((uint16_t)buf[7] << 8));
    if (ser != (uint16_t)LV_META_BOOT_VERSION
        || digest_ver != (uint16_t)LV_META_DIGEST_VERSION) {
        return E_TYPE_MISMATCH; /* 版本不符显式失败，不静默重算 */
    }
    total = get_u32(buf + 8);
    id_len = get_u32(buf + 12);
    if (total != len || id_len == 0u || id_len >= (uint32_t)LV_META_ID_MAX) {
        return E_INTERNAL;
    }
    payload_len = get_u32(buf + (size_t)LV_BOOT_HEADER_BYTES + id_len
                          + 16u /* type/state/load_seq/act_seq */);
    if (payload_len != (uint32_t)LV_META_PAYLOAD_MAX) {
        return E_TYPE_MISMATCH;
    }
    if (get_u64(buf + len - 8u) != lv_meta_digest(buf, len - 8u)) {
        return E_TYPE_MISMATCH; /* 字节被改动：摘要不等不得判等价 */
    }

    if (dom_find(m, LV_DOM_PLUGIN, id, &idx) != LV_OK) {
        if (dom_find(m, LV_DOM_MODULE, id, &idx) == LV_OK) {
            return E_TYPE_MISMATCH;
        }
        return E_STALE_HANDLE;
    }
    e = &m->dom[LV_DOM_PLUGIN].entries[idx];
    if ((e->flags & LV_ENTRY_LIVE) == 0u) {
        return E_STALE_HANDLE;
    }
    if ((e->flags & LV_ENTRY_SERVING) != 0u) {
        return E_NOT_READY; /* 接管发生在开始服务之前（§8.9 步 3 先于步 4） */
    }
    if (e->state != (uint32_t)ST_READY) {
        return E_NOT_READY;
    }
    if (get_u32(buf + (size_t)LV_BOOT_HEADER_BYTES + id_len) != e->type) {
        return E_TYPE_MISMATCH; /* 状态 S 的类型与被接管者不符 */
    }

    err = group_begin(m, id, &g);
    if (err != LV_OK) {
        return err;
    }
    journal_init(&rec, LV_INV_PAYLOAD, g, id);
    rec.domain = (uint32_t)LV_DOM_PLUGIN;
    (void)memcpy(rec.old_payload, e->payload, (size_t)LV_META_PAYLOAD_MAX);
    err = journal_push(m, &rec);
    if (err != LV_OK) {
        (void)rollback_group(m, g);
        return err;
    }
    /* 效果：新者接管 S（只接管受治理载荷；身份/序属于实例，不搬运）。 */
    (void)memcpy(e->payload,
                 buf + (size_t)LV_BOOT_HEADER_BYTES + id_len + 4u + 4u + 4u + 4u + 4u,
                 (size_t)LV_META_PAYLOAD_MAX);
    journal_mark_applied(m);
    return LV_OK;
}

lv_err lv_boot_start_service(lv_meta *m, const char *id, uint32_t slot)
{
    uint32_t      idx;
    lv_meta_entry *e;
    int32_t       old_idx = -1;
    uint32_t      i;
    lv_inv_record rec;
    uint32_t      g = 0u;
    lv_err        err;

    if (m == NULL || id == NULL || m->magic != LV_META_MAGIC || slot == 0u) {
        return E_INTERNAL;
    }
    if (dom_find(m, LV_DOM_PLUGIN, id, &idx) != LV_OK) {
        return E_STALE_HANDLE;
    }
    e = &m->dom[LV_DOM_PLUGIN].entries[idx];
    if ((e->flags & LV_ENTRY_LIVE) == 0u) {
        return E_STALE_HANDLE;
    }
    if ((e->flags & LV_ENTRY_SERVING) != 0u) {
        return E_NOT_READY;
    }
    if (e->state != (uint32_t)ST_READY) {
        return E_NOT_READY;
    }
    /* 找该槽位的当前服务者（I-D：切换后仍只有一个服务者）。 */
    for (i = 0u; i < m->dom[LV_DOM_PLUGIN].cap; ++i) {
        const lv_meta_entry *o = &m->dom[LV_DOM_PLUGIN].entries[i];
        if ((o->flags & (LV_ENTRY_LIVE | LV_ENTRY_SERVING))
                == (LV_ENTRY_LIVE | LV_ENTRY_SERVING)
            && o->slot == slot && i != idx) {
            old_idx = (int32_t)i;
            break;
        }
    }

    err = group_begin(m, id, &g);
    if (err != LV_OK) {
        return err;
    }
    journal_init(&rec, LV_INV_SERVICE, g, id);
    rec.domain = (uint32_t)LV_DOM_PLUGIN;
    rec.slot = slot;
    rec.old_flags = e->flags;
    rec.old_slot = e->slot;
    rec.old_act_seq = e->act_seq;
    rec.old_state = (old_idx >= 0) ? 1u : 0u;
    if (old_idx >= 0) {
        (void)copy_id(rec.target, sizeof rec.target,
                      m->dom[LV_DOM_PLUGIN].entries[old_idx].id);
    }
    err = journal_push(m, &rec);
    if (err != LV_OK) {
        (void)rollback_group(m, g);
        return err;
    }

    /* 效果：原子切换服务者（单线程、两次写之间无挂起点 -> 外部不可观测中途态）。 */
    if (old_idx >= 0) {
        m->dom[LV_DOM_PLUGIN].entries[old_idx].flags &= ~LV_ENTRY_SERVING;
    }
    e->flags |= LV_ENTRY_SERVING;
    e->slot = slot;
    if (e->act_seq == 0u) {
        e->act_seq = m->act_seq_next;
        m->act_seq_next = e->act_seq + 1u;
    }
    journal_mark_applied(m);
    return LV_OK;
}

lv_err lv_boot_revert_service(lv_meta *m, const char *id)
{
    lv_inv_record rec;
    lv_err        e;

    if (m == NULL || id == NULL || m->magic != LV_META_MAGIC) {
        return E_INTERNAL;
    }
    if (m->journal_len == 0u) {
        return E_NOT_READY;
    }
    if (m->journal[m->journal_len - 1u].op != (uint32_t)LV_INV_SERVICE
        || strcmp(m->journal[m->journal_len - 1u].id, id) != 0) {
        return E_NOT_READY; /* 只能回退最近一次开始服务（逆栈顶） */
    }
    e = journal_pop(m, &rec);
    if (e != LV_OK) {
        return e;
    }
    e = inv_exec(m, &rec);
    if (e != LV_OK) {
        return e;
    }
    /* 该动作组的计数器逆紧随其后（group_begin 先登记）。 */
    if (m->journal_len > 0u
        && m->journal[m->journal_len - 1u].op == (uint32_t)LV_INV_SEQ
        && strcmp(m->journal[m->journal_len - 1u].id, id) == 0) {
        e = journal_pop(m, &rec);
        if (e != LV_OK) {
            return e;
        }
        e = inv_exec(m, &rec);
        if (e != LV_OK) {
            return e;
        }
    }
    return LV_OK;
}
