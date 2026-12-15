/* src/kernel/store.c -- B10 存储逻辑层：段归档 + 锚点 + 缓存重建等价（规格 §10）
 *
 * 规格依据（LV-MPS-ENG-SPEC-001@v1.2）：
 *   §10.1  三个平面（版本库 / 日志 / 缓存）；缓存可重算，不得成为事实来源
 *   §10.2  一切皆增量：回滚 = 新提交，历史永不改写
 *   §10.3  段归档 + 段间锚点 "Continues-From: <旧段名>#<提交标识>"
 *   §10.9  目录全貌 data/{repo,segments,journal,cache,types-snapshot}
 *   §6.8   约束集缓存与重建：版本绑定五字段；崩溃后从快照 + 注册表重建；
 *          重建结果须与崩溃前缓存规范字节等价
 *   §9.3   「原子文件替换：要么旧要么新」—— 本层 write 的对象级原子性依据
 *   §10.7  「不完整条目整体丢弃（当作未开始）」—— 撕裂尾部对象的处置依据
 *   §13.0  三态；无法判定不得降格（本层用 E_* 回传；不拿报告计数冒充判定）
 *   §14.6  I-S1 / I-S3 / I-S4（本文件的三条硬判据，见下）
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 *
 * ---------------------------------------------------------------------------
 * 三条不变量的载体（不是注释承诺）
 * ---------------------------------------------------------------------------
 * I-S1 版本库历史永不改写：
 *   - 一个提交 = 一个对象（segments/<段名>/<8 位序号>）。提交对象写出后没有任何
 *     写路径再碰它：append 只写新的最大序号对象，archive 只写新段的首提交对象，
 *     旧段的字节在归档与后续操作前后逐字节相同（负例 neg_store_archived_rewrite）；
 *   - 可读提交序列在任意操作后都是原序列的**前缀**：段内序号必须连续 0..n-1，
 *     每个提交的 seq/parent/id 在 open 时全量校验，撕裂尾部对象被丢弃
 *     （§10.7「不完整条目整体丢弃」）；负例 neg_store_history_nonprefix。
 *
 * I-S3 段间锚点存在、因果链不断：
 *   - 非根段的首提交是锚点提交：空载荷 + 尾注
 *     "Continues-From: <前驱段名>#<前驱最后提交 id>"；
 *   - open 校验：锚点格式、指向的段存在、且前驱最后一个提交 id 与锚点一致；
 *     恰好一个根段、一个末端；从末端沿锚点回溯必须覆盖全部有效段（无环、无第二棵树）。
 *   - 活跃段 = 链末端，由引用关系导出（与 §10.3「这与层号由引用关系导出同构」同构）。
 *     因此归档不需要 rename/delete（IO 抽象没有这两个原语）。
 *
 * I-S4 缓存重建规范字节等价：
 *   - lv_store_cache_rebuild 的输入只有「类型快照 + 实例注册表」，不读 cache 平面；
 *   - lv_store_cache_verify 先校验 content_hash 链（快照内容哈希 == 对象名），再与
 *     重建结果逐字节比对；不等 -> E_INTERNAL 且给出首个差异偏移；
 *   - 本层没有「把 cache/<id> 直接用作约束集」的接口：缓存不是事实来源。
 *
 * ---------------------------------------------------------------------------
 * 存储模型（本层映射；真实文件系统绑定 = lv_store_io 的一个实现）
 * ---------------------------------------------------------------------------
 *   segments/<段名>/<8 位序号>   提交对象（单提交一对象，只写一次）
 *   segments/<段名>/00000000     首提交；非根段首提交 = 锚点提交
 *   types-snapshot/<16 hex>      类型定义快照（内容寻址、只追加）
 *   instances/<实例 id>          实例注册表记录
 *   cache/<实例 id>              约束集缓存（版本绑定头 + 规范正文）
 *   根段名固定 "repo"（对齐 §10.9 的 repo 当前活跃段）；活跃段 = 锚点链末端。
 *   归档只写新段首提交这一**个**对象，旧段不移动、不复制、不重写 —— 复制会引入
 *   第二个事实来源，而 I-S1 要求历史只有一处。
 *
 * ---------------------------------------------------------------------------
 * IO 失败语义（可注入性 = 正确性的前提）
 * ---------------------------------------------------------------------------
 * lv_store_io.write 的契约是「对象级原子性 + 失败后内容为 buf 的前缀」（§9.3）。
 *   - append 失败 -> 至多留下一个撕裂的提交对象；它不是已提交历史，open 丢弃它；
 *     同一 seq 可原地重试覆盖；
 *   - archive 失败 -> 至多留下一个无效的新段首提交对象；它不是链上段，open 忽略，
 *     同名或换名可重试；
 *   - cache build 失败 -> 缓存对象可能是前缀；verify 判为不完整（E_INTERNAL）。
 * 本层不谎报成功：所有 IO 错误原样上抛，内存视图只在 write 成功后推进
 * （负例 neg_store_io_partial_write 逐点钉住）。
 *
 * ---------------------------------------------------------------------------
 * 容量 / 线程 / 分配
 * ---------------------------------------------------------------------------
 *   - 容量上限全部显式拒绝（E_ARENA_FULL），绝不静默截断：段数 64、单段提交数 1e6、
 *     载荷 1 MiB、快照 128 KiB、缓存 256 KiB（与 journal 写入者子账同口径）。
 *   - 线程假设：单写者（版本库没有并发写路径）。两个实例同时 append 同一段会让同一
 *     序号对象被两次写覆盖 —— 属调用方义务，登记在 audit/report-B10.md「破坏情况」。
 *   - 零 malloc：全部内存来自调用方 arena（store 控制块用 open 的 arena；lv_cs 重建图
 *     用调用方传入的 scratch arena，可 reset）。
 *
 * 错误码发射点（只用 lv_mps.h 既有闭集；§14.7「未发射的码不加」）：
 *   E_INTERNAL      NULL/空串/非法名/锚点格式错/记录自描述不符/链断/内容哈希不符/
 *                   快照编码畸形/重建与缓存不等/IO 回调缺失；
 *   E_STALE_HANDLE  段/提交/快照/实例/缓存对象不存在；
 *   E_ARENA_FULL    arena 不足、容量上限、读缓冲不足（*out_len 给所需）；
 *   E_TYPE_MISMATCH 内容地址冲突、重复段名、注册表重复 id、type_id==0；
 *   E_NOT_READY     归档没有用户提交的空段。
 */
#include "kernel/store_internal.h"
#include "kernel/constraint.h"

#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* ---------------------------------------------------------------- 内部常量 */

#define ST_SEG_PREFIX      "segments/"
#define ST_SEG_PREFIX_LEN  9u
#define ST_SNAP_PREFIX     "types-snapshot/"
#define ST_INST_PREFIX     "instances/"
#define ST_CACHE_PREFIX    "cache/"
#define ST_ROOT_SEG_NAME   "repo"
#define ST_ANCHOR_PREFIX   "Continues-From: "
#define ST_ANCHOR_PFX_LEN  16u

#define ST_REC_MAGIC       "LVC1"
#define ST_REC_MAGIC_LEN   4u
#define ST_REC_HDR         30u  /* magic4 + seq4 + id8 + parent8 + alen2 + plen4 */
#define ST_REC_MIN         (ST_REC_HDR + 4u)
#define ST_REC_MAX         (ST_REC_HDR + LV_STORE_ANCHOR_MAX + LV_STORE_MAX_PAYLOAD + 4u)

#define ST_SNAP_MAGIC      "LVTS1"

#define ST_INST_MAGIC      "LVI1"
#define ST_INST_MAGIC_LEN  4u
#define ST_INST_BODY       (ST_INST_MAGIC_LEN + 8u + 4u + 16u) /* 32 */

#define ST_CACHE_MAGIC     "LVCA1"
#define ST_CACHE_CREATOR   "lv-mps.store.B10.v1"
#define ST_CACHE_CREATOR_LEN 20u
#define ST_CACHE_HDR_MIN   39u /* magic5 + id8 + ver4 + hash8 + digest8 + clen2 + blen4 */

#define ST_NAME_BUF        128u
#define ST_MEM_MAX_OBJECTS 512u
#define ST_MEM_NAME_MAX    96u
#define ST_MAX_INSTANCES   256u

#define ST_FNV_OFFSET      1469598103934665603ULL
#define ST_FNV_PRIME       1099511628211ULL

/* ---------------------------------------------------------------- 小端读写 */

static void st_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8u) & 0xFFu);
}

static void st_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8u) & 0xFFu);
    p[2] = (uint8_t)((v >> 16u) & 0xFFu);
    p[3] = (uint8_t)((v >> 24u) & 0xFFu);
}

static void st_put_u64(uint8_t *p, uint64_t v)
{
    uint32_t i;

    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static uint16_t st_get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8u));
}

static uint32_t st_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u) |
           ((uint32_t)p[3] << 24u);
}

static uint64_t st_get_u64(const uint8_t *p)
{
    uint64_t v = 0u;
    uint32_t i;

    for (i = 0u; i < 8u; ++i) {
        v |= (uint64_t)p[i] << (8u * i);
    }
    return v;
}

/* ---------------------------------------------------------------- 哈希 / 校验和 */

/* FNV-1a 64：内容标识（提交 id / 快照内容地址 / 缓存正文摘要）。
 * 不是密码学哈希：本层只用它做「内容 = 身份」的等价判定；内容地址冲突显式拒绝。 */
static uint64_t st_fnv_update(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i;

    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= ST_FNV_PRIME;
    }
    return h;
}

static uint64_t st_fnv1a64(const void *data, size_t len)
{
    return st_fnv_update(ST_FNV_OFFSET, data, len);
}

/* CRC-32（IEEE 802.3，反射多项式 0xEDB88320），逐位实现。
 * 用途：提交对象的自描述校验和（§10.7 条目格式的校验和字段同精神）。 */
static uint32_t st_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    uint32_t b;

    for (i = 0u; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (b = 0u; b < 8u; ++b) {
            if ((crc & 1u) != 0u) {
                crc = (crc >> 1u) ^ 0xEDB88320u;
            } else {
                crc >>= 1u;
            }
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

static bool st_is_lower_hex(const char *s, size_t n)
{
    size_t i;

    for (i = 0u; i < n; ++i) {
        char c = s[i];

        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool st_hash16_valid(const char *hash)
{
    return hash != NULL && st_is_lower_hex(hash, 16u) && hash[16] == '\0';
}

static uint64_t st_hash_parse(const char *hash)
{
    uint64_t v = 0u;
    uint32_t i;

    for (i = 0u; i < 16u; ++i) {
        char c = hash[i];
        uint64_t nib = (uint64_t)((c <= '9') ? (int)(c - '0') : (int)(c - 'a' + 10));

        v = (v << 4u) | nib;
    }
    return v;
}

static void st_hash_render(uint64_t v, char out[LV_STORE_HASH_CHARS])
{
    static const char hex[] = "0123456789abcdef";
    uint32_t i;

    for (i = 0u; i < 16u; ++i) {
        out[15u - i] = hex[(v >> (4u * i)) & 0x0Fu];
    }
    out[16] = '\0';
}

/* ---------------------------------------------------------------- 名字合法性 */

/* 段名：小写字母 / 数字 / 连字符，1..31 字符（G21 同口径：按「可容纳 + NUL」判）。 */
static bool st_seg_name_valid(const char *name)
{
    size_t n = 0u;
    size_t i;

    if (name == NULL) {
        return false;
    }
    while (name[n] != '\0') {
        ++n;
        if (n >= LV_STORE_SEG_NAME_CAP) {
            return false;
        }
    }
    if (n == 0u) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        char c = name[i];

        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

/* 实例 id：1..63 字符；不允许 '/'（名字空间分隔符）与不可打印字符。 */
static bool st_instance_id_valid(const char *id)
{
    size_t n = 0u;
    size_t i;

    if (id == NULL) {
        return false;
    }
    while (id[n] != '\0') {
        ++n;
        if (n >= LV_STORE_INSTANCE_CAP) {
            return false;
        }
    }
    if (n == 0u) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        unsigned char c = (unsigned char)id[i];

        if (c == '/' || c < 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    return true;
}

static void st_copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);

    if (n >= cap) {
        n = cap - 1u;
    }
    (void)memcpy(dst, src, n);
    dst[n] = '\0';
}

/* ---------------------------------------------------------------- 提交记录 */

/* 提交对象布局（单对象 = 单提交；小端序）：
 *   +0  "LVC1"
 *   +4  seq         u32
 *   +8  id          u64  （内容标识 = FNV-1a64(除 id/crc 外的全部字段)）
 *   +16 parent      u64  （段内前一提交 id；seq==0 为 0）
 *   +24 anchor_len  u16
 *   +26 payload_len u32
 *   +30 anchor[anchor_len]
 *       payload[payload_len]
 *       末尾 crc32 u32（覆盖除自身外全部字节）
 */
static size_t st_rec_total(uint16_t anchor_len, uint32_t payload_len)
{
    return (size_t)ST_REC_HDR + (size_t)anchor_len + (size_t)payload_len + 4u;
}

static uint64_t st_rec_compute_id(uint32_t seq, uint64_t parent,
                                  const uint8_t *anchor, uint16_t anchor_len,
                                  const uint8_t *payload, uint32_t payload_len)
{
    uint8_t head[4u + 4u + 8u + 2u + 4u];
    uint64_t h = ST_FNV_OFFSET;

    (void)memcpy(head, ST_REC_MAGIC, ST_REC_MAGIC_LEN);
    st_put_u32(head + 4u, seq);
    st_put_u64(head + 8u, parent);
    st_put_u16(head + 16u, anchor_len);
    st_put_u32(head + 18u, payload_len);
    h = st_fnv_update(h, head, sizeof head);
    h = st_fnv_update(h, anchor, (size_t)anchor_len);
    h = st_fnv_update(h, payload, (size_t)payload_len);
    return h;
}

static void st_rec_encode(uint8_t *buf, uint32_t seq, uint64_t parent,
                          const uint8_t *anchor, uint16_t anchor_len,
                          const uint8_t *payload, uint32_t payload_len,
                          uint64_t *out_id)
{
    size_t total = st_rec_total(anchor_len, payload_len);
    uint64_t id = st_rec_compute_id(seq, parent, anchor, anchor_len, payload,
                                    payload_len);

    (void)memcpy(buf, ST_REC_MAGIC, ST_REC_MAGIC_LEN);
    st_put_u32(buf + 4u, seq);
    st_put_u64(buf + 8u, id);
    st_put_u64(buf + 16u, parent);
    st_put_u16(buf + 24u, anchor_len);
    st_put_u32(buf + 26u, payload_len);
    if (anchor_len > 0u) {
        (void)memcpy(buf + ST_REC_HDR, anchor, (size_t)anchor_len);
    }
    if (payload_len > 0u) {
        (void)memcpy(buf + ST_REC_HDR + anchor_len, payload, (size_t)payload_len);
    }
    st_put_u32(buf + total - 4u, st_crc32(buf, total - 4u));
    *out_id = id;
}

typedef struct {
    uint32_t       seq;
    uint64_t       id;
    uint64_t       parent;
    uint16_t       anchor_len;
    uint32_t       payload_len;
    const uint8_t *anchor;   /* 指向读缓冲（store scratch） */
    const uint8_t *payload;  /* 指向读缓冲（store scratch） */
} st_rec_view;

/* 解一条记录：长度自描述 + magic + 上界 + crc + 内容标识，全部自洽才认。 */
static lv_err st_rec_decode(const uint8_t *buf, size_t len, st_rec_view *out)
{
    uint16_t anchor_len;
    uint32_t payload_len;
    uint64_t id;

    if (buf == NULL || out == NULL || len < ST_REC_MIN) {
        return E_INTERNAL;
    }
    if (memcmp(buf, ST_REC_MAGIC, ST_REC_MAGIC_LEN) != 0) {
        return E_INTERNAL;
    }
    anchor_len = st_get_u16(buf + 24u);
    payload_len = st_get_u32(buf + 26u);
    if (anchor_len > LV_STORE_ANCHOR_MAX) {
        return E_INTERNAL;
    }
    if (payload_len > LV_STORE_MAX_PAYLOAD) {
        return E_INTERNAL;
    }
    if (st_rec_total(anchor_len, payload_len) != len) {
        return E_INTERNAL; /* 长度不符：半途写入或尾随垃圾 */
    }
    if (st_get_u32(buf + len - 4u) != st_crc32(buf, len - 4u)) {
        return E_INTERNAL;
    }
    id = st_rec_compute_id(st_get_u32(buf + 4u), st_get_u64(buf + 16u),
                           buf + ST_REC_HDR, anchor_len,
                           buf + ST_REC_HDR + (size_t)anchor_len, payload_len);
    if (st_get_u64(buf + 8u) != id) {
        return E_INTERNAL; /* 内容标识与内容不符：记录被改写 */
    }
    out->seq = st_get_u32(buf + 4u);
    out->id = id;
    out->parent = st_get_u64(buf + 16u);
    out->anchor_len = anchor_len;
    out->payload_len = payload_len;
    out->anchor = buf + ST_REC_HDR;
    out->payload = buf + ST_REC_HDR + (size_t)anchor_len;
    return LV_OK;
}

/* ---------------------------------------------------------------- 锚点（§10.3） */

lv_err lv_store_anchor_validate(const char *text)
{
    const char *rest;
    const char *hash;
    size_t name_len;
    char name[LV_STORE_SEG_NAME_CAP];

    if (text == NULL) {
        return E_INTERNAL;
    }
    if (strncmp(text, ST_ANCHOR_PREFIX, ST_ANCHOR_PFX_LEN) != 0) {
        return E_INTERNAL;
    }
    rest = text + ST_ANCHOR_PFX_LEN;
    hash = strchr(rest, '#');
    if (hash == NULL) {
        return E_INTERNAL;
    }
    name_len = (size_t)(hash - rest);
    if (name_len == 0u || name_len > LV_STORE_SEG_NAME_MAX) {
        return E_INTERNAL;
    }
    (void)memcpy(name, rest, name_len);
    name[name_len] = '\0';
    if (!st_seg_name_valid(name)) {
        return E_INTERNAL;
    }
    if (!st_is_lower_hex(hash + 1, 16u) || hash[1 + 16] != '\0') {
        return E_INTERNAL;
    }
    return LV_OK;
}

lv_err lv_store_anchor_parse(const char *text, char out_seg[LV_STORE_SEG_NAME_CAP],
                             uint64_t *out_id)
{
    const char *rest;
    const char *hash;
    size_t name_len;
    lv_err e;

    if (out_seg == NULL || out_id == NULL) {
        return E_INTERNAL;
    }
    e = lv_store_anchor_validate(text);
    if (e != LV_OK) {
        return e;
    }
    rest = text + ST_ANCHOR_PFX_LEN;
    hash = strchr(rest, '#');
    name_len = (size_t)(hash - rest);
    (void)memcpy(out_seg, rest, name_len);
    out_seg[name_len] = '\0';
    *out_id = st_hash_parse(hash + 1);
    return LV_OK;
}

/* 由「前驱段名 + 前驱最后提交 id」生成锚点原文。 */
static void st_anchor_make(char out[LV_STORE_ANCHOR_MAX + 1u], const char *prev_seg,
                           uint64_t prev_id)
{
    char hex[LV_STORE_HASH_CHARS];
    size_t nlen = strlen(prev_seg);
    size_t n;

    st_hash_render(prev_id, hex);
    (void)memcpy(out, ST_ANCHOR_PREFIX, ST_ANCHOR_PFX_LEN);
    (void)memcpy(out + ST_ANCHOR_PFX_LEN, prev_seg, nlen);
    n = ST_ANCHOR_PFX_LEN + nlen;
    out[n] = '#';
    (void)memcpy(out + n + 1u, hex, 16u);
    out[n + 17u] = '\0';
}

/* ---------------------------------------------------------------- 内存 IO（参考绑定 + 故障注入） */

typedef struct {
    char     name[ST_MEM_NAME_MAX];
    uint8_t *data;
    size_t   len;
} st_mem_obj;

struct lv_store_mem_io {
    lv_arena   *arena;
    size_t      capacity;      /* 逻辑容量预算（字节）：超了报 E_ARENA_FULL（模拟盘满） */
    size_t      used_bytes;
    st_mem_obj *objs;
    uint32_t    n_objs;
    uint32_t    max_objs;
    uint32_t    write_calls;
    uint32_t    read_calls;
    uint32_t    list_calls;
    uint32_t    fail_write_call;
    size_t      fail_write_prefix;
    uint32_t    fail_read_call;
    uint32_t    fail_list_call;
    lv_store_io face;
};

static st_mem_obj *st_mem_find(lv_store_mem_io *m, const char *name)
{
    uint32_t i;

    for (i = 0u; i < m->n_objs; ++i) {
        if (strcmp(m->objs[i].name, name) == 0) {
            return &m->objs[i];
        }
    }
    return NULL;
}

/* 找到/新建对象并把长度设为 len；内容由调用方随后写入。
 * 逻辑容量按「所有对象当前长度之和」计，替换对象时先扣旧长度。 */
static lv_err st_mem_reserve(lv_store_mem_io *m, const char *name, size_t len,
                             st_mem_obj **out)
{
    st_mem_obj *o;
    size_t next;

    if (name == NULL || out == NULL) {
        return E_INTERNAL;
    }
    if (strlen(name) >= ST_MEM_NAME_MAX) {
        return E_INTERNAL;
    }
    o = st_mem_find(m, name);
    if (o == NULL) {
        if (m->n_objs >= m->max_objs) {
            return E_ARENA_FULL;
        }
        o = &m->objs[m->n_objs];
        (void)memset(o, 0, sizeof *o);
        st_copy_str(o->name, sizeof o->name, name);
        m->n_objs += 1u;
    }
    next = m->used_bytes - o->len + len;
    if (next > m->capacity) {
        return E_ARENA_FULL;
    }
    if (len > 0u) {
        uint8_t *p = (uint8_t *)lv_arena_alloc(m->arena, len, 1u);

        if (p == NULL) {
            return E_ARENA_FULL;
        }
        o->data = p;
    }
    m->used_bytes = next;
    o->len = len;
    *out = o;
    return LV_OK;
}

static lv_err st_mem_read(void *io, const char *name, uint8_t *buf, size_t cap,
                          size_t *out_len)
{
    lv_store_mem_io *m = (lv_store_mem_io *)io;
    st_mem_obj *o;

    if (m == NULL || name == NULL || out_len == NULL) {
        return E_INTERNAL;
    }
    m->read_calls += 1u;
    if (m->fail_read_call != 0u && m->read_calls == m->fail_read_call) {
        return E_INTERNAL;
    }
    o = st_mem_find(m, name);
    if (o == NULL) {
        *out_len = 0u;
        return E_STALE_HANDLE;
    }
    *out_len = o->len;
    if (buf == NULL || cap == 0u) {
        return LV_OK; /* 只查长度 */
    }
    if (cap < o->len) {
        return E_ARENA_FULL; /* *out_len 已给出所需长度 */
    }
    if (o->len > 0u) {
        (void)memcpy(buf, o->data, o->len);
    }
    return LV_OK;
}

static lv_err st_mem_write(void *io, const char *name, const uint8_t *buf, size_t len)
{
    lv_store_mem_io *m = (lv_store_mem_io *)io;
    st_mem_obj *o;
    size_t prefix = len;
    lv_err e;

    if (m == NULL || name == NULL || (len > 0u && buf == NULL)) {
        return E_INTERNAL;
    }
    m->write_calls += 1u;
    if (m->fail_write_call != 0u && m->write_calls == m->fail_write_call) {
        /* 半途失败：先落 prefix 字节（对象内容 = buf 的前缀），再报错。 */
        prefix = (m->fail_write_prefix < len) ? m->fail_write_prefix : len;
        e = st_mem_reserve(m, name, prefix, &o);
        if (e == LV_OK && prefix > 0u) {
            (void)memcpy(o->data, buf, prefix);
        }
        return E_INTERNAL;
    }
    e = st_mem_reserve(m, name, len, &o);
    if (e != LV_OK) {
        return e;
    }
    if (len > 0u) {
        (void)memcpy(o->data, buf, len);
    }
    return LV_OK;
}

static lv_err st_mem_list(void *io, const char *prefix, lv_store_list_cb cb, void *ctx)
{
    lv_store_mem_io *m = (lv_store_mem_io *)io;
    size_t plen;
    uint32_t i;

    if (m == NULL || cb == NULL) {
        return E_INTERNAL;
    }
    m->list_calls += 1u;
    if (m->fail_list_call != 0u && m->list_calls == m->fail_list_call) {
        return E_INTERNAL;
    }
    plen = (prefix == NULL) ? 0u : strlen(prefix);
    for (i = 0u; i < m->n_objs; ++i) {
        st_mem_obj *o = &m->objs[i];
        lv_err e;

        if (plen > 0u && strncmp(o->name, prefix, plen) != 0) {
            continue;
        }
        e = cb(ctx, o->name, o->len);
        if (e != LV_OK) {
            return e;
        }
    }
    return LV_OK;
}

lv_store_mem_io *lv_store_io_mem_create(lv_arena *a, size_t capacity)
{
    lv_store_mem_io *m;

    if (a == NULL) {
        return NULL;
    }
    m = (lv_store_mem_io *)lv_arena_alloc(a, sizeof *m, _Alignof(lv_store_mem_io));
    if (m == NULL) {
        return NULL;
    }
    (void)memset(m, 0, sizeof *m);
    m->objs = (st_mem_obj *)lv_arena_alloc(
        a, (size_t)ST_MEM_MAX_OBJECTS * sizeof(st_mem_obj), _Alignof(st_mem_obj));
    if (m->objs == NULL) {
        return NULL;
    }
    (void)memset(m->objs, 0, (size_t)ST_MEM_MAX_OBJECTS * sizeof(st_mem_obj));
    m->arena = a;
    m->capacity = capacity;
    m->max_objs = ST_MEM_MAX_OBJECTS;
    m->face.read = st_mem_read;
    m->face.write = st_mem_write;
    m->face.list = st_mem_list;
    m->face.self = m;
    return m;
}

const lv_store_io *lv_store_io_mem_face(lv_store_mem_io *m)
{
    return (m == NULL) ? NULL : &m->face;
}

void lv_store_io_mem_fail_write_at(lv_store_mem_io *m, uint32_t call,
                                   size_t prefix_bytes)
{
    if (m != NULL) {
        m->fail_write_call = call;
        m->fail_write_prefix = prefix_bytes;
    }
}

void lv_store_io_mem_fail_read_at(lv_store_mem_io *m, uint32_t call)
{
    if (m != NULL) {
        m->fail_read_call = call;
    }
}

void lv_store_io_mem_fail_list_at(lv_store_mem_io *m, uint32_t call)
{
    if (m != NULL) {
        m->fail_list_call = call;
    }
}

void lv_store_io_mem_clear_faults(lv_store_mem_io *m)
{
    if (m != NULL) {
        m->fail_write_call = 0u;
        m->fail_write_prefix = 0u;
        m->fail_read_call = 0u;
        m->fail_list_call = 0u;
    }
}

lv_err lv_store_io_mem_seed(lv_store_mem_io *m, const char *name,
                            const uint8_t *buf, size_t len)
{
    st_mem_obj *o;
    lv_err e;

    if (m == NULL || name == NULL || (len > 0u && buf == NULL)) {
        return E_INTERNAL;
    }
    e = st_mem_reserve(m, name, len, &o);
    if (e != LV_OK) {
        return e;
    }
    if (len > 0u) {
        (void)memcpy(o->data, buf, len);
    }
    return LV_OK;
}

const uint8_t *lv_store_io_mem_peek(lv_store_mem_io *m, const char *name,
                                    size_t *out_len)
{
    st_mem_obj *o;

    if (out_len != NULL) {
        *out_len = 0u;
    }
    if (m == NULL || name == NULL) {
        return NULL;
    }
    o = st_mem_find(m, name);
    if (o == NULL) {
        return NULL;
    }
    if (out_len != NULL) {
        *out_len = o->len;
    }
    return o->data;
}

uint32_t lv_store_io_mem_write_calls(const lv_store_mem_io *m)
{
    return (m == NULL) ? 0u : m->write_calls;
}

uint32_t lv_store_io_mem_read_calls(const lv_store_mem_io *m)
{
    return (m == NULL) ? 0u : m->read_calls;
}

uint32_t lv_store_io_mem_list_calls(const lv_store_mem_io *m)
{
    return (m == NULL) ? 0u : m->list_calls;
}

size_t lv_store_io_mem_bytes(const lv_store_mem_io *m)
{
    return (m == NULL) ? 0u : m->used_bytes;
}

/* ---------------------------------------------------------------- store 对象 */

typedef struct {
    char     name[LV_STORE_SEG_NAME_CAP];
    uint32_t commits;      /* 可读提交数（含锚点提交） */
    uint64_t last_id;      /* 最后一个可读提交的 id */
    char     anchor[LV_STORE_ANCHOR_MAX + 1u]; /* 首提交锚点（根段为空串） */
} st_seg;

struct lv_store {
    lv_arena   *arena;
    lv_store_io io;        /* 打开时整体拷贝（self 指向绑定对象，调用方保证其存活） */
    st_seg     *segs;      /* segs[0..n_segs) 按链序：0 最旧，n-1 活跃 */
    uint32_t    n_segs;
    uint8_t    *scratch;   /* 读对象缓冲（按需增长；arena 不回收） */
    size_t      scratch_cap;
};

static lv_err st_scratch_reserve(lv_store *s, size_t need)
{
    size_t cap;
    uint8_t *p;

    if (need <= s->scratch_cap) {
        return LV_OK;
    }
    cap = (s->scratch_cap == 0u) ? 256u : s->scratch_cap;
    while (cap < need) {
        if (cap > (SIZE_MAX / 2u)) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    p = (uint8_t *)lv_arena_alloc(s->arena, cap, 1u);
    if (p == NULL) {
        return E_ARENA_FULL;
    }
    s->scratch = p;
    s->scratch_cap = cap;
    return LV_OK;
}

/* 读整个对象进 store 的 scratch。max_len 是本层对该类对象的容量上限。
 * 先查长度再读，长度超过上限时**不分配、不截断**（E_ARENA_FULL）。 */
static lv_err st_read_object(lv_store *s, const char *name, size_t max_len,
                             uint8_t **out, size_t *out_len)
{
    size_t need = 0u;
    size_t got = 0u;
    lv_err e;

    if (s == NULL || name == NULL || out == NULL || out_len == NULL) {
        return E_INTERNAL;
    }
    *out = NULL;
    *out_len = 0u;
    e = s->io.read(s->io.self, name, NULL, 0u, &need);
    if (e != LV_OK) {
        return e;
    }
    if (need > max_len) {
        return E_ARENA_FULL;
    }
    e = st_scratch_reserve(s, need);
    if (e != LV_OK) {
        return e;
    }
    e = s->io.read(s->io.self, name, (need == 0u) ? NULL : s->scratch, need, &got);
    if (e != LV_OK) {
        return e;
    }
    if (got != need) {
        return E_INTERNAL; /* IO 前后长度不一致（绑定说谎/并发改写） */
    }
    *out = (need == 0u) ? NULL : s->scratch;
    *out_len = need;
    return LV_OK;
}

/* "segments/<段名>/<8 位十进制序号>"，序号补零到 8 位（字典序 = 数值序）。 */
static void st_commit_name(char *buf, size_t cap, const char *seg, uint32_t seq)
{
    size_t base;
    uint32_t v = seq;
    uint32_t i;

    (void)cap;
    (void)memcpy(buf, ST_SEG_PREFIX, ST_SEG_PREFIX_LEN);
    base = ST_SEG_PREFIX_LEN + strlen(seg);
    (void)memcpy(buf + ST_SEG_PREFIX_LEN, seg, strlen(seg));
    buf[base] = '/';
    base += 1u;
    for (i = 0u; i < 8u; ++i) {
        buf[base + 7u - i] = (char)('0' + (char)(v % 10u));
        v /= 10u;
    }
    buf[base + 8u] = '\0';
}

/* 读并解一条提交记录（读时校验 crc 与内容标识）。 */
static lv_err st_read_record_checked(lv_store *s, const char *seg_name, uint32_t seq,
                             st_rec_view *out, bool *decoded)
{
    char name[ST_NAME_BUF];
    uint8_t *buf = NULL;
    size_t len = 0u;
    lv_err e;

    st_commit_name(name, sizeof name, seg_name, seq);
    e = st_read_object(s, name, ST_REC_MAX, &buf, &len);
    if (e != LV_OK) {
        return e;
    }
    *decoded = true;
 return st_rec_decode(buf, len, out);
}
static lv_err st_read_record(lv_store *s, const char *seg_name, uint32_t seq,
                             st_rec_view *out)
{
 bool decoded=false;
 return st_read_record_checked(s,seg_name,seq,out,&decoded);
}


/* ---------------------------------------------------------------- 打开：扫描 / 链接 */

typedef struct {
    char     name[LV_STORE_SEG_NAME_CAP];
    uint32_t listed;   /* list 到的对象数 */
    uint32_t max_seq;  /* 最大序号 */
    uint32_t commits;  /* 全量扫描后的可读提交数 */
    uint64_t last_id;
    char     anchor[LV_STORE_ANCHOR_MAX + 1u];
    bool     valid;    /* 是否有可读首提交（>0 表示进入链） */
} st_open_seg;

typedef struct {
    st_open_seg *segs;
    uint32_t     n;
    uint32_t     cap;
    lv_err       err;
} st_list_ctx;

/* list 回调：解析 "segments/<段名>/<8 位序号>"，按段名聚合对象数/最大序号。
 * 任何畸形对象名都是 E_INTERNAL（不把「不认识的名字」当空段，§13.0 不降格）。 */
static lv_err st_seg_list_cb(void *ctx, const char *name, size_t len)
{
    st_list_ctx *c = (st_list_ctx *)ctx;
    const char *p;
    const char *slash;
    size_t nlen;
    size_t rest;
    uint32_t seq = 0u;
    uint32_t i;
    char segname[LV_STORE_SEG_NAME_CAP];
    st_open_seg *s = NULL;

    (void)len;
    if (c == NULL || name == NULL) {
        return E_INTERNAL;
    }
    if (c->err != LV_OK) {
        return c->err;
    }
    if (strncmp(name, ST_SEG_PREFIX, ST_SEG_PREFIX_LEN) != 0) {
        c->err = E_INTERNAL;
        return c->err;
    }
    p = name + ST_SEG_PREFIX_LEN;
    slash = strchr(p, '/');
    if (slash == NULL) {
        c->err = E_INTERNAL;
        return c->err;
    }
    nlen = (size_t)(slash - p);
    if (nlen == 0u || nlen > LV_STORE_SEG_NAME_MAX) {
        c->err = E_INTERNAL;
        return c->err;
    }
    (void)memcpy(segname, p, nlen);
    segname[nlen] = '\0';
    if (!st_seg_name_valid(segname)) {
        c->err = E_INTERNAL;
        return c->err;
    }
    p = slash + 1;
    if (strlen(p) != 8u) {
        c->err = E_INTERNAL;
        return c->err;
    }
    for (rest = 0u; rest < 8u; ++rest) {
        if (p[rest] < '0' || p[rest] > '9') {
            c->err = E_INTERNAL;
            return c->err;
        }
        seq = seq * 10u + (uint32_t)(p[rest] - '0');
    }
    for (i = 0u; i < c->n; ++i) {
        if (strcmp(c->segs[i].name, segname) == 0) {
            s = &c->segs[i];
            break;
        }
    }
    if (s == NULL) {
        if (c->n >= c->cap) {
            c->err = E_ARENA_FULL;
            return c->err;
        }
        s = &c->segs[c->n];
        (void)memset(s, 0, sizeof *s);
        st_copy_str(s->name, sizeof s->name, segname);
        c->n += 1u;
    }
    s->listed += 1u;
    if (seq > s->max_seq) {
        s->max_seq = seq;
    }
    return LV_OK;
}

/* 全量扫描一个段：序号连续 / seq / parent / crc / 内容标识 / 锚点位置。
 * 唯一允许的例外是「最后序号对象无效」（写半途失败留下的撕裂尾部），
 * 丢弃它后取 0..max-1 为可读前缀（§10.7「不完整条目整体丢弃」）。 */
static lv_err st_scan_segment(lv_store *s, st_open_seg *os)
{
    uint32_t expect;
    uint64_t prev_id = 0u;
    bool have_first = false;

    if (os->max_seq >= LV_STORE_MAX_COMMITS) {
        return E_ARENA_FULL; /* 超单段提交数上限：显式拒绝，不静默截断 */
    }
    if (os->listed != os->max_seq + 1u) {
        return E_INTERNAL; /* 序号有洞：历史不是连续前缀 */
    }
    os->commits = 0u;
    os->anchor[0] = '\0';
    for (expect = 0u; expect <= os->max_seq; ++expect) {
        st_rec_view rv;
        bool decoded=false;
 lv_err e = st_read_record_checked(s,os->name,expect,&rv,&decoded);
 if(!decoded)return e; /* A failed IO is not a torn record. */

        if (e == LV_OK) {
            if (rv.seq != expect) {
                return E_INTERNAL; /* 文件名序号与记录序号不符 */
            }
            if (rv.parent != prev_id) {
                return E_INTERNAL; /* 父链断：历史不是一条连续链 */
            }
            if (expect == 0u) {
                have_first = true;
                if (rv.anchor_len > 0u) {
                    (void)memcpy(os->anchor, rv.anchor, (size_t)rv.anchor_len);
                    os->anchor[rv.anchor_len] = '\0';
                    if (lv_store_anchor_validate(os->anchor) != LV_OK) {
                        return E_INTERNAL;
                    }
                }
            } else if (rv.anchor_len != 0u) {
                return E_INTERNAL; /* 只有首提交可以携带锚点 */
            }
            prev_id = rv.id;
            os->commits = expect + 1u;
            os->last_id = rv.id;
        } else {
            if (expect != os->max_seq) {
                return E_INTERNAL; /* 撕裂只允许发生在尾部 */
            }
            break;
        }
    }
    os->valid = have_first;
    return LV_OK;
}

/* 链校验（I-S3）：锚点格式 -> 前驱存在 -> 前驱 last_id 相符 -> 唯一根 / 唯一末端
 * -> 从末端回溯覆盖全部有效段。任何一条不成立都是 E_INTERNAL（链断不是「空库」）。 */
static lv_err st_build_chain(lv_store *s, st_open_seg *segs, uint32_t n)
{
    int32_t  pred[LV_STORE_MAX_SEGMENTS];
    bool     referenced[LV_STORE_MAX_SEGMENTS];
    uint32_t valid[LV_STORE_MAX_SEGMENTS];
    bool     seen[LV_STORE_MAX_SEGMENTS];
    uint32_t visited[LV_STORE_MAX_SEGMENTS];
    uint32_t n_valid = 0u;
    uint32_t n_visited = 0u;
    int32_t  root = -1;
    int32_t  tip = -1;
    uint32_t i;
    uint32_t k;
    int32_t  cur;

    (void)memset(pred, 0xFF, sizeof pred);       /* -1 */
    (void)memset(referenced, 0, sizeof referenced);
    (void)memset(seen, 0, sizeof seen);
    for (i = 0u; i < n; ++i) {
        pred[i] = -1;
        if (segs[i].valid) {
            valid[n_valid] = i;
            n_valid += 1u;
        }
    }
    if (n_valid == 0u) {
        s->n_segs = 0u;
        return LV_OK; /* 新库：尚无任何段 */
    }
    for (k = 0u; k < n_valid; ++k) {
        char pred_name[LV_STORE_SEG_NAME_CAP];
        uint64_t pred_id = 0u;
        int32_t p = -1;
        uint32_t j;

        i = valid[k];
        if (segs[i].anchor[0] == '\0') {
            if (root >= 0) {
                return E_INTERNAL; /* 两个根段：不是一条链 */
            }
            root = (int32_t)i;
            continue;
        }
        if (lv_store_anchor_parse(segs[i].anchor, pred_name, &pred_id) != LV_OK) {
            return E_INTERNAL;
        }
        for (j = 0u; j < n_valid; ++j) {
            if (strcmp(segs[valid[j]].name, pred_name) == 0) {
                p = (int32_t)valid[j];
                break;
            }
        }
        if (p < 0) {
            return E_INTERNAL; /* 锚点指向不存在的段：断链 */
        }
        if (p == (int32_t)i) {
            return E_INTERNAL;
        }
        if (segs[p].last_id != pred_id) {
            return E_INTERNAL; /* 锚点提交标识与前驱最后提交不符 */
        }
        pred[i] = p;
        referenced[p] = true;
    }
    if (root < 0) {
        return E_INTERNAL; /* 无根：必有环 */
    }
    for (k = 0u; k < n_valid; ++k) {
        i = valid[k];
        if (!referenced[i]) {
            if (tip >= 0) {
                return E_INTERNAL; /* 两个末端：不是一条链 */
            }
            tip = (int32_t)i;
        }
    }
    if (tip < 0) {
        return E_INTERNAL; /* 无末端：必有环 */
    }
    cur = tip;
    for (;;) {
        if (n_visited >= n_valid) {
            return E_INTERNAL; /* 环 */
        }
        if (cur < 0 || (uint32_t)cur >= n) {
            return E_INTERNAL;
        }
        if (seen[cur]) {
            return E_INTERNAL; /* 环 */
        }
        seen[cur] = true;
        visited[n_visited] = (uint32_t)cur;
        n_visited += 1u;
        if (pred[cur] < 0) {
            break;
        }
        cur = pred[cur];
    }
    if (n_visited != n_valid) {
        return E_INTERNAL; /* 有段不在同一条链上 */
    }
    for (k = 0u; k < n_valid; ++k) {
        const st_open_seg *src = &segs[visited[n_valid - 1u - k]];
        st_seg *dst = &s->segs[k];

        (void)memset(dst, 0, sizeof *dst);
        st_copy_str(dst->name, sizeof dst->name, src->name);
        dst->commits = src->commits;
        dst->last_id = src->last_id;
        st_copy_str(dst->anchor, sizeof dst->anchor, src->anchor);
    }
    s->n_segs = n_valid;
    return LV_OK;
}

lv_err lv_store_open(lv_arena *a, const lv_store_io *io, lv_store **out)
{
    lv_store    *s;
    st_open_seg *osegs;
    st_list_ctx  ctx;
    lv_err       e;
    uint32_t     i;

    if (a == NULL || io == NULL || out == NULL) {
        return E_INTERNAL;
    }
    *out = NULL;
    if (io->read == NULL || io->write == NULL || io->list == NULL) {
        return E_INTERNAL;
    }
    s = (lv_store *)lv_arena_alloc(a, sizeof *s, _Alignof(lv_store));
    if (s == NULL) {
        return E_ARENA_FULL;
    }
    (void)memset(s, 0, sizeof *s);
    s->arena = a;
    s->io = *io;
    s->segs = (st_seg *)lv_arena_alloc(
        a, (size_t)LV_STORE_MAX_SEGMENTS * sizeof(st_seg), _Alignof(st_seg));
    if (s->segs == NULL) {
        return E_ARENA_FULL;
    }
    (void)memset(s->segs, 0, (size_t)LV_STORE_MAX_SEGMENTS * sizeof(st_seg));
    osegs = (st_open_seg *)lv_arena_alloc(
        a, (size_t)LV_STORE_MAX_SEGMENTS * sizeof(st_open_seg), _Alignof(st_open_seg));
    if (osegs == NULL) {
        return E_ARENA_FULL;
    }
    (void)memset(osegs, 0, (size_t)LV_STORE_MAX_SEGMENTS * sizeof(st_open_seg));

    ctx.segs = osegs;
    ctx.n = 0u;
    ctx.cap = LV_STORE_MAX_SEGMENTS;
    ctx.err = LV_OK;
    e = s->io.list(s->io.self, ST_SEG_PREFIX, st_seg_list_cb, &ctx);
    if (e != LV_OK) {
        return e;
    }
    if (ctx.err != LV_OK) {
        return ctx.err;
    }
    for (i = 0u; i < ctx.n; ++i) {
        e = st_scan_segment(s, &osegs[i]);
        if (e != LV_OK) {
            return e;
        }
    }
    e = st_build_chain(s, osegs, ctx.n);
    if (e != LV_OK) {
        return e;
    }
    *out = s;
    return LV_OK;
}

void lv_store_close(lv_store *s)
{
    (void)s; /* 控制块归 arena：本函数只是脸面，不触碰 IO */
}

/* ---------------------------------------------------------------- 版本库：访问器 */

const char *lv_store_active_segment(const lv_store *s)
{
    if (s == NULL) {
        return NULL;
    }
    if (s->n_segs == 0u) {
        return ST_ROOT_SEG_NAME; /* 新库：下一次 append 创建根段 repo */
    }
    return s->segs[s->n_segs - 1u].name;
}

uint32_t lv_store_segment_count(const lv_store *s)
{
    return (s == NULL) ? 0u : s->n_segs;
}

const char *lv_store_segment_name(const lv_store *s, uint32_t seg)
{
    if (s == NULL || seg >= s->n_segs) {
        return NULL;
    }
    return s->segs[seg].name;
}

uint32_t lv_store_segment_commits(const lv_store *s, uint32_t seg)
{
    if (s == NULL || seg >= s->n_segs) {
        return 0u;
    }
    return s->segs[seg].commits;
}

uint32_t lv_store_segment_user_commits(const lv_store *s, uint32_t seg)
{
    if (s == NULL || seg >= s->n_segs) {
        return 0u;
    }
    if (seg == 0u) {
        return s->segs[0].commits; /* 根段全部是用户提交 */
    }
    return (s->segs[seg].commits == 0u) ? 0u : (s->segs[seg].commits - 1u);
}

lv_err lv_store_find_segment(const lv_store *s, const char *name, uint32_t *seg)
{
    uint32_t i;

    if (s == NULL || name == NULL || seg == NULL) {
        return E_INTERNAL;
    }
    for (i = 0u; i < s->n_segs; ++i) {
        if (strcmp(s->segs[i].name, name) == 0) {
            *seg = i;
            return LV_OK;
        }
    }
    return E_STALE_HANDLE;
}

lv_err lv_store_segment_commit(lv_store *s, uint32_t seg, uint32_t seq,
                               lv_store_commit *out)
{
    st_rec_view rv;
    lv_err e;

    if (s == NULL || out == NULL) {
        return E_INTERNAL;
    }
    if (seg >= s->n_segs || seq >= s->segs[seg].commits) {
        return E_STALE_HANDLE;
    }
    e = st_read_record(s, s->segs[seg].name, seq, &rv);
    if (e != LV_OK) {
        return e;
    }
    if (rv.seq != seq) {
        return E_INTERNAL;
    }
    out->id = rv.id;
    out->seq = seq;
    out->seg = seg;
    st_copy_str(out->segment, sizeof out->segment, s->segs[seg].name);
    return LV_OK;
}

const char *lv_store_segment_anchor(const lv_store *s, uint32_t seg)
{
    if (s == NULL || seg >= s->n_segs) {
        return NULL;
    }
    if (s->segs[seg].anchor[0] == '\0') {
        return NULL; /* 根段没有锚点（不是错误路径） */
    }
    return s->segs[seg].anchor;
}

lv_err lv_store_commit_anchor(const lv_store *s, const lv_store_commit *c,
                              const char **out_text)
{
    if (s == NULL || c == NULL || out_text == NULL) {
        return E_INTERNAL;
    }
    *out_text = NULL;
    if (c->seg >= s->n_segs || c->seq >= s->segs[c->seg].commits) {
        return E_STALE_HANDLE;
    }
    if (c->seg == 0u || c->seq != 0u) {
        return LV_OK; /* 只有非根段的首提交携带锚点 */
    }
    if (s->segs[c->seg].anchor[0] == '\0') {
        return E_INTERNAL; /* 非根段首提交缺锚点：结构不自洽 */
    }
    *out_text = s->segs[c->seg].anchor;
    return LV_OK;
}

lv_err lv_store_commit_payload(lv_store *s, const lv_store_commit *c,
                               uint8_t *buf, size_t cap, size_t *out_len)
{
    st_rec_view rv;
    lv_err e;

    if (s == NULL || c == NULL || out_len == NULL) {
        return E_INTERNAL;
    }
    if (c->seg >= s->n_segs || c->seq >= s->segs[c->seg].commits) {
        return E_STALE_HANDLE;
    }
    if (strcmp(c->segment, s->segs[c->seg].name) != 0) {
        return E_STALE_HANDLE;
    }
    e = st_read_record(s, c->segment, c->seq, &rv);
    if (e != LV_OK) {
        return e;
    }
    if (rv.id != c->id) {
        return E_STALE_HANDLE; /* 提交标识不符 = 句柄已过期 */
    }
    *out_len = (size_t)rv.payload_len;
    if (buf == NULL || cap == 0u) {
        return LV_OK;
    }
    if (cap < (size_t)rv.payload_len) {
        return E_ARENA_FULL;
    }
    if (rv.payload_len > 0u) {
        (void)memcpy(buf, rv.payload, (size_t)rv.payload_len);
    }
    return LV_OK;
}

/* ---------------------------------------------------------------- 版本库：写路径 */

lv_err lv_store_append(lv_store *s, const uint8_t *payload, size_t len,
                       lv_store_commit *out)
{
    st_seg  *active;
    char     name[ST_NAME_BUF];
    uint32_t seq;
    uint64_t parent = 0u;
    uint64_t id = 0u;
    size_t   total;
    lv_err   e;

    if (s == NULL || out == NULL || (len > 0u && payload == NULL)) {
        return E_INTERNAL;
    }
    if (len > LV_STORE_MAX_PAYLOAD) {
        return E_ARENA_FULL;
    }
    active = (s->n_segs == 0u) ? NULL : &s->segs[s->n_segs - 1u];
    seq = (active == NULL) ? 0u : active->commits;
    if (active != NULL) {
        parent = active->last_id;
        if (seq >= LV_STORE_MAX_COMMITS) {
            return E_ARENA_FULL;
        }
    }
    total = st_rec_total(0u, (uint32_t)len);
    e = st_scratch_reserve(s, total);
    if (e != LV_OK) {
        return e;
    }
    st_rec_encode(s->scratch, seq, parent, NULL, 0u, payload, (uint32_t)len, &id);
    if (active == NULL) {
        st_commit_name(name, sizeof name, ST_ROOT_SEG_NAME, seq);
    } else {
        st_commit_name(name, sizeof name, active->name, seq);
    }
    e = s->io.write(s->io.self, name, s->scratch, total);
    if (e != LV_OK) {
        return e; /* 不谎报成功：内存视图不推进 */
    }
    if (active == NULL) {
        active = &s->segs[0];
        (void)memset(active, 0, sizeof *active);
        st_copy_str(active->name, sizeof active->name, ST_ROOT_SEG_NAME);
        s->n_segs = 1u;
    }
    active->commits = seq + 1u;
    active->last_id = id;
    out->id = id;
    out->seq = seq;
    out->seg = s->n_segs - 1u;
    st_copy_str(out->segment, sizeof out->segment, active->name);
    return LV_OK;
}

lv_err lv_store_archive(lv_store *s, const char *name)
{
    st_seg  *active;
    st_seg  *ns;
    char     anchor[LV_STORE_ANCHOR_MAX + 1u];
    char     objname[ST_NAME_BUF];
    uint32_t seg_i;
    uint64_t id = 0u;
    size_t   alen;
    size_t   total;
    lv_err   e;

    if (s == NULL || name == NULL) {
        return E_INTERNAL;
    }
    if (!st_seg_name_valid(name)) {
        return E_INTERNAL;
    }
    if (strcmp(name, ST_ROOT_SEG_NAME) == 0) {
        return E_TYPE_MISMATCH; /* 根段名保留 */
    }
    if (lv_store_find_segment(s, name, &seg_i) == LV_OK) {
        return E_TYPE_MISMATCH; /* 段名是身份：不覆盖已存在的段 */
    }
    if (s->n_segs == 0u) {
        return E_NOT_READY; /* 没有提交可以继续 */
    }
    if (s->n_segs >= LV_STORE_MAX_SEGMENTS) {
        return E_ARENA_FULL;
    }
    active = &s->segs[s->n_segs - 1u];
    if (lv_store_segment_user_commits(s, s->n_segs - 1u) == 0u) {
        return E_NOT_READY; /* 只有锚点提交的段没有可归档的新历史 */
    }
    st_anchor_make(anchor, active->name, active->last_id);
    if (lv_store_anchor_validate(anchor) != LV_OK) {
        return E_INTERNAL;
    }
    alen = strlen(anchor);
    total = st_rec_total((uint16_t)alen, 0u);
    e = st_scratch_reserve(s, total);
    if (e != LV_OK) {
        return e;
    }
    st_rec_encode(s->scratch, 0u, 0u, (const uint8_t *)anchor, (uint16_t)alen,
                  NULL, 0u, &id);
    st_commit_name(objname, sizeof objname, name, 0u);
    e = s->io.write(s->io.self, objname, s->scratch, total);
    if (e != LV_OK) {
        return e; /* 归档未提交：活跃段不变 */
    }
    ns = &s->segs[s->n_segs];
    (void)memset(ns, 0, sizeof *ns);
    st_copy_str(ns->name, sizeof ns->name, name);
    ns->commits = 1u;
    ns->last_id = id;
    st_copy_str(ns->anchor, sizeof ns->anchor, anchor);
    s->n_segs += 1u;
    return LV_OK;
}

/* ---------------------------------------------------------------- 类型快照平面 */

/* 类型快照编码（本层内部规范；报告 §B 给出布局）：
 *   "LVTS1" | n_layers u32 | Layer*
 *   Layer := name_len u16 | name | n_entries u32 | Entry*
 *   Entry := key_len u16 | key | mask u64
 * 层序 = 优先级（后者赢，§6.2 M1）；编码只决定「输入」，
 * 重建结果由 lv_cs_merge 规范化（键字典序），与层内条目顺序无关（M2/M3）。 */
static lv_err st_snap_encode(lv_arena *scratch, const lv_store_snap_layer *layers,
                             uint32_t n_layers, uint8_t **out, size_t *out_len)
{
    size_t total = 5u + 4u;
    uint32_t i;
    uint32_t j;
    uint8_t *buf;
    size_t off;

    if (scratch == NULL || out == NULL || out_len == NULL) {
        return E_INTERNAL;
    }
    *out = NULL;
    *out_len = 0u;
    if (n_layers > LV_STORE_MAX_SNAP_LAYERS) {
        return E_ARENA_FULL;
    }
    if (n_layers > 0u && layers == NULL) {
        return E_INTERNAL;
    }
    for (i = 0u; i < n_layers; ++i) {
        const lv_store_snap_layer *L = &layers[i];
        size_t nlen;

        if (L->name == NULL) {
            return E_INTERNAL;
        }
        nlen = strlen(L->name);
        if (nlen == 0u || nlen > LV_STORE_MAX_KEY) {
            return E_INTERNAL;
        }
        if (L->n_entries > LV_STORE_MAX_SNAP_ENTRIES) {
            return E_ARENA_FULL;
        }
        if (L->n_entries > 0u && (L->keys == NULL || L->masks == NULL)) {
            return E_INTERNAL;
        }
        total += 2u + nlen + 4u;
        for (j = 0u; j < L->n_entries; ++j) {
            size_t klen;
            uint32_t q;

            if (L->keys[j] == NULL) {
                return E_INTERNAL;
            }
            klen = strlen(L->keys[j]);
            if (klen == 0u || klen > LV_STORE_MAX_KEY) {
                return E_INTERNAL;
            }
            for (q = 0u; q < j; ++q) {
                if (strcmp(L->keys[q], L->keys[j]) == 0) {
                    return E_INTERNAL; /* 同一层重复键：不是规范快照 */
                }
            }
            total += 2u + klen + 8u;
            if (total > LV_STORE_MAX_SNAPSHOT) {
                return E_ARENA_FULL;
            }
        }
        if (total > LV_STORE_MAX_SNAPSHOT) {
            return E_ARENA_FULL;
        }
    }
    buf = (uint8_t *)lv_arena_alloc(scratch, total, 1u);
    if (buf == NULL) {
        return E_ARENA_FULL;
    }
    off = 0u;
    (void)memcpy(buf, ST_SNAP_MAGIC, 5u);
    off += 5u;
    st_put_u32(buf + off, n_layers);
    off += 4u;
    for (i = 0u; i < n_layers; ++i) {
        const lv_store_snap_layer *L = &layers[i];
        size_t nlen = strlen(L->name);

        st_put_u16(buf + off, (uint16_t)nlen);
        off += 2u;
        (void)memcpy(buf + off, L->name, nlen);
        off += nlen;
        st_put_u32(buf + off, L->n_entries);
        off += 4u;
        for (j = 0u; j < L->n_entries; ++j) {
            size_t klen = strlen(L->keys[j]);

            st_put_u16(buf + off, (uint16_t)klen);
            off += 2u;
            (void)memcpy(buf + off, L->keys[j], klen);
            off += klen;
            st_put_u64(buf + off, L->masks[j]);
            off += 8u;
        }
    }
    *out = buf;
    *out_len = off;
    return LV_OK;
}

static bool st_rd_take(const uint8_t **p, size_t *left, size_t n,
                       const uint8_t **out)
{
    if (n > *left) {
        return false;
    }
    *out = *p;
    *p += n;
    *left -= n;
    return true;
}

/* 解析快照 -> lv_cs 层序列 -> 合并成约束集（I-S4 的「从快照重算」）。 */
static lv_err st_snap_build_constraints(lv_arena *scratch, const uint8_t *buf,
                                        size_t len, lv_cs **out)
{
    const uint8_t *p = buf;
    size_t left = len;
    const uint8_t *raw;
    uint32_t n_layers;
    lv_cs *layers[LV_STORE_MAX_SNAP_LAYERS];
    uint32_t i;
    uint32_t j;

    if (scratch == NULL || buf == NULL || out == NULL) {
        return E_INTERNAL;
    }
    *out = NULL;
    if (!st_rd_take(&p, &left, 5u, &raw) ||
        memcmp(raw, ST_SNAP_MAGIC, 5u) != 0) {
        return E_INTERNAL;
    }
    if (!st_rd_take(&p, &left, 4u, &raw)) {
        return E_INTERNAL;
    }
    n_layers = st_get_u32(raw);
    if (n_layers > LV_STORE_MAX_SNAP_LAYERS) {
        return E_INTERNAL;
    }
    for (i = 0u; i < n_layers; ++i) {
        char lname[LV_STORE_MAX_KEY + 1u];
        uint32_t n_entries;
        lv_cs *cs;
        size_t nlen;

        if (!st_rd_take(&p, &left, 2u, &raw)) {
            return E_INTERNAL;
        }
        nlen = (size_t)st_get_u16(raw);
        if (nlen == 0u || nlen > LV_STORE_MAX_KEY) {
            return E_INTERNAL;
        }
        if (!st_rd_take(&p, &left, nlen, &raw)) {
            return E_INTERNAL;
        }
        (void)memcpy(lname, raw, nlen);
        lname[nlen] = '\0';
        if (!st_rd_take(&p, &left, 4u, &raw)) {
            return E_INTERNAL;
        }
        n_entries = st_get_u32(raw);
        if (n_entries > LV_STORE_MAX_SNAP_ENTRIES) {
            return E_INTERNAL;
        }
        cs = lv_cs_create(scratch, (n_entries == 0u) ? 1u : n_entries);
        if (cs == NULL) {
            return E_ARENA_FULL;
        }
        for (j = 0u; j < n_entries; ++j) {
            char key[LV_STORE_MAX_KEY + 1u];
            uint64_t mask;
            size_t klen;
            lv_err e;

            if (!st_rd_take(&p, &left, 2u, &raw)) {
                return E_INTERNAL;
            }
            klen = (size_t)st_get_u16(raw);
            if (klen == 0u || klen > LV_STORE_MAX_KEY) {
                return E_INTERNAL;
            }
            if (!st_rd_take(&p, &left, klen, &raw)) {
                return E_INTERNAL;
            }
            (void)memcpy(key, raw, klen);
            key[klen] = '\0';
            if (!st_rd_take(&p, &left, 8u, &raw)) {
                return E_INTERNAL;
            }
            mask = st_get_u64(raw);
            e = lv_cs_set(cs, key, mask, lname);
            if (e == E_ARENA_FULL) {
                return E_ARENA_FULL;
            }
            if (e != LV_OK) {
                return E_INTERNAL; /* 重复键/畸形键：快照不是规范形态 */
            }
        }
        layers[i] = cs;
    }
    if (left != 0u) {
        return E_INTERNAL; /* 尾随垃圾 */
    }
    return lv_cs_merge(scratch,
                       (n_layers == 0u) ? NULL : (const lv_cs *const *)layers,
                       n_layers, out);
}

static void st_snap_name(char out[ST_NAME_BUF], const char *hash)
{
    size_t plen = strlen(ST_SNAP_PREFIX);

    (void)memcpy(out, ST_SNAP_PREFIX, plen);
    (void)memcpy(out + plen, hash, 17u);
}

lv_err lv_store_snapshot_put(lv_store *s, const uint8_t *bytes, size_t len,
                             char out_hash[LV_STORE_HASH_CHARS])
{
    char     name[ST_NAME_BUF];
    char     hash[LV_STORE_HASH_CHARS];
    uint64_t h;
    uint8_t *existing = NULL;
    size_t   elen = 0u;
    lv_err   e;

    if (s == NULL || bytes == NULL || len == 0u) {
        return E_INTERNAL;
    }
    if (len > LV_STORE_MAX_SNAPSHOT) {
        return E_ARENA_FULL;
    }
    h = st_fnv1a64(bytes, len);
    st_hash_render(h, hash);
    st_snap_name(name, hash);
    e = st_read_object(s, name, LV_STORE_MAX_SNAPSHOT, &existing, &elen);
    if (e == LV_OK) {
        /* 内容地址已被占用：同内容幂等，不同内容 = 冲突（绝不静默覆盖） */
        if (elen != len || memcmp(existing, bytes, len) != 0) {
            return E_TYPE_MISMATCH;
        }
        if (out_hash != NULL) {
            (void)memcpy(out_hash, hash, LV_STORE_HASH_CHARS);
        }
        return LV_OK;
    }
    if (e != E_STALE_HANDLE) {
        return e;
    }
    e = s->io.write(s->io.self, name, bytes, len);
    if (e != LV_OK) {
        return e;
    }
    if (out_hash != NULL) {
        (void)memcpy(out_hash, hash, LV_STORE_HASH_CHARS);
    }
    return LV_OK;
}

lv_err lv_store_snapshot_put_layers(lv_store *s, lv_arena *scratch,
                                    const lv_store_snap_layer *layers,
                                    uint32_t n_layers,
                                    char out_hash[LV_STORE_HASH_CHARS])
{
    uint8_t *bytes = NULL;
    size_t   len = 0u;
    lv_err   e;

    if (s == NULL) {
        return E_INTERNAL;
    }
    e = st_snap_encode(scratch, layers, n_layers, &bytes, &len);
    if (e != LV_OK) {
        return e;
    }
    return lv_store_snapshot_put(s, bytes, len, out_hash);
}

/* 读快照并校验 content_hash 链：对象内容哈希必须等于其名字（§6.8 判据第一句）。 */
static lv_err st_load_snapshot(lv_store *s, const char *hash,
                               const uint8_t **out, size_t *out_len)
{
    char     name[ST_NAME_BUF];
    uint8_t *buf = NULL;
    size_t   len = 0u;
    lv_err   e;

    if (s == NULL || out == NULL || out_len == NULL) {
        return E_INTERNAL;
    }
    *out = NULL;
    *out_len = 0u;
    if (!st_hash16_valid(hash)) {
        return E_INTERNAL;
    }
    st_snap_name(name, hash);
    e = st_read_object(s, name, LV_STORE_MAX_SNAPSHOT, &buf, &len);
    if (e != LV_OK) {
        return e; /* 快照缺失 = 链断（E_STALE_HANDLE） */
    }
    if (len == 0u) {
        return E_INTERNAL;
    }
    if (st_fnv1a64(buf, len) != st_hash_parse(hash)) {
        return E_INTERNAL; /* 快照对象被改写：内容与内容地址不符 */
    }
    *out = buf;
    *out_len = len;
    return LV_OK;
}

lv_err lv_store_snapshot_get(lv_store *s, const char *hash, uint8_t *buf,
                             size_t cap, size_t *out_len)
{
    const uint8_t *data = NULL;
    size_t         len = 0u;
    lv_err         e;

    if (out_len == NULL) {
        return E_INTERNAL;
    }
    e = st_load_snapshot(s, hash, &data, &len);
    if (e != LV_OK) {
        return e;
    }
    *out_len = len;
    if (buf == NULL || cap == 0u) {
        return LV_OK;
    }
    if (cap < len) {
        return E_ARENA_FULL;
    }
    (void)memcpy(buf, data, len);
    return LV_OK;
}

/* ---------------------------------------------------------------- 实例注册表平面 */

struct lv_store_registry {
    lv_arena          *arena;
    lv_store_instance *items; /* 按 id 升序（迭代确定，便于差分） */
    uint32_t           count;
    uint32_t           capacity;
};

static lv_err st_instance_validate(const lv_store_instance *inst)
{
    if (inst == NULL) {
        return E_INTERNAL;
    }
    if (!st_instance_id_valid(inst->id)) {
        return E_INTERNAL;
    }
    if (inst->type_id == 0u) {
        return E_TYPE_MISMATCH; /* 类型 0 非法（与登记表同口径） */
    }
    if (!st_hash16_valid(inst->snapshot_hash)) {
        return E_INTERNAL;
    }
    return LV_OK;
}

lv_store_registry *lv_store_registry_create(lv_arena *a, uint32_t capacity)
{
    lv_store_registry *r;

    if (a == NULL || capacity == 0u || capacity > 0xFFFFFu) {
        return NULL;
    }
    r = (lv_store_registry *)lv_arena_alloc(a, sizeof *r,
                                            _Alignof(lv_store_registry));
    if (r == NULL) {
        return NULL;
    }
    r->items = (lv_store_instance *)lv_arena_alloc(
        a, (size_t)capacity * sizeof(lv_store_instance), _Alignof(lv_store_instance));
    if (r->items == NULL) {
        return NULL;
    }
    (void)memset(r->items, 0, (size_t)capacity * sizeof(lv_store_instance));
    r->arena = a;
    r->count = 0u;
    r->capacity = capacity;
    return r;
}

lv_err lv_store_registry_add(lv_store_registry *r, const lv_store_instance *inst)
{
    uint32_t lo;
    uint32_t hi;
    lv_err   e;

    if (r == NULL) {
        return E_INTERNAL;
    }
    e = st_instance_validate(inst);
    if (e != LV_OK) {
        return e;
    }
    lo = 0u;
    hi = r->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;

        if (strcmp(r->items[mid].id, inst->id) < 0) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    if (lo < r->count && strcmp(r->items[lo].id, inst->id) == 0) {
        return E_TYPE_MISMATCH; /* id 是身份：不覆盖 */
    }
    if (r->count >= r->capacity) {
        return E_ARENA_FULL;
    }
    if (lo < r->count) {
        (void)memmove(&r->items[lo + 1u], &r->items[lo],
                      (size_t)(r->count - lo) * sizeof(lv_store_instance));
    }
    r->items[lo] = *inst;
    r->count += 1u;
    return LV_OK;
}

lv_err lv_store_registry_find(const lv_store_registry *r, const char *id,
                              lv_store_instance *out)
{
    uint32_t lo;
    uint32_t hi;

    if (r == NULL || id == NULL || out == NULL) {
        return E_INTERNAL;
    }
    lo = 0u;
    hi = r->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        int      c = strcmp(r->items[mid].id, id);

        if (c == 0) {
            *out = r->items[mid];
            return LV_OK;
        }
        if (c < 0) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return E_STALE_HANDLE;
}

uint32_t lv_store_registry_count(const lv_store_registry *r)
{
    return (r == NULL) ? 0u : r->count;
}

const lv_store_instance *lv_store_registry_at(const lv_store_registry *r, uint32_t i)
{
    if (r == NULL || i >= r->count) {
        return NULL;
    }
    return &r->items[i];
}

/* 实例记录编码："LVI1" | type_id u64 | type_version u32 | snapshot_hash[16] */
static void st_instance_encode(uint8_t buf[ST_INST_BODY],
                               const lv_store_instance *inst)
{
    (void)memcpy(buf, ST_INST_MAGIC, ST_INST_MAGIC_LEN);
    st_put_u64(buf + ST_INST_MAGIC_LEN, inst->type_id);
    st_put_u32(buf + ST_INST_MAGIC_LEN + 8u, inst->type_version);
    (void)memcpy(buf + ST_INST_MAGIC_LEN + 12u, inst->snapshot_hash, 16u);
}

static lv_err st_instance_decode(const uint8_t *buf, size_t len,
                                 lv_store_instance *out)
{
    if (buf == NULL || out == NULL || len != ST_INST_BODY) {
        return E_INTERNAL;
    }
    if (memcmp(buf, ST_INST_MAGIC, ST_INST_MAGIC_LEN) != 0) {
        return E_INTERNAL;
    }
    (void)memset(out, 0, sizeof *out);
    out->type_id = st_get_u64(buf + ST_INST_MAGIC_LEN);
    out->type_version = st_get_u32(buf + ST_INST_MAGIC_LEN + 8u);
    (void)memcpy(out->snapshot_hash, buf + ST_INST_MAGIC_LEN + 12u, 16u);
    out->snapshot_hash[16] = '\0';
    return LV_OK;
}

static void st_inst_name(char out[ST_NAME_BUF], const char *id)
{
    size_t plen = strlen(ST_INST_PREFIX);

    (void)memcpy(out, ST_INST_PREFIX, plen);
    (void)memcpy(out + plen, id, strlen(id) + 1u);
}

lv_err lv_store_instance_put(lv_store *s, const lv_store_instance *inst)
{
    char    name[ST_NAME_BUF];
    uint8_t buf[ST_INST_BODY];
    lv_err  e;

    if (s == NULL) {
        return E_INTERNAL;
    }
    e = st_instance_validate(inst);
    if (e != LV_OK) {
        return e;
    }
    st_inst_name(name, inst->id);
    st_instance_encode(buf, inst);
    return s->io.write(s->io.self, name, buf, sizeof buf);
}

lv_err lv_store_instance_get(lv_store *s, const char *id, lv_store_instance *out)
{
    char     name[ST_NAME_BUF];
    uint8_t *buf = NULL;
    size_t   len = 0u;
    lv_err   e;

    if (s == NULL || out == NULL || !st_instance_id_valid(id)) {
        return E_INTERNAL;
    }
    st_inst_name(name, id);
    e = st_read_object(s, name, ST_INST_BODY, &buf, &len);
    if (e != LV_OK) {
        return e;
    }
    e = st_instance_decode(buf, len, out);
    if (e != LV_OK) {
        return e;
    }
    st_copy_str(out->id, sizeof out->id, id);
    return st_instance_validate(out);
}

typedef struct {
    char   ids[ST_MAX_INSTANCES][LV_STORE_INSTANCE_CAP];
    uint32_t n;
    lv_err err;
} st_inst_list_ctx;

static lv_err st_inst_list_cb(void *ctx, const char *name, size_t len)
{
    st_inst_list_ctx *c = (st_inst_list_ctx *)ctx;
    const char *p;
    size_t plen = strlen(ST_INST_PREFIX);
    size_t idlen;

    (void)len;
    if (c == NULL || name == NULL) {
        return E_INTERNAL;
    }
    if (c->err != LV_OK) {
        return c->err;
    }
    if (strncmp(name, ST_INST_PREFIX, plen) != 0) {
        c->err = E_INTERNAL;
        return c->err;
    }
    p = name + plen;
    if (strchr(p, '/') != NULL) {
        c->err = E_INTERNAL;
        return c->err;
    }
    idlen = strlen(p);
    if (idlen == 0u || idlen >= LV_STORE_INSTANCE_CAP) {
        c->err = E_INTERNAL;
        return c->err;
    }
    if (c->n >= ST_MAX_INSTANCES) {
        c->err = E_ARENA_FULL;
        return c->err;
    }
    (void)memcpy(c->ids[c->n], p, idlen + 1u);
    c->n += 1u;
    return LV_OK;
}

lv_err lv_store_registry_load(lv_store *s, lv_store_registry *out)
{
    st_inst_list_ctx *ctx;
    lv_err            e;
    uint32_t          i;

    if (s == NULL || out == NULL) {
        return E_INTERNAL;
    }
    ctx = (st_inst_list_ctx *)lv_arena_alloc(s->arena, sizeof *ctx,
                                             _Alignof(st_inst_list_ctx));
    if (ctx == NULL) {
        return E_ARENA_FULL;
    }
    (void)memset(ctx, 0, sizeof *ctx);
    e = s->io.list(s->io.self, ST_INST_PREFIX, st_inst_list_cb, ctx);
    if (e != LV_OK) {
        return e;
    }
    if (ctx->err != LV_OK) {
        return ctx->err;
    }
    for (i = 0u; i < ctx->n; ++i) {
        lv_store_instance inst;

        e = lv_store_instance_get(s, ctx->ids[i], &inst);
        if (e != LV_OK) {
            return e;
        }
        e = lv_store_registry_add(out, &inst);
        if (e != LV_OK) {
            return e;
        }
    }
    return LV_OK;
}

/* ---------------------------------------------------------------- 缓存平面 */

/* 规范约束集正文："LVCS1" | count u32 | Entry*，Entry := key_len u16 | key |
 * layer_len u16 | layer | mask u64；键按 lv_cs 的规范顺序（字典序）输出。 */
static lv_err st_cache_body_len(const lv_cs *cs, size_t *out_len)
{
    size_t   total = 5u + 4u;
    uint32_t i;
    uint32_t n;

    if (out_len == NULL) {
        return E_INTERNAL;
    }
    n = lv_cs_count(cs);
    for (i = 0u; i < n; ++i) {
        const char *key = lv_cs_key_at(cs, i);
        const char *layer = (key == NULL) ? NULL : lv_cs_provenance(cs, key);
        size_t      klen;
        size_t      llen;

        if (key == NULL || layer == NULL) {
            return E_INTERNAL; /* 约束集内部不自洽 */
        }
        klen = strlen(key);
        llen = strlen(layer);
        total += 2u + klen + 2u + llen + 8u;
        if (total > LV_STORE_MAX_CACHE) {
            return E_ARENA_FULL;
        }
    }
    *out_len = total;
    return LV_OK;
}

static void st_cache_body_encode(uint8_t *buf, const lv_cs *cs)
{
    uint32_t i;
    uint32_t n = lv_cs_count(cs);
    size_t   off = 0u;

    (void)memcpy(buf, "LVCS1", 5u);
    off = 5u;
    st_put_u32(buf + off, n);
    off += 4u;
    for (i = 0u; i < n; ++i) {
        const char *key = lv_cs_key_at(cs, i);
        const char *layer = lv_cs_provenance(cs, key);
        bool        exists = false;
        uint64_t    mask = lv_cs_mask(cs, key, &exists);
        size_t      klen = strlen(key);
        size_t      llen = strlen(layer);

        (void)exists; /* 键来自枚举：必然存在 */
        st_put_u16(buf + off, (uint16_t)klen);
        off += 2u;
        (void)memcpy(buf + off, key, klen);
        off += klen;
        st_put_u16(buf + off, (uint16_t)llen);
        off += 2u;
        (void)memcpy(buf + off, layer, llen);
        off += llen;
        st_put_u64(buf + off, mask);
        off += 8u;
    }
}

/* 缓存文件 = 版本绑定头（§6.8 五字段 + created_by）+ 规范正文。 */
static lv_err st_cache_encode(lv_arena *scratch, const lv_store_instance *inst,
                              const lv_cs *merged,
                              uint8_t **out, size_t *out_len)
{
    size_t   body_len = 0u;
    size_t   hdr_len;
    size_t   total;
    uint8_t *body;
    uint8_t *buf;
    uint64_t digest;
    lv_err   e;

    if (scratch == NULL || inst == NULL || merged == NULL || out == NULL ||
        out_len == NULL) {
        return E_INTERNAL;
    }
    *out = NULL;
    *out_len = 0u;
    e = st_cache_body_len(merged, &body_len);
    if (e != LV_OK) {
        return e;
    }
    hdr_len = ST_CACHE_HDR_MIN + ST_CACHE_CREATOR_LEN;
    total = hdr_len + body_len;
    if (total > LV_STORE_MAX_CACHE) {
        return E_ARENA_FULL;
    }
    body = (uint8_t *)lv_arena_alloc(scratch, body_len, 1u);
    if (body == NULL) {
        return E_ARENA_FULL;
    }
    st_cache_body_encode(body, merged);
    digest = st_fnv1a64(body, body_len);
    buf = (uint8_t *)lv_arena_alloc(scratch, total, 1u);
    if (buf == NULL) {
        return E_ARENA_FULL;
    }
    (void)memcpy(buf, ST_CACHE_MAGIC, 5u);
    st_put_u64(buf + 5u, inst->type_id);
    st_put_u32(buf + 13u, inst->type_version);
    st_put_u64(buf + 17u, st_hash_parse(inst->snapshot_hash));
    st_put_u64(buf + 25u, digest);
    st_put_u16(buf + 33u, (uint16_t)ST_CACHE_CREATOR_LEN);
    (void)memcpy(buf + 35u, ST_CACHE_CREATOR, ST_CACHE_CREATOR_LEN);
    st_put_u32(buf + 35u + ST_CACHE_CREATOR_LEN, (uint32_t)body_len);
    (void)memcpy(buf + hdr_len, body, body_len);
    *out = buf;
    *out_len = total;
    return LV_OK;
}

lv_err lv_store_cache_inspect(const uint8_t *bytes, size_t len,
                              lv_store_cache_meta *out)
{
    uint16_t clen;
    size_t   body_off;

    if (bytes == NULL || out == NULL) {
        return E_INTERNAL;
    }
    (void)memset(out, 0, sizeof *out);
    if (len < ST_CACHE_HDR_MIN) {
        return E_INTERNAL;
    }
    if (memcmp(bytes, ST_CACHE_MAGIC, 5u) != 0) {
        return E_INTERNAL;
    }
    clen = st_get_u16(bytes + 33u);
    if (clen == 0u || clen >= (uint16_t)sizeof out->created_by) {
        return E_INTERNAL;
    }
    body_off = (size_t)ST_CACHE_HDR_MIN + (size_t)clen;
    if (len < body_off) {
        return E_INTERNAL;
    }
    out->type_id = st_get_u64(bytes + 5u);
    out->type_version = st_get_u32(bytes + 13u);
    out->content_hash = st_get_u64(bytes + 17u);
    out->cache_digest = st_get_u64(bytes + 25u);
    (void)memcpy(out->created_by, bytes + 35u, (size_t)clen);
    out->created_by[clen] = '\0';
    out->body_len = st_get_u32(bytes + 35u + (size_t)clen);
    if ((size_t)out->body_len != len - body_off) {
        return E_INTERNAL;
    }
    if (st_fnv1a64(bytes + body_off, (size_t)out->body_len) != out->cache_digest) {
        return E_INTERNAL; /* 正文与头部摘要不符：缓存被改写 */
    }
    return LV_OK;
}

/* 重建核心：只读「快照 + 注册表」，产出规范缓存字节（不读 cache/）。 */
lv_err lv_store_constraints(lv_store *s, lv_arena *scratch, const char *hash,
                            lv_cs **out) {
  const uint8_t *snap = NULL;
  size_t snap_len = 0;
  if (!s || !scratch || !hash || !out)
    return E_INTERNAL;
  *out = NULL;
  lv_err e = st_load_snapshot(s, hash, &snap, &snap_len);
  if (e != LV_OK)
    return e;
  return st_snap_build_constraints(scratch, snap, snap_len, out);
}

static lv_err st_cache_make(lv_store *s, lv_arena *scratch,
                            const lv_store_registry *registry,
                            const char *instance_id,
                            uint8_t **out, size_t *out_len)
{
    lv_store_instance inst;
    lv_cs            *merged = NULL;
    lv_err            e;

    if (s == NULL || scratch == NULL || registry == NULL ||
        instance_id == NULL || out == NULL || out_len == NULL) {
        return E_INTERNAL;
    }
    *out = NULL;
    *out_len = 0u;
    e = lv_store_registry_find(registry, instance_id, &inst);
    if (e != LV_OK) {
        return e; /* 实例不在注册表：缓存没有可重建的来源 */
    }
    e = lv_store_constraints(s, scratch, inst.snapshot_hash, &merged);
    if (e != LV_OK)
      return e;
    return st_cache_encode(scratch, &inst, merged, out, out_len);
}

lv_err lv_store_cache_rebuild(lv_store *s, lv_arena *scratch,
                              const lv_store_registry *registry,
                              const char *instance_id,
                              uint8_t *buf, size_t cap, size_t *out_len)
{
    uint8_t *bytes = NULL;
    size_t   blen = 0u;
    lv_err   e;

    if (out_len == NULL) {
        return E_INTERNAL;
    }
    e = st_cache_make(s, scratch, registry, instance_id, &bytes, &blen);
    if (e != LV_OK) {
        return e;
    }
    *out_len = blen;
    if (buf == NULL || cap == 0u) {
        return LV_OK;
    }
    if (cap < blen) {
        return E_ARENA_FULL;
    }
    (void)memcpy(buf, bytes, blen);
    return LV_OK;
}

static void st_cache_name(char out[ST_NAME_BUF], const char *instance_id)
{
    size_t plen = strlen(ST_CACHE_PREFIX);

    (void)memcpy(out, ST_CACHE_PREFIX, plen);
    (void)memcpy(out + plen, instance_id, strlen(instance_id) + 1u);
}

lv_err lv_store_cache_build(lv_store *s, lv_arena *scratch,
                            const lv_store_registry *registry,
                            const char *instance_id)
{
    char     name[ST_NAME_BUF];
    uint8_t *bytes = NULL;
    size_t   blen = 0u;
    lv_err   e;

    if (s == NULL || !st_instance_id_valid(instance_id)) {
        return E_INTERNAL;
    }
    e = st_cache_make(s, scratch, registry, instance_id, &bytes, &blen);
    if (e != LV_OK) {
        return e;
    }
    st_cache_name(name, instance_id);
    return s->io.write(s->io.self, name, bytes, blen); /* 写失败 != 成功 */
}

lv_err lv_store_cache_verify(lv_store *s, lv_arena *scratch,
                             const lv_store_registry *registry,
                             const char *instance_id, lv_store_cache_diff *diff)
{
    char     name[ST_NAME_BUF];
    uint8_t *expect = NULL;
    size_t   expect_len = 0u;
    uint8_t *cache = NULL;
    size_t   clen = 0u;
    size_t   got = 0u;
    size_t   minlen;
    size_t   i;
    lv_err   e;

    if (diff != NULL) {
        diff->first_diff = SIZE_MAX;
        diff->cache_len = 0u;
        diff->rebuilt_len = 0u;
    }
    if (s == NULL || scratch == NULL || registry == NULL ||
        !st_instance_id_valid(instance_id)) {
        return E_INTERNAL;
    }
    /* 1. 重建（其中先校验 content_hash 链：快照内容哈希 == 对象名） */
    e = st_cache_make(s, scratch, registry, instance_id, &expect, &expect_len);
    if (e != LV_OK) {
        return e;
    }
    /* 2. 读磁盘缓存 */
    st_cache_name(name, instance_id);
    e = s->io.read(s->io.self, name, NULL, 0u, &clen);
    if (e == E_STALE_HANDLE) {
        return E_STALE_HANDLE;
    }
    if (e != LV_OK) {
        return e;
    }
    if (clen > LV_STORE_MAX_CACHE) {
        return E_INTERNAL;
    }
    cache = (uint8_t *)lv_arena_alloc(scratch, (clen == 0u) ? 1u : clen, 1u);
    if (cache == NULL) {
        return E_ARENA_FULL;
    }
    e = s->io.read(s->io.self, name, cache, clen, &got);
    if (e != LV_OK) {
        return e;
    }
    if (got != clen) {
        return E_INTERNAL;
    }
    if (diff != NULL) {
        diff->cache_len = clen;
        diff->rebuilt_len = expect_len;
    }
    /* 3. 逐字节比对（规范字节等价；差异可定位） */
    minlen = (clen < expect_len) ? clen : expect_len;
    for (i = 0u; i < minlen; ++i) {
        if (cache[i] != expect[i]) {
            if (diff != NULL) {
                diff->first_diff = i;
            }
            return E_INTERNAL;
        }
    }
    if (clen != expect_len) {
        if (diff != NULL) {
            diff->first_diff = minlen;
        }
        return E_INTERNAL;
    }
    return LV_OK;
}

/* ---------------------------------------------------------------- 三个平面（§10.1） */

const char *lv_store_plane_name(lv_store_plane p)
{
    switch (p) {
    case LV_PLANE_REPO:
        return "REPO";
    case LV_PLANE_JOURNAL:
        return "JOURNAL";
    case LV_PLANE_CACHE:
        return "CACHE";
    case LV_PLANE__COUNT:
        break; /* 计数哨兵不是平面 */
    }
    return "INVALID_PLANE";
}

const char *lv_store_plane_rollback(lv_store_plane p)
{
    /* §10.1 第四列逐字：版本库 = 新提交；日志 = 按 §9 恢复；缓存 = 直接删/重建 */
    switch (p) {
    case LV_PLANE_REPO:
        return "NEW-COMMIT";
    case LV_PLANE_JOURNAL:
        return "RECOVER-S9";
    case LV_PLANE_CACHE:
        return "RECOMPUTE";
    case LV_PLANE__COUNT:
        break;
    }
    return "INVALID_ROLLBACK";
}


