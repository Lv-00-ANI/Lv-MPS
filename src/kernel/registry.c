/* lv-MPS registry layer —— 登记表 / 生命周期强制 / 模块组分类 / END 处置
 *
 * 规格依据：
 *   §3.7.2  元系统关于资源只做四件事（本层做第 2「登记归属」与第 3「处置 END」）
 *   §4.3    模块组是分类器，不是容器（协议集是判定集；不持有成员引用）
 *   §7.2    END 处置三选一：无声明通知释放 / 声明接收方移除 / 声明放池转移
 *   §7.6    生命周期八态；状态转移由内核强制；终止态不可复活
 *   §14.2   I2：任何句柄/对象失效 -> 返回 E_STALE，绝不崩溃
 *   §14.7   错误码闭集（不新增码）
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 *
 * 本包（B3-a）验收判据：
 *   1. 登记表：id -> (type, state)；容量上限 0xFFFFF（超限返回 NULL，不静默截断）；
 *      type==0 与「同 id 重复登记」-> E_TYPE_MISMATCH；未登记 id -> E_STALE_HANDLE；
 *      id 过长 -> E_INTERNAL；容量耗尽 -> E_ARENA_FULL。
 *   2. 生命周期：8x8 表驱动（不是 if 链），共 12 条合法转移（audit/domain-registry.md）；
 *      非法转移 -> E_NOT_READY；终止态（DESTROYED / FAILED）出发的非法转移
 *      -> E_DESTROYED（不可复活）。8x8 共 64 格由 tests/unit/test_registry.c 逐格断言。
 *   3. 模块组：只按声明判交集（不记成员名单）；交集非空 -> TRI_LEGAL；
 *      一条都不实现 -> TRI_PROBLEM；协议集为空 -> TRI_UNDECIDABLE（判定集不具备
 *      判定条件，不是「不属于」）。无法判定的输入（NULL mg / NULL implements /
 *      implements 含 NULL 且无任何命中）不得降格为 PROBLEM。
 *   4. END：按 kind 产生 lv_end_record 并从登记表移除该实例（内核只通知不执行，
 *      由「返回记录而不是执行动作」保证）；recoverable 仅 END_POOL 为 true。
 *
 * 内存（规格 §7.7）：create 一次性从传入 arena 取控制块 + 槽数组 + 桶数组；
 *   insert / lookup / transition / end / active_count 在热路径上不再分配
 *   （id 内联在槽里，最长 63 字符 + NUL）。arena 不归登记表所有（调用方给，
 *   调用方管生命周期）；create 失败时已取走的 arena 字节由调用方整块 reset/destroy。
 *
 * 线程假设：与 A2 句柄表一致，库按「单次调用作用域串行」实现（线程模型是
 *   collab-ledger 待 Owner 裁决项 ③）。不引入原子操作，避免制造「库已线程安全」的错觉。
 */
#include "kernel/registry.h"

#include <stdint.h>
#include <string.h>

/* 容量上限：与 D03 §4.2 / 句柄表一致（LZ2_OBJ_MAX_CAP = 0xFFFFF）。
 * 超过上限显式拒绝（返回 NULL），绝不静默截断 —— 截断会让两个活实例共享同一 id。 */
#define LV_REG_MAX_CAPACITY 0xFFFFFu

/* id 承载上限：与 lv_end_record.id[64] 一致，最长 63 字符 + NUL。
 * 超长 id 无法进入 END 记录，故在入口显式拒绝（E_INTERNAL）。 */
#define LV_REG_MAX_ID_LEN 63u

/* 空闲链尾部哨兵。合法槽位索引 <= 0xFFFFE，因此 UINT32_MAX 不会与真实索引撞车。 */
#define LV_REG_NIL UINT32_MAX

/* 模块组协议集上限（registry.h：超过 64 条返回 E_ARENA_FULL）。 */
#define LV_MG_MAX_PROTOCOLS 64u

/* ---------- 登记表 ---------- */

typedef struct {
    char     id[LV_REG_MAX_ID_LEN + 1u]; /* id 副本（NUL 结尾）；空槽内容无意义 */
    uint32_t next;   /* live 时 = 同桶链下一槽（1-based），0 = 链尾；空闲时 = 空闲链下一槽 */
    uint32_t type;   /* 类型标签（本层只保证非零，合法性由 schema 层判） */
    uint8_t  state;  /* lv_state 八态 */
    uint8_t  live;   /* 1 = 已登记；0 = 空闲（在空闲链上或从未使用） */
} lv_reg_slot;

/* 槽位大小 76 B（64 + 4 + 4 + 1 + 1 + 补齐）：capacity 上限 0xFFFFF 时
 * 槽数组约 76 MiB —— 这就是「上限 0xFFFFF」在内存侧的代价，create 一次付清。 */

struct lv_registry {
    lv_reg_slot *slots;        /* arena 内槽数组，长度 capacity */
    uint32_t    *buckets;      /* 哈希桶：存 1-based 槽索引，0 = 空桶 */
    uint32_t     capacity;     /* 槽位总数 1..LV_REG_MAX_CAPACITY */
    uint32_t     bucket_count; /* 桶数 = 不小于 capacity 的最小 2 的幂 */
    uint32_t     count;        /* 当前已登记实例数 */
    uint32_t     used;         /* 曾被使用过的槽位数（含已注销）；首次分配游标 */
    uint32_t     free_head;    /* 空闲链头，LV_REG_NIL 表示空 */
};

/* ---------- 模块组 ---------- */

struct lv_module_group {
    lv_arena   *arena;   /* 创建时传入的 arena：只用于 add_protocol 的 id 副本 */
    const char *name;    /* name 的 arena 副本（可为 NULL）；本层无 getter，只为诊断驻留 */
    const char *protocols[LV_MG_MAX_PROTOCOLS]; /* 协议 id 的 arena 副本 = 判定集 */
    uint32_t    n_protocols; /* 协议集基数 0..64 */
};

/* ---------- 哈希与查找 ---------- */

/* FNV-1a 32 位。顺带输出长度，insert/lookup 只需扫描一次 id。 */
static uint32_t lv_reg_id_hash(const char *id, size_t *len_out)
{
    uint32_t h = 2166136261u;
    size_t n = 0u;

    while (id[n] != '\0') {
        h ^= (uint32_t)(unsigned char)id[n];
        h *= 16777619u;
        n += 1u;
    }
    if (len_out != NULL) {
        *len_out = n;
    }
    return h;
}

/* 在桶链上按 id 精确查找；找到返回槽指针，未找到返回 NULL。
 * 调用方保证 id 已通过长度检查（< 64），且槽内 id 以 NUL 结尾。 */
static lv_reg_slot *lv_reg_find(const lv_registry *r, const char *id, uint32_t h)
{
    uint32_t i = r->buckets[h & (r->bucket_count - 1u)];

    while (i != 0u) {
        lv_reg_slot *s = &r->slots[i - 1u];
        if (strcmp(s->id, id) == 0) {
            return s;
        }
        i = s->next;
    }
    return NULL;
}

/* 取一个槽位：优先复用空闲链，否则推进首次分配游标。
 * 调用方已保证 count < capacity，故必有一个可用槽位。 */
static uint32_t lv_reg_take_slot(lv_registry *r)
{
    uint32_t idx;

    if (r->free_head != LV_REG_NIL) {
        idx = r->free_head;
        r->free_head = r->slots[idx].next;
        return idx;
    }
    idx = r->used;
    r->used += 1u;
    return idx;
}

/* 把槽位从桶链摘下并归还空闲链。返回 false 表示链上找不到该槽（内部状态损坏），
 * 此时不改任何状态 —— 不猜测修复。 */
static bool lv_reg_detach(lv_registry *r, lv_reg_slot *s)
{
    uint32_t h = lv_reg_id_hash(s->id, NULL);
    uint32_t target = (uint32_t)(s - r->slots) + 1u;
    uint32_t b = h & (r->bucket_count - 1u);
    uint32_t *link = &r->buckets[b];

    while (*link != 0u) {
        uint32_t cur = *link;
        lv_reg_slot *cs = &r->slots[cur - 1u];

        if (cur == target) {
            *link = cs->next;
            cs->live = 0u;
            cs->next = r->free_head;
            r->free_head = cur - 1u;
            r->count -= 1u;
            return true;
        }
        link = &cs->next;
    }
    return false;
}

/* ---------- 生命周期转移表（本包核心：表驱动，不用 if 链） ----------
 *
 * 来源：audit/domain-registry.md「生命周期合法转移闭集」（DOMAIN-1）。
 * 12 条合法（LV_OK）：
 *   CREATED->LOADING    CREATED->DESTROYED   LOADING->READY     LOADING->FAILED
 *   READY->RUNNING      READY->DESTROYED     RUNNING->DRAINING  RUNNING->FAILED
 *   DRAINING->DRAINED   DRAINING->FAILED     DRAINED->DESTROYED FAILED->DESTROYED
 * 其余为非法转移：
 *   - 从非终止态出发 -> E_NOT_READY（「其余全部为非法转移」）
 *   - 从终止态 DESTROYED / FAILED 出发的非法转移 -> E_DESTROYED（不可复活）
 * 注（已登记于 audit/report-B3a.md 降级说明 D-1）：闭集表把 FAILED->DESTROYED 列为
 *   12 条合法之一，故该格取 LV_OK；「终止态不可复活」只升级非法转移的错误码。
 *   若按「FAILED 出发一律 E_DESTROYED」字面执行，则闭集表第 12 条无法成立，
 *   失败实例永远无法销毁清理，与 §7.6 状态图（FAILED -> DESTROYED）矛盾。
 */
static const lv_err k_lv_trans[ST__COUNT][ST__COUNT] = {
    /* 行 = from，列 = to：CREATED, LOADING, READY, RUNNING, DRAINING, DRAINED, FAILED, DESTROYED */
    /* CREATED   */ { E_NOT_READY, LV_OK,       E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK       },
    /* LOADING   */ { E_NOT_READY, E_NOT_READY, LV_OK,       E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK,       E_NOT_READY },
    /* READY     */ { E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK,       E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK       },
    /* RUNNING   */ { E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK,       E_NOT_READY, LV_OK,       E_NOT_READY },
    /* DRAINING  */ { E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK,       LV_OK,       E_NOT_READY },
    /* DRAINED   */ { E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, E_NOT_READY, LV_OK       },
    /* FAILED    */ { E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  LV_OK       },
    /* DESTROYED */ { E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED,  E_DESTROYED }
};

/* ---------- 登记表实现 ---------- */

lv_registry *lv_reg_create(lv_arena *a, uint32_t capacity)
{
    lv_registry *r;
    lv_reg_slot *slots;
    uint32_t *buckets;
    uint32_t bucket_count = 1u;
    size_t slot_bytes;

    if (a == NULL) {
        return NULL;
    }
    /* 上限与零容量都显式拒绝：容量 0 的登记表无法登记任何实例，不是有用对象
     * （与 A2 句柄表对 capacity==0 的处理一致）。 */
    if (capacity == 0u || capacity > LV_REG_MAX_CAPACITY) {
        return NULL;
    }
    /* capacity <= 0xFFFFF，slot_bytes 不会溢出 size_t。 */
    slot_bytes = (size_t)capacity * sizeof(lv_reg_slot);

    r = (lv_registry *)lv_arena_alloc(a, sizeof(*r), _Alignof(lv_registry));
    if (r == NULL) {
        return NULL;
    }
    slots = (lv_reg_slot *)lv_arena_alloc(a, slot_bytes, _Alignof(lv_reg_slot));
    if (slots == NULL) {
        return NULL; /* arena 不可回滚；调用方整块 reset/destroy */
    }
    /* 桶数取不小于 capacity 的最小 2 的幂：capacity <= 0xFFFFF => bucket_count <= 0x100000，
     * bucket_count*4 不会溢出。 */
    while (bucket_count < capacity) {
        bucket_count <<= 1u;
    }
    buckets = (uint32_t *)lv_arena_alloc(a, (size_t)bucket_count * sizeof(uint32_t),
                                         _Alignof(uint32_t));
    if (buckets == NULL) {
        return NULL;
    }
    (void)memset(buckets, 0, (size_t)bucket_count * sizeof(uint32_t));
    /* 槽数组不做 memset：只有 [0, used) 会被读到，每个槽在首次分配时整块初始化。
     * 这使 create(0xFFFFF) 少扫 76 MiB，容量上限的代价只在真正登记时付。 */

    r->slots = slots;
    r->buckets = buckets;
    r->capacity = capacity;
    r->bucket_count = bucket_count;
    r->count = 0u;
    r->used = 0u;
    r->free_head = LV_REG_NIL;
    return r;
}

lv_err lv_reg_insert(lv_registry *r, const char *id, uint32_t type)
{
    size_t len = 0u;
    uint32_t h;
    uint32_t idx;
    uint32_t b;
    lv_reg_slot *s;

    if (r == NULL || id == NULL) {
        return E_INTERNAL; /* 调用方编程错误：不崩溃、不留下半登记 */
    }
    /* type==0 非法：类型槽必须非零（本层只管 type tag 非零，合法性归 schema 层）。 */
    if (type == 0u) {
        return E_TYPE_MISMATCH;
    }
    h = lv_reg_id_hash(id, &len);
    if (len > LV_REG_MAX_ID_LEN) {
        return E_INTERNAL; /* 超长 id 无法进入 END 记录，显式拒绝，绝不截断 */
    }
    if (lv_reg_find(r, id, h) != NULL) {
        /* id 是身份，不是可覆盖的标签：重复登记显式拒绝，绝不静默覆盖状态。 */
        return E_TYPE_MISMATCH;
    }
    if (r->count >= r->capacity) {
        return E_ARENA_FULL; /* 槽位用尽：显式拒绝，绝不静默丢弃登记项 */
    }

    idx = lv_reg_take_slot(r);
    s = &r->slots[idx];
    (void)memcpy(s->id, id, len + 1u);
    s->type = type;
    s->state = (uint8_t)ST_CREATED; /* registry.h：登记后初始状态 ST_CREATED */
    s->live = 1u;
    b = h & (r->bucket_count - 1u);
    s->next = r->buckets[b];
    r->buckets[b] = idx + 1u; /* 桶存 1-based 索引，0 = 空桶 */
    r->count += 1u;
    return LV_OK;
}

lv_err lv_reg_lookup(const lv_registry *r, const char *id,
                     lv_state *out_state, uint32_t *out_type)
{
    size_t len = 0u;
    uint32_t h;
    const lv_reg_slot *s;

    if (r == NULL || id == NULL) {
        return E_INTERNAL;
    }
    h = lv_reg_id_hash(id, &len);
    if (len > LV_REG_MAX_ID_LEN) {
        return E_INTERNAL;
    }
    s = lv_reg_find(r, id, h);
    if (s == NULL) {
        return E_STALE_HANDLE; /* 未登记：I2 精神 —— 失效只返回码，绝不崩溃 */
    }
    /* 输出指针允许为 NULL（只查其一）；类型以登记表记录为准。 */
    if (out_state != NULL) {
        *out_state = (lv_state)s->state;
    }
    if (out_type != NULL) {
        *out_type = s->type;
    }
    return LV_OK;
}

lv_err lv_reg_transition(lv_registry *r, const char *id, lv_state to)
{
    size_t len = 0u;
    uint32_t h;
    lv_reg_slot *s;
    lv_err verdict;

    if (r == NULL || id == NULL) {
        return E_INTERNAL;
    }
    /* 目标态必须是八态闭集内的值；非法造型不是「转移」，是调用方错误。 */
    if ((unsigned)to >= (unsigned)ST__COUNT) {
        return E_INTERNAL;
    }
    h = lv_reg_id_hash(id, &len);
    if (len > LV_REG_MAX_ID_LEN) {
        return E_INTERNAL;
    }
    s = lv_reg_find(r, id, h);
    if (s == NULL) {
        return E_STALE_HANDLE;
    }
    if ((unsigned)s->state >= (unsigned)ST__COUNT) {
        return E_INTERNAL; /* 内部状态损坏：不吞、不猜，返回内部错误 */
    }

    verdict = k_lv_trans[s->state][to];
    if (verdict == LV_OK) {
        s->state = (uint8_t)to;
    }
    /* 非法转移只返回码：不静默忽略（状态保持原值）、不崩溃。 */
    return verdict;
}

lv_err lv_reg_end(lv_registry *r, const char *id, lv_end_kind kind, lv_end_record *out)
{
    size_t len = 0u;
    uint32_t h;
    lv_reg_slot *s;

    if (r == NULL || id == NULL || out == NULL) {
        return E_INTERNAL;
    }
    if ((unsigned)kind >= (unsigned)END__COUNT) {
        return E_INTERNAL; /* 非法 kind：三值闭集外；不猜意图 */
    }
    h = lv_reg_id_hash(id, &len);
    if (len > LV_REG_MAX_ID_LEN) {
        return E_INTERNAL;
    }
    s = lv_reg_find(r, id, h);
    if (s == NULL) {
        return E_STALE_HANDLE;
    }

    /* 先摘链再写 out：内部状态损坏（链上找不到）时返回 E_INTERNAL 且不产出记录。 */
    if (!lv_reg_detach(r, s)) {
        return E_INTERNAL;
    }

    /* 记录 = 通知（§7.2）。内核只把「该通知什么」交回调用方：
     * 不释放、不转移、不调用任何对象方法 —— 「只通知不执行」由返回记录而不是
     * 执行动作保证，不靠本函数自律。 */
    (void)memcpy(out->id, s->id, len + 1u);
    out->kind = kind;
    out->recoverable = (kind == END_POOL); /* 只有「声明放资源池」的可恢复 */
    return LV_OK;
}

uint32_t lv_reg_active_count(const lv_registry *r)
{
    uint32_t i;
    uint32_t n = 0u;

    if (r == NULL) {
        return 0u;
    }
    for (i = 0u; i < r->used; ++i) {
        const lv_reg_slot *s = &r->slots[i];

        if (s->live == 0u) {
            continue;
        }
        /* 可服务 = READY / RUNNING（registry.h）。其余六态（含 DESTROYED/FAILED）
         * 都不是可服务实例；END 处置后实例已不在登记表内。 */
        if (s->state == (uint8_t)ST_READY || s->state == (uint8_t)ST_RUNNING) {
            n += 1u;
        }
    }
    return n;
}

/* ---------- 模块组：分类器，不是容器（§4.3） ---------- */

lv_module_group *lv_mg_create(lv_arena *a, const char *name)
{
    lv_module_group *mg;

    if (a == NULL) {
        return NULL;
    }
    mg = (lv_module_group *)lv_arena_alloc(a, sizeof(*mg), _Alignof(lv_module_group));
    if (mg == NULL) {
        return NULL;
    }
    mg->arena = a;
    mg->name = NULL;
    mg->n_protocols = 0u;
    if (name != NULL) {
        size_t len = strlen(name);
        char *copy = (char *)lv_arena_alloc(a, len + 1u, 1u);

        if (copy == NULL) {
            return NULL; /* name 也驻留 arena；失败不返回半成品模块组 */
        }
        (void)memcpy(copy, name, len + 1u);
        mg->name = copy;
    }
    return mg;
}

lv_err lv_mg_add_protocol(lv_module_group *mg, const char *proto_id)
{
    uint32_t i;
    size_t len;
    char *copy;

    if (mg == NULL || proto_id == NULL) {
        return E_INTERNAL;
    }
    /* 协议集是判定集：同一协议重复出现会让「交集」判定变成多选题，显式拒绝。 */
    for (i = 0u; i < mg->n_protocols; ++i) {
        if (strcmp(mg->protocols[i], proto_id) == 0) {
            return E_TYPE_MISMATCH;
        }
    }
    if (mg->n_protocols >= LV_MG_MAX_PROTOCOLS) {
        return E_ARENA_FULL; /* registry.h：超过 64 条返回 E_ARENA_FULL */
    }
    len = strlen(proto_id);
    copy = (char *)lv_arena_alloc(mg->arena, len + 1u, 1u);
    if (copy == NULL) {
        return E_ARENA_FULL; /* arena 额度耗尽 */
    }
    (void)memcpy(copy, proto_id, len + 1u);
    mg->protocols[mg->n_protocols] = copy;
    mg->n_protocols += 1u;
    return LV_OK;
}

lv_tri lv_mg_classify(const lv_module_group *mg,
                      const char *const *implements, uint32_t n_implements)
{
    uint32_t i;
    uint32_t p;
    bool incomplete = false;

    /* 判定集缺失：无法判定（§13.0「输入缺失」），不得降格为 PROBLEM。 */
    if (mg == NULL) {
        return TRI_UNDECIDABLE;
    }
    /* 协议集为空 = 判定集不具备判定条件：不是「不属于本组」，是「判不了」。
     * 这条必须先于「一条都不实现」检查 —— 否则空判定集会把任何插件误判为 PROBLEM。 */
    if (mg->n_protocols == 0u) {
        return TRI_UNDECIDABLE;
    }
    if (n_implements > 0u && implements == NULL) {
        return TRI_UNDECIDABLE; /* 声明数组缺失：输入不完整 */
    }

    for (i = 0u; i < n_implements; ++i) {
        const char *impl = implements[i];

        if (impl == NULL) {
            incomplete = true; /* 该声明项缺失：不能把它当作「不实现」 */
            continue;
        }
        for (p = 0u; p < mg->n_protocols; ++p) {
            if (strcmp(impl, mg->protocols[p]) == 0) {
                return TRI_LEGAL; /* 至少实现一条本组协议 -> 是本组成员 */
            }
        }
    }
    /* 无命中：若存在缺失声明项则判不了；否则「一条都不实现」是明确结论。
     * 三态纪律：证据不足不得降格为 PROBLEM（§13.0）。 */
    return incomplete ? TRI_UNDECIDABLE : TRI_PROBLEM;
}

/* ---------- 名称表 ---------- */

const char *lv_end_kind_name(lv_end_kind k)
{
    switch (k) {
    case END_RELEASE:  return "END_RELEASE";
    case END_TRANSFER: return "END_TRANSFER";
    case END_POOL:     return "END_POOL";
    case END__COUNT:   break; /* 计数哨兵不是处置方式：落到哨兵串 */
    }
    /* 闭集外造型（只能由非法造型到达）：稳定哨兵串，非 NULL、不冒名三值之一。 */
    return "INVALID_END_KIND";
}

const char *lv_state_name(lv_state s)
{
    switch (s) {
    case ST_CREATED:   return "CREATED";
    case ST_LOADING:   return "LOADING";
    case ST_READY:     return "READY";
    case ST_RUNNING:   return "RUNNING";
    case ST_DRAINING:  return "DRAINING";
    case ST_DRAINED:   return "DRAINED";
    case ST_FAILED:    return "FAILED";
    case ST_DESTROYED: return "DESTROYED";
    case ST__COUNT:    break; /* 计数哨兵不是生命周期态：落到哨兵串 */
    }
    /* 闭集外造型（只能由非法造型到达）：稳定哨兵串，非 NULL、不冒名八态之一。 */
    return "INVALID_STATE";
}
