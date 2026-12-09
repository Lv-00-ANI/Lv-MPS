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
 * 内存（规格 §7.7）：池控制块、槽位数组、声明数组、每片锁全部在 create 时从 per-call
 *   arena 一次性取得；acquire/release/validate/declare 热路径零 malloc/free。
 *   arena 不归池所有（调用方给、调用方管生命周期）；destroy 不释放 arena 内存。
 *   池对象所在内存必须活到 destroy 之后最后一次调用为止（见报告「会破坏的三种情况」3）。
 *
 * ---- 并发（T2 / D-025 分片所有权模型的落地；audit/concurrency-model.md §2）----
 *
 * 本层的状态有两把不同的「键」， deshalb 有两族分片锁：
 *
 *   ① 槽位（资源）按 **resource_id** 分片：片 = (rid - 1) & (N-1)。
 *      为什么不用 type 分片：规格 §7.3 的校验只有「存在 + epoch + gen」三条，type 是
 *      不透明标签、**不是有效性谓词**（tests/unit/test_pool.c 钉死：把 handle.type 改成
 *      任意值后 validate/release 仍必须成功）。若按 handle->type 选片，伪造/损坏的 type
 *      会把查找导向错误分片 -> 一个合法句柄被误报 E_STALE_HANDLE，直接违反 §7.3。
 *      槽位是句柄的查找键，所以分片键必须是 rid。
 *   ② 类型声明按 **type** 分片：片 = type & (N-1)。声明表是 type -> 三谓词的判定表，
 *      其查找键就是 type（派单「pool 按 type 哈希」落在这一族上）。
 *
 *   两族锁永不嵌套：acquire 先拿类型片锁（读声明）-> 释放 -> 再拿槽位片锁（写槽位）。
 *   本文件没有任何路径同时持两把锁（见报告 §3「跨片双锁路径 = 无」）。
 *
 * 跨片聚合量 lv_pool_in_use：**方案 A（原子总数）**。r->live 是 lv_atomic_u32，
 *   acquire 成功时 +1、release 成功时 -1，均在对应槽位片锁的临界区内；
 *   destroy 在清空所有槽位片之后把它归零。读是单条原子 load（无锁、O(1)）。
 *   代价：每次 acquire/release 多一条原子 RMW；与槽位状态的可见性不是同一时刻。
 *   收益：单次调用返回值精确（该 load 线性化点上的在池资源数），不是 N 片快照拼接。
 *
 * 容量口径（分片引入的第 4 个真问题）：E_POOL_FULL 必须按**全局**在池数判定。
 *   若按分片切容量，或每片各留空闲链，type 倾斜/跨片释放会造成「分片假满」：
 *   全局未满却拒发。故槽位供给是**跨片共享的无锁栈 + 单调新槽游标**（与 registry.c
 *   同一算法）：槽位三态 = 在池(live) / 空闲栈 / 尚未发放(fresh)；取槽 = 先弹栈、
 *   再领新槽、再弹一次栈；三者皆空 <=> 全部槽位都已被在池资源或并发在途的 acquire
 *   占用 => E_POOL_FULL 精确。空闲栈不是锁（单条 CAS），不构成第二把锁。
 *
 * 槽位字段 next_free 是 lv_atomic_u32：空闲时是跨片无锁栈的链接（CAS 访问），
 *   在池时无意义。槽位的其余字段（gen/type/live/retired）只在槽位片锁内访问 ——
 *   因此「一个槽位同一时刻只可能被一把片锁保护」成立。
 *
 * 类型标签：handle.type 是不透明标签（台账 B1 裁决 2），池不做闭集校验、也不把它
 *   作为有效性谓词（§7.3 的校验只有 存在 + epoch + gen 三条）。
 */
#include "lv_mps.h"
#include "kernel/pool.h"
#include "kernel/sync.h"

#include <stdint.h>
#include <string.h>

/* 20 位对象索引上限（D03 §4.2：LZ2_OBJ_MAX_CAP；与 handle.c 同一口径） */
#define LV_POOL_MAX_CAPACITY 0xFFFFFu

/* 类型声明表总容量：接口未给参数，取显式常量上界；满则 E_ARENA_FULL（全局口径） */
#define LV_POOL_TYPE_CAPACITY 64u

/* 新槽位初始代际：0 保留给「从未分配」的槽位，便于诊断（也是伪造句柄的天然哨兵） */
#define LV_POOL_GEN_INIT 1u

/* 分片数：2^3 = 8（位掩码取模）。理由见 audit/report-T2.md §1：
 *   2 的幂（无除法）；目标工作线程 4..16；槽位按 rid 分片时 1,2,3... 恰好轮转 8 片；
 *   声明表每片 64 项 * 8 = 4 KiB（全局仍只允许 64 条声明）；锁开销 16 把 * 8 B。 */
#define LV_POOL_SHARD_BITS  3u
#define LV_POOL_SHARD_COUNT (1u << LV_POOL_SHARD_BITS)
#define LV_POOL_SHARD_MASK  (LV_POOL_SHARD_COUNT - 1u)

typedef struct {
    uint32_t      gen;       /* 当前代际；release 后递增，防 ABA */
    uint32_t      type;      /* 资源类型标签（不透明，见文件头） */
    lv_atomic_u32 next_free; /* 空闲栈链接（1-based，0 = 栈底）；在池时无意义 */
    uint8_t       live;      /* 1 = 槽位在池；0 = 空闲或退役 */
    uint8_t       retired;   /* 1 = 代际耗尽，永久退役，绝不复用（防 gen 回绕 ABA） */
} lv_pool_slot;

/* 槽位 16 B 的布局是「容量上限 0xFFFFF -> 16 MiB」的载体（B4-b 报告已登记），
 * lv_atomic_u32 恰好 4 字节（sync.h 静态断言），布局不变。 */
_Static_assert(sizeof(lv_pool_slot) == 16u,
               "lv_pool_slot 布局变化会改变容量上限的内存代价，须同步报告");

typedef struct {
    uint32_t type;         /* 类型标签（不透明） */
    uint8_t  queryable;    /* 谓词 1：可查询 */
    uint8_t  releasable;   /* 谓词 2：可释放 */
    uint8_t  serializable; /* 谓词 3：可序列化 */
} lv_pool_type_decl;

/* 类型声明分片：自己的锁 + 自己的定长声明数组 + 本地条数。
 * 全局 64 条上限由 lv_atomic_u64 decl_count 的 CAS 把关（见 lv_pool_decl_claim）。 */
typedef struct {
    lv_mutex          *lock;
    lv_pool_type_decl  decls[LV_POOL_TYPE_CAPACITY];
    uint32_t           n_decls;
} lv_pool_type_shard;

struct lv_pool {
    lv_pool_slot       *slots;     /* arena 内槽位数组，长度 capacity（跨片共享） */
    lv_mutex           *slot_locks[LV_POOL_SHARD_COUNT]; /* 槽位片锁（按 rid 分片） */
    lv_pool_type_shard  types[LV_POOL_SHARD_COUNT];      /* 声明分片（按 type 分片） */
    uint32_t            capacity;  /* 槽位总数，1..LV_POOL_MAX_CAPACITY */
    uint64_t            epoch;     /* 本池启动代际；acquire 用它盖戳句柄（不可变） */
    lv_atomic_u64       free_head; /* 空闲槽无锁栈：低 32 位 = 索引+1，高 32 位 = ABA 标签 */
    lv_atomic_u64       fresh;     /* 已发放过的「新槽」数（单调，0..capacity） */
    lv_atomic_u64       decl_count;/* 已声明类型总数（全局容量门，<= 64） */
    lv_atomic_u32       live;      /* 方案 A：在池资源数（跨片聚合量） */
    lv_atomic_u32       destroyed; /* 1 = 已销毁：所有操作 E_POOL_GONE */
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

/* ---------- 分片映射 ---------- */

/* 槽位片：句柄的查找键是 resource_id，故槽位按 rid 分片（不是 type，见文件头）。 */
static uint32_t lv_pool_slot_shard(uint32_t idx)
{
    return idx & LV_POOL_SHARD_MASK;
}

/* 声明片：声明表的查找键是 type。 */
static uint32_t lv_pool_type_shard_of(uint32_t type)
{
    return type & LV_POOL_SHARD_MASK;
}

/* ---------- 跨片空闲槽无锁栈（不是锁：单条 CAS，无阻塞） ---------- */

/* 打包：低 32 位 = 槽索引 + 1（0 = 空栈；索引 <= 0xFFFFE，不与哨兵撞车）；
 * 高 32 位 = 每次 push 递增的 ABA 标签（与 registry.c 同一算法与同一取舍）。 */
static uint64_t lv_pool_stack_pack(uint32_t tag, uint32_t idx1)
{
    return ((uint64_t)tag << 32) | (uint64_t)idx1;
}

static uint32_t lv_pool_stack_idx(uint64_t v)
{
    return (uint32_t)(v & 0xFFFFFFFFull);
}

static uint32_t lv_pool_stack_tag(uint64_t v)
{
    return (uint32_t)(v >> 32);
}

/* 弹出一个空闲槽；false = 此刻栈空。线性化点 = 成功的那条 CAS。 */
static bool lv_pool_slot_pop(lv_pool *p, uint32_t *idx_out)
{
    for (;;) {
        uint64_t head = lv_a64_load(&p->free_head);
        uint32_t idx1 = lv_pool_stack_idx(head);
        uint32_t next1;
        uint64_t desired;

        if (idx1 == 0u) {
            return false;
        }
        if (idx1 > p->capacity) {
            return false; /* 内部损坏：fail-closed */
        }
        next1 = lv_a32_load(&p->slots[idx1 - 1u].next_free);
        if (next1 > p->capacity) {
            return false;
        }
        desired = lv_pool_stack_pack(lv_pool_stack_tag(head) + 1u, next1);
        if (lv_a64_cas(&p->free_head, head, desired) == head) {
            *idx_out = idx1 - 1u;
            return true;
        }
    }
}

/* 把槽位压回空闲栈。必须在槽位片锁内、且该槽位已从在池集合移除后调用：
 * 之后任何分片的 acquire 都能复用它（容量口径是全局在池数）。 */
static void lv_pool_slot_push(lv_pool *p, uint32_t idx)
{
    for (;;) {
        uint64_t head = lv_a64_load(&p->free_head);
        uint64_t desired;

        lv_a32_store(&p->slots[idx].next_free, lv_pool_stack_idx(head));
        desired = lv_pool_stack_pack(lv_pool_stack_tag(head) + 1u, idx + 1u);
        if (lv_a64_cas(&p->free_head, head, desired) == head) {
            return;
        }
    }
}

/* 取一个槽位：空闲栈 -> 新槽游标 -> 再取一次空闲栈。
 * 「再取一次」关闭「弹栈看到空 -> 别人 release 归还 -> 我们读新槽游标已满 -> 误报
 * E_POOL_FULL」的窗口；第三次仍空 => 全部槽位都已被在池资源或在途 acquire 占用 =>
 * E_POOL_FULL 精确（不按分片切容量，见文件头「容量口径」）。 */
static bool lv_pool_slot_alloc(lv_pool *p, uint32_t *idx_out)
{
    if (lv_pool_slot_pop(p, idx_out)) {
        return true;
    }
    for (;;) {
        uint64_t cur = lv_a64_load(&p->fresh);

        if (cur >= (uint64_t)p->capacity) {
            break;
        }
        if (lv_a64_cas(&p->fresh, cur, cur + 1u) == cur) {
            *idx_out = (uint32_t)cur;
            return true;
        }
    }
    return lv_pool_slot_pop(p, idx_out);
}

/* ---------- 类型声明分片（定长线性表 + 全局容量门） ---------- */

static const lv_pool_type_decl *lv_pool_decl_find(const lv_pool_type_shard *ts, uint32_t type)
{
    uint32_t i;

    for (i = 0u; i < ts->n_decls; ++i) {
        if (ts->decls[i].type == type) {
            return &ts->decls[i];
        }
    }
    return NULL;
}

/* Poolable T = queryable 且 releasable 且 serializable。
 * 声明缺失、或任一谓词为假，都不是 Poolable；三种情况共用同一个「不可入池」判定：
 * 准入是二值栅栏（未知可以拒绝、不可以放行，§13.2 判据 3），三态差异由 is_poolable 保留。 */
static bool lv_pool_type_admissible(const lv_pool_type_shard *ts, uint32_t type)
{
    const lv_pool_type_decl *d = lv_pool_decl_find(ts, type);

    return d != NULL && d->queryable != 0u && d->releasable != 0u &&
           d->serializable != 0u;
}

/* 全局声明容量门：CAS 把已声明总数 +1，总数到 64 则拒绝。
 * 这是「分片后仍保持全局上界」的唯一方式（每片各 64 会允许 512 条声明）。
 * 线性化点 = 成功的那条 CAS；因此至多 64 条声明被接受（精确，不是"接近"）。 */
static bool lv_pool_decl_claim(lv_pool *p)
{
    for (;;) {
        uint64_t cur = lv_a64_load(&p->decl_count);

        if (cur >= (uint64_t)LV_POOL_TYPE_CAPACITY) {
            return false;
        }
        if (lv_a64_cas(&p->decl_count, cur, cur + 1u) == cur) {
            return true;
        }
    }
}

/* ---------- 句柄校验的唯一实现点（调用方已持槽位片锁） ---------- */

/* 校验：存在 且 epoch 匹配 且 gen 匹配（规格 §7.3）。
 * 对空指针、0 号句柄、越界 resource_id 一概不崩溃（I2）。
 * resource_id 是 uint64_t：先以 64 位无符号比较判界，再转 32 位索引，绝不做隐式截断
 * （否则 0x1_0000_0001 会截成 1 而误中真实槽位）。
 * type 不参与校验（§7.3 的三条 + 台账 B1 裁决 2）——这也是槽位分片键必须用 rid 的原因。 */
static lv_pool_lookup_result lv_pool_slot_check(const lv_pool *p, const lv_handle *h,
                                                uint32_t idx)
{
    const lv_pool_slot *s = &p->slots[idx];

    if (s->live == 0u) {
        /* 读 retired：区分「曾分配后代际耗尽而退役」与「从未分配/当前空闲」，
         * 两者对外都返回 E_STALE_HANDLE，但内部路径不同（诊断可见）。 */
        return (s->retired != 0u) ? LV_POOL_LOOKUP_STALE_RETIRED
                                  : LV_POOL_LOOKUP_STALE_ABSENT;
    }
    if (h->gen != s->gen) {
        return LV_POOL_LOOKUP_STALE_GEN; /* ABA 旧句柄 / 父句柄已失效（代际级联） */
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

/* 句柄 -> 槽位索引；界内返回 true。调用方负责先判 epoch（epoch 优先于界内）。 */
static bool lv_pool_handle_index(const lv_pool *p, const lv_handle *h, uint32_t *idx_out)
{
    if (h->resource_id == 0u || h->resource_id > (uint64_t)p->capacity) {
        return false;
    }
    *idx_out = (uint32_t)(h->resource_id - 1u);
    return true;
}

/* 可达 + 句柄非空 + epoch + rid 界内。判定顺序与改造前逐条一致：
 * 池不可达优先于句柄非法；epoch 优先于 rid 界内（跨池/重启句柄得 epoch 码而非 stale）。 */
static lv_pool_lookup_result lv_pool_precheck(const lv_pool *p, const lv_handle *h,
                                              uint32_t *idx_out)
{
    if (p == NULL || lv_a32_load(&p->destroyed) != 0u) {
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
    if (!lv_pool_handle_index(p, h, idx_out)) {
        return LV_POOL_LOOKUP_STALE_BOUNDS;
    }
    return LV_POOL_LOOKUP_OK;
}

/* ---------- 构造与销毁 ---------- */

lv_pool *lv_pool_create(lv_arena *a, uint32_t capacity, uint64_t epoch)
{
    lv_pool *p;
    lv_pool_slot *slots;
    uint32_t i;
    size_t slot_bytes;

    if (a == NULL) {
        return NULL;
    }
    /* 显式拒绝 0 与超限容量，绝不静默截断为更小容量（OBJ-CAP-CEILING 反例）。
     * 拒绝发生在任何 arena 分配之前（调用方可用 arena_used 验证）。 */
    if (capacity == 0u || capacity > LV_POOL_MAX_CAPACITY) {
        return NULL;
    }

    p = (lv_pool *)lv_arena_alloc(a, sizeof(*p), _Alignof(lv_pool));
    if (p == NULL) {
        return NULL;
    }
    (void)memset(p, 0, sizeof(*p)); /* 声明数组/本地条数/计数器一次清零（锁随后创建） */
    slot_bytes = (size_t)capacity * sizeof(*slots); /* 上限保证不溢出 size_t */
    slots = (lv_pool_slot *)lv_arena_alloc(a, slot_bytes, _Alignof(lv_pool_slot));
    if (slots == NULL) {
        return NULL; /* arena 不可回收已分配的 p，由调用方整块 reset/destroy */
    }
    /* 槽位数组必须清零：未发放槽要"看起来从未分配"（gen=0，live=0）。否则伪造句柄
     * 可能撞上未初始化内存里的垃圾 gen/live，把 E_STALE_HANDLE 变成"碰巧有效"。
     * 这也让 fresh 槽的判定（gen==0）无需额外标志位。 */
    (void)memset(slots, 0, slot_bytes);
    for (i = 0u; i < LV_POOL_SHARD_COUNT; ++i) {
        /* 锁从 arena 取：sync.h 没有 destroy —— 锁的寿命 = arena 的寿命。
         * 调用方必须在回收 arena 之前确保没有线程还在用本池（T1-a 寿命纪律）。 */
        p->slot_locks[i] = lv_mutex_create(a);
        if (p->slot_locks[i] == NULL) {
            return NULL;
        }
        p->types[i].lock = lv_mutex_create(a);
        if (p->types[i].lock == NULL) {
            return NULL;
        }
    }
    lv_a64_init(&p->free_head, 0u);
    lv_a64_init(&p->fresh, 0u);
    lv_a64_init(&p->decl_count, 0u);
    lv_a32_init(&p->live, 0u);
    lv_a32_init(&p->destroyed, 0u);
    p->slots = slots;
    p->capacity = capacity;
    /* epoch 由调用方给定：池重启必须换新 epoch（pool.h 契约）。
     * 不额外禁止任何取值（含 0 / UINT64_MAX）：最小性 —— 伪造零句柄已被
     * resource_id==0 与 gen==0 两条挡住，再加限制不推任何目标性质。 */
    p->epoch = epoch;
    return p;
}

void lv_pool_destroy(lv_pool *p)
{
    uint32_t sh;
    uint64_t fresh_snapshot;

    /* 幂等：重复 destroy 是空操作，不崩溃、不二次释放（arena 归调用方）。
     * 并发 destroy 不幂等 —— 那是调用方错误（与 arena 的寿命纪律同源）。 */
    if (p == NULL || lv_a32_load(&p->destroyed) != 0u) {
        return;
    }
    /* 先竖旗：此后所有入口（含在途操作在各自片锁内的二次检查）都返回 E_POOL_GONE。
     * 之所以"先竖旗再清状态"：清状态路径可能被在途写者观察，竖旗让它们提前退出。 */
    lv_a32_store(&p->destroyed, 1u);
    lv_a64_store(&p->free_head, 0u); /* 空闲栈不再有意义 */
    fresh_snapshot = lv_a64_load(&p->fresh);
    lv_a64_store(&p->fresh, (uint64_t)p->capacity); /* 不再发放新槽 */
    /* 逐片清空在池标记（一次只持一把片锁；不递归、不嵌套）。
     * 只扫 [0, fresh) —— 未发放过的槽从未被观察，不必触碰（与改造前 O(used) 同口径）。 */
    for (sh = 0u; sh < LV_POOL_SHARD_COUNT; ++sh) {
        uint32_t i;

        lv_mutex_lock(p->slot_locks[sh]);
        for (i = sh; i < (uint32_t)fresh_snapshot; i += LV_POOL_SHARD_COUNT) {
            p->slots[i].live = 0u;
            p->slots[i].retired = 0u;
            lv_a32_store(&p->slots[i].next_free, 0u);
        }
        lv_mutex_unlock(p->slot_locks[sh]);
    }
    /* 最后归零：此前所有在途 acquire/release 要么已在片锁内完成（其计数已包含在
     * 上面的清槽里），要么在片锁内看到 destroyed 后退出（不再动计数）。 */
    lv_a32_store(&p->live, 0u);
}

/* ---------- 类型谓词 ---------- */

lv_err lv_pool_declare_type(lv_pool *p, uint32_t type,
                            bool queryable, bool releasable, bool serializable)
{
    lv_pool_type_shard *ts;
    const lv_pool_type_decl *existing;
    lv_pool_type_decl *d;

    if (p == NULL || lv_a32_load(&p->destroyed) != 0u) {
        return E_POOL_GONE; /* 池不可达：不可声明类型（不是崩溃） */
    }
    ts = &p->types[lv_pool_type_shard_of(type)];
    lv_mutex_lock(ts->lock);
    if (lv_a32_load(&p->destroyed) != 0u) {
        lv_mutex_unlock(ts->lock);
        return E_POOL_GONE;
    }
    existing = lv_pool_decl_find(ts, type);
    if (existing != NULL) {
        /* 类型身份只绑定一次：同值重复声明幂等放行；
         * 不同值意味着「同一类型标签在本池生命周期内改判」——显式拒绝，绝不静默后者赢。
         * 否则已入池对象的准入状态会被事后改写（类型系统层的策略漂移）。 */
        bool same = (existing->queryable != 0u) == queryable &&
                    (existing->releasable != 0u) == releasable &&
                    (existing->serializable != 0u) == serializable;

        lv_mutex_unlock(ts->lock);
        return same ? LV_OK : E_TYPE_MISMATCH;
    }
    /* 同值幂等先于容量门：表满时已声明类型的同值重声明仍必须放行。 */
    if (!lv_pool_decl_claim(p)) {
        lv_mutex_unlock(ts->lock);
        return E_ARENA_FULL; /* 声明表满：显式拒绝，不淘汰既有声明 */
    }
    d = &ts->decls[ts->n_decls];
    d->type = type;
    d->queryable = queryable ? 1u : 0u;
    d->releasable = releasable ? 1u : 0u;
    d->serializable = serializable ? 1u : 0u;
    ts->n_decls += 1u;
    lv_mutex_unlock(ts->lock);
    return LV_OK;
}

lv_tri lv_pool_is_poolable(const lv_pool *p, uint32_t type)
{
    /* 逻辑 const：拿/放类型片锁不改变声明，但读判定表必须与写者互斥。 */
    lv_pool *rw = (lv_pool *)p;
    lv_pool_type_shard *ts;
    const lv_pool_type_decl *d;

    if (p == NULL || lv_a32_load(&p->destroyed) != 0u) {
        /* 池不可达：判据所需的外部状态不可得 -> 无法判定（不得降格成 PROBLEM/LEGAL） */
        return TRI_UNDECIDABLE;
    }
    ts = &rw->types[lv_pool_type_shard_of(type)];
    lv_mutex_lock(ts->lock);
    if (lv_a32_load(&p->destroyed) != 0u) {
        lv_mutex_unlock(ts->lock);
        return TRI_UNDECIDABLE;
    }
    d = lv_pool_decl_find(ts, type);
    lv_mutex_unlock(ts->lock);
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
    lv_mutex *slot_lock;
    lv_pool_type_shard *ts;

    if (p == NULL || lv_a32_load(&p->destroyed) != 0u) {
        return E_POOL_GONE;
    }
    if (out == NULL) {
        return E_INTERNAL; /* 调用方编程错误；不崩溃、不产出半成品句柄 */
    }
    /* 类型层先于容量层：非 Poolable 不是容量问题，扩容也解决不了；
     * 满池 + 坏类型时必须报类型，否则运维会朝错误方向加容量。
     * 声明是「一旦成立不可撤销」的（同值幂等、异值拒绝），故在类型片锁外做槽位操作
     * 不会改变可入池判定 —— 两把锁因此可以先后取放、绝不嵌套。 */
    ts = &p->types[lv_pool_type_shard_of(type)];
    lv_mutex_lock(ts->lock);
    if (lv_a32_load(&p->destroyed) != 0u) {
        lv_mutex_unlock(ts->lock);
        return E_POOL_GONE;
    }
    if (!lv_pool_type_admissible(ts, type)) {
        lv_mutex_unlock(ts->lock);
        return E_NOT_POOLABLE;
    }
    lv_mutex_unlock(ts->lock);

    if (!lv_pool_slot_alloc(p, &idx)) {
        return E_POOL_FULL; /* 槽位用尽（全局口径）：显式拒绝，绝不淘汰在池资源 */
    }
    slot_lock = p->slot_locks[lv_pool_slot_shard(idx)];
    lv_mutex_lock(slot_lock);
    if (lv_a32_load(&p->destroyed) != 0u) {
        lv_mutex_unlock(slot_lock);
        return E_POOL_GONE; /* 槽已领但池已销毁：槽位作废（池不再有意义） */
    }
    s = &p->slots[idx];
    if (s->live != 0u) {
        /* 不变式守卫：刚领取的槽位必然空闲。走到这里说明内部状态被破坏，
         * 返回 E_INTERNAL 而不是猜测修复。 */
        lv_mutex_unlock(slot_lock);
        return E_INTERNAL;
    }
    if (s->gen == 0u) {
        /* 新槽（从未发放）：初始化代际；复用槽的代际已在 release 时 +1。 */
        s->gen = LV_POOL_GEN_INIT;
        s->retired = 0u;
    }
    s->type = type;
    s->live = 1u;
    (void)lv_a32_add(&p->live, 1u); /* 方案 A：同临界区内原子 +1 */

    out->pool_epoch = p->epoch;            /* 用本池 epoch 盖戳（跨池/重启隔离的关键） */
    out->resource_id = (uint64_t)idx + 1u; /* 1-based；0 是哨兵 */
    out->gen = s->gen;
    out->type = type;
    lv_mutex_unlock(slot_lock);
    return LV_OK;
}

lv_err lv_pool_release(lv_pool *p, const lv_handle *h)
{
    uint32_t idx = 0u;
    lv_pool_slot *s;
    lv_mutex *slot_lock;
    lv_pool_lookup_result r = lv_pool_precheck(p, h, &idx);

    /* 旧句柄不得归还掉复用同一槽位的新资源：先做三重校验，再动状态（防 ABA） */
    if (r != LV_POOL_LOOKUP_OK) {
        return lv_pool_lookup_err(r);
    }
    slot_lock = p->slot_locks[lv_pool_slot_shard(idx)];
    lv_mutex_lock(slot_lock);
    if (lv_a32_load(&p->destroyed) != 0u) {
        lv_mutex_unlock(slot_lock);
        return E_POOL_GONE;
    }
    r = lv_pool_slot_check(p, h, idx);
    if (r != LV_POOL_LOOKUP_OK) {
        lv_mutex_unlock(slot_lock);
        return lv_pool_lookup_err(r);
    }

    s = &p->slots[idx];
    s->live = 0u;
    (void)lv_a32_sub(&p->live, 1u); /* 方案 A：同临界区内原子 -1 */

    if (s->gen == UINT32_MAX) {
        /* 32 位代际已耗尽：再复用就回绕到 0，使 2^32 代之前的旧句柄重新有效（ABA）。
         * 因此该槽位永久退役，绝不归还空闲链。实际不可达（需 2^32 次复用）。 */
        s->retired = 1u;
        lv_a32_store(&s->next_free, 0u);
        lv_mutex_unlock(slot_lock);
        return LV_OK;
    }
    s->gen += 1u; /* 规格 §7.3：release 后代际递增；同一槽位复用的旧句柄自然失败 */
    /* 压回**跨片共享**空闲栈：任何分片的下一次 acquire 都能复用该槽位
     * （容量口径是在池资源数，不是分片份额；否则会出现"全局未满却 E_POOL_FULL"）。 */
    lv_pool_slot_push(p, idx);
    lv_mutex_unlock(slot_lock);
    return LV_OK;
}

lv_err lv_pool_validate(const lv_pool *p, const lv_handle *h)
{
    /* 只验不取：不改变 live/gen/空闲链，成功也不消耗句柄。
     * 「验过就等于用过」会让调用方无法「先校验后使用」，也会让重复校验变成状态变化。
     * 逻辑 const：拿/放槽位片锁不改变池状态，但读槽位必须与写者互斥。 */
    lv_pool *rw = (lv_pool *)p;
    uint32_t idx = 0u;
    lv_mutex *slot_lock;
    lv_pool_lookup_result r = lv_pool_precheck(p, h, &idx);

    if (r != LV_POOL_LOOKUP_OK) {
        return lv_pool_lookup_err(r);
    }
    slot_lock = rw->slot_locks[lv_pool_slot_shard(idx)];
    lv_mutex_lock(slot_lock);
    if (lv_a32_load(&rw->destroyed) != 0u) {
        lv_mutex_unlock(slot_lock);
        return E_POOL_GONE;
    }
    r = lv_pool_slot_check(rw, h, idx);
    lv_mutex_unlock(slot_lock);
    return lv_pool_lookup_err(r);
}

/* ---------- 查询 ---------- */

uint32_t lv_pool_in_use(const lv_pool *p)
{
    /* 池不可达（NULL/已销毁）时在池资源数为 0：池没了，资源也就不在池里。
     * 方案 A：单条原子 load，无锁、O(1)，返回值是该 load 线性化点上的精确在池数。 */
    if (p == NULL || lv_a32_load(&p->destroyed) != 0u) {
        return 0u;
    }
    return lv_a32_load(&p->live);
}

uint32_t lv_pool_capacity(const lv_pool *p)
{
    /* 池不可达时容量为 0（不可再用）：0 同时是「没有可分配槽位」的中性值。
     * capacity 在 create 后不可变，无需加锁。 */
    return (p == NULL || lv_a32_load(&p->destroyed) != 0u) ? 0u : p->capacity;
}

uint64_t lv_pool_epoch(const lv_pool *p)
{
    /* 池不可达时返回 0：0 不分配给任何「活着的池」的判定用途，
     * 调用方可用 epoch != 0 判存活（池重启后必须用新 epoch 重建）。
     * epoch 在 create 后不可变，无需加锁。 */
    return (p == NULL || lv_a32_load(&p->destroyed) != 0u) ? 0u : p->epoch;
}
