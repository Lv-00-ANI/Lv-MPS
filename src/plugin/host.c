/* lv-MPS C 插件宿主 —— ABI 门 / 生命周期逆 / 三态一致性（B8-a）
 *
 * 为什么 C 插件不需要桥（写进报告的第一句）：
 *   桥负责跨语言资源所有权转移，而 C 插件与内核同语言同 ABI，转移本身就是
 *   ABI 的一部分。所以这条路径验证的是内核本身，不是抽象 —— 这是它与 Python
 *   路径的根本区别（PROJECT.md 10.3；规格 S4.4 只定义「桥」，未定义 C 宿主）。
 *
 * 规格依据与边界（逐条核对见 audit/report-B8a.md 的 C-1..C-11）：
 *   4.1 D 块      卸载必须是加载的逆 -> 本层落成「fini 成功 = 槽位回到 init 前状态」；
 *   1.5.2 R-2     处置登记在内核 -> 本层只有 vtable 级粗粒度逆，无逐效果登记表（缺口）；
 *   7.6          生命周期由内核强制、终止态不可复活 -> 本层三态与八态的映射规格未写，
 *                 本层不发明映射（缺口，见报告 C-7）；
 *   14.2 I2       失效只返回码、绝不崩溃 -> 未登记 id 一律 E_STALE_HANDLE；
 *   14.7          错误码闭集 -> 外部代码回调的返回值是外部输入，闭集外值归一化为 E_INTERNAL。
 * 论域版本：DOMAIN-1（audit/domain-registry.md）。
 *
 * 本包（B8-a）判据（派单表逐条 + B8v 裁定）：
 *   1. ABI 主版本不符 -> E_TYPE_MISMATCH，不提供兼容层（lv_host_check_abi）；
 *   2. vtable 三成员 init/fini/call 任一 NULL -> 拒绝注册（E_TYPE_MISMATCH）；
 *   3. fini 是 init 的逆：REGISTERED 不能 fini；READY / FAILED 成功 fini 后都回到
 *      注册态；重复 fini 被拒（B8v U-1 / G75：FAILED 也必须能 fini）；
 *   4. 未 fini 不能 unregister（READY 与 FAILED 都 -> E_NOT_READY）；
 *   5. 不存在半初始化中间态：回调执行期间状态仍是注册态，回调返回后才迁移；
 *      consistency 把闭集外状态判 PROBLEM；
 *   6. 窄签名：ctx 只有 arena 与不透明 host；宿主不向插件暴露结构布局；
 *   7. register 用插件自报的 abi_major / abi_minor 校验（B8v U-2 / G76）：
 *      主版本不符或次版本高于宿主 -> E_TYPE_MISMATCH，不提供兼容层。
 *
 * 状态机（表驱动；4 操作 x 3 态 = 12 格，单元测试逐格穷尽）：
 *
 *   REGISTERED --init(OK)--> READY --fini(OK)--> REGISTERED --unregister--> 移除
 *       |                      |
 *       | init(ERR)            | fini(ERR)
 *       v                      v
 *     FAILED --fini(OK)--> REGISTERED
 *            --fini(ERR)-->  FAILED（可重试 fini）
 *
 *   fini 的合法前置是 {READY, FAILED}（B8v U-1 / G75）：若 FAILED 不能 fini，
 *   插件可用「init 取资源后返回错误」把状态推进 FAILED，使逆不可达再直接注销 ——
 *   partial effect 被静默丢弃，与 R-1「无处置不效果」冲突。
 *   unregister 只在 REGISTERED 合法：未 fini 的 READY / FAILED 一律 E_NOT_READY，
 *   FAILED 必须先走完一次成功的 fini 才能注销。
 *
 * 回调期间的重入：宿主在调用插件代码时置 depth>0；depth>0 时
 *   register / init / fini / unregister 一律 E_NOT_READY（只读查询不拦）。
 *   理由：外部代码在 init 中注销自己，会把「半初始化槽位」暴露成可观测状态，
 *   并让宿主在回调返回后写已移除的槽位 —— 这是行为时序不变量的载体。
 *   嵌套 call 允许（不改变宿主状态），见 report-B8a 降级 D-4。
 *
 * 内存（7.7）：create 一次性从传入 arena 取控制块 + 槽数组 + 桶数组；
 *   register / init / call / fini / unregister / state / count 热路径零分配
 *   （id 内联在槽里，最长 63 字符 + NUL）。arena 不归宿主所有（调用方给，
 *   调用方管生命周期）；plugin.h 无 host 销毁入口，宿主随 arena 整块释放。
 *   槽大小 80 B：capacity 上限 0xFFFFF 时槽数组约 80 MiB，create 一次付清。
 *
 * ---------------------------------------------------------------------------
 * 多线程（D-025 表第 7 项「host.c 插件状态：原子或每插件锁」）
 * ---------------------------------------------------------------------------
 * 选择：**每插件锁**（不是纯原子三态），理由是一个可测判据否决了纯原子方案：
 *   本层已冻结的判据「回调期间状态仍是迁移前态」（不存在半初始化中间态，
 *   test_lifecycle_roundtrip 在插件回调里用 lv_host_state 自证：init 期间读到
 *   REGISTERED、fini 期间读到 READY）要求**状态字段在回调执行期间不可改变**。
 *   纯原子三态若用 CAS 在回调前就把状态推进到 READY，回调期间读到的是新态 ——
 *   判据破产；若想在回调前留一个「迁移中」标记，就必须引入**第四态**，而
 *   lv_host_state / lv_host_consistency 的闭集判据（PLUGIN__COUNT 哨兵）会把它
 *   当成半初始化中间态报 PROBLEM —— 同样破产。
 *   结论：状态机的互斥必须由**状态字段之外的载体**承担 —— 即每个插件槽一把锁。
 *   （「原子三态」只在子命题「状态写入是单条原子写」上成立，本实现仍吸收它：
 *   state 是 lv_atomic_u32，无锁观测读到的是某个合法三态，不撕裂。）
 *
 * 三类共享状态、两种机制：
 *   1. 每插件槽的**状态迁移**（4 操作 x 3 态）：slot->lock。init/fini/call/unregister
 *      在持锁期间完成「读态 -> 判定 -> 调插件 -> 写态」整段 —— 不存在半转移，
 *      也不存在两个线程同时通过同一格判定。
 *   2. **登记表结构**（桶链 / 空闲链 / used / count）：h->table_lock。查桶、
 *      领槽、摘链、改计数都必须互斥（无锁链表需要内存回收/hazard pointer，而槽位
 *      在固定数组里且会被复用，next 链会被新登记覆盖 —— 做不到）。
 *   3. **无锁观测量**：state / live / gen / count / used / depth 是 lv_atomic_u32。
 *      lv_host_state / lv_host_count / lv_host_consistency 因此不必拿锁（只读快照），
 *      而状态迁移的判断仍在锁内（原子性来自锁，不来自原子类型）。
 *
 * 锁序（唯一允许的方向）：**插件锁 -> 表锁**。
 *   - 查表（lv_host_locate）先拿表锁取「槽位 + 代际」，**释放表锁后**才拿插件锁；
 *   - 摘链（unregister）在持有插件锁时拿表锁（「一次只持一把」在这里必须破一次：
 *     注销要同时排除「在途回调」与「链上的新查找」）；
 *   - 没有任何路径「持表锁去拿插件锁」，故不存在环路等待。
 *
 * 每插件锁是**同线程可重入**的（见 lv_host_slot_lock 注释）：插件回调里再 call
 *   同一插件是 D-4 已冻结的行为（adv_plugin_reentrant_mutations 钉住 fini 期间的自
 *   call 必须被服务），而 sync.h 的互斥量是非递归的 —— 故用 holder + nest 承担
 *   「同线程重入」，跨线程仍真互斥。
 *
 * 槽位复用的 ABA 防护（为什么需要 gen）：
 *   locate 在表锁内取到槽位指针与代际后释放表锁，到拿插件锁之间存在窗口：
 *   槽位可能已被注销并被**另一个插件复用**。若不复核，就会把操作作用到错误插件上
 *   （例如 init 了别人）。故每个槽位携带 lv_atomic_u32 gen，每次领槽 +1；
 *   操作在插件锁内复核 live == 1 且 gen == 快照值，不符返回 E_STALE_HANDLE。
 *
 * 重入门（depth）与旧实现同语义（全局：任一回调在途时 register/init/fini/unregister
 *   一律 E_NOT_READY，只读查询不拦；嵌套 call 允许）。改原子计数是为了并发下不丢
 *   更新；它是「回调期间宿主自持控制权」的可执行载体，不是锁。检查发生在**拿任何
 *   锁之前**，因此插件在回调里重入改状态不会自死锁（拿不到锁就返回 E_NOT_READY）。
 *
 * 已知代价（登记在报告「本设计会破坏的三种情况」）：
 *   - **交叉嵌套 call 会死锁**：A 的回调里 call B 且 B 的回调里 call A，两线程各持
 *     一把插件锁互等。旧实现（无锁）允许这种图。约束：插件回调内不得 call 其它
 *     插件，或调用方必须保证嵌套方向（锁序 = 槽位下标递增）。
 *   - **插件回调是「持锁执行的外部代码」**：回调里阻塞多久，同插件的 init/fini/
 *     unregister 就等多久（这正是「注销不得打断在途调用」的代价）。
 *   - 表锁是**单把**（T2 的分片模式在这里退化为一张表一把锁）：register/unregister
 *     不是热路径，热路径（init/call/fini）只走 locate 的短临界区 + 插件锁。
 *
 * 测试专用内部符号 lv_host__inject_state 在文件末：不进公共头、不是 ABI 面
 * （与 B1 的 lv_ht_next_epoch_from 同法，协调者已裁定接受）。
 */
#include "plugin/plugin.h"
#include "kernel/sync.h"

#include <stdint.h>
#include <string.h>

/* 容量上限：与登记表 / 句柄表同一常量族（0xFFFFF），超限返回 NULL，不静默截断。 */
#define LV_HOST_MAX_CAPACITY 0xFFFFFu

/* id 承载上限：63 字符 + NUL（与 lv_mps.h 的 G21 口径一致；超长显式拒绝）。 */
#define LV_HOST_MAX_ID_LEN 63u

/* 空闲链尾部哨兵。合法槽位索引 <= 0xFFFFE，因此 UINT32_MAX 不会与真实索引撞车。 */
#define LV_HOST_NIL UINT32_MAX

typedef struct {
    char     id[LV_HOST_MAX_ID_LEN + 1u]; /* id 副本（NUL 结尾）；空闲槽内容无意义 */
    const lv_plugin_vtable *vt;           /* 注册时保存的 vtable 指针（唯一翻译层） */
    uint32_t next;                        /* live 时 = 同桶链下一槽（1-based），0 = 链尾；
                                           * 空闲时 = 空闲链下一槽（表锁内读写） */
    lv_atomic_u32 state;                  /* lv_plugin_state 三态（原子观测；迁移在插件锁内） */
    lv_atomic_u32 live;                   /* 1 = 已登记；0 = 空闲（原子观测） */
    lv_atomic_u32 gen;                    /* 槽位代际：每次领槽 +1（复用 ABA 防护） */
    lv_mutex     *lock;                   /* 每插件锁：状态机 4x3 转移动的互斥载体 */
    lv_atomic_u64 holder;                 /* 当前持锁线程 id；0 = 无人持有（同线程重入判定用） */
    uint32_t      nest;                   /* 同线程重入层数（只有 holder 线程读写） */
} lv_host_slot;

struct lv_host {
    lv_arena     *arena;        /* 创建时传入的 arena（回调 ctx 原样交付） */
    lv_host_slot *slots;        /* arena 内槽数组，长度 capacity */
    uint32_t     *buckets;      /* 哈希桶：存 1-based 槽索引，0 = 空桶（表锁内） */
    uint32_t      capacity;     /* 槽位总数 1..LV_HOST_MAX_CAPACITY */
    uint32_t      bucket_count; /* 桶数 = 不小于 capacity 的最小 2 的幂 */
    lv_mutex     *table_lock;   /* 登记表结构锁：桶链 / 空闲链 / 领槽 / 计数（见文件头） */
    lv_atomic_u32 count;        /* 当前已登记插件数（原子观测） */
    lv_atomic_u32 used;         /* 曾被使用过的槽位数（含已注销）；首次分配游标 */
    uint32_t      free_head;    /* 空闲链头，LV_HOST_NIL 表示空（表锁内） */
    lv_atomic_u32 depth;        /* 正在执行的插件回调用深层数（全局重入门，原子） */
};

/* ---------- 哈希与查找 ---------- */

/* FNV-1a 32 位。顺带输出长度：register/init 只需扫描一次 id。 */
static uint32_t lv_host_id_hash(const char *id, size_t *len_out)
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
 * 调用方保证 id 已通过长度检查（<= 63），且槽内 id 以 NUL 结尾。 */
static lv_host_slot *lv_host_find(const lv_host *h, const char *id, uint32_t hash)
{
    uint32_t i = h->buckets[hash & (h->bucket_count - 1u)];

    while (i != 0u) {
        lv_host_slot *s = &h->slots[i - 1u];

        if (strcmp(s->id, id) == 0) {
            return s;
        }
        i = s->next;
    }
    return NULL;
}

/* 取一个槽位：优先复用空闲链，否则推进首次分配游标。**调用方必须持有 table_lock**。
 * 调用方已保证 count < capacity，故必有一个可用槽位。
 * 领槽时把 gen +1：让「已经取到槽位指针、尚未拿插件锁」的旧快照失效
 * （否则注销后的复用会让操作作用到另一个插件上）。 */
static uint32_t lv_host_take_slot(lv_host *h)
{
    uint32_t idx;

    if (h->free_head != LV_HOST_NIL) {
        idx = h->free_head;
        h->free_head = h->slots[idx].next;
    } else {
        idx = lv_a32_load(&h->used);
        lv_a32_store(&h->used, idx + 1u);
    }
    (void)lv_a32_add(&h->slots[idx].gen, 1u);
    return idx;
}

/* 把槽位从桶链摘下并归还空闲链。**调用方必须持有 table_lock**（桶链是表结构）。
 * 返回 false 表示链上找不到该槽（内部状态损坏），此时不改任何状态 —— 不猜测修复。 */
static bool lv_host_detach(lv_host *h, lv_host_slot *s)
{
    uint32_t hash = lv_host_id_hash(s->id, NULL);
    uint32_t target = (uint32_t)(s - h->slots) + 1u;
    uint32_t b = hash & (h->bucket_count - 1u);
    uint32_t *link = &h->buckets[b];

    while (*link != 0u) {
        uint32_t cur = *link;
        lv_host_slot *cs = &h->slots[cur - 1u];

        if (cur == target) {
            *link = cs->next;
            lv_a32_store(&cs->live, 0u);
            cs->next = h->free_head;
            h->free_head = cur - 1u;
            (void)lv_a32_sub(&h->count, 1u);
            return true;
        }
        link = &cs->next;
    }
    return false;
}

/* ---------- 状态机：4 操作 x 3 态，格内 = 是否允许 ---------- */

typedef enum {
    LV_HOST_OP_INIT = 0,
    LV_HOST_OP_FINI = 1,
    LV_HOST_OP_CALL = 2,
    LV_HOST_OP_UNREGISTER = 3,
    LV_HOST_OP__COUNT = 4
} lv_host_op;

/* 行 = 操作，列 = 当前态（REGISTERED, READY, FAILED）。
 * 格内 true 才执行；false 一律 E_NOT_READY（不是静默忽略，也不崩溃）。
 *
 * B8v U-1 / G75 后：FINI 行 READY 与 FAILED 都放行；UNREGISTER 行只放行 REGISTERED。
 * 变更前 FAILED 可直接注销 —— 那让「init 返回错误」成为规避逆义务的通道。 */
static const bool k_lv_host_op_allowed[LV_HOST_OP__COUNT][PLUGIN__COUNT] = {
    /* INIT       */ { true,  false, false },
    /* FINI       */ { false, true,  true  },
    /* CALL       */ { false, true,  false },
    /* UNREGISTER */ { true,  false, false }
};

static bool lv_host_state_in_closed_set(uint8_t state)
{
    return (unsigned)state < (unsigned)PLUGIN__COUNT;
}

/* ---------- 每插件锁（同线程可重入）----------
 *
 * 为什么需要可重入：插件回调里再 call 同一插件是**已冻结的行为**——
 * adv_plugin_reentrant_mutations 钉住「fini 期间的自 call 必须被服务」（D-4
 * 「嵌套 call 允许」）；test_nested_call_allowed_mutation_blocked 钉住「call 里 call
 * 另一个插件」。而 sync.h 的 lv_mutex 是 pthread 默认互斥量（非递归），同一线程
 * 二次 lock 会**自死锁**。所以每插件锁在「互斥」之外增加**同线程重入**语义：
 *   - holder 记录当前持有者线程 id（原子读写：别的线程读到的是 0 或持有者，不会
 *     把自己误判成持有者）；
 *   - nest 只有 holder 线程在持锁期间读写（重入不需要额外互斥）；
 *   - 跨线程仍然真正互斥：阻塞在 lv_mutex 上（这正是「注销/fini 必须等在途 call
 *     结束」的载体）。
 * 注意：这只解决**同一线程**的重入。两个插件互相嵌套 call（A 的回调 call B、B 的
 * 回调 call A）跨线程仍会死锁 —— 这条写在文件头的「已知代价」与报告里。 */
static void lv_host_slot_lock(lv_host_slot *s)
{
    lv_tid me = lv_thread_id();

    if (lv_a64_load(&s->holder) == (uint64_t)me) {
        s->nest += 1u; /* 同线程重入：底层互斥量已经由本线程持有 */
        return;
    }
    lv_mutex_lock(s->lock);
    lv_a64_store(&s->holder, (uint64_t)me);
    s->nest = 1u;
}

static void lv_host_slot_unlock(lv_host_slot *s)
{
    if (s->nest > 1u) {
        s->nest -= 1u;
        return;
    }
    s->nest = 0u;
    lv_a64_store(&s->holder, 0u);
    lv_mutex_unlock(s->lock);
}

/* ---------- 错误码归一化（外部代码返回值是外部输入） ---------- */

/* 14.7 错误码闭集。外部代码返回闭集外的值不得穿透给调用方：
 * 穿透会让调用方的 switch 出现未定义分支，并把「插件违约」伪装成一个码。 */
static bool lv_host_err_is_closed(lv_err e)
{
    switch (e) {
    case LV_OK:
    case E_STALE_HANDLE:
    case E_TYPE_MISMATCH:
    case E_OWNER_MISMATCH:
    case E_OUT_OF_SCOPE:
    case E_UNJUDGED:
    case E_CONSTRAINT_CHANGED:
    case E_LEASE_EXPIRED:
    case E_NOT_READY:
    case E_DRAINING:
    case E_DESTROYED:
    case E_POOL_GONE:
    case E_POOL_EPOCH:
    case E_POOL_FULL:
    case E_NOT_POOLABLE:
    case E_DEPTH_EXCEEDED:
    case E_ARENA_FULL:
    case E_INTERNAL:
        return true;
    }
    return false;
}

static lv_err lv_host_normalize_plugin_rc(lv_err rc)
{
    return lv_host_err_is_closed(rc) ? rc : E_INTERNAL;
}

/* ---------- ctx 构造 ---------- */

/* ctx 的生命周期 = 单次回调（14.2 I1 的精神：交付给插件的缓冲区生命周期
 * 不超出单次调用）。插件不得在回调返回后持有 ctx 指针。 */
static void lv_host_make_ctx(const lv_host *h, lv_plugin_ctx *ctx)
{
    ctx->abi_major = LV_PLUGIN_ABI_MAJOR;
    ctx->abi_minor = LV_PLUGIN_ABI_MINOR;
    ctx->arena = h->arena;
    ctx->host = (void *)(uintptr_t)h; /* 不透明：仅允许交还给 lv_host_* 入口 */
}

/* ---------- 创建 ---------- */

lv_host *lv_host_create(lv_arena *a, uint32_t capacity)
{
    lv_host *h;
    lv_host_slot *slots;
    uint32_t *buckets;
    uint32_t bucket_count = 1u;
    uint32_t i;

    if (a == NULL) {
        return NULL;
    }
    /* 容量 0 的宿主无法登记任何插件，不是有用对象；超上限显式拒绝，不截断。
     * （与 registry 对 capacity==0 / >0xFFFFF 的处理一致。） */
    if (capacity == 0u || capacity > LV_HOST_MAX_CAPACITY) {
        return NULL;
    }

    h = (lv_host *)lv_arena_alloc(a, sizeof(*h), _Alignof(lv_host));
    if (h == NULL) {
        return NULL;
    }
    slots = (lv_host_slot *)lv_arena_alloc(a, (size_t)capacity * sizeof(lv_host_slot),
                                           _Alignof(lv_host_slot));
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
    /* 槽数组不做 memset：只有 [0, used) 会被读到，每个槽在首次分配时整块初始化。 */

    /* 表结构锁 + 每插件锁：创建期单线程，不构成并发路径；分配失败按同一口径返回
     * NULL（arena 不可回滚，由调用方整块 reset/destroy）。
     * 每插件锁在 create 时一次取齐 -> 热路径（register/init/call/fini/unregister）零分配。 */
    h->table_lock = lv_mutex_create(a);
    if (h->table_lock == NULL) {
        return NULL;
    }
    for (i = 0u; i < capacity; ++i) {
        lv_a32_init(&slots[i].state, (uint32_t)PLUGIN_REGISTERED);
        lv_a32_init(&slots[i].live, 0u);
        lv_a32_init(&slots[i].gen, 0u);
        lv_a64_init(&slots[i].holder, 0u);
        slots[i].nest = 0u;
        slots[i].lock = lv_mutex_create(a);
        if (slots[i].lock == NULL) {
            return NULL;
        }
    }

    h->arena = a;
    h->slots = slots;
    h->buckets = buckets;
    h->capacity = capacity;
    h->bucket_count = bucket_count;
    lv_a32_init(&h->count, 0u);
    lv_a32_init(&h->used, 0u);
    h->free_head = LV_HOST_NIL;
    lv_a32_init(&h->depth, 0u);
    return h;
}

/* ---------- ABI 门 ---------- */

lv_err lv_host_check_abi(uint32_t major, uint32_t minor)
{
    /* 主版本号 = 「接口不再兼容」的编码（11.5 的同一原则用于 C ABI）。
     * 主版本不同即不兼容：没有兼容层、没有降级路径。 */
    if (major != LV_PLUGIN_ABI_MAJOR) {
        return E_TYPE_MISMATCH;
    }
    /* 次版本：插件要求的次版本高于宿主 -> 宿主没有它需要的接口，拒绝；
     * 插件更旧（minor <= 宿主）-> 向后兼容（6.6「增加可选方法不会让旧插件失效」）。 */
    if (minor > LV_PLUGIN_ABI_MINOR) {
        return E_TYPE_MISMATCH;
    }
    return LV_OK;
}

/* ---------- 注册 ---------- */

lv_err lv_host_register(lv_host *h, const lv_plugin_vtable *vt)
{
    size_t len = 0u;
    uint32_t hash;
    uint32_t idx;
    uint32_t b;
    lv_host_slot *s;

    if (h == NULL || vt == NULL) {
        return E_INTERNAL; /* 调用方编程错误：不崩溃、不留下半登记 */
    }
    /* 回调期间不可重入登记：否则外部代码能把「half-initialized」槽位塞进桶链，
     * 破坏 depth 保护要保的时序不变量。 */
    if (lv_a32_load(&h->depth) != 0u) {
        return E_NOT_READY;
    }
    /* ABI 注册门（B8v U-2 / G76）：输入是**插件自报的版本**，不是调用方传的版本 ——
     * 调用方可以传任意值，而插件本身必须声明自己是哪个 ABI。主版本不符或次版本
     * 高于宿主 -> E_TYPE_MISMATCH；没有兼容层、没有降级路径。 */
    if (lv_host_check_abi(vt->abi_major, vt->abi_minor) != LV_OK) {
        return E_TYPE_MISMATCH;
    }
    if (vt->id == NULL) {
        return E_INTERNAL;
    }
    hash = lv_host_id_hash(vt->id, &len);
    if (len == 0u || len > LV_HOST_MAX_ID_LEN) {
        /* 空 id 不是身份；超长 id 无法内联承载。显式拒绝，绝不截断。 */
        return E_INTERNAL;
    }
    /* 三成员是 ABI 契约的一部分（5.1「类型是行为契约」）：缺一即不是本 ABI 的
     * vtable，返回 E_TYPE_MISMATCH（与主版本不符同族），不是 E_INTERNAL。 */
    if (vt->init == NULL || vt->fini == NULL || vt->call == NULL) {
        return E_TYPE_MISMATCH;
    }
    /* 查重 + 领槽 + 挂链 + 计数必须在同一临界区（表结构锁）：否则并发注册同一 id
     * 会各自看到「不存在」并登记两条（身份分裂，与 registry 同族）。 */
    lv_mutex_lock(h->table_lock);
    if (lv_host_find(h, vt->id, hash) != NULL) {
        /* id 是身份，不是可覆盖的标签：重复注册显式拒绝，绝不静默覆盖状态。 */
        lv_mutex_unlock(h->table_lock);
        return E_TYPE_MISMATCH;
    }
    if (lv_a32_load(&h->count) >= h->capacity) {
        lv_mutex_unlock(h->table_lock);
        return E_ARENA_FULL; /* 槽位用尽：显式拒绝，绝不静默丢弃登记项 */
    }

    idx = lv_host_take_slot(h);
    s = &h->slots[idx];
    (void)memcpy(s->id, vt->id, len + 1u);
    s->vt = vt;
    lv_a32_store(&s->state, (uint32_t)PLUGIN_REGISTERED); /* 注册后初始状态：注册态 */
    lv_a32_store(&s->live, 1u);
    b = hash & (h->bucket_count - 1u);
    s->next = h->buckets[b];
    h->buckets[b] = idx + 1u; /* 桶存 1-based 索引，0 = 空桶 */
    (void)lv_a32_add(&h->count, 1u);
    lv_mutex_unlock(h->table_lock);
    return LV_OK;
}

/* ---------- 查找 + 公共前置 ---------- */

/* 定位槽位：返回槽位指针 + 代际快照；调用方需要 err 出口。语义：
 *   - 入参非法（NULL / 超长 id）-> E_INTERNAL
 *   - 未登记 -> E_STALE_HANDLE（14.2 I2：失效只返回码，绝不崩溃）
 *   - 槽位状态闭集外 -> E_INTERNAL（内部状态损坏，不吞不猜）
 * out_slot / out_gen 仅在 LV_OK 时写。
 *
 * 并发契约：**表锁只保护查找**，返回前必须释放。调用方随后拿插件锁时要复核
 * （live == 1 && gen == 快照值）——窗口内槽位可能被注销并复用（见文件头 ABA 段）。 */
static lv_err lv_host_locate(const lv_host *h, const char *id,
                            lv_host_slot **out_slot, uint32_t *out_gen)
{
    size_t len = 0u;
    uint32_t hash;
    lv_host_slot *s;
    lv_mutex *tl = (lv_mutex *)(void *)h->table_lock; /* const 对象内部可变（与 T2 同法） */

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    hash = lv_host_id_hash(id, &len);
    if (len == 0u || len > LV_HOST_MAX_ID_LEN) {
        return E_INTERNAL;
    }
    lv_mutex_lock(tl);
    s = lv_host_find(h, id, hash);
    if (s == NULL) {
        lv_mutex_unlock(tl);
        return E_STALE_HANDLE;
    }
    if (!lv_host_state_in_closed_set((uint8_t)lv_a32_load(&s->state))) {
        lv_mutex_unlock(tl);
        return E_INTERNAL;
    }
    *out_gen = lv_a32_load(&s->gen);
    lv_mutex_unlock(tl);
    *out_slot = s;
    return LV_OK;
}

/* ---------- 生命周期操作 ---------- */

lv_err lv_host_init(lv_host *h, const char *id)
{
    lv_host_slot *s = NULL;
    lv_plugin_ctx ctx;
    uint32_t gen = 0u;
    uint32_t st;
    lv_err rc;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    /* 重入门先于一切锁：插件在自己的回调里重入 init 必须立刻拿到 E_NOT_READY，
     * 而不是去抢自己已持有的插件锁（非递归锁会自死锁）。 */
    if (lv_a32_load(&h->depth) != 0u) {
        return E_NOT_READY; /* 回调期间不可重入初始化 */
    }
    rc = lv_host_locate(h, id, &s, &gen);
    if (rc != LV_OK) {
        return rc;
    }

    /* 每插件锁：把「读态 -> 判定 -> 调插件 -> 写态」做成一个原子转移。
     * 16 线程并发 init 同一插件时，恰好一个线程能通过这里的判定并调用 init；
     * 其余要么在 depth 门被拒，要么稍后拿到锁看到 READY 被拒。 */
    lv_host_slot_lock(s);
    if (lv_a32_load(&s->live) == 0u || lv_a32_load(&s->gen) != gen) {
        lv_host_slot_unlock(s);
        return E_STALE_HANDLE; /* 槽位已被注销并复用：快照失效 */
    }
    st = lv_a32_load(&s->state);
    if (st >= (uint32_t)PLUGIN__COUNT) {
        lv_host_slot_unlock(s);
        return E_INTERNAL; /* 内部状态损坏：不吞不猜 */
    }
    if (!k_lv_host_op_allowed[LV_HOST_OP_INIT][(lv_plugin_state)st]) {
        lv_host_slot_unlock(s);
        return E_NOT_READY; /* 已初始化 / 初始化失败：不是可 init 的态 */
    }

    /* 状态迁移放在回调返回之后：回调期间查询到的仍是 REGISTERED ——
     * 这就是「不存在半初始化中间态」的可观测证据（插件可自证）。
     * 原子类型只保证「读到的是三态之一」；互斥由每插件锁提供。 */
    lv_host_make_ctx(h, &ctx);
    (void)lv_a32_add(&h->depth, 1u);
    rc = s->vt->init(&ctx);
    (void)lv_a32_sub(&h->depth, 1u);

    if (rc == LV_OK) {
        lv_a32_store(&s->state, (uint32_t)PLUGIN_READY);
        lv_host_slot_unlock(s);
        return LV_OK;
    }
    lv_a32_store(&s->state, (uint32_t)PLUGIN_FAILED);
    lv_host_slot_unlock(s);
    return lv_host_normalize_plugin_rc(rc);
}

lv_err lv_host_call(lv_host *h, const char *id, uint64_t op, uint64_t arg)
{
    lv_host_slot *s = NULL;
    lv_plugin_ctx ctx;
    uint32_t gen = 0u;
    uint32_t st;
    lv_err rc;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    /* call 不拦 depth：一个插件的 call 回调里嵌套调用另一个插件是合法组合，
     * 且 call 不改变宿主登记状态。嵌套的 register/init/fini/unregister 仍被拦。 */
    rc = lv_host_locate(h, id, &s, &gen);
    if (rc != LV_OK) {
        return rc;
    }

    /* 每插件锁：call 与 unregister/fini 互斥。注销/反初始化必须等在途 call 结束
     * 才能摘链/改态 —— 于是「已注销却 call 成功」在结构上不可能：注销返回后
     * 槽位已离开桶链，后续 call 在 locate 就拿到 E_STALE_HANDLE。 */
    lv_host_slot_lock(s);
    if (lv_a32_load(&s->live) == 0u || lv_a32_load(&s->gen) != gen) {
        lv_host_slot_unlock(s);
        return E_STALE_HANDLE;
    }
    st = lv_a32_load(&s->state);
    if (st >= (uint32_t)PLUGIN__COUNT) {
        lv_host_slot_unlock(s);
        return E_INTERNAL;
    }
    if (!k_lv_host_op_allowed[LV_HOST_OP_CALL][(lv_plugin_state)st]) {
        lv_host_slot_unlock(s);
        return E_NOT_READY; /* init 之前 / fini 之后：时序不允许 */
    }

    lv_host_make_ctx(h, &ctx);
    (void)lv_a32_add(&h->depth, 1u);
    rc = s->vt->call(&ctx, op, arg);
    (void)lv_a32_sub(&h->depth, 1u);
    lv_host_slot_unlock(s);

    /* call 失败不改变生命周期态：状态迁移只由 init/fini 驱动（7.6「状态转移由
     * 内核强制」，但内核不把「一次调用报错」当生命周期事件）。 */
    return lv_host_normalize_plugin_rc(rc);
}

lv_err lv_host_fini(lv_host *h, const char *id)
{
    lv_host_slot *s = NULL;
    lv_plugin_ctx ctx;
    uint32_t gen = 0u;
    uint32_t st;
    lv_err rc;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    if (lv_a32_load(&h->depth) != 0u) {
        return E_NOT_READY; /* 回调期间不可重入反初始化 */
    }
    rc = lv_host_locate(h, id, &s, &gen);
    if (rc != LV_OK) {
        return rc;
    }
    lv_host_slot_lock(s);
    if (lv_a32_load(&s->live) == 0u || lv_a32_load(&s->gen) != gen) {
        lv_host_slot_unlock(s);
        return E_STALE_HANDLE;
    }
    st = lv_a32_load(&s->state);
    if (st >= (uint32_t)PLUGIN__COUNT) {
        lv_host_slot_unlock(s);
        return E_INTERNAL;
    }
    if (!k_lv_host_op_allowed[LV_HOST_OP_FINI][(lv_plugin_state)st]) {
        lv_host_slot_unlock(s);
        return E_NOT_READY; /* 未 init / 已 fini / init 失败：无可逆对象 */
    }

    /* 回调期间状态仍是迁移前态（READY 或 FAILED，fini 尚未完成）；成功后回到
     * 注册态。fini 是 init 的逆：成功的 fini 把槽位恢复到 init 之前的状态，
     * 因而可再次 init；FAILED 上的成功 fini 是 partial effect 的清理出口。 */
    lv_host_make_ctx(h, &ctx);
    (void)lv_a32_add(&h->depth, 1u);
    rc = s->vt->fini(&ctx);
    (void)lv_a32_sub(&h->depth, 1u);

    if (rc == LV_OK) {
        /* 成功的 fini 把槽位恢复到 init 之前的状态 —— READY 与 FAILED 同一出口：
         * FAILED 上的成功 fini 表示 partial effect 已被插件清理，注册可重新使用
         * （G75：义务必须留一条即使在失败态也能走的路径）。 */
        lv_a32_store(&s->state, (uint32_t)PLUGIN_REGISTERED);
        lv_host_slot_unlock(s);
        return LV_OK;
    }
    /* 逆未完成：不能假装回到注册态（否则可静默丢掉未撤销的效果）。
     * FAILED 保留并允许重试 fini（表 FINI 行）；unregister 仍被拒。 */
    lv_a32_store(&s->state, (uint32_t)PLUGIN_FAILED);
    lv_host_slot_unlock(s);
    return lv_host_normalize_plugin_rc(rc);
}

lv_err lv_host_unregister(lv_host *h, const char *id)
{
    lv_host_slot *s = NULL;
    uint32_t gen = 0u;
    uint32_t st;
    bool detached;
    lv_err rc;

    if (h == NULL || id == NULL) {
        return E_INTERNAL;
    }
    if (lv_a32_load(&h->depth) != 0u) {
        return E_NOT_READY; /* 回调期间不可重入注销（包括插件注销自己） */
    }
    rc = lv_host_locate(h, id, &s, &gen);
    if (rc != LV_OK) {
        return rc;
    }
    /* 锁序：插件锁 -> 表锁（本层唯一允许的嵌套方向，见文件头）。
     * 持插件锁保证「没有在途回调」；拿表锁保证「没有并发的查找/登记」把槽位
     * 从链上读走一半。两个同时满足，注销才是原子的。 */
    lv_host_slot_lock(s);
    if (lv_a32_load(&s->live) == 0u || lv_a32_load(&s->gen) != gen) {
        lv_host_slot_unlock(s);
        return E_STALE_HANDLE;
    }
    st = lv_a32_load(&s->state);
    if (st >= (uint32_t)PLUGIN__COUNT) {
        lv_host_slot_unlock(s);
        return E_INTERNAL;
    }
    if (!k_lv_host_op_allowed[LV_HOST_OP_UNREGISTER][(lv_plugin_state)st]) {
        /* 未 fini 就注销：READY（有未撤销的服务效果）与 FAILED（有未完成的逆）
         * 都必须被拒（B8v U-1 / G75）。FAILED 的清理出口是「fini 成功 -> REGISTERED
         * -> 注销」，不是绕过 fini。 */
        lv_host_slot_unlock(s);
        return E_NOT_READY;
    }
    lv_mutex_lock(h->table_lock);
    detached = lv_host_detach(h, s);
    lv_mutex_unlock(h->table_lock);
    lv_host_slot_unlock(s);
    if (!detached) {
        return E_INTERNAL; /* 桶链损坏：不吞、不猜，返回内部错误 */
    }
    /* 仅 REGISTERED 可达：从未 init（无逆可做）或 fini 已成功（逆已完成）。
     * 返回后：槽位已离开桶链（后续 locate 一律 E_STALE_HANDLE），且在途 call 已结束
     * （我们拿到插件锁时它必须已退出临界区）——「已注销却 call 成功」不可达。 */
    return LV_OK;
}

/* ---------- 查询 ---------- */

lv_plugin_state lv_host_state(const lv_host *h, const char *id, bool *found)
{
    size_t len = 0u;
    uint32_t hash;
    const lv_host_slot *s;
    lv_plugin_state st;

    if (found != NULL) {
        *found = false;
    }
    if (h == NULL || id == NULL || found == NULL) {
        return PLUGIN__COUNT; /* 闭集哨兵：没有可报告的态 */
    }
    hash = lv_host_id_hash(id, &len);
    if (len == 0u || len > LV_HOST_MAX_ID_LEN) {
        return PLUGIN__COUNT;
    }
    /* 查桶必须持表锁（桶链会被 register/unregister 改）；返回值是原子态。
     * 单次调用精确 = 某个线性化点上的三态之一；不承诺「查完以后态不变」。 */
    lv_mutex_lock((lv_mutex *)(void *)h->table_lock);
    s = lv_host_find(h, id, hash);
    if (s == NULL) {
        lv_mutex_unlock((lv_mutex *)(void *)h->table_lock);
        return PLUGIN__COUNT;
    }
    *found = true;
    st = (lv_plugin_state)lv_a32_load(&s->state);
    lv_mutex_unlock((lv_mutex *)(void *)h->table_lock);
    /* 正常路径只可能返回三态之一；损坏槽位原样返回，由 consistency 检出 ——
     * 查询不替损坏状态选一个「看起来合法」的值（那会制造假绿）。 */
    return st;
}

uint32_t lv_host_count(const lv_host *h)
{
    return h == NULL ? 0u : lv_a32_load(&h->count);
}

/* 一致性判据是「所有已登记槽位的状态都在三态闭集内」—— 只需要原子读，不必拿锁。
 * 边界（与 T2 的 aggregate 同族）：它是**无锁快照**，要求没有并发的 register/
 * unregister 正在改槽位（槽位内容由表锁保护，扫描不持锁）。不承诺跨槽位同一时刻。 */
lv_tri lv_host_consistency(const lv_host *h)
{
    uint32_t i;
    uint32_t used;

    if (h == NULL) {
        return TRI_UNDECIDABLE; /* 没有对象可判：输入缺失，不降格为 LEGAL */
    }
    used = lv_a32_load(&h->used);
    for (i = 0u; i < used; ++i) {
        const lv_host_slot *s = &h->slots[i];

        if (lv_a32_load(&s->live) == 0u) {
            continue;
        }
        /* 半初始化中间态 = 不在三态闭集里的槽位值。不是「看起来像哪个」再猜。 */
        if (s->vt == NULL) {
            return TRI_PROBLEM;
        }
        if (!lv_host_state_in_closed_set((uint8_t)lv_a32_load(&s->state))) {
            return TRI_PROBLEM;
        }
    }
    /* 空宿主：全称命题在空集上为真（没有插件 = 没有半初始化插件）。
     * 这不是「没验就通过」：判据是「所有已登记槽位都在闭集内」，空集可判。 */
    return TRI_LEGAL;
}

/* ---------- 名称表 ---------- */

const char *lv_plugin_state_name(lv_plugin_state s)
{
    switch (s) {
    case PLUGIN_REGISTERED: return "REGISTERED";
    case PLUGIN_READY:      return "READY";
    case PLUGIN_FAILED:     return "FAILED";
    case PLUGIN__COUNT:     break; /* 计数哨兵不是状态：落到哨兵串 */
    }
    /* 闭集外造型（只能由非法造型或损坏状态到达）：稳定哨兵串，非 NULL、不冒名三态。 */
    return "INVALID_PLUGIN_STATE";
}

/* ---------- 测试专用内部符号（不进公共头；不是 ABI 面） ---------- */

/* 把已登记槽位的状态改成任意字节值，用于构造「半初始化中间态」证据：
 * consistency 必须判 PROBLEM。非 static 是因为测试需要它；它不是公共接口，
 * 可随时重命名/删除（B1 对 lv_ht_next_epoch_from 的同一裁定）。 */
bool lv_host__inject_state(lv_host *h, const char *id, unsigned raw)
{
    size_t len = 0u;
    uint32_t hash;
    lv_host_slot *s;

    if (h == NULL || id == NULL || raw > 255u) {
        return false;
    }
    /* 故意绕过 lv_host_locate 的状态闭集检查（只查桶、不取插件锁）：本函数要能构造损坏态并修复它，
     * 否则注入一次之后就无法再注入（无法验证「恢复后回到 LEGAL」）。 */
    hash = lv_host_id_hash(id, &len);
    if (len == 0u || len > LV_HOST_MAX_ID_LEN) {
        return false;
    }
    s = lv_host_find(h, id, hash);
    if (s == NULL) {
        return false;
    }
    lv_a32_store(&s->state, (uint32_t)raw);
    return true;
}
