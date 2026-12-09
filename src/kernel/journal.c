/* src/kernel/journal.c -- B7-b 日志 + 恢复编排 + 待定清单
 * （规格 §9.1 / §9.2 / §9.5 / §9.7 / §10.4 / §10.7 / §13.0 / §13.1 / §14.6 I-S2）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 本文件只实现 src/kernel/recovery.h 中「日志 + 恢复 + 待定清单」部分；
 * 效果声明六元组 / 2x2 决策表 / 四栏撤销报告属 B7-a（effect.c），不在此文件。
 *
 * ---------------------------------------------------------------------------
 * 核心：日志是索引，不是事实（规格 §9.1）
 * ---------------------------------------------------------------------------
 * 三条要求都落成结构，不是注释：
 *   1. 日志不能判事实 —— lv_recover 把 probe 列为必填：probe == NULL 一律
 *      E_INTERNAL，且本文件的每条恢复路径都要么逐条调用 probe、要么显式报错；
 *      不存在「不调 probe 也返回 LV_OK」的分支（END 豁免见下）。
 *   2. 日志只缩小范围 —— lv_recover 对每条索引条目都调用一次 probe，
 *      不跳过、不缓存、不假设；probe 的返回值是唯一分派依据。
 *   3. 恢复是只读 —— lv_recover 全程 const 读日志：不移动/不删除/不追加条目、
 *      不写日志任何字节、不分配（arena 用量不变）；返回后 lv_journal_count 不变。
 *      裁定 D-020 把这条从「承诺」升级为「校验」：恢复结束后重新读 lv_journal_count，
 *      与开始时的工作集基数 expected 不一致 -> E_INTERNAL（probe 回调改日志必被检出）。
 *
 * 错误返回纪律（裁定 D-019）：错误码与报告是两条信息通路，调用方可能只看其中一条。
 * 因此**任何 return E_* 的分支都不得留下投影为 LEGAL 的报告**：
 *   参数错（日志非空）-> expected=索引数、checked=0 -> PROBLEM（§13.1）；
 *   参数错（日志为空或不可用）-> 记一条 unknown（输入缺失=无法判定）-> UNDECIDABLE；
 *   记账漂移/日志被改 -> 记 failures 后返回 E_INTERNAL -> PROBLEM。
 * 不存在「E_INTERNAL + LEGAL」的组合。
 *
 * 四态分派（§9.2 第 3 步；probe 返回值 -> 报告记账；裁定 D-018）：
 *   OP_DONE        -> passes  （已完成；不动作）
 *   OP_NOT_STARTED -> passes  （未开始；可以执行，执行属调用方）
 *   OP_HALF        -> failures（执行一半 = 还有收尾工作没做，不是通过）
 *   OP_UNKNOWN     -> unknowns（不降格为失败：§13.0「无法判定不得降格」）
 *   闭集外造型      -> unknowns + E_INTERNAL（既不当确定状态，也不降格成失败）
 * 报告判据是「恢复是否完成」：DONE/NOT_STARTED 通过；HALF 是「还有工作没做」，
 * 记 failures —— 否则「5 条 HALF、零 unknown」会投影 LEGAL（宣布恢复完成而实际
 * 有 5 个半成品），正是 §13.10 第 2 类假绿（把非空当空）。收尾策略仍属收尾层
 * （§9.12 finalize），本层只记账、不执行收尾。
 *
 * 记账不变量（§13.1 / I-R1 / I-R3）：
 *   expected = 索引条目数（END 日志见下）；checked = 调过 probe 的条目数；
 *   每条索引恰记一次 -> checked == expected 恒成立（结构性，非约定）；
 *   checked == 0 且 expected > 0 只能由「参数错」路径产生，且此时返回值非 LV_OK，
 *   报告投影为 PROBLEM（lv_report_project 的 §13.1 分支），不会出现假绿。
 *
 * END 豁免（§10.4「恢复定位精准 = 找没有 END 标记的任务」+ 接口头
 * 「有 END 的任务不需要恢复」）：has_end 的日志，工作集为空 -> expected = 0，
 * 不调用 probe，返回 LV_OK（投影 LEGAL）。这不是「拿日志当事实」：
 * END 决定的是「是否需要恢复」这个工作集边界，不是每条操作的实际状态。
 *
 * 待定清单（§9.5 / §9.6 / §9.7）：
 *   唯一来源是 REC_PENDING（不可查且非幂等，2x2 决策表右下角）；
 *   每条必须有 impact（外部处理时要知道影响了什么）；
 *   resolution 只允许三值（RES_UNKNOWN / RES_ROLLED_BACK / RES_COMMITTED）；
 *   回填未知 op_id -> E_STALE_HANDLE；查询未知 op_id -> RES__COUNT 哨兵
 *   （「未找到」不得冒充 RES_UNKNOWN —— 那是外部明确填写的值）。
 *   lv_unresolved_add(u, op_id, impact) 收不到 effect/journal，因此「来源 =
 *   REC_PENDING」无法在 add 时校验；批量重建路径 lv_unresolved_seed(u, j)
 *   补上了这个结构缺口（只注入 policy==REC_PENDING 的条目，按 effect.impact 记），
 *   配套的 lv_journal_effect_at 让「从日志重建」成为可机械执行的操作
 *   （协调者裁决，见 recovery.h 注释与 audit/report-B7b.md）。
 *   END 日志（裁定 D-022）：lv_unresolved_seed 与 lv_recover 必须给出**同一事实** ——
 *   §10.4「有 END 的任务不需要恢复」意味着待定清单也不应重建，故 seed 对 has_end
 *   日志直接返回 LV_OK 且不注入。两个函数对同一份输入给出相反结论（一个说无事可做、
 *   一个注入待定条目）等于制造「同一系统两个真相」。
 *
 * impact 的「缺失」表示：规格未定义取值域。协调者裁定把 0 定为「未声明」哨兵，
 * lv_unresolved_add 与 lv_unresolved_seed 一律拒绝（E_OUT_OF_SCOPE）——
 * 否则「待定条目缺 impact」在 uint32_t 上无法表达、也无法被负例攻击。
 *
 * 日志条目携带效果声明（append 时拷贝，整体快照，含 has_undo_proof /
 * has_compensation 两个处置槽）：append 是效果发生前的登记点
 * （§9.4「未登记即视为不可逆，注册拒绝」/ I0「发生前其处置方式必已登记」），
 * 故 append 调用 lv_effect_validate 作为注册门：处置槽与 boundary 不匹配
 * （界内必须带 undo 证据且不得带 compensation；界外必须带 compensation 且不得带
 * undo 证据，R2 明文的两个字段）返回 E_OUT_OF_SCOPE，参数非法返回
 * E_INTERNAL，条目一律不落。语义唯一：判定只在 B7-a 的 lv_effect_validate，
 * 本文件只做快照保存，不重写判据。
 *
 * ---------------------------------------------------------------------------
 * 多写入者：每写入者子账（规格 §10.5 / D-025 分片所有权）
 * ---------------------------------------------------------------------------
 * 规格 §10.5 采用「B. 每写入者一个子文件」，理由写得很直白：**天然无锁，合并时归并**。
 * 本层没有磁盘（§10.5 的物理子文件与 §10.7 的字节格式属存储层，本层是进程内形态），
 * 因此把这条语义落成**每写入者一个子账**：
 *
 *   <<写入者 = 线程>>（lv_thread_id()）：每个线程首次 append 时以单条原子加法领一张
 *   「写入者票」，票号就是子账下标；此后的条目全部追加到该子账私有的块链上。
 *
 * 由此得到的结构事实（不是注释承诺）：
 *   1. **子账之间没有共享可写状态**：head / tail / blk->used 只由该子账的写入者
 *      线程读写；另一线程即使同时在 append，也只会碰自己的子账。
 *   2. **每个子账的计数只有一个写者**：每子账的 append 只由它的 owner 线程推进计数，
 *      因此不存在「并发读改写丢更新」的形态（写入者 0 的计数落在结构体的旧字段
 *      count 上、用普通 uint32；其余子账在 writers[] 里用原子类型，供归并读在
 *      无在途 append 的前提下读到定义明确的值）。归并读（lv_journal_count）=
 *      逐子账计数求和。
 *      注：原子类型在这里不是「防丢更新」的必需品（单写者不需要 CAS）—— 它防的是
 *      「读者在写者追加期间读到一个撕开的计数」这种未定义行为；本层读契约仍要求
 *      无在途 append（见下），故两种形态在本包里都可判定。
 *   3. **归并顺序确定**：写者子账下标（= 认领顺序）优先、子账内序号次之 ——
 *      即规格 §10.6 排序键去掉「物理时间」后的形状。进程内形态没有物理时间戳
 *      （接口没有时钟源；§10.7 的时间字段属存储层），故本层不伪造时间序；
 *      这条缺口登记在 audit/report-T3.md「未完成」。
 *
 * 并发的读写契约（T2 报告 §9 给 T3 的约束同精神，必须写清）：
 *   - 多个写入者可以**同时** append 同一日志（本包判据：8 线程各 100 条 -> 恰 800）；
 *   - **读接口（count / op_at / effect_at / recover / seed）要求「无在途 append」**：
 *     它们是归并读，不是并发快照。规格 §10.5 的合并发生在「任务结束」时、§10.4 的
 *     恢复发生在没有 END 的任务上，二者天然满足这条前提；本层不发明跨线程快照。
 *   - END 与 append 并发是调用方错误：END 是任务封存事件（§10.4「任务结束 -> 封存」），
 *     必须在所有写入者停止追加之后调用。实现仍做了原子化（ended 是原子标记），
 *     但「检查 ended 与发布条目」不是单条原子操作，故不宣称 END 与 append 可并发。
 *
 * 为什么不引入全局锁（以及唯一保留的独占点）：
 *   - append 的**记账与发布路径无锁**（子账私有块链，写入者之间零共享写）。
 *     等价的退化写法（多写入者共享同一条块链、用普通整数 ++used/++count）会丢条目：
 *     tests/negative/neg_journal_concurrent_lost_entry.c 把它做成可执行反例
 *     （对照组 + 变异体两段，真实现下样例如期失败）。
 *   - **唯一的独占点**是 arena 分配：arena.c:117 的 `a->used = aligned + n` 是
 *     非原子读改写，arena 根本不是线程安全的分配器；而 arena.c 属 D-025 §3 第 8 项
 *     裁定「不变」的共享文件，不在本包写区。因此用一把**分配互斥量**只包住
 *     1~2 次 lv_arena_alloc（不含 effect 校验、不含字符串拷贝、不含条目发布）。
 *     这是分配器能力边界，不是日志语义需要互斥。若协调者批准把 arena 的 bump 改成
 *     原子（改共享文件 + 并发契约），本锁可整段删除 —— 已写进报告「对 T4 的约束」。
 *
 * 写入者子账上限：LV_JOURNAL_MAX_WRITERS = 64（超限 append 返回 E_ARENA_FULL，
 * 与句柄表 / 登记表 / 池的容量口径一致，绝不静默共享子账）。规格 §10.5 未规定
 * 写入者上限，这是进程内固定控制块的代价，登记在报告「未完成」。
 *
 * 零 malloc：唯一分配来源是调用方 arena（标高路径约束 §7.7）；
 * count/op_at/recover/resolve/result 全路径零分配。
 *
 * 错误码发射点：
 *   E_INTERNAL     非法入参（NULL/空串）、闭集外枚举、probe 返回闭集外造型、
 *                  重复的待定 op_id、日志内部块链与 count 不一致（内存损坏）
 *   E_ARENA_FULL   arena 分配失败（append 条目、unresolved 条目）；
 *                  写入者子账用尽（> LV_JOURNAL_MAX_WRITERS 个并发写入者）
 *   E_NOT_READY    END 之后追加索引条目（任务已封存，追加会静默逃过恢复）
 *   E_OUT_OF_SCOPE append 的效果声明违反 R1/R2/R3（处置槽与 boundary 不匹配）；
 *                  待定条目 impact == 0（未声明影响范围）
 *   E_STALE_HANDLE 回填不存在的待定 op_id（回填到不存在的条目）
 */
#include "lv_mps.h"
#include "kernel/recovery.h"
#include "kernel/sync.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ 常量 */

#define LV_JOURNAL_MAGIC   0x4E524A4Cu /* "LJRN" */
#define LV_JOURNAL_CHUNK   64u         /* 每个块容纳的索引条目数（append 摊销 O(1)） */
#define LV_UNRESOLVED_MAGIC 0x4E52554Cu /* "LURN" */

/* 写入者子账上限（§10.5 的 writer-N 用固定控制块承载；超限 append 显式失败）。
 * 64 = 典型工作线程数的上界（D-025 用途是超高频协调，4~16 线程为设计目标），
 * 固定控制块约 2.2 KiB（63 个子账 × 24 B + 64 个 owner 槽 × 8 B）—— 用固定内存
 * 换「追加路径零共享写」。 */
#define LV_JOURNAL_MAX_WRITERS 64u

/* 待定清单容量上限：沿用本仓 arena 表族的 0xFFFFF 口径
 * （句柄表 / 约束集 / 池 / G27 登记）。 */
#define LV_UNRESOLVED_MAX_CAPACITY 0xFFFFFu
#define LV_UNRESOLVED_NIL 0xFFFFFFFFu

/* ------------------------------------------------------------------ 形态 */

/* 一条索引条目：op_id（arena 副本）+ 效果声明快照（append 时的拷贝）。
 * 效果声明必须随条目保存：待定清单要按 2x2 决策表判断来源，日志不能只留 op_id。 */
typedef struct {
    const char *op_id;
    lv_effect   eff;
} lv_jentry;

typedef struct lv_jblock lv_jblock;
struct lv_jblock {
    lv_jblock *next;
    uint32_t   used;                 /* 本块已用条目数（0..LV_JOURNAL_CHUNK） */
    lv_jentry  e[LV_JOURNAL_CHUNK];  /* 只有 [0, used) 被写、被读 */
};

/* 写入者 1..LV_JOURNAL_MAX_WRITERS-1 的子账控制块。
 * 写入者 0 的账本**不在这里**，而是直接用结构体里的旧字段 head/tail/count —— 见下面
 * struct 注释（白盒对抗用例依赖那三个字段）。
 *
 * 归属：认领后不再释放（写入者身份是任务级的，与 §10.5 子文件的寿命一致）。
 * head/tail 只由该子账的 writer 线程读写 —— 「子账之间零共享写」的结构载体。 */
typedef struct {
    lv_jblock    *head;
    lv_jblock    *tail;
    lv_atomic_u32 count;   /* 本子账条目数（原子 RMW） */
} lv_jwriter;

struct lv_journal {
    uint32_t      magic;      /* 最后写：magic 出现即对象完整 */
    lv_arena     *arena;      /* 分配源（非拥有；生命周期由调用方保证） */
    const char   *task_id;    /* arena 副本 */

    /* ---- 写入者 0 的子账：沿用旧字段名与语义（兼容性，不是遗留垃圾）----
     * 为什么单独保留：tests/adversarial/adv_journal_checked_expected.c 以白盒方式
     * include 本文件，直接构造「块链与 count 不一致」的内存损坏（j->count = 3 /
     * j->count = 0 / j->head = NULL），钉住「损坏不得以 LV_OK 放行漂移报告」这条判据。
     * 让写入者 0 的账本长在旧字段上，那组白盒损坏的语义逐字节保持不变；写入者 0 是
     * 单写者子账（只有它自己的 owner 线程写），故 count 用普通 uint32 不会丢更新。 */
    lv_jblock    *head;
    lv_jblock    *tail;
    uint32_t      count;

    lv_jwriter    writers[LV_JOURNAL_MAX_WRITERS - 1u]; /* 写入者 1..N-1 的子账 */
    lv_atomic_u64 owners[LV_JOURNAL_MAX_WRITERS];      /* 各子账认领者线程 id；0 = 未认领 */
    lv_atomic_u64 writers_claimed; /* 已发出票号（1..N）；票号 k -> 子账 k-1 */
    lv_mutex     *alloc_lock;      /* 唯一独占点：只包住 arena bump 分配（见文件头） */
    lv_atomic_u32 ended;           /* 0/1：END 标记（只追加机制的进程内形态） */
};

typedef struct {
    const char   *op_id;      /* arena 副本 */
    uint32_t      impact;     /* 影响范围 id（来自 effect 声明；0 = 未声明，拒绝） */
    lv_resolution resolution; /* 外部回填；初始 RES_UNKNOWN */
} lv_unres_ent;

struct lv_unresolved {
    uint32_t      magic;
    lv_arena     *arena;
    uint32_t      capacity;
    uint32_t      count;
    lv_unres_ent *entries;
};

/* ------------------------------------------------------------------ 自检 */

static bool journal_valid(const lv_journal *j)
{
    return j != NULL && j->magic == LV_JOURNAL_MAGIC;
}

static bool unresolved_valid(const lv_unresolved *u)
{
    return u != NULL && u->magic == LV_UNRESOLVED_MAGIC;
}

/* 已发出的写入者票数（截到子账数组长度）。票号从 1 起，故子账下标 = 票号 - 1。
 * 读取用单条原子 load：并发的认领只会让这个数变大，不会让已发下标失效。 */
static uint32_t journal_claimed(const lv_journal *j)
{
    uint64_t n = lv_a64_load(&j->writers_claimed);

    return (n > (uint64_t)LV_JOURNAL_MAX_WRITERS) ? LV_JOURNAL_MAX_WRITERS : (uint32_t)n;
}

/* 子账访问器：写入者 0 的账本在旧字段上，其余在 writers[] 数组里。
 * 这样「每写入者子账」的同时，adv_journal_checked_expected 的白盒损坏构造仍然有效。 */
static lv_jblock *journal_sub_head(const lv_journal *j, uint32_t w)
{
    return (w == 0u) ? j->head : j->writers[w - 1u].head;
}

static uint32_t journal_sub_count(const lv_journal *j, uint32_t w)
{
    return (w == 0u) ? j->count : lv_a32_load(&j->writers[w - 1u].count);
}

/* 归并读：总条目数 = 逐子账计数求和。
 * 语义边界（与 T2 方案 A 同族）：每个子账的计数在它的写者线程视角是精确的；
 * 跨子账求和不是「同一时刻快照」，但**要求无在途 append** 的调用方（见文件头契约）
 * 得到的是精确值。写入者 0 的计数是普通 uint32（单写者子账，无丢更新）。 */
static uint32_t journal_total(const lv_journal *j)
{
    uint32_t claimed = journal_claimed(j);
    uint32_t total = 0u;
    uint32_t w;

    for (w = 0u; w < claimed; ++w) {
        total += journal_sub_count(j, w);
    }
    return total;
}

/* 取某个子账内的第 i 条（子账内序号）。越界或块链损坏返回 NULL。 */
static const lv_jentry *writer_entry_at(const lv_jblock *head, uint32_t i)
{
    const lv_jblock *b = head;
    uint32_t chunk = i / LV_JOURNAL_CHUNK;

    while (b != NULL && chunk > 0u) {
        b = b->next;
        --chunk;
    }
    if (b == NULL) {
        return NULL; /* 块链长度与 count 不一致：内部损坏 */
    }
    if ((i % LV_JOURNAL_CHUNK) >= b->used) {
        return NULL; /* 同上 */
    }
    return &b->e[i % LV_JOURNAL_CHUNK];
}

/* 取归并后的第 i 条索引条目：归并顺序 =（子账下标 = 认领顺序，子账内序号）。
 * 越界或块链损坏返回 NULL。复杂度 O(子账数 + 本子账块数)，只服务外部观测；
 * lv_recover 自己按子账顺链遍历（O(n)）。 */
static const lv_jentry *journal_entry_at(const lv_journal *j, uint32_t i)
{
    uint32_t claimed = journal_claimed(j);
    uint32_t w;

    if (i >= journal_total(j)) {
        return NULL;
    }
    for (w = 0u; w < claimed; ++w) {
        uint32_t c = journal_sub_count(j, w);

        if (i < c) {
            return writer_entry_at(journal_sub_head(j, w), i);
        }
        i -= c;
    }
    return NULL;
}

/* ------------------------------------------------------------------ 日志 */

lv_journal *lv_journal_open(lv_arena *a, const char *task_id)
{
    lv_journal *j;
    lv_mutex   *lock;
    size_t      n;
    char       *copy;
    uint32_t    w;

    if (a == NULL || task_id == NULL || task_id[0] == '\0') {
        return NULL; /* 无 task_id 的日志无法按任务定位（§10.4） */
    }
    n = strlen(task_id);
    j = (lv_journal *)lv_arena_alloc(a, sizeof *j, _Alignof(lv_journal));
    if (j == NULL) {
        return NULL;
    }
    copy = (char *)lv_arena_alloc(a, n + 1u, 1u);
    if (copy == NULL) {
        return NULL; /* arena 不可回收：调用方整块 reset/destroy（与 constraint.c 同口径） */
    }
    /* 分配互斥量：创建期是单线程，不构成并发路径；分配失败按同一口径返回 NULL
     * （arena 不可回滚，由调用方整块回收）。 */
    lock = lv_mutex_create(a);
    if (lock == NULL) {
        return NULL;
    }
    (void)memcpy(copy, task_id, n + 1u);

    /* 写入者 0 的子账（旧字段）+ 其余子账控制块就地初始化。
     * 用原子 init 而不是 memset（原子类型的表示不由本层发明）。 */
    j->head  = NULL;
    j->tail  = NULL;
    j->count = 0u;
    for (w = 0u; w < LV_JOURNAL_MAX_WRITERS - 1u; ++w) {
        j->writers[w].head = NULL;
        j->writers[w].tail = NULL;
        lv_a32_init(&j->writers[w].count, 0u);
    }
    for (w = 0u; w < LV_JOURNAL_MAX_WRITERS; ++w) {
        lv_a64_init(&j->owners[w], 0u);
    }
    lv_a64_init(&j->writers_claimed, 0u);
    lv_a32_init(&j->ended, 0u);

    j->arena      = a;
    j->task_id    = copy;
    j->alloc_lock = lock;
    j->magic      = LV_JOURNAL_MAGIC; /* 最后写：magic 出现即对象完整（半成品不可观测） */
    return j;
}

/* 解析（必要时认领）调用线程的写入者子账；返回子账下标，未成功返回 -1。
 *
 * 认领协议：票号 = 单条原子加法（lv_a64_add 返回新值）；票号唯一 => 子账下标唯一。
 * 同一线程后续 append 走线性扫描命中自己的 owner（子账数 <= 64，代价可忽略）。
 * 已认领的子账永不释放：写入者身份是任务级的（§10.5 的 writer-N 子文件同寿命）。 */
static int32_t journal_writer_of(lv_journal *j, lv_tid owner)
{
    uint32_t claimed = journal_claimed(j);
    uint32_t w;
    uint64_t ticket;

    for (w = 0u; w < claimed; ++w) {
        if (lv_a64_load(&j->owners[w]) == (uint64_t)owner) {
            return (int32_t)w;
        }
    }
    ticket = lv_a64_add(&j->writers_claimed, 1u);
    if (ticket == 0u || ticket > (uint64_t)LV_JOURNAL_MAX_WRITERS) {
        return -1; /* 票号回绕（实际不可达）/ 写入者子账用尽 */
    }
    lv_a64_store(&j->owners[(uint32_t)(ticket - 1u)], (uint64_t)owner);
    return (int32_t)(ticket - 1u);
}

lv_err lv_journal_append(lv_journal *j, const char *op_id, const lv_effect *e)
{
    lv_jblock **phead;
    lv_jblock **ptail;
    lv_jblock  *blk;
    char       *copy;
    size_t      n;
    lv_err      verr;
    int32_t     wid;
    bool        need_block;

    if (!journal_valid(j) || op_id == NULL || e == NULL) {
        return E_INTERNAL; /* 调用方编程错误：不崩溃、不留半条目 */
    }
    if (op_id[0] == '\0') {
        return E_INTERNAL; /* 空 op_id 无法被 probe 定位（probe 以 op_id 为键） */
    }
    if (lv_a32_load(&j->ended) != 0u) {
        /* 任务已封存：END 之后的追加会静默逃过恢复（恢复定位不看有 END 的任务）。 */
        return E_NOT_READY;
    }

    /* 注册门（§9.4 R1-R3 / I0）：非法效果声明一律不落日志。
     * 参数错（闭集外）-> E_INTERNAL；语义越界（处置槽与 boundary 不匹配：
     * 界内必须带 undo 证据且不得带 compensation，界外必须带 compensation 且不得带
     * undo 证据）-> E_OUT_OF_SCOPE。语义唯一：判定在 B7-a 的 lv_effect_validate，
     * 不在此重写（13130ee 新增的 has_compensation 槽只做快照保存）。 */
    verr = lv_effect_validate(e);
    if (verr != LV_OK) {
        return verr;
    }

    wid = journal_writer_of(j, lv_thread_id());
    if (wid < 0) {
        return E_ARENA_FULL; /* 写入者子账用尽（不静默共享别人的子账） */
    }
    /* 写入者 0 的账本在旧字段上（见结构体注释），其余在 writers[wid-1] 里。 */
    if (wid == 0) {
        phead = &j->head;
        ptail = &j->tail;
    } else {
        phead = &j->writers[(uint32_t)wid - 1u].head;
        ptail = &j->writers[(uint32_t)wid - 1u].tail;
    }
    n = strlen(op_id);

    /* 本子账当前块是否还有空位。tail / blk->used 只有本子账的 writer 线程读写，
     * 故这一步无竞争。 */
    blk = *ptail;
    need_block = (blk == NULL || blk->used >= LV_JOURNAL_CHUNK);

    /* 唯一独占点：arena bump 分配（arena 不是线程安全的，见文件头）。
     * 临界区只含 1~2 次 lv_arena_alloc —— effect 校验、字符串拷贝、块链接、
     * 条目发布全部在锁外，且只碰本写入者私有数据。 */
    lv_mutex_lock(j->alloc_lock);
    if (need_block) {
        blk = (lv_jblock *)lv_arena_alloc(j->arena, sizeof *blk, _Alignof(lv_jblock));
        if (blk == NULL) {
            lv_mutex_unlock(j->alloc_lock);
            return E_ARENA_FULL;
        }
    }
    copy = (char *)lv_arena_alloc(j->arena, n + 1u, 1u);
    lv_mutex_unlock(j->alloc_lock);

    /* 先备块再串：块可复用（串分配失败时留作下一条），串失败即 E_ARENA_FULL。
     * 两者都不会留下「可见条目」—— used 未推进、子账计数未推进。 */
    if (need_block) {
        blk->next = NULL;
        blk->used = 0u;
        if (*ptail != NULL) {
            (*ptail)->next = blk;
        } else {
            *phead = blk;
        }
        *ptail = blk;
    }
    if (copy == NULL) {
        return E_ARENA_FULL;
    }
    (void)memcpy(copy, op_id, n + 1u);

    blk->e[blk->used].op_id = copy;
    blk->e[blk->used].eff   = *e; /* 快照：调用方之后改自己的 effect 不影响日志 */
    ++blk->used;
    if (wid == 0) {
        ++j->count; /* 写入者 0 是单写者子账：只有本线程写这个字段，无丢更新 */
    } else {
        (void)lv_a32_add(&j->writers[(uint32_t)wid - 1u].count, 1u); /* 原子 RMW */
    }
    return LV_OK;
}

lv_err lv_journal_end(lv_journal *j)
{
    if (!journal_valid(j)) {
        return E_INTERNAL;
    }
    /* END 是标记不是条目：不推进 count（§10.4 END 标记与索引条目是两种记录）。
     * 幂等：已 END 再 END 无状态变化（S9.8「清理句柄是 armed 的」同精神），
     * 不返回错误 —— 重复收尾不应制造一次假故障。
     * 原子标记：并发的 has_end/append 读到的是「END 前」或「END 后」，不撕裂；
     * 但 END 与 append 并发仍是调用方错误（见文件头契约）。 */
    lv_a32_store(&j->ended, 1u);
    return LV_OK;
}

bool lv_journal_has_end(const lv_journal *j)
{
    return journal_valid(j) && lv_a32_load(&j->ended) != 0u;
}

uint32_t lv_journal_count(const lv_journal *j)
{
    return journal_valid(j) ? journal_total(j) : 0u;
}

const char *lv_journal_op_at(const lv_journal *j, uint32_t i)
{
    const lv_jentry *en;

    if (!journal_valid(j) || i >= journal_total(j)) {
        return NULL;
    }
    en = journal_entry_at(j, i);
    return en != NULL ? en->op_id : NULL;
}

const lv_effect *lv_journal_effect_at(const lv_journal *j, uint32_t i)
{
    const lv_jentry *en;

    if (!journal_valid(j) || i >= journal_total(j)) {
        return NULL;
    }
    en = journal_entry_at(j, i);
    return en != NULL ? &en->eff : NULL;
}

/* ------------------------------------------------------------------ 恢复 */

lv_err lv_recover(lv_arena *a, const lv_journal *j, lv_probe_fn probe,
                  void *user, lv_report *rpt)
{
    const lv_jblock *b;
    lv_err            err = LV_OK;
    uint32_t          processed = 0u;
    uint32_t          claimed;
    uint32_t          w;

    /* 参数校验。日志不能判事实：没有 probe 就无法完成恢复，一律拒绝。
     * 裁定 D-019：错误返回不得让报告投影为 LEGAL（两条信息通路不得互相矛盾）；
     *   日志可用且非空 -> expected = 索引数、checked = 0 -> 投影 PROBLEM（§13.1）；
     *   日志可用但为空 / 日志不可用 -> 记一条 unknown（输入缺失 = 无法判定，
     *     §13.0 第一条判据）-> 投影 UNDECIDABLE。空日志 + probe==NULL 不再留下
     *     expected=0/checked=0 的 LEGAL 读数（U-2）。 */
    if (a == NULL || !journal_valid(j) || probe == NULL || rpt == NULL) {
        if (rpt != NULL) {
            if (journal_valid(j) && journal_total(j) != 0u) {
                lv_report_init(rpt, journal_total(j));
            } else {
                lv_report_init(rpt, 0u);
                lv_report_unknown(rpt);
            }
        }
        return E_INTERNAL;
    }

    /* END 豁免（§10.4）：有 END 的任务不需要恢复 -> 工作集为空。 */
    if (lv_a32_load(&j->ended) != 0u) {
        lv_report_init(rpt, 0u);
        return LV_OK;
    }

    lv_report_init(rpt, journal_total(j));
    /* 本层零分配：arena 是接口为收尾层保留的分配源，恢复编排本身不取内存。 */

    claimed = journal_claimed(j);
    for (w = 0u; w < claimed; ++w) {
        for (b = journal_sub_head(j, w); b != NULL; b = b->next) {
            uint32_t k;

            for (k = 0u; k < b->used; ++k) {
                const lv_jentry *en = &b->e[k];
                lv_op_state      st;

                /* 待定类别留痕（§9.5 右下角）：只记警告 —— 警告永不改变三态
                 * （§13.0 投影纪律 3），也绝不代替 probe 的事实（仍然照常探测）。 */
                if (lv_effect_policy(&en->eff) == REC_PENDING) {
                    lv_report_warn(rpt);
                }

                /* 每条索引都探一次：不跳过、不假设（日志只缩小范围）。 */
                st = probe(en->op_id, user);
                ++processed;

                switch (st) {
                case OP_DONE:
                case OP_NOT_STARTED:
                    /* 已完成 / 未开始：都是「不需要收尾」的确定状态 -> 通过。 */
                    lv_report_pass(rpt);
                    break;
                case OP_HALF:
                    /* 执行一半：还有收尾工作没做 —— 「还有工作没做」不是通过（D-018）。
                     * 记 failures 而非 passes，否则全 HALF 的日志会投影 LEGAL
                     * （§13.10 第 2 类假绿：把非空当空）。收尾动作本身不在本层。 */
                    lv_report_fail(rpt);
                    break;
                case OP_UNKNOWN:
                    /* 状态不明 -> 上报。不得降格为失败（§13.0）。 */
                    lv_report_unknown(rpt);
                    break;
                case OP_STATE__COUNT:
                default:
                    /* 闭集外造型（只能由非法造型到达）：既不当确定状态，也不当失败，
                     * 记 unknown 保留明细；返回码显式报参数错（不静默）。 */
                    lv_report_unknown(rpt);
                    err = E_INTERNAL;
                    break;
                }
            }
        }
    }

    /* 结构不变量：每条索引恰记一次 -> checked == expected（I-R1/I-R3 的载体）。
     * 正常路径恒成立；块链与 count 不一致（内存损坏，U-3）或 probe 回调改了日志
     * （D-020/U-4）时不成立，此时显式报错，绝不把漂移的报告以 LV_OK 放出去。
     * 判据用**开始时的工作集基数 expected**，不是恢复结束时的归并计数 —— 否则
     * 「probe 里 append 一条」会让 checked 与当前 count 同时变大而互相抵消。 */
    if (rpt->checked != rpt->expected || processed != rpt->expected
        || lv_journal_count(j) != rpt->expected) {
        /* D-019：错误返回前把漂移记成 failures，保证报告投影为 PROBLEM 而不是
         * LEGAL（否则「恢复出错」与「恢复通过」在报告上不可分辨）。 */
        lv_report_fail(rpt);
        err = E_INTERNAL;
    }
    return err;
}

/* ------------------------------------------------------------------ 待定清单 */

static uint32_t unresolved_find(const lv_unresolved *u, const char *op_id)
{
    uint32_t i;

    for (i = 0u; i < u->count; ++i) {
        if (strcmp(u->entries[i].op_id, op_id) == 0) {
            return i;
        }
    }
    return LV_UNRESOLVED_NIL;
}

lv_unresolved *lv_unresolved_create(lv_arena *a, uint32_t capacity)
{
    lv_unresolved *u;
    lv_unres_ent  *entries;

    if (a == NULL) {
        return NULL;
    }
    /* 容量 0 的待定清单无法记录任何条目（空清单用 create(a,1) 不添加得到）；
     * 上限沿用本仓 arena 表族的 0xFFFFF 口径（G27）。 */
    if (capacity == 0u || capacity > LV_UNRESOLVED_MAX_CAPACITY) {
        return NULL;
    }

    u = (lv_unresolved *)lv_arena_alloc(a, sizeof *u, _Alignof(lv_unresolved));
    if (u == NULL) {
        return NULL;
    }
    entries = (lv_unres_ent *)lv_arena_alloc(
        a, (size_t)capacity * sizeof *entries, _Alignof(lv_unres_ent));
    if (entries == NULL) {
        return NULL; /* arena 不可回收；调用方整块 reset/destroy */
    }

    u->magic    = LV_UNRESOLVED_MAGIC; /* 最后写 */
    u->arena    = a;
    u->capacity = capacity;
    u->count    = 0u;
    u->entries  = entries;
    return u;
}

lv_err lv_unresolved_add(lv_unresolved *u, const char *op_id, uint32_t impact)
{
    char   *copy;
    size_t  n;

    if (!unresolved_valid(u) || op_id == NULL || op_id[0] == '\0') {
        return E_INTERNAL;
    }
    /* §9.7：影响范围是待定条目的必填字段（外部处理时要知道影响了什么）。
     * uint32_t 没有其它「缺失」表示，故 0 = 未声明，一律拒绝（协调者裁定
     * 用 E_OUT_OF_SCOPE：这是「声明不完整」的明确越界，不是参数造型错）。 */
    if (impact == 0u) {
        return E_OUT_OF_SCOPE;
    }
    /* op_id 是清单的键：重复添加会重复计数、也会让回填语义分叉。 */
    if (unresolved_find(u, op_id) != LV_UNRESOLVED_NIL) {
        return E_INTERNAL;
    }
    if (u->count >= u->capacity) {
        return E_ARENA_FULL; /* 清单取自 arena：容量耗尽即 arena 额度耗尽（A1/A2 同口径） */
    }

    n = strlen(op_id);
    copy = (char *)lv_arena_alloc(u->arena, n + 1u, 1u);
    if (copy == NULL) {
        return E_ARENA_FULL;
    }
    (void)memcpy(copy, op_id, n + 1u);

    u->entries[u->count].op_id      = copy;
    u->entries[u->count].impact     = impact;
    u->entries[u->count].resolution = RES_UNKNOWN; /* 初始：外部尚未处理 */
    ++u->count;
    return LV_OK;
}

uint32_t lv_unresolved_count(const lv_unresolved *u)
{
    return unresolved_valid(u) ? u->count : 0u;
}

const char *lv_unresolved_op_at(const lv_unresolved *u, uint32_t i)
{
    if (!unresolved_valid(u) || i >= u->count) {
        return NULL;
    }
    return u->entries[i].op_id;
}

uint32_t lv_unresolved_impact_at(const lv_unresolved *u, uint32_t i)
{
    if (!unresolved_valid(u) || i >= u->count) {
        return 0u; /* 无错误通道：0 与「未声明 impact」同哨兵（该哨兵不入清单） */
    }
    return u->entries[i].impact;
}

lv_err lv_unresolved_resolve(lv_unresolved *u, const char *op_id, lv_resolution r)
{
    uint32_t idx;

    if (!unresolved_valid(u) || op_id == NULL || op_id[0] == '\0') {
        return E_INTERNAL;
    }
    /* resolution 只允许三值（§9.7）：闭集外造型（含 RES__COUNT 哨兵）是参数错。 */
    switch (r) {
    case RES_UNKNOWN:
    case RES_ROLLED_BACK:
    case RES_COMMITTED:
        break;
    case RES__COUNT:
    default:
        return E_INTERNAL;
    }

    idx = unresolved_find(u, op_id);
    if (idx == LV_UNRESOLVED_NIL) {
        /* 回填到不存在的条目：句柄失效语义（I2 同族），不创建、不静默忽略。 */
        return E_STALE_HANDLE;
    }
    /* 允许重填（外部处理结果可能先 unknown 后确定）；最后一次写入为准。 */
    u->entries[idx].resolution = r;
    return LV_OK;
}

lv_resolution lv_unresolved_result(const lv_unresolved *u, const char *op_id)
{
    uint32_t idx;

    if (!unresolved_valid(u) || op_id == NULL) {
        return RES__COUNT; /* 无错误通道：返回闭集外哨兵，不冒充三值之一 */
    }
    idx = unresolved_find(u, op_id);
    if (idx == LV_UNRESOLVED_NIL) {
        return RES__COUNT; /* 「未找到」不得冒充 RES_UNKNOWN（那是外部明确填写的值） */
    }
    return u->entries[idx].resolution;
}

/* ------------------------------------------------------------------ 从日志重建待定清单 */

/* 唯一来源 = REC_PENDING（§9.5 决策表右下角；§9.1「待定清单是日志的一部分」）。
 * 只注入 policy == REC_PENDING 的条目，按其 effect.impact 记录；其余三格跳过
 * （跳过是「不属于待定」的确定判定，不是「拿不准所以略过」）。
 * 遇 impact == 0（未声明）返回 E_OUT_OF_SCOPE，且**不静默跳过**——add 失败即返回，
 * 已注入的条目保留（arena 不可回滚；调用方整块 reset/destroy）。
 * 失败码透传：缺 impact -> E_OUT_OF_SCOPE；重复/容量/arena -> 各自码。 */
lv_err lv_unresolved_seed(lv_unresolved *u, const lv_journal *j)
{
    const lv_jblock *b;
    uint32_t         claimed;
    uint32_t         w;

    if (!unresolved_valid(u) || !journal_valid(j)) {
        return E_INTERNAL;
    }
    /* 裁定 D-022：END 日志不需要恢复（§10.4），因此也不应重建待定清单。
     * 必须与 lv_recover 的 END 短路给出**同一事实**：同一份 END 日志，recover 说
     * 「工作集为空」，seed 却注入待定条目，会让外部处理者看到两种互相矛盾的结论。 */
    if (lv_a32_load(&j->ended) != 0u) {
        return LV_OK;
    }
    /* 归并读：与 lv_recover 同一遍历顺序（子账下标 -> 子账内序号），
     * 保证「恢复编排」与「待定清单重建」看到同一个工作集（D-022 的同一事实）。 */
    claimed = journal_claimed(j);
    for (w = 0u; w < claimed; ++w) {
        for (b = journal_sub_head(j, w); b != NULL; b = b->next) {
            uint32_t k;

            for (k = 0u; k < b->used; ++k) {
                const lv_jentry   *en = &b->e[k];
                lv_recovery_policy p = lv_effect_policy(&en->eff);
                lv_err             aerr;

                if (p == REC__COUNT) {
                    return E_INTERNAL; /* 效果声明不可解释（只可能来自内存损坏） */
                }
                if (p != REC_PENDING) {
                    continue; /* 唯一来源：只有右下角（不可查且非幂等）进待定清单 */
                }
                aerr = lv_unresolved_add(u, en->op_id, en->eff.impact);
                if (aerr != LV_OK) {
                    return aerr; /* 含「缺 impact」(0) 的 E_OUT_OF_SCOPE：不静默跳过 */
                }
            }
        }
    }
    return LV_OK;
}

/* ------------------------------------------------------------------ 名称表 */

const char *lv_op_state_name(lv_op_state s)
{
    switch (s) {
    case OP_DONE:        return "OP_DONE";
    case OP_NOT_STARTED: return "OP_NOT_STARTED";
    case OP_HALF:        return "OP_HALF";
    case OP_UNKNOWN:     return "OP_UNKNOWN";
    case OP_STATE__COUNT: break; /* 计数哨兵不是状态：落到哨兵串 */
    }
    /* 闭集外造型（只能由非法造型到达）：稳定哨兵串，非 NULL、不冒名四态之一。 */
    return "INVALID_OP_STATE";
}

/* ------------------------------------------------------------------ 内部符号
 *
 * lv_journal_task_id 不进 recovery.h（接口冻结；B1 先例：非 static 内部符号，
 * 测试以 extern 声明使用，不是 ABI 面，可随时重命名/删除）。
 * 读点用途：把日志身份变成可观测面，用于证明 task_id 是 arena 拷贝而不是别名。
 * （效果声明访问器 lv_journal_effect_at 与批量重建入口 lv_unresolved_seed
 *   已由协调者晋升为接口，见 recovery.h。）
 */

const char *lv_journal_task_id(const lv_journal *j)
{
    return journal_valid(j) ? j->task_id : NULL;
}
