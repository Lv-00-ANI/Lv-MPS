/* lv-MPS 跨进程句柄表 —— 规格 §7.3 [融合-5]
 *
 * 规格判据（§7.3 / §14.2 I2）：
 *   - 句柄形态固定为 {pool_epoch, resource_id, gen, type}；
 *   - 校验：存在 且 epoch 匹配 且 gen 匹配 -> 有效；否则返回 E_STALE_HANDLE，绝不崩溃（I2）；
 *   - remove 后代际递增，旧句柄失效（防 ABA）：同一槽位复用时旧句柄必然失效；
 *   - bump_epoch 使本表全部已有句柄失效（池重启语义，§7.4）；
 *   - 代际级联：父句柄代际递增时，所有派生句柄的代际检查自然失败。
 *     派生句柄与父句柄共享 (resource_id, gen)，只收窄 type —— 这正是规格
 *     “无需新增数据结构”的落地方式；本表不需要父子链接即可让派生的
 *     gen 校验随父槽位的代际递增一起失败。
 *
 * 跨池隔离（第二轮修复，协调者裁决）：
 *   pool_epoch 的唯一意义是区分“池的启动代际”，硬编码成常量等于让该字段失效，
 *   两张表 (resource_id, gen) 相同的句柄会互相接受。因此：
 *     - lv_ht_create 自动分配进程内唯一 epoch（单调计数器，绝不回绕）；
 *     - lv_ht_create_epoch 显式接收 pool_epoch（需要指定值时使用）；
 *     - insert 用【本表】epoch 盖戳，get/remove 必须同时匹配 rid + gen + epoch；
 *     - 两张不同 epoch 的表互不接受对方句柄（跨池碰撞被拒）。
 *   注意：句柄结构里没有“表身份”，所以 epoch 相同的表在字段层面不可区分——
 *   同 epoch 的不同表被定义为“同一个池的两个视图”，互相接受属预期语义；
 *   调用方必须保证“一个 epoch 只对应一个池实例”，否则会把不同资源别名化。
 *
 * 容量上限（D03 §4.2：LZ2_OBJ_MAX_CAP = 0xFFFFF，20 位索引；OBJ-CAP-CEILING / R264 教训）：
 *   resource_id 为 1-based（0 是哨兵），最多 0xFFFFF 个槽位。
 *   超过上限一律显式拒绝：create 返回 NULL、insert 返回 E_ARENA_FULL；
 *   绝不静默截断 —— 截断会让两个活对象共享句柄，过期 unref 会杀错对象。
 *
 * 内存（规格 §7.7）：
 *   槽位数组在创建时一次性从 per-call arena 取得；insert/get/remove/bump_epoch
 *   热路径上零 malloc/free。arena 不归句柄表所有（调用方给，调用方管生命周期）。
 *
 * ============================================================================
 * 并发（D-025 分片所有权模型；T1-b 改造）
 * ============================================================================
 *
 * 1) epoch 计数器：进程级、跨线程共享的**唯一**可变全局状态。
 *    载体是 lv_atomic_u64，分配走 CAS 循环（见 lv_ht_claim_epoch）：
 *      - 线性化点 = 那一条比较-交换；每个成功领取的 epoch 在 CAS 全序中唯一，
 *        因此 8 线程各建 100 张表时 800 个 epoch 两两不同是**精确保证**，
 *        不是“大概率”；
 *      - 到 UINT64_MAX 显式拒绝（返回 NULL），绝不回绕 —— CAS 循环在发号前
 *        先用 lv_ht_next_epoch_from 判耗尽，成功路径只递增不发 MAX；
 *      - 显式 epoch 仍推进计数器（create_epoch / bump_epoch）：CAS 取 max，
 *        保证“之后的自动分配不会撞上任何已显式指定的 epoch”。
 *
 * 2) 句柄表本身：按分片所有权模型**只属于创建它的线程（owner）**，因此不加表锁。
 *    insert / get / remove / bump_epoch / epoch 入口先用 lv_owner_guard 断言；
 *    非 owner 线程一律返回 E_OWNER_MISMATCH(12)，且在拒绝前**不读表内非原子字段**
 *    （不崩溃、不制造数据竞争 —— 与 I2“绝不崩溃”同源）。
 *    为什么这样选（而不是“每表一把锁”）：见 audit/report-T1b.md §5。
 *    一句话：一张表只被一个线程写时，锁只会把热路径变成新的全局争用点；
 *    而跨线程共享一张表在当前接口下**没有消费者**（模型规定跨线程只传消息）。
 *    若将来 T2/T4 需要共享，必须显式加“每表一把锁”的接口/实现变更，不在本层偷加。
 *
 * 3) arena 不是线程安全的：lv_arena_alloc 是普通 bump 分配器（无原子/无锁）。
 *    所以“并发创建表”的正确用法是**每个线程各自的 arena**（模型本来就是
 *    per-call / per-thread arena）。本文件只保证 epoch 发号的并发安全，
 *    不承诺“多个线程共用一个 arena 并发建表”安全（见报告“会破坏的三种情况”②）。
 */
#include "lv_mps.h"
#include "kernel/internal.h"
#include "kernel/sync.h"

#include <stdint.h>
#include <string.h>

/* 20 位索引上限：resource_id 最大 0xFFFFF（1-based） */
#define LV_HT_MAX_CAPACITY 0xFFFFFu

/* 进程级单调计数器：lv_ht_create 自动分配进程内唯一的 pool_epoch。
 * 纪律：计数器一旦推进绝不回退、绝不回绕（回绕会让新表复用旧 epoch，
 *      使旧表句柄复活，直接破坏 I2 的跨池隔离载体）。
 * 字面全局唯一（裁定 ④）：lv_ht_create_epoch(E) 成功后也把计数器推到 E+1，
 *      于是“自动分配的 epoch 与任何曾经显式指定过的 epoch 都不相同”，
 *      只需一个标量、无需已发放 epoch 注册表（无界状态被否决）。
 *      代价：显式指定过的 epoch 及其以下的值不再被自动分配（自动分配本就不保证连续）。
 * 线程假设（T1-b 起，D-025）：多线程内核。本变量是进程级共享状态，
 *      必须用原子载体 + CAS 循环访问；任何“读 -> 改 -> 写”的裸操作都会让
 *      两个线程拿到同一个 epoch（tests/negative/neg_handle_concurrent_plain_epoch.c
 *      与 neg_handle_concurrent_no_cas_retry.c 是它的可执行反例）。
 *      静态初始化在 .data 段完成，不依赖“谁先调用谁初始化”，因此没有初始化竞态。
 * epoch 取值域：自动分配 [1, UINT64_MAX)，0 保留给“未初始化/伪造”句柄
 *      （显式 create_epoch 仍可指定任意值，含 0 与 UINT64_MAX）。 */
static lv_atomic_u64 lv_ht_next_epoch = { 1u };

/* 新槽位初始代际：0 保留给“从未分配”的槽位，便于诊断 */
#define LV_HT_GEN_INIT 1u

/* 空闲链尾部哨兵。合法槽位索引 <= 0xFFFFE，因此 UINT32_MAX 不会与真实索引撞车。 */
#define LV_HT_NIL UINT32_MAX

typedef struct {
    uint32_t gen;       /* 当前代际；remove 后递增，防 ABA */
    uint32_t type;      /* 资源类型标签（闭集六值之一，见 lv_kind） */
    uint32_t next_free; /* 空闲链：下一个空闲槽索引；live 时无意义 */
    uint8_t  live;      /* 1 = 槽位在表；0 = 空闲或退役 */
    uint8_t  retired;   /* 1 = 代际耗尽，永久退役，绝不复用（防 gen 回绕 ABA）；
                         *   校验路径读它区分“已退役”与“从未分配/空闲” */
} lv_ht_slot;

struct lv_handletab {
    lv_ht_slot *slots;      /* arena 内的槽位数组，长度 capacity */
    uint32_t    capacity;   /* 槽位总数，1..LV_HT_MAX_CAPACITY */
    uint32_t    live;       /* 在表资源数（诊断/断言用途） */
    uint32_t    used;       /* 曾被分配过的槽位数（含退役）；首次分配游标 */
    uint32_t    free_head;  /* 空闲链头，LV_HT_NIL 表示空 */
    uint64_t    pool_epoch; /* 池的启动代际；由 create_epoch 给定，bump_epoch 可改 */
    lv_owner_guard owner;   /* 单写者断言：本表归属创建线程（T1-b）
                             *   owner == 0 表示未绑定，check 恒 false（fail-closed） */
};

/* 内部校验结果：对外一律映射为 E_STALE_HANDLE（I2），但内部路径区分失效原因，
 * 使“从未分配 / 已退役 / 池代际不符 / 资源代际不符 / 入参非法”可分别诊断。 */
typedef enum {
    LV_HT_LOOKUP_OK = 0,
    LV_HT_LOOKUP_STALE_ARG,      /* ht 或 h 为 NULL */
    LV_HT_LOOKUP_STALE_BOUNDS,   /* resource_id 为 0 哨兵或超出本表容量 */
    LV_HT_LOOKUP_STALE_ABSENT,   /* 槽位从未分配或当前空闲：对象不存在 */
    LV_HT_LOOKUP_STALE_RETIRED,  /* 槽位代际耗尽、永久退役：对象永不存在 */
    LV_HT_LOOKUP_STALE_EPOCH,    /* 池代际不符：跨池碰撞 / 本表池已重启 */
    LV_HT_LOOKUP_STALE_GEN       /* 资源代际不符：ABA 旧句柄 / 代际级联 */
} lv_ht_lookup_result;

/* ============================================================================
 * epoch 计数器：唯一的跨线程共享状态
 * ============================================================================ */

/* 内部纯函数（不是公共接口，未在 src/lv_mps.h 声明）：给定自动计数器的当前值，
 * 产生本次自动分配可用的 epoch。
 *   - cur < UINT64_MAX：可发放，*out = cur（调用方成功后把计数器置 cur+1）；
 *   - cur == UINT64_MAX：配额耗尽，返回 TRI_PROBLEM 且不写 *out —— 显式拒绝，
 *     绝不回绕（回绕会让新表复用旧 epoch，使旧表句柄复活）。
 * 拆成可注入初值的纯函数，是为了让溢出边界在单测里可直接覆盖：无需构造 2^64 张表，
 * 也不依赖静态计数器符号（该入口被重命名时单测会在编译期响亮失败，而不是静默失效）。
 * 仅测试与 handle.c 内部使用；不属于 ABI/语义接口。 */
lv_tri lv_ht_next_epoch_from(uint64_t cur, uint64_t *out)
{
    if (cur == UINT64_MAX) {
        return TRI_PROBLEM; /* 耗尽：显式拒绝，绝不回绕 */
    }
    if (out != NULL) {
        *out = cur;
    }
    return TRI_LEGAL;
}

/* 从进程级原子计数器领取一个自动分配的 epoch（CAS 循环，无锁）。
 *
 * 语义与单线程版逐字一致：
 *   - 计数器当前值 cur 就是本次发放的 epoch，成功后计数器 = cur + 1；
 *   - cur == UINT64_MAX 时显式拒绝（TRI_PROBLEM），绝不回绕；
 *   - 失败（CAS 被别的线程抢先）就**重读后重试** —— 绝不把失败时读到的旧值
 *     当成本次发放值（那就是“不做 CAS 重试”的变异，见 T1-b 负例 2）。
 *
 * 为什么用 CAS 循环而不是 lv_a64_add：add 是“先加后取/先取后加”的单一原子操作，
 * 无法表达“到 MAX 拒绝且不递增”（add 在 MAX 上会回绕），也无法把纯函数
 * lv_ht_next_epoch_from 的边界判据放进线性化点。CAS 让“判界 + 领号 + 推进”
 * 三段在一条指令里线性化。 */
static lv_tri lv_ht_claim_epoch(uint64_t *out)
{
    for (;;) {
        uint64_t cur = lv_a64_load(&lv_ht_next_epoch);
        uint64_t epoch = 0u;

        if (lv_ht_next_epoch_from(cur, &epoch) != TRI_LEGAL) {
            return TRI_PROBLEM; /* 配额耗尽：显式拒绝，绝不回绕 */
        }
        /* 成功 iff 返回值 == expected（sync.h 的 CAS 契约）。
         * 失败返回的是“当时实际值”，只用于说明为什么失败，不能当发放值。 */
        if (lv_a64_cas(&lv_ht_next_epoch, cur, epoch + 1u) == cur) {
            if (out != NULL) {
                *out = epoch;
            }
            return TRI_LEGAL;
        }
        /* CAS 失败：另一线程已领取 cur（或把计数器推得更远）。重读后重试。 */
    }
}

/* 显式 epoch 的计数器推进（create_epoch / bump_epoch 共用）。
 *
 * 语义与单线程版 “if (counter <= epoch) counter = epoch + 1” 一致：
 *   - epoch == UINT64_MAX：不推进（+1 会溢出；自动分配域 [1, MAX) 不含 MAX）；
 *   - counter > epoch：已越过，不推进（显式回退是调用方意图，计数器只增不减）；
 *   - counter <= epoch：CAS 推进到 epoch + 1。
 * 并发下用 CAS 循环：只能单调向上、绝不回退；两个显式值并发时取较大者推进。
 *
 * 为什么推进要发生在“显式值发布之前”：create_epoch 在构造表之前推进、
 * bump_epoch 在改表之前推进。若先发布再推进，并发的自动分配可能在这段窗口里
 * 领取到同一个 epoch（见 report-T1b §3 的窗口分析）。以“可能留下一个 epoch 洞”
 * 换取“之后开始的自动分配绝不会撞上该显式值”，这个取舍在报告里写清。 */
static void lv_ht_advance_epoch(uint64_t epoch)
{
    if (epoch == UINT64_MAX) {
        return; /* 自动域是 [1, MAX)，与 MAX 不相交；+1 也无定义 */
    }
    for (;;) {
        uint64_t cur = lv_a64_load(&lv_ht_next_epoch);

        if (cur > epoch) {
            return; /* 已越过：无需推进（保持单调，显式回退不倒退计数器） */
        }
        if (lv_a64_cas(&lv_ht_next_epoch, cur, epoch + 1u) == cur) {
            return;
        }
        /* CAS 失败：别的线程同时推进，重读重试（单调性保证收敛：每次重试 cur 不减） */
    }
}

/* ============================================================================
 * 单写者断言
 * ============================================================================ */

/* 本表的 owner 是否是当前线程。false = 跨线程访问，调用方必须拒绝操作。
 *
 * 安全性：lv_owner_check 只原子读 guard 自身，**不读表内其他字段**。
 * 因此“未授权线程”在拒绝之前不会触碰表中被 owner 并发修改的非原子状态，
 * 不会因为断言本身制造数据竞争。 */
static bool lv_ht_owner_ok(const lv_handletab *ht)
{
    return lv_owner_check(&ht->owner);
}

/* ============================================================================
 * 构造与发号
 * ============================================================================ */

/* 在 arena 上分配并初始化一张空表（不设置 pool_epoch、不推进全局计数器）。
 * 调用方负责：写 pool_epoch、必要时推进计数器。
 * 失败路径不触碰全局计数器 -> 保留“失败不推进”的原有语义（单线程时代的判据）。
 * owner 在本函数内绑定：表归属创建线程。 */
static lv_handletab *lv_ht_construct(lv_arena *a, uint32_t capacity)
{
    lv_handletab *ht;
    lv_ht_slot *slots;
    size_t slot_bytes;

    if (a == NULL) {
        return NULL;
    }
    /* 显式拒绝超限容量，绝不静默截断为更小容量（OBJ-CAP-CEILING 反例） */
    if (capacity == 0u || capacity > LV_HT_MAX_CAPACITY) {
        return NULL;
    }

    ht = (lv_handletab *)lv_arena_alloc(a, sizeof(*ht), _Alignof(lv_handletab));
    if (ht == NULL) {
        return NULL;
    }
    slot_bytes = (size_t)capacity * sizeof(*slots);
    slots = (lv_ht_slot *)lv_arena_alloc(a, slot_bytes, _Alignof(lv_ht_slot));
    if (slots == NULL) {
        return NULL; /* arena 不可回收已分配的 ht，由调用方整块 reset/destroy */
    }

    memset(ht, 0, sizeof(*ht));
    memset(slots, 0, slot_bytes);
    ht->slots = slots;
    ht->capacity = capacity;
    ht->live = 0u;
    ht->used = 0u;
    ht->free_head = LV_HT_NIL;
    ht->pool_epoch = 0u; /* 占位；调用方在返回前覆盖 */
    lv_owner_bind(&ht->owner); /* 单写者断言：表属于创建它的线程 */
    return ht;
}

/* 自动 epoch 接口：从进程级原子计数器取号，构造表。
 *
 * 失败路径零配额副作用（保留原有语义）：
 *   - 计数器已到 UINT64_MAX：在分配前就拒绝（不浪费 arena 字节）；
 *   - 参数非法 / arena 不足：构造失败，不领号、不推进计数器。
 * 成功路径的形状是“先构造、后领号”：构造可能失败（arena 不足），此时不消耗配额；
 * 领号用 CAS 循环，并发下每个线程拿到不同值。
 * 极端情形（并发下最后一个 epoch 被别的线程领走）：本次已构造的表作废，
 * arena 是 bump 分配器无法回收这一小段 —— 宁可浪费 arena 字节，也不制造 epoch 空洞。
 * 该情形需要计数器恰好停在 UINT64_MAX 附近，实际不可达；登记在报告“未完成”里。 */
lv_handletab *lv_ht_create(lv_arena *a, uint32_t capacity)
{
    lv_handletab *ht;
    uint64_t epoch = 0u;

    /* 快照检查：配额已耗尽时不分配（快照可能刚被别的线程改写，真正判定在 CAS 里）。
     * 注意这只影响失败路径的副作用，不影响正确性。 */
    if (lv_a64_load(&lv_ht_next_epoch) == UINT64_MAX) {
        return NULL; /* 进程级 epoch 配额耗尽（需 2^64-2 张表才会到达） */
    }

    ht = lv_ht_construct(a, capacity);
    if (ht == NULL) {
        return NULL;
    }
    if (lv_ht_claim_epoch(&epoch) != TRI_LEGAL) {
        return NULL; /* 并发窗口里最后一个号被领走：表作废（见函数注释） */
    }
    ht->pool_epoch = epoch;
    return ht;
}

/* 显式 epoch 接口。语义与单线程版一致，另加并发约束：
 *
 *   1. 入参非法（NULL arena / 容量越界）时**不推进计数器**（保留“失败不推进”）；
 *   2. 构造成功前先把计数器推到 max(counter, epoch+1)（CAS 循环）——
 *      这样之后开始的自动分配不会领取到本显式值；
 *   3. 代价：若第 2 步之后构造失败（仅 arena 不足），计数器已推进 —— 留下一个
 *      epoch 洞（只浪费配额，不产生撞值）。这是显式路径为并发唯一性付的代价，
 *      在报告“降级说明”里登记。
 *
 * 残余竞态（诚实登记）：若另一个线程的自动分配在“本调用推进计数器之前”已经
 * 领到了同一个 epoch，两张表会同 epoch。这与单线程下“先自动分配、后显式复用
 * 同一 epoch”是同一种调用方意图（契约只说“一个 epoch 一个池实例”）；显式值的
 * 选择义务在调用方。推进只保证“本调用返回之后开始的自动分配”不会撞值。 */
lv_handletab *lv_ht_create_epoch(lv_arena *a, uint32_t capacity, uint64_t pool_epoch)
{
    lv_handletab *ht;

    /* 第 1 步：参数校验必须在推进之前，否则失败会消耗配额 */
    if (a == NULL) {
        return NULL;
    }
    if (capacity == 0u || capacity > LV_HT_MAX_CAPACITY) {
        return NULL;
    }

    /* 第 2 步：先占住自动分配域（详见表头/函数注释） */
    lv_ht_advance_epoch(pool_epoch);

    /* 第 3 步：构造（失败则留下配额洞，见函数注释） */
    ht = lv_ht_construct(a, capacity);
    if (ht == NULL) {
        return NULL;
    }
    ht->pool_epoch = pool_epoch; /* 由调用方给定：不同池必须给不同 epoch */
    return ht;
}

/* ============================================================================
 * 表操作（全部先过单写者断言）
 * ============================================================================ */

uint64_t lv_ht_epoch(const lv_handletab *ht)
{
    /* 空指针按 0 返回（0 不分配给自动 epoch；显式 create_epoch 可指定 0，
     * 故 0 只是“未初始化/伪造”的常用值，不承诺一定是非法 epoch），
     * 与 arena_used(NULL)==0 的空入参约定一致。 */
    if (ht == NULL) {
        return 0u;
    }
    /* 单写者断言：owner 可能正在 bump_epoch，跨线程读 pool_epoch 会数据竞争。
     * 拒绝时返回 0（与 NULL 同码），不崩溃。 */
    if (!lv_ht_owner_ok(ht)) {
        return 0u;
    }
    return ht->pool_epoch;
}

/* 三重校验的唯一实现点：存在 且 epoch 匹配 且 gen 匹配。
 * 对空指针、0 号句柄、越界 resource_id 一概不崩溃（I2）。
 * 注意 resource_id 是 uint64_t，先以 64 位无符号比较判界，再转 32 位索引，
 * 绝不做隐式截断（否则 0x1_0000_0001 会截成 1 而误中真实槽位）。
 * 调用方必须先通过 lv_ht_owner_ok：本函数会读表内非原子字段。 */
static lv_ht_lookup_result lv_ht_lookup(lv_handletab *ht, const lv_handle *h,
                                        lv_ht_slot **slot_out)
{
    uint32_t idx;
    lv_ht_slot *s;

    if (slot_out != NULL) {
        *slot_out = NULL;
    }
    if (ht == NULL || h == NULL) {
        return LV_HT_LOOKUP_STALE_ARG;
    }
    if (h->resource_id == 0u || h->resource_id > (uint64_t)ht->capacity) {
        return LV_HT_LOOKUP_STALE_BOUNDS;
    }
    idx = (uint32_t)(h->resource_id - 1u);
    s = &ht->slots[idx];
    if (s->live == 0u) {
        /* 读 retired：区分“曾分配后代际耗尽而退役”与“从未分配/当前空闲”。
         * 两者对外都返回 E_STALE_HANDLE，但内部路径不同（诊断可见）。 */
        return (s->retired != 0u) ? LV_HT_LOOKUP_STALE_RETIRED
                                  : LV_HT_LOOKUP_STALE_ABSENT;
    }
    if (h->pool_epoch != ht->pool_epoch) {
        return LV_HT_LOOKUP_STALE_EPOCH; /* 跨池碰撞 / 本表池已重启 */
    }
    if (h->gen != s->gen) {
        return LV_HT_LOOKUP_STALE_GEN; /* ABA 旧句柄 / 父句柄已失效（代际级联） */
    }
    if (slot_out != NULL) {
        *slot_out = s;
    }
    return LV_HT_LOOKUP_OK;
}

lv_err lv_ht_insert(lv_handletab *ht, uint32_t type, lv_handle *out)
{
    uint32_t idx;
    lv_ht_slot *s;

    if (ht == NULL || out == NULL) {
        return E_INTERNAL; /* 调用方编程错误；不崩溃、不产出半成品句柄 */
    }
    /* 单写者断言：非 owner 线程拒绝，不读表内存（不崩溃） */
    if (!lv_ht_owner_ok(ht)) {
        return E_OWNER_MISMATCH;
    }

    if (ht->free_head != LV_HT_NIL) {
        /* 复用空闲槽：代际已在 remove/bump_epoch 时递增，旧句柄必然失效 */
        idx = ht->free_head;
        s = &ht->slots[idx];
        if (s->retired != 0u) {
            /* 读 retired 的不变式守卫：退役槽绝不进入空闲链。
             * 走到这里说明内部状态被破坏，返回 E_INTERNAL 而不是猜测修复。 */
            return E_INTERNAL;
        }
        ht->free_head = s->next_free;
        s->next_free = LV_HT_NIL;
    } else if (ht->used < ht->capacity) {
        /* 首次使用该槽位 */
        idx = ht->used;
        ht->used += 1u;
        s = &ht->slots[idx];
        s->gen = LV_HT_GEN_INIT;
    } else {
        /* 槽位用尽（含全部退役的情形）：显式拒绝，绝不静默截断索引 */
        return E_ARENA_FULL;
    }

    s->type = type;
    s->live = 1u;
    ht->live += 1u;

    out->pool_epoch = ht->pool_epoch; /* 用本表 epoch 盖戳（跨池隔离的关键） */
    out->resource_id = (uint64_t)idx + 1u; /* 1-based；0 是哨兵 */
    out->gen = s->gen;
    out->type = type;
    return LV_OK;
}

lv_err lv_ht_get(lv_handletab *ht, const lv_handle *h, uint32_t *type_out)
{
    lv_ht_slot *s = NULL;
    lv_ht_lookup_result lr;

    /* 入参错误优先于所有权（只读指针判空，不触碰表内存） */
    if (ht == NULL || h == NULL) {
        return E_STALE_HANDLE;
    }
    /* 单写者断言：跨线程读会与 owner 的写竞争 -> 拒绝（不崩溃） */
    if (!lv_ht_owner_ok(ht)) {
        return E_OWNER_MISMATCH;
    }

    lr = lv_ht_lookup(ht, h, &s);
    /* I2：任何失效只返回 E_STALE_HANDLE，绝不崩溃。内部 lr 区分失效原因，
     * 但对外码唯一（调用方不得依赖具体失效种类）。 */
    switch (lr) {
    case LV_HT_LOOKUP_OK:
        if (type_out != NULL) {
            *type_out = s->type; /* 类型以表内记录为准；句柄里的 type 只是标签 */
        }
        return LV_OK;
    case LV_HT_LOOKUP_STALE_ARG:
    case LV_HT_LOOKUP_STALE_BOUNDS:
    case LV_HT_LOOKUP_STALE_ABSENT:
    case LV_HT_LOOKUP_STALE_RETIRED:
    case LV_HT_LOOKUP_STALE_EPOCH:
    case LV_HT_LOOKUP_STALE_GEN:
        return E_STALE_HANDLE;
    }
    return E_STALE_HANDLE; /* 不可达；防御性返回，保证所有路径有值 */
}

lv_err lv_ht_remove(lv_handletab *ht, const lv_handle *h)
{
    lv_ht_slot *s = NULL;
    lv_ht_lookup_result lr;

    if (ht == NULL || h == NULL) {
        return E_STALE_HANDLE;
    }
    if (!lv_ht_owner_ok(ht)) {
        return E_OWNER_MISMATCH;
    }

    lr = lv_ht_lookup(ht, h, &s);

    /* 旧句柄不得移除新资源：先做三重校验，再动状态（防 ABA / 跨池杀错对象） */
    switch (lr) {
    case LV_HT_LOOKUP_OK:
        break;
    case LV_HT_LOOKUP_STALE_ARG:
    case LV_HT_LOOKUP_STALE_BOUNDS:
    case LV_HT_LOOKUP_STALE_ABSENT:
    case LV_HT_LOOKUP_STALE_RETIRED:
    case LV_HT_LOOKUP_STALE_EPOCH:
    case LV_HT_LOOKUP_STALE_GEN:
        return E_STALE_HANDLE;
    default:
        return E_STALE_HANDLE; /* 不可达；防御性返回 */
    }

    s->live = 0u;
    ht->live -= 1u;

    if (s->gen == UINT32_MAX) {
        /* 32 位代际已耗尽：再复用就回绕到 0，使 2^32 代之前的旧句柄重新有效（ABA）。
         * 因此该槽位永久退役，绝不归还空闲链。实际不可达（需 2^32 次复用）。 */
        s->retired = 1u;
        return LV_OK;
    }
    s->gen += 1u; /* 规格 §7.3：remove 后代际递增；派生句柄随此检查自然失败 */
    s->next_free = ht->free_head;
    ht->free_head = (uint32_t)(s - ht->slots);
    return LV_OK;
}

lv_err lv_ht_bump_epoch(lv_handletab *ht, uint64_t new_epoch)
{
    uint32_t i;

    if (ht == NULL) {
        return E_INTERNAL;
    }
    if (!lv_ht_owner_ok(ht)) {
        return E_OWNER_MISMATCH; /* 池重启是 owner 的写操作，跨线程拒绝 */
    }
    if (new_epoch == ht->pool_epoch) {
        /* 同值无法让任何旧句柄失效；显式拒绝，绝不制造“已作废”的假象 */
        return E_INTERNAL;
    }

    /* 裁定 ④ 的同源补齐（A5 NOTE：bump 也是“向系统引入 epoch 值”的显式路径）：
     * bump 到未来值时推进自动计数器，保证之后的自动分配不与本表新 epoch 撞值。
     * 与 create_epoch 同法：先占号（CAS 循环），再改表 —— 改表是 owner 私有写，
     * 别的线程看不到中间态；而自动分配线程是并发的，必须先占位。
     *   - new_epoch == UINT64_MAX：不推进（防 E+1 溢出），自动域仍为 [1, MAX)；
     *   - new_epoch <= 当前计数器：不推进（回退是调用方意图；未来自动分配已越过它）。
     * 同值 bump 在函数入口已被显式拒绝（E_INTERNAL），不会产生“无效推进”。 */
    lv_ht_advance_epoch(new_epoch);

    /* 池重启语义（§7.4）：本池非元资源全部消失，本表按整池清空重新申请。
     * 每个在表槽位：代际递增 + 归还空闲链，保证即使未来 epoch 数值回绕，
     * 旧句柄也不会因 epoch 数值相同而复活（代际级联的第二道闸）。
     * 只影响本表：其他表（不同池）的 epoch 与槽位保持不变。 */
    for (i = 0u; i < ht->used; ++i) {
        lv_ht_slot *s = &ht->slots[i];

        if (s->live == 0u) {
            continue;
        }
        s->live = 0u;
        ht->live -= 1u;
        if (s->gen == UINT32_MAX) {
            s->retired = 1u;
            continue;
        }
        s->gen += 1u;
        s->next_free = ht->free_head;
        ht->free_head = i;
    }

    ht->pool_epoch = new_epoch;
    return LV_OK;
}
