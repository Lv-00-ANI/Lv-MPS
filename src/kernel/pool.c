/* lv-MPS 资源池 —— Poolable 类型谓词、句柄颁发与校验、E_POOL_* 错误码发射点
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 规格判据（§4.5 / §7.3 / §7.4 / §14.7）：
 *   Poolable T = queryable 且 releasable 且 serializable（三个谓词缺一不可）；
 *   未声明的类型一律视为非 Poolable —— 不是默认可入池。
 *   句柄形态固定为 {pool_epoch, resource_id, gen, type}；
 *   resource_id 为 1-based（0 是哨兵），gen 从 1 起；release 后同槽位复用但 gen 递增（防 ABA）。
 *
 * 四条 E_POOL_* 必须分开发射（混用会让账本无法分辨）：
 *   E_NOT_POOLABLE(43)  类型层拒绝：未声明，或声明的三谓词缺一
 *   E_POOL_FULL(42)     池资源槽位耗尽（不是 E_ARENA_FULL：后者是 arena 内存额度）
 *   E_POOL_EPOCH(41)    池代际不符（不是 E_STALE_HANDLE：后者是句柄失效）
 *   E_POOL_GONE(40)     池不可达（NULL 或已销毁）；销毁后所有操作返回它，绝不崩溃
 * 判定顺序（先机制、后句柄）：池可达 -> 句柄非空 -> epoch -> rid 界内 -> 槽位在用 -> gen。
 * epoch 先于 rid 界内，保证「跨池/池重启的句柄」永远得到 epoch 码，而不是被误报成失效句柄。
 *
 * 容量上限（对齐 D03 §4.2 LZ2_OBJ_MAX_CAP / handle.c 的 20 位对象索引口径）：
 *   0xFFFFF 个资源槽位；create 对 0 与超限容量显式返回 NULL（不静默截断）。
 *   该上限使槽位数组字节数（0xFFFFF * sizeof(slot) = 16 MiB）在任何 32/64 位平台上
 *   都不可能溢出 size_t，因此不需要额外的乘法防护分支。
 *
 * 声明表容量：接口没有「声明容量」参数，故必须有显式上界：
 *   LV_POOL_TYPE_CAPACITY = 64（与模块组协议集上限同一量级）。
 *   声明表满且是新类型 -> E_ARENA_FULL（登记表容量满的既有口径，见
 *   audit/error-code-registry.md），原子拒绝，不淘汰既有声明。
 *
 * 内存（规格 §7.7）：池控制块、槽位数组、声明数组全部在 create 时从 per-call arena
 *   一次性取得；acquire/release/validate/declare 热路径零 malloc/free。
 *   arena 不归池所有（调用方给、调用方管生命周期）；destroy 不释放 arena 内存。
 *   池对象所在内存必须活到 destroy 之后最后一次调用为止（见报告「会破坏的三种情况」3）。
 *
 * 线程假设：单线程（与 handle.c 一致；线程模型为台账开放决策 ③）。
 *   并发 acquire 会撕裂空闲链、并发 release 会破坏 gen 单调性 —— 本实现不提供原子性。
 *
 * 类型标签：handle.type 是不透明标签（台账 B1 裁决 2），池不做闭集校验、也不把它
 *   作为有效性谓词（§7.3 的校验只有 存在 + epoch + gen 三条）。
 */
#include "lv_mps.h"
#include "kernel/pool.h"

#include <stdint.h>
#include <string.h>

/* 20 位对象索引上限（D03 §4.2：LZ2_OBJ_MAX_CAP；与 handle.c 同一口径） */
#define LV_POOL_MAX_CAPACITY 0xFFFFFu

/* 类型声明表容量：接口未给参数，取显式常量上界；满则 E_ARENA_FULL */
#define LV_POOL_TYPE_CAPACITY 64u

/* 新槽位初始代际：0 保留给「从未分配」的槽位，便于诊断 */
#define LV_POOL_GEN_INIT 1u

/* 空闲链尾部哨兵。合法槽位索引 <= 0xFFFFE，UINT32_MAX 不会与真实索引撞车。 */
#define LV_POOL_NIL UINT32_MAX

typedef struct {
    uint32_t gen;       /* 当前代际；release 后递增，防 ABA */
    uint32_t type;      /* 资源类型标签（不透明，见文件头） */
    uint32_t next_free; /* 空闲链：下一个空闲槽索引；live 时无意义 */
    uint8_t  live;      /* 1 = 槽位在池；0 = 空闲或退役 */
    uint8_t  retired;   /* 1 = 代际耗尽，永久退役，绝不复用（防 gen 回绕 ABA） */
} lv_pool_slot;

typedef struct {
    uint32_t type;         /* 类型标签（不透明） */
    uint8_t  queryable;    /* 谓词 1：可查询 */
    uint8_t  releasable;   /* 谓词 2：可释放 */
    uint8_t  serializable; /* 谓词 3：可序列化 */
} lv_pool_type_decl;

struct lv_pool {
    lv_pool_slot      *slots;     /* arena 内的槽位数组，长度 capacity */
    lv_pool_type_decl *decls;     /* arena 内的类型声明数组，长度 LV_POOL_TYPE_CAPACITY */
    uint32_t capacity;            /* 槽位总数，1..LV_POOL_MAX_CAPACITY */
    uint32_t live;                /* 在池资源数（in_use） */
    uint32_t used;                /* 曾被分配过的槽位数（含退役）；首次分配游标 */
    uint32_t free_head;           /* 空闲链头，LV_POOL_NIL 表示空 */
    uint32_t n_decls;             /* 已声明类型数 */
    uint64_t epoch;               /* 本池启动代际；acquire 用它盖戳句柄 */
    bool     destroyed;           /* 已销毁：所有操作 E_POOL_GONE（不崩溃） */
};

/* 句柄校验结果：对外一律映射为 E_POOL_* 闭集，但内部路径区分失效原因，
 * 使「池不可达 / 跨池代际 / 从未分配 / 已归还 / 已退役 / 代际不符」可分别诊断。 */
typedef enum {
    LV_POOL_LOOKUP_OK = 0,
    LV_POOL_LOOKUP_GONE,           /* 池为 NULL 或已销毁 */
    LV_POOL_LOOKUP_STALE_ARG,      /* h 为 NULL：不存在有效句柄 */
    LV_POOL_LOOKUP_STALE_BOUNDS,   /* resource_id 为 0 哨兵或超出本池容量 */
    LV_POOL_LOOKUP_STALE_ABSENT,   /* 槽位从未分配或当前空闲：资源不存在 */
    LV_POOL_LOOKUP_STALE_RETIRED,  /* 槽位代际耗尽、永久退役：资源永不存在 */
    LV_POOL_LOOKUP_STALE_EPOCH,    /* 池代际不符：跨池碰撞 / 本池已重启 */
    LV_POOL_LOOKUP_STALE_GEN       /* 资源代际不符：ABA 旧句柄 / 代际级联 */
} lv_pool_lookup_result;

/* ---------- 类型声明表（定长线性表） ---------- */

static const lv_pool_type_decl *lv_pool_decl_find(const lv_pool *p, uint32_t type)
{
    uint32_t i;

    for (i = 0u; i < p->n_decls; ++i) {
        if (p->decls[i].type == type) {
            return &p->decls[i];
        }
    }
    return NULL;
}

/* Poolable T = queryable 且 releasable 且 serializable。
 * 声明缺失、或任一谓词为假，都不是 Poolable；三种情况共用同一个「不可入池」判定：
 * 准入是二值栅栏（未知可以拒绝、不可以放行，§13.2 判据 3），三态差异由 is_poolable 保留。 */
static bool lv_pool_type_admissible(const lv_pool *p, uint32_t type)
{
    const lv_pool_type_decl *d = lv_pool_decl_find(p, type);

    return d != NULL && d->queryable != 0u && d->releasable != 0u &&
           d->serializable != 0u;
}

/* ---------- 句柄校验的唯一实现点 ---------- */

/* 校验：存在 且 epoch 匹配 且 gen 匹配（规格 §7.3）。
 * 对空指针、0 号句柄、越界 resource_id 一概不崩溃（I2）。
 * resource_id 是 uint64_t：先以 64 位无符号比较判界，再转 32 位索引，绝不做隐式截断
 * （否则 0x1_0000_0001 会截成 1 而误中真实槽位）。 */
static lv_pool_lookup_result lv_pool_handle_lookup(const lv_pool *p, const lv_handle *h,
                                     const lv_pool_slot **slot_out, uint32_t *idx_out)
{
    uint32_t idx;
    const lv_pool_slot *s;

    if (slot_out != NULL) {
        *slot_out = NULL;
    }
    if (p == NULL || p->destroyed) {
        return LV_POOL_LOOKUP_GONE;
    }
    if (h == NULL) {
        return LV_POOL_LOOKUP_STALE_ARG;
    }
    if (h->pool_epoch != p->epoch) {
        /* 池代际不符必须与句柄失效分开：池重启 vs 句柄过期是两种机制。
         * 放在 rid 界内检查之前，跨池句柄（哪怕 rid 越界）也得到 epoch 码。 */
        return LV_POOL_LOOKUP_STALE_EPOCH;
    }
    if (h->resource_id == 0u || h->resource_id > (uint64_t)p->capacity) {
        return LV_POOL_LOOKUP_STALE_BOUNDS;
    }
    idx = (uint32_t)(h->resource_id - 1u);
    s = &p->slots[idx];
    if (s->live == 0u) {
        /* 读 retired：区分「曾分配后代际耗尽而退役」与「从未分配/当前空闲」，
         * 两者对外都返回 E_STALE_HANDLE，但内部路径不同（诊断可见）。 */
        return (s->retired != 0u) ? LV_POOL_LOOKUP_STALE_RETIRED
                                  : LV_POOL_LOOKUP_STALE_ABSENT;
    }
    if (h->gen != s->gen) {
        return LV_POOL_LOOKUP_STALE_GEN; /* ABA 旧句柄 / 父句柄已失效（代际级联） */
    }
    if (slot_out != NULL) {
        *slot_out = s;
    }
    if (idx_out != NULL) {
        *idx_out = idx;
    }
    return LV_POOL_LOOKUP_OK;
}

/* 内部结果 -> 对外错误码。只有两条非 STALE 路径：池不可达、池代际不符；
 * 其余全部归入 E_STALE_HANDLE（I2：任何句柄失效只返回该码，绝不崩溃）。 */
static lv_err lv_pool_lookup_err(lv_pool_lookup_result r)
{
    switch (r) {
    case LV_POOL_LOOKUP_OK:
        return LV_OK;
    case LV_POOL_LOOKUP_GONE:
        return E_POOL_GONE;
    case LV_POOL_LOOKUP_STALE_EPOCH:
        return E_POOL_EPOCH;
    case LV_POOL_LOOKUP_STALE_ARG:
    case LV_POOL_LOOKUP_STALE_BOUNDS:
    case LV_POOL_LOOKUP_STALE_ABSENT:
    case LV_POOL_LOOKUP_STALE_RETIRED:
    case LV_POOL_LOOKUP_STALE_GEN:
        return E_STALE_HANDLE;
    }
    return E_STALE_HANDLE; /* 不可达；防御性返回，保证所有路径有值 */
}

/* ---------- 构造与销毁 ---------- */

lv_pool *lv_pool_create(lv_arena *a, uint32_t capacity, uint64_t epoch)
{
    lv_pool *p;
    lv_pool_slot *slots;
    lv_pool_type_decl *decls;
    size_t slot_bytes;

    if (a == NULL) {
        return NULL;
    }
    /* 显式拒绝 0 与超限容量，绝不静默截断为更小容量（OBJ-CAP-CEILING 反例） */
    if (capacity == 0u || capacity > LV_POOL_MAX_CAPACITY) {
        return NULL;
    }

    p = (lv_pool *)lv_arena_alloc(a, sizeof(*p), _Alignof(lv_pool));
    if (p == NULL) {
        return NULL;
    }
    slot_bytes = (size_t)capacity * sizeof(*slots); /* 上限保证不溢出 size_t */
    slots = (lv_pool_slot *)lv_arena_alloc(a, slot_bytes, _Alignof(lv_pool_slot));
    if (slots == NULL) {
        return NULL; /* arena 不可回收已分配的 p，由调用方整块 reset/destroy */
    }
    decls = (lv_pool_type_decl *)lv_arena_alloc(
        a, (size_t)LV_POOL_TYPE_CAPACITY * sizeof(*decls), _Alignof(lv_pool_type_decl));
    if (decls == NULL) {
        return NULL;
    }

    memset(p, 0, sizeof(*p));
    memset(slots, 0, slot_bytes);
    memset(decls, 0, (size_t)LV_POOL_TYPE_CAPACITY * sizeof(*decls));
    p->slots = slots;
    p->decls = decls;
    p->capacity = capacity;
    p->live = 0u;
    p->used = 0u;
    p->free_head = LV_POOL_NIL;
    p->n_decls = 0u;
    /* epoch 由调用方给定：池重启必须换新 epoch（pool.h 契约）。
     * 不额外禁止任何取值（含 0 / UINT64_MAX）：最小性 —— 伪造零句柄已被
     * resource_id==0 与 gen==0 两条挡住，再加限制不推任何目标性质。 */
    p->epoch = epoch;
    p->destroyed = false;
    return p;
}

void lv_pool_destroy(lv_pool *p)
{
    uint32_t i;

    /* 幂等：重复 destroy 是空操作，不崩溃、不二次释放（arena 归调用方） */
    if (p == NULL || p->destroyed) {
        return;
    }

    /* 本池非元资源全部消失（规格 §7.4 池重启语义）：
     * 清空在用标记与空闲链，使任何在途句柄在「先判池可达」的路径上一律 E_POOL_GONE。
     * 保留槽位内存（arena 所有），池对象仍可读 —— 这就是「销毁后不崩溃」的载体。 */
    for (i = 0u; i < p->used; ++i) {
        p->slots[i].live = 0u;
        p->slots[i].next_free = LV_POOL_NIL;
    }
    p->live = 0u;
    p->free_head = LV_POOL_NIL;
    p->destroyed = true;
}

/* ---------- 类型谓词 ---------- */

lv_err lv_pool_declare_type(lv_pool *p, uint32_t type,
                            bool queryable, bool releasable, bool serializable)
{
    const lv_pool_type_decl *existing;
    lv_pool_type_decl *d;

    if (p == NULL || p->destroyed) {
        return E_POOL_GONE; /* 池不可达：不可声明类型（不是崩溃） */
    }

    existing = lv_pool_decl_find(p, type);
    if (existing != NULL) {
        /* 类型身份只绑定一次：同值重复声明幂等放行；
         * 不同值意味着「同一类型标签在本池生命周期内改判」——显式拒绝，绝不静默后者赢。
         * 否则已入池对象的准入状态会被事后改写（类型系统层的策略漂移）。 */
        bool same = (existing->queryable != 0u) == queryable &&
                    (existing->releasable != 0u) == releasable &&
                    (existing->serializable != 0u) == serializable;

        return same ? LV_OK : E_TYPE_MISMATCH;
    }

    if (p->n_decls == LV_POOL_TYPE_CAPACITY) {
        return E_ARENA_FULL; /* 声明表满：显式拒绝，不淘汰既有声明 */
    }

    d = &p->decls[p->n_decls];
    d->type = type;
    d->queryable = queryable ? 1u : 0u;
    d->releasable = releasable ? 1u : 0u;
    d->serializable = serializable ? 1u : 0u;
    p->n_decls += 1u;
    return LV_OK;
}

lv_tri lv_pool_is_poolable(const lv_pool *p, uint32_t type)
{
    const lv_pool_type_decl *d;

    if (p == NULL || p->destroyed) {
        /* 池不可达：判据所需的外部状态不可得 -> 无法判定（不得降格成 PROBLEM/LEGAL） */
        return TRI_UNDECIDABLE;
    }

    d = lv_pool_decl_find(p, type);
    if (d == NULL) {
        /* 未声明：没有判据可判 -> 无法判定。
         * 注意这不是「非 Poolable 的判定」，而是「没有判定」；准入侧仍一律拒绝。 */
        return TRI_UNDECIDABLE;
    }
    if (d->queryable != 0u && d->releasable != 0u && d->serializable != 0u) {
        return TRI_LEGAL;
    }
    return TRI_PROBLEM; /* 有明确违反：缺任一谓词 */
}

/* ---------- 句柄颁发与归还 ---------- */

lv_err lv_pool_acquire(lv_pool *p, uint32_t type, lv_handle *out)
{
    uint32_t idx;
    lv_pool_slot *s;

    if (p == NULL || p->destroyed) {
        return E_POOL_GONE;
    }
    if (out == NULL) {
        return E_INTERNAL; /* 调用方编程错误；不崩溃、不产出半成品句柄 */
    }
    /* 类型层先于容量层：非 Poolable 不是容量问题，扩容也解决不了；
     * 满池 + 坏类型时必须报类型，否则运维会朝错误方向加容量。 */
    if (!lv_pool_type_admissible(p, type)) {
        return E_NOT_POOLABLE;
    }

    if (p->free_head != LV_POOL_NIL) {
        /* 复用空闲槽：代际已在 release 时递增，旧句柄必然失效 */
        idx = p->free_head;
        s = &p->slots[idx];
        if (s->retired != 0u) {
            /* 读 retired 的不变式守卫：退役槽绝不进入空闲链。
             * 走到这里说明内部状态被破坏，返回 E_INTERNAL 而不是猜测修复。 */
            return E_INTERNAL;
        }
        p->free_head = s->next_free;
        s->next_free = LV_POOL_NIL;
    } else if (p->used < p->capacity) {
        /* 首次使用该槽位 */
        idx = p->used;
        p->used += 1u;
        s = &p->slots[idx];
        s->gen = LV_POOL_GEN_INIT;
        s->retired = 0u;
    } else {
        /* 槽位用尽（含全部退役的情形）：显式拒绝，绝不静默截断索引、绝不淘汰在池资源 */
        return E_POOL_FULL;
    }

    s->type = type;
    s->live = 1u;
    p->live += 1u;

    out->pool_epoch = p->epoch;            /* 用本池 epoch 盖戳（跨池/重启隔离的关键） */
    out->resource_id = (uint64_t)idx + 1u; /* 1-based；0 是哨兵 */
    out->gen = s->gen;
    out->type = type;
    return LV_OK;
}

lv_err lv_pool_release(lv_pool *p, const lv_handle *h)
{
    uint32_t idx = 0u;
    lv_pool_slot *s;
    lv_pool_lookup_result r = lv_pool_handle_lookup(p, h, NULL, &idx);

    /* 旧句柄不得归还掉复用同一槽位的新资源：先做三重校验，再动状态（防 ABA） */
    if (r != LV_POOL_LOOKUP_OK) {
        return lv_pool_lookup_err(r);
    }

    s = &p->slots[idx];
    s->live = 0u;
    p->live -= 1u;

    if (s->gen == UINT32_MAX) {
        /* 32 位代际已耗尽：再复用就回绕到 0，使 2^32 代之前的旧句柄重新有效（ABA）。
         * 因此该槽位永久退役，绝不归还空闲链。实际不可达（需 2^32 次复用）。 */
        s->retired = 1u;
        s->next_free = LV_POOL_NIL;
        return LV_OK;
    }
    s->gen += 1u; /* 规格 §7.3：release 后代际递增；同一槽位复用的旧句柄自然失败 */
    s->next_free = p->free_head;
    p->free_head = idx;
    return LV_OK;
}

lv_err lv_pool_validate(const lv_pool *p, const lv_handle *h)
{
    /* 只验不取：不改变 live/gen/空闲链，成功也不消耗句柄。
     * 「验过就等于用过」会让调用方无法「先校验后使用」，也会让重复校验变成状态变化。 */
    return lv_pool_lookup_err(lv_pool_handle_lookup(p, h, NULL, NULL));
}

/* ---------- 查询 ---------- */

uint32_t lv_pool_in_use(const lv_pool *p)
{
    /* 池不可达（NULL/已销毁）时在池资源数为 0：池没了，资源也就不在池里 */
    return (p == NULL || p->destroyed) ? 0u : p->live;
}

uint32_t lv_pool_capacity(const lv_pool *p)
{
    /* 池不可达时容量为 0（不可再用）：0 同时是「没有可分配槽位」的中性值 */
    return (p == NULL || p->destroyed) ? 0u : p->capacity;
}

uint64_t lv_pool_epoch(const lv_pool *p)
{
    /* 池不可达时返回 0：0 不分配给任何「活着的池」的判定用途，
     * 调用方可用 epoch != 0 判存活（池重启后必须用新 epoch 重建）。 */
    return (p == NULL || p->destroyed) ? 0u : p->epoch;
}
