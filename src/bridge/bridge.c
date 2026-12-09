/* lv-MPS 跨语言桥 —— 哑桥三约束、句柄搬运、引用计数协议的协议层
 *
 * 依据：规格 S4.4（「一个语言一个桥，桥必然在内核态」+ 哑桥三条约束）；
 *       项目章程 PROJECT.md 10.3（C 路径验证内核本身，Python 路径验证「桥」这个抽象）。
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）。
 *
 * 本文件只实现「与语言无关」的部分。具体语言（首个目标是 Python）在语言侧实现
 * lv_bridge_ops 的五个函数；本层不绑定任何运行时，因此可以用桩运行时验证协议本身。
 *
 * 三约束在本层的载体（与 bridge.h:75-79 的注释逐条对应；措辞修正见
 * audit/report-B8b.md §5 的 C-I1..C-I4）：
 *   C1 只搬句柄：跨边界的数据只有 lv_handle（24 字节值）与标量；协议表里没有任何
 *                具名语言对象类型 —— 内核侧不存在能承载语言对象的类型。
 *   C2 不持内核指针：桥交给语言侧的只有语言自己的 rt（不透明 void*）与 const lv_handle*；
 *                桥侧唯一持有的外部指针是 attach 交出的 rt，detach 必须交回。
 *   C3 写入经内核分配器：本层没有分配入口；槽位数组、记账表与语言名只从 arena 取。
 *
 * 记账协议（B8v 裁定 U-3 / U-4，bridge.h:51-67）：
 *   - **按 (lang, handle) 分别记账**：每个语言、每个句柄一个 outstanding 计数。
 *     transfer_in 成功 = 该 (lang, handle) 的计数 +1；transfer_out 成功 = -1；到 0 即出表。
 *     detach 要求**所有句柄**的计数为 0 —— 只看总数时，语言侧 release 不校验句柄身份
 *     的情形会让「in h0 / out h1」把总数清零而真实引用仍在（静默泄漏）。
 *   - **失败必须是零效果**：先校验、后修改。retain / release 返回失败时不得改变任何
 *     计数；新建记账项所需的容量检查/扩容也发生在调用语言侧之前。
 *   - 搬运方向不对称：transfer_in 调 ops.retain（+1），transfer_out 调 ops.release（-1）。
 *
 * 记账表：初始 16 项，满则 2 倍扩容（上限 0xFFFFF 项，20 位索引惯例），
 * 分配失败或到顶一律 E_ARENA_FULL —— 不静默截断、不丢项。扩容只发生在 transfer_in
 * 的新句柄路径上，且先于语言侧调用（失败时账不变，只有 arena 额度可能已预留）。
 *
 * ---------------------------------------------------------------------------
 * 多线程（D-025 表第 6 项「桥引用计数：原子 fetch_add/sub」）
 * ---------------------------------------------------------------------------
 * 本层有**两类共享可变状态**，用两种不同的机制：
 *   1. **每个 (lang, handle) 的 outstanding 计数** -> `lv_atomic_u32`，只用
 *      sync.h 的 lv_a32_add / lv_a32_sub / lv_a32_load（没有一处裸 ++/--）。
 *      原子 RMW 是「要么成功要么未改」的最小载体，也是 U-4「失败零效果」在并发下的
 *      可判形态：记账的前置增加/回滚都是单条原子操作，不存在「改了一半」。
 *   2. **记账表本身（refs / ref_used / ref_cap）、语言槽位的链接状态、注册计数**
 *      -> 一把桥级互斥量 `b->lock`。表是变长数组 + 交换删除 + 2 倍扩容，
 *      没有内存回收集制（槽位在 arena 内，换块后旧块不回收），因此**不能用无锁链表**：
 *      交换删除会让任意在途下标失效，扩容会让 refs 指针换块。T2 的分片模式在这里
 *      退化为「一张表一把锁」，因为桥只有一张表、且 transfer 是低频（相对句柄表）。
 *
 * 锁的纪律（与 T2 报告第 9 节给 T3 的约束逐条对齐）：
 *   - **语言侧回调（attach / detach / retain / release）一律在锁外调用**：那是外部
 *     代码，可能阻塞、可能重入，且 T2 约束「临界区是叶子代码」同样适用于本层。
 *   - 锁内只做表结构与原子计数操作，不含 arena 之外的系统调用；扩容的 arena 分配
 *     在锁内（同一把桥锁串行化，不会与其它 transfer 并发进入同一个 arena 分配器）。
 *   - 单锁 -> 不存在锁序；本层不与任何其它层的锁嵌套（detach / transfer 不调用
 *     其它内核接口）—— 对 T4 的约束：handover 的锁内**不得**调用本层任何入口，
 *     否则形成 handover -> bridge 的锁序。
 *
 * transfer 的并发协议（U-3 / U-4 在并发下的精确表述）：
 *   transfer_in  先在锁内**预记 +1**（新句柄则先扩容并插入 count=1 的项），
 *    再在锁外调语言侧 retain；retain 失败时在锁内 -1（减到 0 则出表）——净效果为零。
 *    「先 +1 再调用」而不是「先调用再 +1」的理由：若先调用，锁内的 detach 可能在
 *    语言侧 +1 之后、记账之前观察到「该语言账面为 0」并成功 detach —— 那正是
 *    U-3 要防的静默泄漏。预记的代价是：**失败在途期间**该笔计数短暂可见（它是
 *    真实在途引用，不是泄漏）；失败返回后账目与调用前逐字节一致。
 *   transfer_out 锁内校验存在，锁外调 release，成功后才在锁内 -1（减到 0 出表）；
 *    release 失败 -> 账不变（U-4）。并发下记账项不会在窗口内消失：它还包含本次
 *    尚未归还的那一笔（见桥头注释 U-3），因此 -1 前一定能重新找到它；找不到只会
 *    来自调用方不配对（重复 release）——那是协议违反，返回 E_STALE_HANDLE 且不改账。
 *   语言槽位的链接状态是原子三值（detached / attached / busy）：attach/detach 的
 *    语言侧调用在途时状态为 busy，transfer 与重复 attach/detach 一律 E_NOT_READY
 *    （不排队、不阻塞在外部代码上）。
 *
 * 已知边界（登记进报告，不在本层发明机制）：
 *   - 「句柄无效」只可判语法无效（NULL / resource_id == 0 / gen == 0）；
 *     语义有效性（存在 + epoch + gen 匹配）需要句柄表参数，接口没有（C-I3 / G70）。
 *   - 「一个语言一个桥」只在单实例内强制；跨实例唯一无载体（G71）。
 *   - 语言侧在 retain/release 之外自持的引用对桥不可见（G72）。
 *   - 语言侧「先应用 -1 再报错」的部分效果桥无法撤销（U-4 的残余，见报告 §7）。
 */
#include "bridge/bridge.h"
#include "kernel/sync.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 语言数上限：沿用内核两张表的口径 0xFFFFF（20 位索引；G27 同族，规格未写） */
#define LV_BRIDGE_MAX_CAPACITY 0xFFFFFu

/* 语言名最大长度：63 字节 + NUL（与 registry 的 id 口径一致，见 spec-gaps G21） */
#define LV_BRIDGE_LANG_MAX 64u

/* 记账表容量：初始 16 项（512 B，随 create 一次落位），满则 2 倍扩容，
 * 上限沿用 0xFFFFF 项（B8v U-3 的「每 (lang,handle) 记账」载体；G27 同族）。 */
#define LV_BRIDGE_REF_INIT 16u
#define LV_BRIDGE_REF_MAX 0xFFFFFu

/* 桥槽位：一个槽位 = 一个语言的桥。
 * 语言名与 ops 都按值拷进槽位（不是存调用方指针）：
 *   - 调用方注册后改/释放 ops 结构（例如栈上的表）不得改变桥的行为；
 *   - ops.lang 指回本槽的 lang[]，桥的整个生命周期不依赖调用方内存。
 * 这是「结构上做不到」的一次应用：调用方即使想制造悬垂指针也没有入口。 */
/* 语言槽的链接状态（原子三值）。为什么需要显式 busy：
 * attach / detach 的语言侧调用在锁外进行，期间槽位既不算 attached 也不算
 * detached —— 用「先置 busy、调用完再落终态」把「外部调用在途」变成可观测状态，
 * 使并发的 attach / detach / transfer 不会把在途迁移误判成已完成（也不阻塞在外部
 * 代码上）。detached=0 是零值，create 后 memset 得到的就是它。 */
#define LV_BRIDGE_LINK_DETACHED 0u /* attach 尚未成功（或 detach 已成功） */
#define LV_BRIDGE_LINK_ATTACHED 1u /* attach 成功且 detach 尚未开始 */
#define LV_BRIDGE_LINK_BUSY     2u /* attach / detach 的语言侧调用在途 */

typedef struct {
    lv_bridge_ops ops;        /* 注册时按值拷贝；ops.lang 指向本槽的 lang[] */
    void         *rt;         /* attach 交出的语言侧运行时句柄（不透明；detach 后必须为 NULL） */
    char          lang[LV_BRIDGE_LANG_MAX];
    uint32_t      lang_len;   /* 不含 NUL */
    lv_atomic_u32 link;       /* LV_BRIDGE_LINK_*：链接状态（原子，见上） */
} lv_bridge_slot;

/* 记账项：一个 (语言槽, 句柄值) 的未归还搬运次数。
 * 计数到 0 的项立即出表（不留 0 项），因此「表里有没有该语言的项」等价于
 * 「该语言还有没有未归还的引用」—— detach / transfer_out 的判断不必再遍历求和。
 * 句柄按值比较（4 个字段逐一比），不用 memcmp：不依赖结构体的填充字节。 */
typedef struct {
    uint64_t pool_epoch;
    uint64_t resource_id;
    uint32_t gen;
    uint32_t type;
    uint32_t lang;            /* 语言槽下标（b->slots - b->slots 的差） */
    lv_atomic_u32 count;      /* 未归还次数，> 0 才在表内（原子 RMW，见文件头） */
} lv_bridge_ref;

struct lv_bridge {
    lv_arena       *arena;    /* 槽位/记账表存储来源；桥自身不引入任何第二分配器（C3 载体） */
    lv_bridge_slot *slots;    /* 长度 capacity，arena 内 */
    uint32_t        capacity; /* 语言数上限（create 时定，之后不变） */
    lv_atomic_u32   count;    /* 已注册语言数（= 可遍历前缀长度；原子发布） */
    lv_bridge_ref  *refs;     /* 记账表，长度 ref_cap，arena 内；前 ref_used 项有效 */
    uint32_t        ref_cap;  /* 记账表容量（16 起，2 倍扩容，上限 0xFFFFF） */
    uint32_t        ref_used; /* 有效记账项数（= 当前未归还的 (lang,handle) 对数） */
    lv_mutex       *lock;     /* 桥级互斥量：记账表结构 + 槽位链接状态（见文件头） */
};

/* ============================ 内部小工具 ============================ */

/* §14.7 错误码闭集判定。
 * 语言侧是「外部代码」（与插件同族）：它返回的是 lv_err 形状的 int，可以落在闭集外。
 * 闭集外的值不得穿进内核账本，统一归一化为 E_INTERNAL（B8-a 的 D-6 同法）。 */
static bool lv_bridge_rc_in_closed_set(lv_err rc)
{
    switch (rc) {
    /* 成功 */
    case LV_OK:                return true;
    /* 句柄 / 对象 */
    case E_STALE_HANDLE:
    case E_TYPE_MISMATCH:
    case E_OWNER_MISMATCH:     return true;
    /* 约束 */
    case E_OUT_OF_SCOPE:
    case E_UNJUDGED:
    case E_CONSTRAINT_CHANGED:
    case E_LEASE_EXPIRED:      return true;
    /* 生命周期 */
    case E_NOT_READY:
    case E_DRAINING:
    case E_DESTROYED:          return true;
    /* 资源池 */
    case E_POOL_GONE:
    case E_POOL_EPOCH:
    case E_POOL_FULL:
    case E_NOT_POOLABLE:       return true;
    /* 判定 */
    case E_DEPTH_EXCEEDED:
    case E_ARENA_FULL:
    case E_INTERNAL:           return true;
    }
    /* 闭集外（只能由外部代码的非法返回值到达） */
    return false;
}

static lv_err lv_bridge_norm_rc(lv_err rc)
{
    return lv_bridge_rc_in_closed_set(rc) ? rc : E_INTERNAL;
}

/* I2 的可判定部分：句柄「语法无效」。
 *
 * 语义有效性（存在 + epoch 匹配 + gen 匹配）只能由句柄表判定，而本接口没有句柄表参数
 * （C-I3 / G70）—— 本层不假装校验它，也不假装它已校验过。
 * 可判定的是句柄表永远不会发出的形状：
 *   - NULL；
 *   - resource_id == 0（handle.c：0 是哨兵，resource_id 是 1-based）；
 *   - gen == 0（handle.c：LV_HT_GEN_INIT == 1，代际 0 表示「从未分配」）。
 * type 刻意不校验：B1 第 7 轮裁决 2 明确「type 只是不透明标签，闭集校验属类型系统层」。 */
static bool lv_bridge_handle_syntactically_ok(const lv_handle *h)
{
    if (h == NULL) {
        return false;
    }
    if (h->resource_id == 0u) {
        return false;
    }
    if (h->gen == 0u) {
        return false;
    }
    return true;
}

/* 按语言名线性查找（一个语言一个桥的判定点）。
 * 名字按字节精确匹配：不做大小写折叠、不做前缀/子串匹配（避免 "python" 命中
 * "python2" 或 "Python" 这类别名化）。 */
static const lv_bridge_slot *lv_bridge_find_const(const lv_bridge *b, const char *lang)
{
    uint32_t i;

    if (b == NULL || lang == NULL) {
        return NULL;
    }
    uint32_t n = lv_a32_load(&b->count); /* 原子发布：注册线程先写槽位、再发布 count */

    for (i = 0u; i < n; ++i) {
        if (strcmp(b->slots[i].lang, lang) == 0) {
            return &b->slots[i];
        }
    }
    return NULL;
}

/* 非 const 版：调用方持有可写桥对象，返回的槽位允许修改。 */
static lv_bridge_slot *lv_bridge_find(lv_bridge *b, const char *lang)
{
    return (lv_bridge_slot *)(void *)lv_bridge_find_const(b, lang);
}

/* 槽位下标：指针差只在 b->slots 数组内做，不做任何隐式截断（容量 <= 0xFFFFF）。 */
static uint32_t lv_bridge_slot_index(const lv_bridge *b, const lv_bridge_slot *slot)
{
    return (uint32_t)(slot - b->slots);
}

/* 句柄值相等（逐字段比较，绕开结构体填充字节）。 */
static bool lv_bridge_handle_equal(const lv_bridge_ref *e, const lv_handle *h)
{
    return e->pool_epoch == h->pool_epoch && e->resource_id == h->resource_id &&
           e->gen == h->gen && e->type == h->type;
}

/* 找 (语言槽, 句柄) 的记账项；返回下标，未找到返回 -1。 */
static int lv_bridge_ref_find(const lv_bridge *b, uint32_t lang, const lv_handle *h)
{
    uint32_t i;

    for (i = 0u; i < b->ref_used; ++i) {
        if (b->refs[i].lang == lang && lv_bridge_handle_equal(&b->refs[i], h)) {
            return (int)i;
        }
    }
    return -1;
}

/* 该语言当前在表内的记账项数。
 * 计数到 0 的项会被 Remove，因此「项数 > 0」等价于「该语言仍有未归还引用」——
 * 这是 detach 门与 transfer_out 第一道门的判据（U-3 的核心）。 */
static uint32_t lv_bridge_refs_of_lang(const lv_bridge *b, uint32_t lang)
{
    uint32_t i;
    uint32_t n = 0u;

    for (i = 0u; i < b->ref_used; ++i) {
        if (b->refs[i].lang == lang) {
            n += 1u;
        }
    }
    return n;
}

/* 记账项按字段复制。为什么不用结构体赋值 / memcpy：count 是 _Atomic 成员，
 * 结构体赋值逐成员进行但编译器可能在原子成员上做非原子优化；逐字段 + 原子
 * load/store 是定义明确且可审查的写法（表内复制只发生在持锁时）。 */
static void lv_bridge_ref_copy(lv_bridge_ref *dst, const lv_bridge_ref *src)
{
    dst->pool_epoch  = src->pool_epoch;
    dst->resource_id = src->resource_id;
    dst->gen         = src->gen;
    dst->type        = src->type;
    dst->lang        = src->lang;
    lv_a32_store(&dst->count, lv_a32_load(&src->count));
}

/* 记账表满则扩容（2 倍，上限 LV_BRIDGE_REF_MAX）。
 * 满与到顶都显式返回 E_ARENA_FULL —— 不静默截断、不淘汰旧项。
 * 注意：扩容本身要占 arena（旧块留给 arena 整块回收，不在此处 free，I1/I3）。
 * 调用顺序约束：扩容必须在调用语言侧之前完成（见 transfer_in），
 * 失败时账不变 —— 这是 U-4「失败零效果」在记账结构上的落地。
 * 并发约束：**调用方必须持有 b->lock**（表结构是共享可变状态，见文件头）。 */
static lv_err lv_bridge_refs_grow(lv_bridge *b)
{
    uint32_t new_cap;
    lv_bridge_ref *grown;

    if (b->ref_cap >= LV_BRIDGE_REF_MAX) {
        return E_ARENA_FULL; /* 到顶：显式拒绝 */
    }
    new_cap = b->ref_cap * 2u;
    if (new_cap > LV_BRIDGE_REF_MAX) {
        new_cap = LV_BRIDGE_REF_MAX;
    }
    grown = (lv_bridge_ref *)lv_arena_alloc(b->arena, (size_t)new_cap * sizeof(*grown),
                                            _Alignof(lv_bridge_ref));
    if (grown == NULL) {
        return E_ARENA_FULL; /* arena 额度不够：显式拒绝 */
    }
    {
        uint32_t i;

        for (i = 0u; i < b->ref_used; ++i) {
            lv_bridge_ref_copy(&grown[i], &b->refs[i]);
        }
    }
    b->refs = grown;
    b->ref_cap = new_cap;
    return LV_OK;
}

/* 为新记账项预留空间；表未满则零效果。调用方持有 b->lock。 */
static lv_err lv_bridge_refs_reserve(lv_bridge *b)
{
    if (b->ref_used < b->ref_cap) {
        return LV_OK;
    }
    return lv_bridge_refs_grow(b);
}

/* 追加记账项（调用方已 reserve 且持有 b->lock）。count 由调用方给：
 * transfer_in 预记时为 1（见文件头：先记后调用的理由）。 */
static void lv_bridge_ref_push(lv_bridge *b, uint32_t lang, const lv_handle *h, uint32_t count)
{
    lv_bridge_ref *e = &b->refs[b->ref_used];

    e->pool_epoch = h->pool_epoch;
    e->resource_id = h->resource_id;
    e->gen = h->gen;
    e->type = h->type;
    e->lang = lang;
    lv_a32_init(&e->count, count);
    b->ref_used += 1u;
}

/* 移除记账项（计数到 0 时调用）：与末项交换后收缩，保持前 ref_used 项连续。
 * 调用方持有 b->lock（交换删除会让任意下标失效，这正是表必须持锁的原因之一）。 */
static void lv_bridge_ref_remove(lv_bridge *b, uint32_t idx)
{
    uint32_t last = b->ref_used - 1u;

    b->ref_used = last;
    if (idx != last) {
        lv_bridge_ref_copy(&b->refs[idx], &b->refs[last]);
    }
}

/* ============================ 创建 / 注册 ============================ */

lv_bridge *lv_bridge_create(lv_arena *a, uint32_t capacity)
{
    lv_bridge *b;
    lv_bridge_slot *slots;
    lv_bridge_ref *refs;
    size_t slot_bytes;

    if (a == NULL) {
        return NULL;
    }
    /* 0 与超上限显式拒绝，绝不静默截断为更小容量（G26/G27 同族惯例） */
    if (capacity == 0u || capacity > LV_BRIDGE_MAX_CAPACITY) {
        return NULL;
    }

    b = (lv_bridge *)lv_arena_alloc(a, sizeof(*b), _Alignof(lv_bridge));
    if (b == NULL) {
        return NULL;
    }
    slot_bytes = (size_t)capacity * sizeof(*slots);
    slots = (lv_bridge_slot *)lv_arena_alloc(a, slot_bytes, _Alignof(lv_bridge_slot));
    if (slots == NULL) {
        return NULL; /* arena 不可回收已分配的 b，由调用方整块 reset/destroy */
    }
    refs = (lv_bridge_ref *)lv_arena_alloc(a, (size_t)LV_BRIDGE_REF_INIT * sizeof(*refs),
                                           _Alignof(lv_bridge_ref));
    if (refs == NULL) {
        return NULL;
    }
    /* 桥级互斥量：创建期单线程，不构成并发路径；分配失败按同一口径返回 NULL。 */
    b->lock = lv_mutex_create(a);
    if (b->lock == NULL) {
        return NULL;
    }

    memset(slots, 0, slot_bytes); /* link 的原子 init 在 register 里逐槽完成 */
    b->arena = a;
    b->slots = slots;
    b->capacity = capacity;
    lv_a32_init(&b->count, 0u);
    b->refs = refs;
    b->ref_cap = LV_BRIDGE_REF_INIT;
    b->ref_used = 0u;
    return b;
}

lv_err lv_bridge_register(lv_bridge *b, const lv_bridge_ops *ops)
{
    lv_bridge_slot *slot;
    uint32_t idx;
    size_t len;

    if (b == NULL || ops == NULL) {
        return E_INTERNAL; /* 调用方编程错误 */
    }
    /* bridge.h 的字面约定：lang 为 NULL 或空串 -> E_INTERNAL */
    if (ops->lang == NULL) {
        return E_INTERNAL;
    }
    len = strlen(ops->lang);
    if (len == 0u || len >= (size_t)LV_BRIDGE_LANG_MAX) {
        return E_INTERNAL; /* 空 / 超长（63 + NUL 口径，G21 同族） */
    }

    /* 必填项：四个与「句柄搬运 + 生命周期」直接相关的入口。
     * refcount 是可选的观测钩子：本层不消费它，把它设为必填会是一条无必要的约束
     * （方法论「极小性」：多加约束会让组合更不可满足），故不强制。
     * 具体哪几项必填，bridge.h 只写了「任一必填项」而未列举（G-B8b-1）。 */
    if (ops->attach == NULL || ops->detach == NULL ||
        ops->retain == NULL || ops->release == NULL) {
        return E_TYPE_MISMATCH; /* 行为契约不完整：类型是行为契约（§5.1） */
    }

    /* 查重 + 槽位领取 + count 发布必须在同一临界区：否则两个线程并发注册同一
     * 语言会各自看到「不存在」并各写一个槽位（身份分裂，与 registry 同族缺陷）。 */
    lv_mutex_lock(b->lock);
    /* 一个语言一个桥：重复注册是身份冲突，不是覆盖（id 是身份，不是标签） */
    if (lv_bridge_find(b, ops->lang) != NULL) {
        lv_mutex_unlock(b->lock);
        return E_TYPE_MISMATCH;
    }
    if (lv_a32_load(&b->count) >= b->capacity) {
        /* 槽位额度耗尽：取 arena 的表容量满，用 E_ARENA_FULL（不静默截断） */
        lv_mutex_unlock(b->lock);
        return E_ARENA_FULL;
    }

    idx = lv_a32_load(&b->count);
    slot = &b->slots[idx];
    memset(slot, 0, sizeof(*slot));
    memcpy(&slot->lang[0], ops->lang, len + 1u);
    slot->lang_len = (uint32_t)len;
    slot->ops = *ops;            /* 按值拷贝：调用方之后改/释放表都不影响桥 */
    slot->ops.lang = slot->lang; /* 名字也拷进来了，去掉对调用方内存的依赖 */
    slot->rt = NULL;
    lv_a32_init(&slot->link, LV_BRIDGE_LINK_DETACHED);
    lv_a32_store(&b->count, idx + 1u); /* 先写槽位内容、后发布 count（原子发布） */
    lv_mutex_unlock(b->lock);
    return LV_OK;
}

/* ============================ 生命周期 ============================ */

lv_err lv_bridge_attach(lv_bridge *b, const char *lang)
{
    lv_bridge_slot *slot;
    void *rt = NULL;  /* 先用临时量接：attach 失败时不得在槽位里留下半成品 */
    lv_err rc;

    if (b == NULL || lang == NULL) {
        return E_INTERNAL;
    }
    /* 状态判定与「置 busy」在同一临界区：并发 attach 里只有一个能进入外部调用，
     * 其余拿 E_NOT_READY（重复 attach 会建立第二个运行时并丢掉第一个）。 */
    lv_mutex_lock(b->lock);
    slot = lv_bridge_find(b, lang);
    if (slot == NULL) {
        lv_mutex_unlock(b->lock);
        return E_TYPE_MISMATCH; /* 目标语言未注册 */
    }
    if (lv_a32_load(&slot->link) != LV_BRIDGE_LINK_DETACHED) {
        lv_mutex_unlock(b->lock);
        return E_NOT_READY; /* 已 attached / 有 attach-detach 在途 */
    }
    lv_a32_store(&slot->link, LV_BRIDGE_LINK_BUSY);
    lv_mutex_unlock(b->lock);

    rc = lv_bridge_norm_rc(slot->ops.attach(&rt)); /* 外部代码：锁外调用 */

    lv_mutex_lock(b->lock);
    if (rc == LV_OK) {
        slot->rt = rt;
        lv_a32_store(&slot->link, LV_BRIDGE_LINK_ATTACHED);
    } else {
        slot->rt = NULL; /* 逆未建立：状态不变（busy 撤销），可原地重试 */
        lv_a32_store(&slot->link, LV_BRIDGE_LINK_DETACHED);
    }
    lv_mutex_unlock(b->lock);
    return rc;
}

lv_err lv_bridge_detach(lv_bridge *b, const char *lang)
{
    lv_bridge_slot *slot;
    uint32_t lang_idx;
    void *rt;
    lv_err rc;

    if (b == NULL || lang == NULL) {
        return E_INTERNAL;
    }
    /* 「仍有人在途」的检查与「置 busy」必须同临界区：否则 transfer_in 可以在
     * 检查之后、detach 调用之前把一笔引用记进表里（U-3 要防的正是这个窗口）。 */
    lv_mutex_lock(b->lock);
    slot = lv_bridge_find(b, lang);
    if (slot == NULL) {
        lv_mutex_unlock(b->lock);
        return E_TYPE_MISMATCH;
    }
    if (lv_a32_load(&slot->link) != LV_BRIDGE_LINK_ATTACHED) {
        lv_mutex_unlock(b->lock);
        return E_NOT_READY; /* detach 是 attach 的逆：没有 attach 就没有逆可做 */
    }
    lang_idx = lv_bridge_slot_index(b, slot);
    /* U-3（按句柄记账）：不是「总数为 0」，而是「该语言没有任何句柄的记账项」。
     * 只看总数时，in h0 / out h1 会让总数清零而 h0 引用仍在 —— 静默丢弃。 */
    if (lv_bridge_refs_of_lang(b, lang_idx) != 0u) {
        lv_mutex_unlock(b->lock);
        return E_NOT_READY; /* 不静默丢弃：仍有语言侧持有的句柄引用 */
    }
    lv_a32_store(&slot->link, LV_BRIDGE_LINK_BUSY); /* busy 期间 transfer 一律 E_NOT_READY */
    rt = slot->rt;
    lv_mutex_unlock(b->lock);

    rc = lv_bridge_norm_rc(slot->ops.detach(rt)); /* 外部代码：锁外调用 */

    lv_mutex_lock(b->lock);
    if (rc == LV_OK) {
        slot->rt = NULL;
        lv_a32_store(&slot->link, LV_BRIDGE_LINK_DETACHED);
    } else {
        /* 逆未完成：保持 attached，允许修复后重试（rt 原样留着） */
        lv_a32_store(&slot->link, LV_BRIDGE_LINK_ATTACHED);
    }
    lv_mutex_unlock(b->lock);
    return rc;
}

/* ============================ 句柄搬运 ============================ */

/* 两个搬运入口共用的前置校验（顺序即契约，B8v 用例逐条钉住）：
 *   1) b / lang 空指针 -> E_INTERNAL（调用方编程错误）；
 *   2) 语言未注册 -> E_TYPE_MISMATCH（类型门最先）；
 *   3) 句柄语法无效 -> E_STALE_HANDLE（I2 优先于生命周期门，本层可判定的那部分）；
 *   4) 未 attach（含 attach/detach 在途 busy）-> E_NOT_READY（attach 后才能 transfer）；
 *   5) 参数/对象有效 -> LV_OK，继续各自的记账逻辑。
 * 返回 LV_OK 时 *slot_out 已写出目标语言槽位。
 * 注意：本函数不持锁（快路径只做原子 load 与只读槽位扫描）；两个调用方在拿到
 * 桥锁后都会**重新检查** link 状态，避免与 detach 的 busy 迁移交错。 */
static lv_err lv_bridge_transfer_precheck(const lv_bridge *b, const char *lang,
                                          const lv_handle *h,
                                          const lv_bridge_slot **slot_out)
{
    const lv_bridge_slot *slot;

    if (b == NULL || lang == NULL) {
        return E_INTERNAL;
    }
    slot = lv_bridge_find_const(b, lang);
    if (slot == NULL) {
        return E_TYPE_MISMATCH; /* 目标语言未注册（类型门最先） */
    }
    if (!lv_bridge_handle_syntactically_ok(h)) {
        return E_STALE_HANDLE; /* I2 优先于生命周期门 */
    }
    if (lv_a32_load(&slot->link) != LV_BRIDGE_LINK_ATTACHED) {
        return E_NOT_READY; /* attach 后才能 transfer（busy = 迁移在途，同样拒绝） */
    }
    *slot_out = slot;
    return LV_OK;
}

lv_err lv_bridge_transfer_in(lv_bridge *b, const char *lang, const lv_handle *h)
{
    const lv_bridge_slot *slot_c;
    lv_bridge *bb;
    lv_bridge_slot *slot;
    uint32_t lang_idx;
    int entry;
    lv_err rc;

    rc = lv_bridge_transfer_precheck(b, lang, h, &slot_c);
    if (rc != LV_OK) {
        return rc;
    }
    bb = (lv_bridge *)(void *)b;
    slot = (lv_bridge_slot *)(void *)slot_c;
    lang_idx = lv_bridge_slot_index(bb, slot);

    /* 预记 +1（锁内），再在锁外调语言侧 retain（文件头「先 +1 再调用」的理由：
     * 否则 detach 可能在语言侧 +1 之后、记账之前看到账面为 0 并成功 —— 静默泄漏）。 */
    lv_mutex_lock(bb->lock);
    if (lv_a32_load(&slot->link) != LV_BRIDGE_LINK_ATTACHED) {
        lv_mutex_unlock(bb->lock);
        return E_NOT_READY; /* 与 detach 的 busy 迁移竞争：附件已开始撤销 */
    }
    entry = lv_bridge_ref_find(bb, lang_idx, h);
    if (entry >= 0) {
        if (lv_a32_load(&bb->refs[entry].count) == UINT32_MAX) {
            /* 记账饱和：显式拒绝且不调语言侧（否则产生无法记账的引用，detach 永不可达）。
             * 饱和而非回绕，与 D-021 同法。 */
            lv_mutex_unlock(bb->lock);
            return E_ARENA_FULL;
        }
        (void)lv_a32_add(&bb->refs[entry].count, 1u);
    } else {
        /* U-4（先校验后修改）：新句柄需要的记账容量在调用语言侧之前预留。
         * 预留失败 -> E_ARENA_FULL，语言侧一次不被调用，账保持零效果。 */
        rc = lv_bridge_refs_reserve(bb);
        if (rc != LV_OK) {
            lv_mutex_unlock(bb->lock);
            return rc;
        }
        lv_bridge_ref_push(bb, lang_idx, h, 1u);
    }
    lv_mutex_unlock(bb->lock);

    rc = lv_bridge_norm_rc(slot->ops.retain(h)); /* 外部代码：锁外调用 */
    if (rc != LV_OK) {
        /* 回滚预记：失败返回后账目与调用前一致（U-4 的并发形态）。
         * 减到 0 才出表；计数 > 0 说明还有别的在途引用，项保留。 */
        lv_mutex_lock(bb->lock);
        entry = lv_bridge_ref_find(bb, lang_idx, h);
        if (entry >= 0) {
            if (lv_a32_sub(&bb->refs[entry].count, 1u) == 0u) {
                lv_bridge_ref_remove(bb, (uint32_t)entry);
            }
        }
        lv_mutex_unlock(bb->lock);
        return rc; /* 语言侧没接受这次 +1：账已回到零效果，保持可重试 */
    }
    return LV_OK;
}

lv_err lv_bridge_transfer_out(lv_bridge *b, const char *lang, const lv_handle *h)
{
    const lv_bridge_slot *slot_c;
    lv_bridge *bb;
    lv_bridge_slot *slot;
    uint32_t lang_idx;
    int entry;
    lv_err rc;

    rc = lv_bridge_transfer_precheck(b, lang, h, &slot_c);
    if (rc != LV_OK) {
        return rc;
    }
    bb = (lv_bridge *)(void *)b;
    slot = (lv_bridge_slot *)(void *)slot_c;
    lang_idx = lv_bridge_slot_index(bb, slot);

    lv_mutex_lock(bb->lock);
    if (lv_a32_load(&slot->link) != LV_BRIDGE_LINK_ATTACHED) {
        lv_mutex_unlock(bb->lock);
        return E_NOT_READY; /* attach/detach 在途或已 detach */
    }
    if (lv_bridge_refs_of_lang(bb, lang_idx) == 0u) {
        /* 该语言没有任何在途引用：没有可归还的记账（生命周期式拒绝）。
         * 无配对搬出一律被拒 —— 不把语言侧计数减成负（U-3 之后这是桥自己的门）。 */
        lv_mutex_unlock(bb->lock);
        return E_NOT_READY;
    }
    entry = lv_bridge_ref_find(bb, lang_idx, h);
    if (entry < 0) {
        /* U-3：别句柄还有账，但这个 (lang,handle) 没有 —— 该句柄在本语言侧无引用。
         * 显式拒绝且不调语言侧 release（不靠语言侧「宽松地返回 OK」来兜底）。 */
        lv_mutex_unlock(bb->lock);
        return E_STALE_HANDLE;
    }
    lv_mutex_unlock(bb->lock);

    /* U-4（先校验后修改）：先确认记账项存在，再调语言侧；失败时账不变。 */
    rc = lv_bridge_norm_rc(slot->ops.release(h)); /* 外部代码：锁外调用 */
    if (rc != LV_OK) {
        return rc; /* 语言侧没完成 -1：桥侧账保留，detach 仍被拒（不静默丢弃） */
    }
    /* 语言侧成功才 -1；到零即出表（U-3：detach 看的是这张表）。
     * 记账项在窗口内不会消失：本次尚未归还的这一笔仍被计入（文件头 U-3 论证）。
     * 找不到只可能来自调用方不配对（重复 release）——不改账、返回失效，不崩溃。 */
    lv_mutex_lock(bb->lock);
    entry = lv_bridge_ref_find(bb, lang_idx, h);
    if (entry < 0) {
        lv_mutex_unlock(bb->lock);
        return E_STALE_HANDLE;
    }
    if (lv_a32_sub(&bb->refs[entry].count, 1u) == 0u) {
        lv_bridge_ref_remove(bb, (uint32_t)entry);
    }
    lv_mutex_unlock(bb->lock);
    return LV_OK;
}

/* ============================ 三约束检查 ============================ */

/* 三约束的「可测部分」—— 逐条给出运行时载体（D-note 见报告）：
 *   C1：句柄搬运入口必须存在（retain / release）。C1 说的「只搬句柄」在类型上由
 *       lv_bridge_ops 的形状保证（没有具名语言对象类型），运行时能测的载体就是
 *       「搬运入口在不在」。
 *   C2：桥侧唯一允许持有的外部指针是 attach 期间的 rt；detach 完成后必须为 NULL。
 *       同时 attached 时必须有 detach 入口可把 rt 交回（否则桥被迫永久持有它）。
 *   C3：桥只有 create 时给的 arena 一个分配器来源；没有 arena 就没有内核分配器可经。
 * 三态（§13.0）：输入缺失 / 被检查对象不存在 -> UNDECIDABLE；任一载体被破坏 -> PROBLEM；
 * 全部通过 -> LEGAL。PROBLEM 只能由内部损坏（注入）到达 —— 这与 B8-a 的
 * consistency 相同：注册门在正常情况下已经挡住了这些状态。 */
lv_tri lv_bridge_check_constraints(const lv_bridge *b, const char *lang)
{
    const lv_bridge_slot *slot;
    uint32_t             link;

    if (b == NULL || lang == NULL) {
        return TRI_UNDECIDABLE; /* 输入缺失 */
    }
    slot = lv_bridge_find_const(b, lang);
    if (slot == NULL) {
        return TRI_UNDECIDABLE; /* 被检查对象不存在：判不了，不降格为 PROBLEM */
    }

    /* C1：只搬句柄 —— 搬运入口必须在 */
    if (slot->ops.retain == NULL || slot->ops.release == NULL) {
        return TRI_PROBLEM;
    }
    /* C2：不持内核指针 —— 唯一允许的外来指针是 rt，且 detach 后必须交回。
     * busy（attach/detach 的外部调用在途）时槽位处于中间态：此刻判不了，
     * 按 §13.0 判 UNDECIDABLE，不降格成 PROBLEM。 */
    link = lv_a32_load(&slot->link);
    if (link == LV_BRIDGE_LINK_BUSY) {
        return TRI_UNDECIDABLE;
    }
    if (link == LV_BRIDGE_LINK_ATTACHED) {
        if (slot->ops.detach == NULL) {
            return TRI_PROBLEM;
        }
    } else if (slot->rt != NULL) {
        return TRI_PROBLEM;
    }
    /* C3：写入经内核分配器 —— 桥只有一个分配器来源（create 给的 arena） */
    if (b->arena == NULL) {
        return TRI_PROBLEM;
    }

    return TRI_LEGAL; /* 空语言表对空集合为真：没有已注册桥时按全称命题判 LEGAL */
}

/* ============================ 观测 ============================ */

uint32_t lv_bridge_count(const lv_bridge *b)
{
    return (b == NULL) ? 0u : lv_a32_load(&b->count);
}

const char *lv_bridge_lang_at(const lv_bridge *b, uint32_t i)
{
    /* 越界没有错误通道：返回 NULL（与 arena_used(NULL)==0 的空入参约定一致） */
    if (b == NULL || i >= lv_a32_load(&b->count)) {
        return NULL;
    }
    return b->slots[i].lang;
}

/* ============================ 测试专用内部符号（不是 ABI 面） ============================
 *
 * 白盒损坏注入：让 lv_bridge_check_constraints 的 PROBLEM 分支可被构造。
 * 三约束的载体在正常情况下无法被违反（注册门已挡住），要测「检查函数能检出
 * 载体被破坏」，只能绕过注册门直接改状态 —— 与 B8-a 的 lv_host__inject_state 同法、
 * 同裁定（非 static、不进公共头、不是 ABI 面，可随测试一起重命名/删除）。
 * 生产代码不得调用。
 */
#define LV_BRIDGE_INJ_C1_NO_HANDLE_OPS 1    /* 槽位缺句柄搬运入口（C1 载体被破坏） */
#define LV_BRIDGE_INJ_C2_RETAINED_RT   2    /* 已 detached 却仍持有 rt（C2 载体被破坏） */
#define LV_BRIDGE_INJ_C3_NO_ARENA      3    /* 桥失去内核分配器（C3 载体被破坏） */

lv_err lv_bridge__inject(lv_bridge *b, const char *lang, int which)
{
    lv_bridge_slot *slot;

    if (b == NULL || lang == NULL) {
        return E_INTERNAL;
    }
    slot = lv_bridge_find(b, lang);
    if (slot == NULL) {
        return E_STALE_HANDLE;
    }

    switch (which) {
    case LV_BRIDGE_INJ_C1_NO_HANDLE_OPS:
        slot->ops.retain = NULL;
        slot->ops.release = NULL;
        return LV_OK;
    case LV_BRIDGE_INJ_C2_RETAINED_RT:
        /* 模拟「detach 声称完成却把 rt 留在槽位里」：桥仍持有语言指针 */
        lv_a32_store(&slot->link, LV_BRIDGE_LINK_DETACHED);
        return LV_OK;
    case LV_BRIDGE_INJ_C3_NO_ARENA:
        b->arena = NULL;
        return LV_OK;
    default:
        return E_INTERNAL;
    }
}

/* 测试专用：把 (lang, handle) 的记账项直接置为 UINT32_MAX（记账饱和边界）。
 * 该状态正常路径不可达（需要同一句柄 2^32 次搬入），只能白盒构造；
 * 用于证明「饱和显式拒绝、不回绕把非空变成空」。 */
lv_err lv_bridge__inject_ref_sat(lv_bridge *b, const char *lang, const lv_handle *h)
{
    lv_bridge_slot *slot;
    uint32_t lang_idx;
    int entry;
    lv_err rc;

    if (b == NULL || lang == NULL || h == NULL) {
        return E_INTERNAL;
    }
    slot = lv_bridge_find(b, lang);
    if (slot == NULL) {
        return E_STALE_HANDLE;
    }
    lang_idx = lv_bridge_slot_index(b, slot);
    lv_mutex_lock(b->lock);
    entry = lv_bridge_ref_find(b, lang_idx, h);
    if (entry < 0) {
        rc = lv_bridge_refs_reserve(b);
        if (rc != LV_OK) {
            lv_mutex_unlock(b->lock);
            return rc;
        }
        lv_bridge_ref_push(b, lang_idx, h, 0u);
        entry = (int)(b->ref_used - 1u);
    }
    lv_a32_store(&b->refs[entry].count, UINT32_MAX);
    lv_mutex_unlock(b->lock);
    return LV_OK;
}
