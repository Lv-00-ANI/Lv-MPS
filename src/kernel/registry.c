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
 * 内存（规格 §7.7）：create 一次性从传入 arena 取控制块 + 槽数组 + 每片桶数组 + 每片锁；
 *   insert / lookup / transition / end / active_count 在热路径上不再分配
 *   （id 内联在槽里，最长 63 字符 + NUL）。arena 不归登记表所有（调用方给，
 *   调用方管生命周期）；create 失败时已取走的 arena 字节由调用方整块 reset/destroy。
 *
 * ---- 并发（T2 / D-025 分片所有权模型的落地；audit/concurrency-model.md §2）----
 *
 * 分片：按 id 的 FNV-1a 哈希**低 LV_REG_SHARD_BITS 位**分到 LV_REG_SHARD_COUNT = 8 个
 *   分片，每片一把 lv_mutex（从 arena 取；sync.h 没有 destroy，锁的寿命 = arena 寿命）。
 *   「同一 id 永远落同一分片」由「id 哈希是 id 的纯函数」保证 —— 这是无跨片锁的前提：
 *   insert/lookup/transition/end 只碰一个分片的桶链与槽位。
 *
 * 锁层级（本文件全部路径）：**一次只持一把分片锁，没有任何路径同时持两把**。
 *   读跨片聚合量 lv_reg_active_count 不拿锁（见下），故也不存在「逐片加锁求和」。
 *   create 不持任何锁（单线程构造），也不得与其它线程并发调用。
 *
 * 跨片聚合量 lv_reg_active_count：**方案 A（原子总数）**。
 *   r->active 是 lv_atomic_u32；每次**改变「是否为可服务态」**的操作在**同一临界区内**
 *   做一次原子加/减：transition 进入 {READY,RUNNING} -> +1、离开 -> -1；
 *   end 删除处于可服务态的实例 -> -1。读是单条原子 load：无锁、O(1)。
 *   代价（必须写清）：每次状态变更多一条原子 RMW；count 与各分片槽位状态的可见性
 *   不是同一时刻（外部观察者若把 active_count 和逐片状态分开读，可能看到「短暂不一致」）。
 *   收益：单次调用返回的值是**精确**的 —— 它是该原子 load 线性化点上的真实可服务数，
 *   不是 N 个分片在不同时刻的快照拼接（方案 B），也不是近似值（方案 C）。
 *
 * 容量口径（分片引入的第 4 个真问题）：容量满必须按**全局在册数**判定。
 *   若按分片切容量、或每片各留空闲链，id 哈希倾斜 / 跨片释放会造成「分片假满」：
 *   全局未满却返回 E_ARENA_FULL。故槽位供给是**跨片共享的无锁栈 + 单调新槽游标**：
 *     槽位三态 = 在册(live) / 空闲栈 / 尚未发放(fresh)。
 *   取槽 = 先复取空闲栈，再领新槽，再复取一次空闲栈；三者皆空 <=> 全部槽位已被
 *   在册项或并发在途的 insert 占用 => E_ARENA_FULL 精确。
 *   空闲栈不是锁：单条 CAS、无阻塞、无优先级反转、不持有期间等待任何东西；
 *   因此"一次只持一把分片锁"的纪律仍然成立（取槽是在分片锁内做的原子操作，
 *   不是第二把锁）。代价：insert/end 各多一条 CAS；高争用下该 CAS 是全局竞争点，
 *   但它不阻塞写者，且只在槽位复用/发放的一次指针交换上竞争。
 *
 * 槽位字段 next 是 lv_atomic_u32：在册时用作桶链链接（只在分片锁内访问），
 *   空闲时用作跨片无锁栈链接（CAS 访问）。两者共用同一字段是安全的：
 *   槽位要么在某条桶链里（被分片锁保护）、要么在空闲栈上（被 CAS 保护），
 *   不存在同时可见于两处的时刻。
 */
#include "kernel/registry.h"
#include "kernel/sync.h"

#include <stdint.h>
#include <string.h>

/* 容量上限：与 D03 §4.2 / 句柄表一致（LZ2_OBJ_MAX_CAP = 0xFFFFF）。
 * 超过上限显式拒绝（返回 NULL），绝不静默截断 —— 截断会让两个活实例共享同一 id。 */
#define LV_REG_MAX_CAPACITY 0xFFFFFu

/* id 承载上限：与 lv_end_record.id[64] 一致，最长 63 字符 + NUL。
 * 超长 id 无法进入 END 记录，故在入口显式拒绝（E_INTERNAL）。 */
#define LV_REG_MAX_ID_LEN 63u

/* 分片数：2^3 = 8（位掩码取模）。取值理由见 audit/report-T2.md §1：
 *   - 必须 2 的幂（位掩码，无除法；哈希低 3 位直接选中分片）；
 *   - 目标工作线程数 4..16：8 片在 8 线程时平均一片一线程，16 线程时才两线程共用；
 *   - 容量上限 0xFFFFF 时每片桶数 = ceil(0xFFFFF/8) 向上取 2 的幂 = 0x20000，
 *     8 * 0x20000 = 0x100000 个桶 = 与改造前单表**完全相同**的 4 MiB 桶内存；
 *     小容量（如 capacity=3）时每片 1 个桶、总 32 B，空片开销可忽略。 */
#define LV_REG_SHARD_BITS  3u
#define LV_REG_SHARD_COUNT (1u << LV_REG_SHARD_BITS)
#define LV_REG_SHARD_MASK  (LV_REG_SHARD_COUNT - 1u)

/* 模块组协议集上限（registry.h：超过 64 条返回 E_ARENA_FULL）。 */
#define LV_MG_MAX_PROTOCOLS 64u

/* ---------- 登记表 ---------- */

typedef struct {
    char          id[LV_REG_MAX_ID_LEN + 1u]; /* id 副本（NUL 结尾）；空闲槽内容无意义 */
    lv_atomic_u32 next;   /* 在册：同桶链下一槽（1-based，0 = 链尾）；
                           * 空闲：跨片无锁空闲栈的链接（1-based，0 = 栈底） */
    uint32_t      type;   /* 类型标签（本层只保证非零，合法性由 schema 层判） */
    uint8_t       state;  /* lv_state 八态 */
    uint8_t       live;   /* 1 = 已登记；0 = 空闲（在空闲栈上或从未使用） */
} lv_reg_slot;

/* 槽位大小必须仍是 76 B：它决定「容量上限 0xFFFFF」在内存侧的代价（B3-a 报告）。
 * lv_atomic_u32 是恰好 4 字节的原子载体（sync.h 的静态断言已保证），布局不变。 */
_Static_assert(sizeof(lv_reg_slot) == 76u,
               "lv_reg_slot 布局变化会改变容量上限的内存代价，须同步报告");

/* 一个分片：自己的桶数组 + 自己的锁。槽数组全局共享（见文件头「容量口径」）。 */
typedef struct {
    lv_mutex *lock;         /* 本片唯一锁；任何持锁路径都不得再取第二把 */
    uint32_t *buckets;      /* 哈希桶：存 1-based 槽索引，0 = 空桶 */
    uint32_t  bucket_count; /* 本片桶数 = 不小于 ceil(capacity/N) 的最小 2 的幂 */
} lv_reg_shard;

struct lv_registry {
    lv_reg_slot   *slots;     /* arena 内槽数组，长度 capacity（跨片共享） */
    lv_reg_shard   shards[LV_REG_SHARD_COUNT];
    uint32_t       capacity;  /* 槽位总数 1..LV_REG_MAX_CAPACITY */
    lv_atomic_u64  free_head; /* 空闲槽无锁栈：低 32 位 = 槽索引+1（0=空栈），
                               * 高 32 位 = 每次 push 递增的 ABA 标签 */
    lv_atomic_u64  fresh;     /* 已发放过的「新槽」数（单调不减，0..capacity） */
    lv_atomic_u32  active;    /* 方案 A：READY/RUNNING 的在册实例数（跨片聚合量） */
};

/* ---------- 模块组 ---------- */

struct lv_module_group {
    lv_arena   *arena;   /* 创建时传入的 arena：只用于 add_protocol 的 id 副本 */
    const char *name;    /* name 的 arena 副本（可为 NULL）；本层无 getter，只为诊断驻留 */
    const char *protocols[LV_MG_MAX_PROTOCOLS]; /* 协议 id 的 arena 副本 = 判定集 */
    uint32_t    n_protocols; /* 协议集基数 0..64 */
};

/* ---------- 哈希与分片映射 ---------- */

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

/* 分片选择：哈希低位。同一 id 的哈希是常量 => 永远同一分片（无跨片锁的前提）。 */
static uint32_t lv_reg_shard_of(uint32_t h)
{
    return h & LV_REG_SHARD_MASK;
}

/* 片内桶选择：必须取「分片位之上」的位。低 LV_REG_SHARD_BITS 位已被分片占用，
 * 若桶索引再用低位，同一分片的全部 id 会落进同一批桶（有效桶数缩小 N 倍）。 */
static uint32_t lv_reg_bucket_of(uint32_t h, uint32_t bucket_count)
{
    return (h >> LV_REG_SHARD_BITS) & (bucket_count - 1u);
}

/* ---------- 跨片空闲槽无锁栈（不是锁：单条 CAS，无阻塞） ---------- */

/* 打包：低 32 位 = 槽索引 + 1（0 表示空栈；索引 <= 0xFFFFE，不会与哨兵撞车）；
 * 高 32 位 = 标签。push 时标签 +1，使「同一槽位在 CAS 窗口内离开又回到栈顶」
 * 无法用同一个 64 位值伪装成功（ABA 防护）。标签 2^32 次 push 后才回绕，
 * 回绕本身只降低防护强度、不破坏正确性（与句柄 epoch 的回绕登记同法）。 */
static uint64_t lv_reg_stack_pack(uint32_t tag, uint32_t idx1)
{
    return ((uint64_t)tag << 32) | (uint64_t)idx1;
}

static uint32_t lv_reg_stack_idx(uint64_t v)
{
    return (uint32_t)(v & 0xFFFFFFFFull);
}

static uint32_t lv_reg_stack_tag(uint64_t v)
{
    return (uint32_t)(v >> 32);
}

/* 弹出一个空闲槽。返回 false 表示此刻栈空（调用方需再试新槽或判满）。
 * 失败（CAS 不匹配）时重读重试：线性化点 = 成功的那条 CAS。 */
static bool lv_reg_slot_pop(lv_registry *r, uint32_t *idx_out)
{
    for (;;) {
        uint64_t head = lv_a64_load(&r->free_head);
        uint32_t idx1 = lv_reg_stack_idx(head);
        uint32_t next1;
        uint64_t desired;

        if (idx1 == 0u) {
            return false; /* 空栈 */
        }
        if (idx1 > r->capacity) {
            return false; /* 内部损坏：fail-closed，不猜修复 */
        }
        next1 = lv_a32_load(&r->slots[idx1 - 1u].next);
        if (next1 > r->capacity) {
            return false; /* 链损坏：同样拒绝，不越界读 */
        }
        desired = lv_reg_stack_pack(lv_reg_stack_tag(head) + 1u, next1);
        if (lv_a64_cas(&r->free_head, head, desired) == head) {
            *idx_out = idx1 - 1u;
            return true;
        }
    }
}

/* 把槽位压回空闲栈。必须在「该槽位已从桶链摘下、且持有分片锁」时调用：
 * 摘下之后别的线程再也找不到它，压栈与「其它线程从栈上弹出并重新初始化」
 * 之间不会出现两个写者同时拥有该槽位的时刻。
 * 注意：push 在分片锁内执行，但栈本身是无锁的 —— 不存在第二把锁。 */
static void lv_reg_slot_push(lv_registry *r, uint32_t idx)
{
    for (;;) {
        uint64_t head = lv_a64_load(&r->free_head);
        uint64_t desired;

        lv_a32_store(&r->slots[idx].next, lv_reg_stack_idx(head));
        desired = lv_reg_stack_pack(lv_reg_stack_tag(head) + 1u, idx + 1u);
        if (lv_a64_cas(&r->free_head, head, desired) == head) {
            return;
        }
    }
}

/* 取一个槽位：空闲栈 -> 新槽游标 -> 再取一次空闲栈。
 *
 * 精确性（为什么"再取一次"是必要的）：若只有前两步，会出现
 *   T1 弹栈看到空 -> T2 end 归还一个槽 -> T1 读新槽游标已满 -> 误报 E_ARENA_FULL。
 * 第三次弹栈把这条窗口关掉：第三次仍空 => 空前一刻/fresh 已满/fresh 单调 =>
 * 此刻每个槽位都已被在册项或在途 insert 占用 => E_ARENA_FULL 正确（在途 insert
 * 已把槽位算作它的保留，线性化点在其弹栈成功处）。
 * 调用方必须已持有分片锁（本函数不改任何分片状态，只动跨片槽位供给）。 */
static bool lv_reg_slot_alloc(lv_registry *r, uint32_t *idx_out)
{
    if (lv_reg_slot_pop(r, idx_out)) {
        return true;
    }
    for (;;) {
        uint64_t cur = lv_a64_load(&r->fresh);

        if (cur >= (uint64_t)r->capacity) {
            break; /* 新槽已发完（单调，不会再变回可发） */
        }
        if (lv_a64_cas(&r->fresh, cur, cur + 1u) == cur) {
            *idx_out = (uint32_t)cur;
            return true;
        }
    }
    return lv_reg_slot_pop(r, idx_out);
}

/* ---------- 桶链查找 / 摘链（全部在对应分片锁内调用） ---------- */

/* 在桶链上按 id 精确查找；找到返回槽指针，未找到返回 NULL。
 * 调用方保证 id 已通过长度检查（< 64），且槽内 id 以 NUL 结尾。 */
static lv_reg_slot *lv_reg_find(lv_registry *r, const lv_reg_shard *sh,
                                const char *id, uint32_t h)
{
    uint32_t i = sh->buckets[lv_reg_bucket_of(h, sh->bucket_count)];

    while (i != 0u) {
        lv_reg_slot *s = &r->slots[i - 1u];

        if (strcmp(s->id, id) == 0) {
            return s;
        }
        i = lv_a32_load(&s->next);
    }
    return NULL;
}

/* 把槽位从桶链摘下（不压空闲栈）。返回 false 表示链上找不到该槽（内部状态损坏），
 * 此时不改任何状态 —— 不猜测修复。调用方持有该槽位所在分片的锁。 */
static bool lv_reg_detach(lv_registry *r, lv_reg_shard *sh, lv_reg_slot *s)
{
    uint32_t h = lv_reg_id_hash(s->id, NULL);
    uint32_t b = lv_reg_bucket_of(h, sh->bucket_count);
    uint32_t target = (uint32_t)(s - r->slots) + 1u;
    uint32_t cur = sh->buckets[b];
    uint32_t prev = 0u;

    while (cur != 0u) {
        lv_reg_slot *cs = &r->slots[cur - 1u];
        uint32_t nxt = lv_a32_load(&cs->next);

        if (cur == target) {
            if (prev == 0u) {
                sh->buckets[b] = nxt;
            } else {
                lv_a32_store(&r->slots[prev - 1u].next, nxt);
            }
            cs->live = 0u;
            lv_a32_store(&cs->next, 0u);
            return true;
        }
        prev = cur;
        cur = nxt;
    }
    return false;
}

/* 可服务态 = READY / RUNNING（registry.h：active_count 的口径）。 */
static bool lv_reg_active_state(uint8_t st)
{
    return st == (uint8_t)ST_READY || st == (uint8_t)ST_RUNNING;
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
    uint32_t per_shard;
    uint32_t bucket_count = 1u;
    uint32_t i;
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
    /* 每片桶数 = 不小于 ceil(capacity/N) 的最小 2 的幂。capacity <= 0xFFFFF 时
     * per_shard <= 0x20000，8 * 0x20000 = 0x100000 个桶 = 4 MiB（与改造前同量级）。 */
    per_shard = (capacity + LV_REG_SHARD_COUNT - 1u) / LV_REG_SHARD_COUNT;
    while (bucket_count < per_shard) {
        bucket_count <<= 1u;
    }
    for (i = 0u; i < LV_REG_SHARD_COUNT; ++i) {
        lv_reg_shard *sh = &r->shards[i];

        sh->buckets = (uint32_t *)lv_arena_alloc(a, (size_t)bucket_count * sizeof(uint32_t),
                                                 _Alignof(uint32_t));
        if (sh->buckets == NULL) {
            return NULL;
        }
        (void)memset(sh->buckets, 0, (size_t)bucket_count * sizeof(uint32_t));
        sh->bucket_count = bucket_count;
        /* 锁从 arena 取：sync.h 没有 destroy —— 锁的寿命 = arena 的寿命，
         * 调用方必须在回收 arena 之前确保没有线程还在用本表（与 T1-a 同一条寿命纪律）。 */
        sh->lock = lv_mutex_create(a);
        if (sh->lock == NULL) {
            return NULL;
        }
    }
    /* 槽数组不做 memset：槽位只有三种状态，未发放(fresh)的槽在被取走前不会被任何
     * 线程读到（不在桶链、不在空闲栈），因此无需预先清零。这使 create(0xFFFFF)
     * 少扫 76 MiB，容量上限的代价只在真正登记时付。 */
    lv_a64_init(&r->free_head, 0u);
    lv_a64_init(&r->fresh, 0u);
    lv_a32_init(&r->active, 0u);
    r->slots = slots;
    r->capacity = capacity;
    return r;
}

lv_err lv_reg_insert(lv_registry *r, const char *id, uint32_t type)
{
    size_t len = 0u;
    uint32_t h;
    uint32_t idx;
    uint32_t sidx;
    uint32_t b;
    lv_reg_shard *sh;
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
    sidx = lv_reg_shard_of(h);
    sh = &r->shards[sidx];

    /* 同一 id 的查找与登记必须在**同一临界区**内完成：拆成两次取锁会让两个线程
     * 都查到"不存在"再各自登记 -> 同一 id 两条登记项（身份被分裂）。
     * 判据 = tests/unit/test_registry.c 的并发同 id 用例与
     *        tests/negative/neg_registry_concurrent_dup_lost_update.c。 */
    lv_mutex_lock(sh->lock);
    if (lv_reg_find(r, sh, id, h) != NULL) {
        /* id 是身份，不是可覆盖的标签：重复登记显式拒绝，绝不静默覆盖状态。 */
        lv_mutex_unlock(sh->lock);
        return E_TYPE_MISMATCH;
    }
    if (!lv_reg_slot_alloc(r, &idx)) {
        lv_mutex_unlock(sh->lock);
        return E_ARENA_FULL; /* 槽位用尽：显式拒绝，绝不静默丢弃登记项 */
    }

    s = &r->slots[idx];
    (void)memcpy(s->id, id, len + 1u);
    s->type = type;
    s->state = (uint8_t)ST_CREATED; /* registry.h：登记后初始状态 ST_CREATED */
    s->live = 1u;
    b = lv_reg_bucket_of(h, sh->bucket_count);
    lv_a32_store(&s->next, sh->buckets[b]);
    sh->buckets[b] = idx + 1u; /* 桶存 1-based 索引，0 = 空桶 */
    lv_mutex_unlock(sh->lock);
    return LV_OK;
}

lv_err lv_reg_lookup(const lv_registry *r, const char *id,
                     lv_state *out_state, uint32_t *out_type)
{
    /* 逻辑 const：拿/放分片锁不改变登记状态，但「读一个分片的槽位」必须与写者互斥，
     * 否则可能读到正在被 insert 初始化的槽位（撕裂的 id/state）。
     * C 语言里把 const 指针转成非 const 用来拿锁是合法且必要的（对象本身不是 const）。 */
    lv_registry *rw = (lv_registry *)r;
    size_t len = 0u;
    uint32_t h;
    lv_reg_shard *sh;
    const lv_reg_slot *s;

    if (r == NULL || id == NULL) {
        return E_INTERNAL;
    }
    h = lv_reg_id_hash(id, &len);
    if (len > LV_REG_MAX_ID_LEN) {
        return E_INTERNAL;
    }
    sh = &rw->shards[lv_reg_shard_of(h)];
    lv_mutex_lock(sh->lock);
    s = lv_reg_find(rw, sh, id, h);
    if (s == NULL) {
        lv_mutex_unlock(sh->lock);
        return E_STALE_HANDLE; /* 未登记：I2 精神 —— 失效只返回码，绝不崩溃 */
    }
    /* 输出指针允许为 NULL（只查其一）；类型以登记表记录为准。
     * 在锁内拷贝到局部量再出锁外写，避免把锁外指针暴露给写者。 */
    if (out_state != NULL) {
        *out_state = (lv_state)s->state;
    }
    if (out_type != NULL) {
        *out_type = s->type;
    }
    lv_mutex_unlock(sh->lock);
    return LV_OK;
}

lv_err lv_reg_transition(lv_registry *r, const char *id, lv_state to)
{
    size_t len = 0u;
    uint32_t h;
    uint32_t sidx;
    lv_reg_shard *sh;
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
    sidx = lv_reg_shard_of(h);
    sh = &r->shards[sidx];

    lv_mutex_lock(sh->lock);
    s = lv_reg_find(r, sh, id, h);
    if (s == NULL) {
        lv_mutex_unlock(sh->lock);
        return E_STALE_HANDLE;
    }
    if ((unsigned)s->state >= (unsigned)ST__COUNT) {
        lv_mutex_unlock(sh->lock);
        return E_INTERNAL; /* 内部状态损坏：不吞、不猜，返回内部错误 */
    }

    verdict = k_lv_trans[s->state][to];
    if (verdict == LV_OK) {
        /* 方案 A：进/出可服务态时在同一临界区内原子加减（见文件头）。
         * 先按原状态算出增量，再改状态；两件事对被锁串行化的操作是同一时刻。 */
        bool was_active = lv_reg_active_state(s->state);
        bool will_active = lv_reg_active_state((uint8_t)to);

        if (was_active && !will_active) {
            (void)lv_a32_sub(&r->active, 1u);
        } else if (!was_active && will_active) {
            (void)lv_a32_add(&r->active, 1u);
        }
        s->state = (uint8_t)to;
    }
    /* 非法转移只返回码：不静默忽略（状态保持原值）、不崩溃。 */
    lv_mutex_unlock(sh->lock);
    return verdict;
}

lv_err lv_reg_end(lv_registry *r, const char *id, lv_end_kind kind, lv_end_record *out)
{
    size_t len = 0u;
    uint32_t h;
    uint32_t sidx;
    lv_reg_shard *sh;
    lv_reg_slot *s;
    uint32_t idx;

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
    sidx = lv_reg_shard_of(h);
    sh = &r->shards[sidx];

    lv_mutex_lock(sh->lock);
    s = lv_reg_find(r, sh, id, h);
    if (s == NULL) {
        lv_mutex_unlock(sh->lock);
        return E_STALE_HANDLE;
    }
    idx = (uint32_t)(s - r->slots);
    /* 先摘链再写 out：内部状态损坏（链上找不到）时返回 E_INTERNAL 且不产出记录。 */
    if (!lv_reg_detach(r, sh, s)) {
        lv_mutex_unlock(sh->lock);
        return E_INTERNAL;
    }

    /* 记录 = 通知（§7.2）。内核只把「该通知什么」交回调用方：
     * 不释放、不转移、不调用任何对象方法 —— 「只通知不执行」由返回记录而不是
     * 执行动作保证，不靠本函数自律。 */
    (void)memcpy(out->id, s->id, len + 1u);
    out->kind = kind;
    out->recoverable = (kind == END_POOL); /* 只有「声明放资源池」的可恢复 */

    /* 可服务实例被 END 删除时同临界区扣减（方案 A）。 */
    if (lv_reg_active_state(s->state)) {
        (void)lv_a32_sub(&r->active, 1u);
    }
    /* 槽位在**记录已拷贝之后**、**仍在锁内**压回跨片空闲栈：
     * 之后任何分片都能复用它（容量口径是全局在册数，不是分片份额）。 */
    lv_reg_slot_push(r, idx);
    lv_mutex_unlock(sh->lock);
    return LV_OK;
}

uint32_t lv_reg_active_count(const lv_registry *r)
{
    if (r == NULL) {
        return 0u;
    }
    /* 方案 A：单条原子 load，无锁、O(1)。返回的是该 load 线性化点上的精确值
     * （不是逐片求和的不同时刻快照），签名保持 const 且不改变并发语义。 */
    return lv_a32_load(&r->active);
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
