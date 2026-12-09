/* src/meta/handover.c -- B5-a 交接三阶段（规格 §8.1-§8.5 / §8.9 / §8.11 / §14.3）
 *                       T4：并发化（D-025 多线程内核）+ 不变量的并发版本
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 阶段机（规格三阶段的排空细化；裁定 D-014 引入 DRAINED）：
 *
 *   INIT --drain--> DRAINING --三条记账全为 0--> DRAINED --fence--> FENCED --commit--> COMMITTED
 *     \               \                            \                 \                 (终态)
 *      \               \--abort--> ABORTED <-------\------------------/
 *       \--abort--> ABORTED                       (终态)
 *
 *   INIT    : 新实例已创建，旧实例仍服务；尚未声明排空。
 *   DRAINING: 旧实例停止接新请求；在途请求可继续，**包括写**（§8.2：旧实例继续
 *             服务已绑定的任务，直到排空）。I-G 的触发点还不是这里。
 *   DRAINED : 排空完成：在途归零 + 待写缓冲归零 + 后台任务归零（§8.5）。
 *             从这一刻起 I-G 生效：旧实例不得再发起任何写。
 *   FENCED  : 安全移交点已过；新实例服务，旧实例只读（§8.2 / A.6 #5）。
 *   COMMITTED: 旧实例可销毁（I-F 的解除点）。
 *   ABORTED : 回滚完成；旧实例重新服务，新实例被丢弃（§8.9 B 的逆「卸载 v1」）。
 *
 * DRAINING -> DRAINED 的进入点（本实现的选择，接口没有「声明排空完成」的独立
 * 入口，裁定 D-014 只给条件）：三条记账各自归零时立即进入。触发点恰是能改变
 * 计数的四个入口：drain（声明时若本已归零）、leave（在途减少）、
 * note_pending_write / note_background（缓冲/后台减少到 0）。这不是「一段时间
 * 没写」的猜测 —— 每次转移都由一次显式记账归零触发（§8.5）。
 *
 * ============================ T4：并发模型 ============================
 *
 * D-025 把内核改成多线程；交接对象是「每对象一把锁」的低频对象
 * （audit/concurrency-model.md 第 2 节）。本文件是 handover 的唯一实现点，
 * T4 之后它有两个同步载体：
 *
 *   1) **每对象互斥量 h->mu**（sync.h 的 lv_mutex；begin 时从 arena 分配）
 *      串行化全部**修改入口**（enter / leave / drain / note_pending_write /
 *      note_background / fence / commit / abort / destroy_old）与全部**多字段
 *      观测**（inflight / phase_of / safe_point / state_bytes / snapshot 各读点 /
 *      pending_writes / background_tasks）。
 *      它的作用不是「有锁就行」，而是：把「检查 -> 动作」做成一个不可分割的
 *      临界区。fence 的「读相位 + 读三条记账 + 读逆记录 + 写逆 + 转移」若分处
 *      多个时刻，并发的第二个 fence 会读到同一个 DRAINED+LEGAL 并一起转移
 *      （T3 报告 §8.2 指出的现状）。锁把这段合成一个线性化操作。
 *
 *   2) **I-D 单字原子 h->serving_word**（lv_atomic_u64；两个 32 位服务者标志
 *      打包为一个 64 位字）。这是 I-D 的唯一载体，也是 T4 要求的
 *      「一个线性化点」的落点：
 *
 *        - fence 的 I-D 转移 = 单条 lv_a64_cas(&serving_word, PK(1,0), PK(0,1))；
 *        - abort 的 I-D 逆   = 单条 lv_a64_cas(&serving_word, cur, inv)；
 *        - 观察者 lv_ho_serving / lv_ho_serving_pair = 单条 lv_a64_load。
 *
 *      为什么是「一个线性化点」而不是「两条原子 store」：把 (old,new) 打成一个
 *      64 位字后，合法取值只有 PK(1,0)（旧服务）与 PK(0,1)（新服务）两个点；
 *      中间值 PK(0,0)/PK(1,1) 在实现里没有任何一条写路径会写出来。观察者用
 *      一条 64 位 load 读同一个字，只可能读到 CAS 前或 CAS 后的完整值 ——
 *      「serving=0/2 的窗口」在取值域中不存在，不是「窗口很窄」。
 *
 *      为什么只打包两个服务者标志、不把相位一起打包：phase + old + new = 96 位，
 *      超过 sync.h 的 u64 CAS 上限（T3 §8.7：128 位 CAS 需要扩冻结头，本包
 *      不扩）。I-D 说的是「谁在服务、恰有一个」，只需要 (old,new) 一个字；
 *      相位是编排状态，所有相位读点都持对象锁（见下），因此不参与 I-D 的单字
 *      判据。这条边界写进报告「不变量的并发版本」与「上报协调者」两节。
 *
 * 线性化点（可逐条引用）：
 *   - I-D 的前向转移：fence 里那条成功的 lv_a64_cas（expected=(1,0)）；
 *   - I-D 的回滚转移：abort 里那条成功的 lv_a64_cas（desired=逆记录）；
 *   - 其余状态转移（drain/commit/相位写/记账）：对象锁临界区；临界区互斥使
 *     任何**持锁观测**只能看到「整个临界区之前」或「整个临界区之后」；
 *   - 观察者：lv_ho_serving 单条 64 位 load（无锁、无阻塞、只可能两端）；
 *     其它观测持锁（与所有修改入口互斥，看到一致快照）。
 *
 * 发布次序：fence 在锁内先写逆记录，再做 I-D 的 CAS，最后写 phase=FENCED。
 * 因此一个无锁的 I-D 观察者一旦读到 PK(0,1)，说明该次 fence 的 I-D 转移已经
 * 发生（相位写在同一临界区内随后完成，而相位读者都持锁，只能看到 unlock 后
 * 的完整状态）。abort 同理：先 CAS 恢复 I-D，再写 phase=ABORTED，再验证快照。
 *
 * 三条记账（T3 §8 第 3 条）：old_inflight / new_inflight / pending_writes /
 * background_tasks 改为 lv_atomic_u32，读改写在对象锁内用 lv_a32_add/sub/
 * store/load 完成（无损更新）；safe_point 的「三条一起为 0」判定与 DRAINING->
 * DRAINED 的推进在同一临界区内，因此判定是稳定快照，不存在「读到一条已归零、
 * 另一条还是旧值」的混合读。D-018（HALF 记 failures）等语义不在本层，未受影响。
 *
 * 锁边界（T3 §8 第 4 条，硬纪律）：
 *   - 锁内只调用 sync.h 原语与 libc 纯函数（strcmp/strlen/memcpy/memset）；
 *     **不调用** journal / bridge / host 的任何入口（会形成锁序环，且 journal
 *     读接口要求无在途 append、host 回调是外部代码）。
 *   - 交接日志（若上层要写）必须在**释放 handover 锁之后**、由**同一线程**写：
 *     journal 的归并序是（写入者子账下标, 子账内序号），不是物理时间序；fence
 *     前后两条记录若由不同线程写，归并读会按子账下标排序，读不出时间序。
 *     T4 不新增任何日志调用（本层没有 journal 参数，接口冻结）。
 *
 * 并发契约（写进报告；handover.h 是冻结头，无法在头里补）：
 *   - 所有公开入口都是**逐调用线性化**的；一次调用返回的值对应其线性化点上的
 *     某个合法状态；
 *   - 跨调用的拼接观测（例如先 phase_of 再 serving）**不承诺**是同一时刻快照；
 *     需要一致组合的调用方应使用持锁观测面（本层未在公共头暴露组合观测，见
 *     「上报协调者」）；
 *   - enter/leave 的配对义务不变，且**同一线程**必须配对（记账是对象级计数，
 *     不记录线程身份；跨线程成对 enter/leave 在计数上合法，但排空判定依赖
 *     调用方不漏结算）；
 *   - 对象生命周期 = 调用方 arena 的生命周期。arena reset/destroy 之前必须没有
 *     任何线程在对象上操作或在互斥量上等待（sync.h 没有锁销毁接口，这是调用方
 *     义务，与 T1 的锁对象生命周期契约同源）。
 *
 * 四条不变量与载体（§14.3；并发版本见 audit/report-T4.md「不变量的并发版本」）：
 *   I-D 服务者恰好一个：载体 = 单字原子 serving_word（old/new 两个 32 位标志
 *       打包）。合法值只有 PK(1,0)/PK(0,1)；fence 的 CAS 是唯一前向转移，
 *       abort 的 CAS 是唯一回滚转移。保留两个显式标志（而不是单值 server 字段）
 *       的理由不变：单值表示会让「serving 变 2」结构上不可能，使 I-D 成为
 *       恒真空断言；两个标志让「只取不放」的错误暴露为 serving==2。
 *   I-E 中止后任务状态与开始前一致：受治理状态面 = {old_serving, new_serving,
 *       old_alive}（3 x u32，规范小端字节；服务者两字段从单字原子读点取出）。
 *       begin 时快照（字节 + FNV-1a 64 摘要 + 序列化版本 + 摘要版本）；abort
 *       先 LIFO 执行逆记录（绝不从快照回写 —— 回写会让比对恒真），再以
 *       「当前字节 vs 快照字节」逐字节 + 摘要双重比对；不一致返回 E_INTERNAL，
 *       绝不把失败报成成功。
 *       为什么不含 inflight / pending / background：它们是「真实存在的在途请求、
 *       未刷盘写入、未结束后台执行体」的记账量，不是任务归属状态。abort 把它们
 *       抹回 0 是「清空」反模式：会隐藏真实工作，且之后 leave() 必然失配。
 *       为什么不含 phase：phase 是交接编排状态，abort 的终态就是 ABORTED，本来
 *       就不等于「开始前」。
 *   I-F 提交前旧实例状态不可销毁：destroy_old 只在 COMMITTED 之后允许；其余相位
 *       一律 E_NOT_READY；已销毁再销毁返回 E_DESTROYED。并发下由对象锁串行化
 *       与 commit 的竞争：一次 destroy 的线性化点由锁给出，提交前必被拒。
 *   I-G 旧实例声明排空完成后不得再写：old_write 在 DRAINED / FENCED 返回
 *       E_DRAINING；COMMITTED 起返回 E_DESTROYED（实例已终止：写权永久终止，
 *       不表示内存已释放，见 handover.h 的 E_DESTROYED 语义段）；
 *       INIT / DRAINING / ABORTED 为 LV_OK（排空完成之前旧实例仍是服务者，在途
 *       任务必须能写完才能让排空完成 —— D-014 的裁定）。并发下 old_write 持锁
 *       读相位，因此「排空完成后仍返回 LV_OK」不可达；与 leave 的交错由锁排序。
 *
 * 统一前置约定（handover.h 末尾，v-b5 F1 反例的接口层依据）：lv_ho 的内部状态若
 * 落在闭集之外（内存被破坏），**每个修改入口都必须在做任何事之前返回
 * E_INTERNAL，且不改变对象任何字节**；不得把闭集外相位当成合法相位、更不得
 * 静默改写损坏证据（改写等于把一次可诊断的损坏变成一次成功的假回滚）。
 * T4 之后该约定不变：修改入口先取对象锁，再在锁内做闭集自检；自检失败只
 * 解锁返回，**不改对象任何字节**（锁对象在 arena 上，不在 lv_ho 内）。
 *
 * 安全移交点（§8.5）：三条条件各有自己的记账载体，缺一条不可判：
 *   在途归零   <- lv_ho_enter / lv_ho_leave
 *   无待写缓冲 <- lv_ho_note_pending_write
 *   无后台任务 <- lv_ho_note_background（裁定 D-013）
 * 「后台任务」口径由接口头钉死：计入「可能写受治理状态的异步执行体」，不计入
 * 纯只读后台任务；判据是「是否可能写状态」，不是「是不是异步」。
 *
 * 三态纪律：能确定时必须确定。DRAINING 下任一条记账非零 -> TRI_PROBLEM
 * （明确不安全，不降格成 UNDECIDABLE）；只有相位不对（INIT/FENCED/COMMITTED/
 * ABORTED）或对象不可用才判 TRI_UNDECIDABLE。
 *
 * 零 malloc：唯一分配在 begin（对象 + 互斥量从调用方 arena 取，各一次）；此后
 * 所有路径零分配（锁在 begin 一次取齐；热路径只有原子与 memcpy/strcmp）。
 *
 * 错误码：非法入参（NULL 指针 / 非法 class / 槽位名非法 / 闭集外内部状态）->
 * E_INTERNAL（与 B3 登记表一致）；阶段不符 / 非法 who -> E_NOT_READY（接口注释
 * 明确）；排空完成后的写与记账 -> E_DRAINING；COMMITTED 起 -> E_DESTROYED
 * （实例已终止，写权永久终止，不是「内存已释放」）；arena 不足（对象或互斥量）
 * -> E_ARENA_FULL。
 */

#include "meta/handover.h"

#include "kernel/sync.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ 常量 */

#define LV_HO_MAGIC          0x4C564F48u /* "LVOH" */
#define LV_HO_SLOT_MAX       64u         /* 槽位名缓冲（含 NUL） */
#define LV_HO_SER_VERSION    1u          /* I-E 规范字节的序列化版本 */
#define LV_HO_DIGEST_VERSION 1u          /* I-E 摘要算法版本（FNV-1a 64） */
#define LV_HO_STATE_U32S     3u
#define LV_HO_STATE_BYTES    (LV_HO_STATE_U32S * 4u)

/* I-D 单字原子的位布局：低 32 位 = old_serving，高 32 位 = new_serving。
 * 具体取值只通过 ho_pair_make / ho_pair_split 生成与解析（与宿主字节序无关：
 * 两边都用同一个联合体形态，字节序只影响字内位置，不影响值）。 */
#define LV_HO_PAIR_BYTES 8u

/* ------------------------------------------------------------------ 形态 */

/* I-D 单字原子的本地形态（与 struct lv_ho 里的匿名联合体同布局）。 */
typedef union {
    uint64_t word;
    struct {
        uint32_t old_serving;
        uint32_t new_serving;
    } field;
} ho_pair;

_Static_assert(sizeof(ho_pair) == LV_HO_PAIR_BYTES,
               "ho_pair must be exactly one 64-bit word (I-D single-word carrier)");

struct lv_ho {
    /* 身份与版本（begin 后不变；只读路径无锁） */
    uint32_t magic;
    uint16_t ser_version;
    uint16_t digest_version;
    char     slot[LV_HO_SLOT_MAX];   /* 槽位名（同一槽位只应有一个交接对象） */
    uint32_t cls;                    /* lv_ho_class（原样保存；策略影响见报告） */
    uint32_t phase;                  /* lv_ho_phase；由对象锁保护（相位读点都持锁） */

    /* I-D 载体：两个显式服务者标志打包为**单个 64 位原子字**。
     * 白盒兼容：字段名 old_serving / new_serving 保留（B5-v 白盒用例直接访问；
     * 漂移即编译失败，这是把「需要同步」变成「无法不同步」的既有裁决）。
     * 生产写路径只有 begin 的整字 store 与 fence/abort 的整字 CAS；读路径只有
     * 整字 atomic load。中间值 PK(0,0)/PK(1,1) 没有任何写路径会写出来。 */
    union {
        struct {
            uint32_t old_serving;
            uint32_t new_serving;
        };
        lv_atomic_u64 serving_word;
    };

    /* I-F 载体：旧实例状态是否仍被持有（COMMITTED 后 destroy_old 置 0）。
     * 读点：destroy_old 用它拒绝二次销毁（已销毁 -> E_DESTROYED）。由对象锁保护。 */
    uint32_t old_alive;

    /* 记账量（不属于 I-E 状态面；abort 不清空）。T4 起全部为原子类型：
     * 并发 enter/leave 不会丢更新；safe_point 在锁内读稳定快照。 */
    lv_atomic_u32 old_inflight;
    lv_atomic_u32 new_inflight;
    lv_atomic_u32 pending_writes;        /* 待写缓冲数（绝对值，非增量） */
    lv_atomic_u32 background_tasks;      /* 可能写状态的后台执行体数（绝对值） */

    /* I0 逆记录：fence 的唯一受治理效果（服务者转移）的逆。
     * 每个交接对象最多 fence 一次，故单槽足够；写不进逆则效果不发生。
     * 由对象锁保护（fence 写、abort 读）。 */
    uint32_t inv_valid;
    uint32_t inv_old_serving;
    uint32_t inv_new_serving;

    /* I-E 快照：begin 时的受治理状态（规范字节 + 摘要 + 两个版本）。begin 后不变。 */
    uint32_t snap_len;
    uint16_t snap_ser_version;
    uint16_t snap_digest_version;
    uint64_t snap_digest;
    unsigned char snap[LV_HO_STATE_BYTES];

    /* T4：每对象互斥量。begin 时从 arena 分配并初始化（热路径零分配）。
     * 生命周期 = arena 的生命周期；sync.h 没有锁销毁接口，reset/destroy 之前
     * 必须没有线程在锁上或临界区内（调用方义务）。非递归锁：本文件任何临界区
     * 内都不得再调用公开入口（内部一律用 ho_*_locked 形态）。 */
    lv_mutex *mu;
};

/* 布局自检：匿名联合体的两个服务者字段必须与单字原子严格重叠，否则
 * ho_pair_make/split 与对象内存会漂移（I-D 的单字判据随之失效）。 */
_Static_assert(offsetof(struct lv_ho, old_serving)
                   == offsetof(struct lv_ho, serving_word),
               "I-D word must overlay old_serving");
_Static_assert(offsetof(struct lv_ho, new_serving)
                   == offsetof(struct lv_ho, old_serving) + 4u,
               "I-D word must overlay old_serving/new_serving contiguously");
_Static_assert(_Alignof(struct lv_ho) <= 16u,
               "arena only guarantees alignment closure {1,2,4,8,16}");
/* ------------------------------------------------------------------ 小工具 */

static bool ho_valid(const lv_ho *h)
{
    return h != NULL && h->magic == LV_HO_MAGIC;
}

/* I-D 单字原子的构造/解析（与对象内存同布局；不依赖宿主字节序）。 */
static uint64_t ho_pair_make(uint32_t old_s, uint32_t new_s)
{
    ho_pair p;

    p.field.old_serving = old_s;
    p.field.new_serving = new_s;
    return p.word;
}

static void ho_pair_split(uint64_t word, uint32_t *old_s, uint32_t *new_s)
{
    ho_pair p;

    p.word = word;
    if (old_s != NULL) {
        *old_s = p.field.old_serving;
    }
    if (new_s != NULL) {
        *new_s = p.field.new_serving;
    }
}

/* I-D 观察的唯一读点：**一条** 64 位原子 load。
 * 无锁、无阻塞；返回的 (old,new) 必是某个 CAS 之前或之后的完整值。 */
static uint64_t ho_serving_load(const lv_ho *h)
{
    return lv_a64_load(&h->serving_word);
}

static void ho_serving_read(const lv_ho *h, uint32_t *old_s, uint32_t *new_s)
{
    ho_pair_split(ho_serving_load(h), old_s, new_s);
}

/* I-D 的内部自检：恰有一个服务者（从单字原子读一次，绝不分别读两个字段）。 */
static bool ho_state_consistent(const lv_ho *h)
{
    uint32_t old_s = 0u;
    uint32_t new_s = 0u;

    ho_serving_read(h, &old_s, &new_s);
    return old_s + new_s == 1u;
}

/* 对象锁：非递归。所有临界区内部只调用 ho_*_locked 形态，不重入公开入口。 */
static void ho_lock(const lv_ho *h)
{
    lv_mutex_lock(h->mu);
}

static void ho_unlock(const lv_ho *h)
{
    lv_mutex_unlock(h->mu);
}

/* FNV-1a 64：与 B3-b 的摘要算法同族，但带独立版本号（I-E 要求摘要算法与序列化
 * 版本一并记录；本层不依赖 blocks.h，保持 B5-a 自足）。 */
static uint64_t ho_digest(const unsigned char *data, size_t len)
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

/* 规范字节：逐字段小端写出，不受结构体填充与宿主字节序影响（I-E 要求可逐字节
 * 比较）。字段顺序固定为 old_serving / new_serving / old_alive。
 * 服务者两字段来自**一次** 64 位原子读（不能分别读，否则并发 fence/abort 下
 * 可能拼出 (1,1)/(0,0) 的混合快照 —— 这正是 I-E 的并发失效点）。 */
static void ho_state_canon(const lv_ho *h, unsigned char out[LV_HO_STATE_BYTES])
{
    uint32_t v[LV_HO_STATE_U32S];
    size_t   i;
    size_t   j;

    ho_serving_read(h, &v[0], &v[1]);
    v[2] = h->old_alive;
    for (i = 0u; i < LV_HO_STATE_U32S; ++i) {
        for (j = 0u; j < 4u; ++j) {
            out[i * 4u + j] = (unsigned char)((v[i] >> (8u * j)) & 0xFFu);
        }
    }
}

/* 统一前置约定：所有修改入口在动手之前必须通过本判定（T4 起在对象锁内调用）。
 * 各字段的合法域：phase ∈ [0, HO_PHASE__COUNT)；cls ∈ [0, HO_CLASS__COUNT)；
 * 服务者计数恰好 1；逆记录 0 或（1 且能恢复出一个服务者）；快照头与当前版本
 * 一致且长度正确。任何一条不满足 = 内部状态损坏 -> E_INTERNAL，不改字节。 */
static bool ho_internals_ok(const lv_ho *h)
{
    bool inv_ok;

    if (h->phase >= (uint32_t)HO_PHASE__COUNT) {
        return false;
    }
    if (h->cls >= (uint32_t)HO_CLASS__COUNT) {
        return false;
    }
    if (!ho_state_consistent(h)) {
        return false;
    }
    if (h->inv_valid == 0u) {
        inv_ok = true;
    } else if (h->inv_valid == 1u) {
        inv_ok = (h->inv_old_serving + h->inv_new_serving == 1u);
    } else {
        inv_ok = false;
    }
    if (!inv_ok) {
        return false;
    }
    if (h->snap_len != LV_HO_STATE_BYTES || h->snap_ser_version != h->ser_version
        || h->snap_digest_version != h->digest_version) {
        return false;
    }
    return true;
}

/* I-E 验证：当前受治理状态 vs begin 快照。必须「字节 + 摘要 + 两个版本」全等。
 * 必须在对象锁内调用（读的是被 fence/abort/enter/leave 保护的状态面）。 */
static lv_err ho_verify_snapshot(const lv_ho *h)
{
    unsigned char canon[LV_HO_STATE_BYTES];

    if (h->snap_len != LV_HO_STATE_BYTES || h->snap_ser_version != h->ser_version
        || h->snap_digest_version != h->digest_version) {
        return E_INTERNAL; /* 版本不符：不静默按新版本重算（§8.11/§14.3） */
    }
    ho_state_canon(h, canon);
    if (memcmp(canon, h->snap, LV_HO_STATE_BYTES) != 0) {
        return E_INTERNAL; /* 规范字节不等：I-E 被破坏 */
    }
    if (ho_digest(canon, LV_HO_STATE_BYTES) != h->snap_digest) {
        return E_INTERNAL; /* 摘要不等：字节相同但摘要记录不符 -> 快照被篡改 */
    }
    return LV_OK;
}

/* 三条记账是否全为零（DRAINED 的进入条件，§8.5）。调用者持锁。 */
static bool ho_drain_complete_locked(const lv_ho *h)
{
    return lv_a32_load(&h->old_inflight) == 0u
        && lv_a32_load(&h->new_inflight) == 0u
        && lv_a32_load(&h->pending_writes) == 0u
        && lv_a32_load(&h->background_tasks) == 0u;
}

static uint32_t ho_inflight_locked(const lv_ho *h)
{
    return lv_a32_load(&h->old_inflight) + lv_a32_load(&h->new_inflight);
}

/* DRAINING -> DRAINED：三条记账全为 0 时进入。只在能改变计数的入口之后调用
 * （drain / leave / note_pending_write / note_background），不靠时间推断。
 * T4：与计数变更同一临界区 -> 「三条一起为 0」是稳定快照，不会出现
 * 「读到一条已归零、另一条还是旧值」的混合判定（T3 §8.4 第 3 行）。 */
static void ho_try_finish_drain_locked(lv_ho *h)
{
    if (h->phase == (uint32_t)HO_PHASE_DRAINING && ho_drain_complete_locked(h)) {
        h->phase = (uint32_t)HO_PHASE_DRAINED;
    }
}

/* ------------------------------------------------------------------ 内部前置声明
 *
 * 公开入口先取锁，再调用 ho_*_locked 形态的 static 实现。C 需要先声明后使用，
 * 这里集中声明，避免每个入口各自重复（也提醒：locked 形态只可在持锁时调用，
 * 不得在临界区内再调用公开入口 —— 非递归锁会自死锁）。
 */
static lv_err ho_enter_locked(lv_ho *h, const char *who);
static lv_err ho_leave_locked(lv_ho *h, const char *who);
static lv_err ho_drain_locked(lv_ho *h);
static lv_err ho_old_write_locked(const lv_ho *h);
static lv_tri ho_safe_point_locked(const lv_ho *h);
static lv_err ho_note_pending_write_locked(lv_ho *h, uint32_t n);
static lv_err ho_note_background_locked(lv_ho *h, uint32_t n);
static lv_err ho_fence_locked(lv_ho *h);
static lv_err ho_commit_locked(lv_ho *h);
static lv_err ho_abort_locked(lv_ho *h);
static lv_err ho_destroy_old_locked(lv_ho *h);

/* ------------------------------------------------------------------ 名称表 */

const char *lv_ho_phase_name(lv_ho_phase p)
{
    switch (p) {
    case HO_PHASE_INIT:      return "INIT";
    case HO_PHASE_DRAINING:  return "DRAINING";
    case HO_PHASE_DRAINED:   return "DRAINED";
    case HO_PHASE_FENCED:    return "FENCED";
    case HO_PHASE_COMMITTED: return "COMMITTED";
    case HO_PHASE_ABORTED:   return "ABORTED";
    case HO_PHASE__COUNT:    break;
    }
    return "INVALID_PHASE";
}

const char *lv_ho_class_name(lv_ho_class c)
{
    switch (c) {
    case HO_STATELESS:    return "STATELESS";
    case HO_SERIALIZABLE: return "SERIALIZABLE";
    case HO_REINIT_ONLY:  return "REINIT_ONLY";
    case HO_CLASS__COUNT: break;
    }
    return "INVALID_CLASS";
}

/* ------------------------------------------------------------------ 阶段 1 */

lv_err lv_ho_begin(lv_arena *a, const char *slot, lv_ho_class cls, lv_ho **out)
{
    lv_ho        *h;
    unsigned char canon[LV_HO_STATE_BYTES];
    size_t         n;

    if (out != NULL) {
        *out = NULL; /* 失败时不留下可被误用的旧值 */
    }
    if (a == NULL || slot == NULL || out == NULL) {
        return E_INTERNAL;
    }
    if ((unsigned)cls >= (unsigned)HO_CLASS__COUNT) {
        return E_INTERNAL; /* 闭集外：不猜意图 */
    }
    n = strlen(slot);
    if (n == 0u || n >= (size_t)LV_HO_SLOT_MAX) {
        /* 槽位名的语法与长度上界规格未定义（登记 G-B5a-1）；这里只拒绝空串与
         * 无法进入定长缓冲的超长名，不发明字符集约束。 */
        return E_INTERNAL;
    }

    h = (lv_ho *)lv_arena_alloc(a, sizeof *h, _Alignof(lv_ho));
    if (h == NULL) {
        return E_ARENA_FULL;
    }
    (void)memset(h, 0, sizeof *h);

    h->magic          = LV_HO_MAGIC;
    h->ser_version    = (uint16_t)LV_HO_SER_VERSION;
    h->digest_version = (uint16_t)LV_HO_DIGEST_VERSION;
    (void)memcpy(h->slot, slot, n + 1u);
    h->cls            = (uint32_t)cls;
    h->phase          = (uint32_t)HO_PHASE_INIT;

    /* 开始前：旧实例是唯一服务者且状态被持有；新实例已创建（阶段 1）。
     * I-D 的初值是**一个整字**：PK(1,0)。 */
    lv_a64_init(&h->serving_word, ho_pair_make(1u, 0u));
    h->old_alive = 1u;

    /* 三条记账（原子）：begin 之后所有读改写都在对象锁内。 */
    lv_a32_init(&h->old_inflight, 0u);
    lv_a32_init(&h->new_inflight, 0u);
    lv_a32_init(&h->pending_writes, 0u);
    lv_a32_init(&h->background_tasks, 0u);

    h->inv_valid       = 0u;
    h->inv_old_serving = 0u;
    h->inv_new_serving = 0u;

    /* I-E 快照：必须在任何效果之前取（状态须被快照覆盖，§8.11 细节一）。
     * 对象尚未发布，本线程是唯一写者。 */
    ho_state_canon(h, canon);
    h->snap_len            = (uint32_t)LV_HO_STATE_BYTES;
    h->snap_ser_version    = h->ser_version;
    h->snap_digest_version = h->digest_version;
    h->snap_digest         = ho_digest(canon, LV_HO_STATE_BYTES);
    (void)memcpy(h->snap, canon, LV_HO_STATE_BYTES);

    /* T4：每对象互斥量。唯一分配点（与对象一起在 begin 付清），热路径零分配。
     * 失败只有两种来源（arena 不足 / pthread_mutex_init 失败），都返回闭集里
     * 与容量相关的 E_ARENA_FULL；此时 *out 保持 NULL，对象不被发布。 */
    h->mu = lv_mutex_create(a);
    if (h->mu == NULL) {
        return E_ARENA_FULL;
    }

    *out = h;
    return LV_OK;
}

/* ------------------------------------------------------------------ 请求记账
 *
 * T4：进/出记账在对象锁内完成；计数用 lv_a32_add/sub（原子 RMW），即使将来
 * 有人在锁外误用也不会丢更新（锁内仍然负责 check-then-act 的相位判定）。
 */

lv_err lv_ho_enter(lv_ho *h, const char *who)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    ho_lock(h);
    e = ho_enter_locked(h, who);
    ho_unlock(h);
    return e;
}

static lv_err ho_enter_locked(lv_ho *h, const char *who)
{
    uint32_t old_s = 0u;
    uint32_t new_s = 0u;

    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    if (who == NULL) {
        return E_NOT_READY; /* 接口契约：非法 who（含空指针）-> E_NOT_READY */
    }

    if (strcmp(who, "old") == 0) {
        switch (h->phase) {
        case HO_PHASE_INIT:
        case HO_PHASE_ABORTED:
            /* 旧实例是服务者，可接请求。DRAINING 起不再接受新请求（drain 契约：
             * 「此后旧实例新请求被拒」）；在途请求用 leave 结算，不需要 enter。 */
            ho_serving_read(h, &old_s, &new_s);
            if (old_s != 1u) {
                return E_INTERNAL; /* I-D 内部状态损坏 */
            }
            (void)lv_a32_add(&h->old_inflight, 1u);
            return LV_OK;
        case HO_PHASE_DRAINING:
        case HO_PHASE_DRAINED:
        case HO_PHASE_FENCED:
        case HO_PHASE_COMMITTED:
            return E_NOT_READY;
        case HO_PHASE__COUNT:
            break;
        }
        return E_INTERNAL;
    }

    if (strcmp(who, "new") == 0) {
        switch (h->phase) {
        case HO_PHASE_FENCED:
        case HO_PHASE_COMMITTED:
            ho_serving_read(h, &old_s, &new_s);
            if (new_s != 1u) {
                return E_INTERNAL;
            }
            (void)lv_a32_add(&h->new_inflight, 1u);
            return LV_OK;
        case HO_PHASE_INIT:
        case HO_PHASE_DRAINING:
        case HO_PHASE_DRAINED:
            /* fence 是唯一向前转移点：fence 前新实例不得接请求（I-D）。 */
            return E_NOT_READY;
        case HO_PHASE_ABORTED:
            return E_NOT_READY; /* 新实例已被丢弃 */
        case HO_PHASE__COUNT:
            break;
        }
        return E_INTERNAL;
    }

    /* 接口契约：非法 who 返回 E_NOT_READY。 */
    return E_NOT_READY;
}

lv_err lv_ho_leave(lv_ho *h, const char *who)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    ho_lock(h);
    e = ho_leave_locked(h, who);
    ho_unlock(h);
    return e;
}

static lv_err ho_leave_locked(lv_ho *h, const char *who)
{
    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    if (who == NULL) {
        return E_NOT_READY; /* 接口契约：非法 who（含空指针）-> E_NOT_READY */
    }

    if (strcmp(who, "old") == 0) {
        switch (h->phase) {
        case HO_PHASE_INIT:
        case HO_PHASE_DRAINING:
        case HO_PHASE_ABORTED:
            if (lv_a32_load(&h->old_inflight) == 0u) {
                return E_NOT_READY; /* 无对应的 enter：不静默下溢 */
            }
            (void)lv_a32_sub(&h->old_inflight, 1u);
            /* 最后一个在途请求离开可能就是「排空完成」的时刻 */
            ho_try_finish_drain_locked(h);
            return LV_OK;
        case HO_PHASE_DRAINED:
        case HO_PHASE_FENCED:
        case HO_PHASE_COMMITTED:
            return E_NOT_READY; /* DRAINED 起旧实例在途必为 0 */
        case HO_PHASE__COUNT:
            break;
        }
        return E_INTERNAL;
    }

    if (strcmp(who, "new") == 0) {
        switch (h->phase) {
        case HO_PHASE_FENCED:
        case HO_PHASE_COMMITTED:
        case HO_PHASE_ABORTED:
            /* ABORTED 仍允许 leave("new")：abort 丢弃新实例但不清除其真实在途
             * 请求的记账，调用方须把它们结算到零（清空 = 记账谎报）。 */
            if (lv_a32_load(&h->new_inflight) == 0u) {
                return E_NOT_READY;
            }
            (void)lv_a32_sub(&h->new_inflight, 1u);
            return LV_OK;
        case HO_PHASE_INIT:
        case HO_PHASE_DRAINING:
        case HO_PHASE_DRAINED:
            return E_NOT_READY; /* 新实例还没有接过请求 */
        case HO_PHASE__COUNT:
            break;
        }
        return E_INTERNAL;
    }

    return E_NOT_READY;
}
/* ------------------------------------------------------------------ 阶段 2 */

lv_err lv_ho_drain(lv_ho *h)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    ho_lock(h);
    e = ho_drain_locked(h);
    ho_unlock(h);
    return e;
}

static lv_err ho_drain_locked(lv_ho *h)
{
    uint32_t old_s = 0u;
    uint32_t new_s = 0u;

    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    if (h->phase != (uint32_t)HO_PHASE_INIT) {
        return E_NOT_READY; /* 重复 drain / 已 fence / 终态 */
    }
    ho_serving_read(h, &old_s, &new_s);
    if (old_s + new_s != 1u || old_s != 1u) {
        return E_INTERNAL;
    }
    h->phase = (uint32_t)HO_PHASE_DRAINING;
    /* 声明时若三条记账本已归零，排空立即完成（DRAINED）。 */
    ho_try_finish_drain_locked(h);
    return LV_OK;
}

lv_err lv_ho_old_write(lv_ho *h)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    /* T4：old_write 不写状态，但相位判定必须与 fence/commit/abort 互斥，
     * 否则并发下可能读到「已经 fence 但相位尚未写入」的编排中间态。
     * 锁在这里也是线性化点：返回 LV_OK 的写权判定发生在临界区内。 */
    ho_lock(h);
    e = ho_old_write_locked(h);
    ho_unlock(h);
    return e;
}

static lv_err ho_old_write_locked(const lv_ho *h)
{
    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
        /* I-G 的触发点是「排空完成」，不是「开始排空」：在途任务可能必须在
         * DRAINING 期间写，否则排空永远无法完成（D-014 / §8.2）。 */
        return LV_OK;
    case HO_PHASE_DRAINED:
    case HO_PHASE_FENCED:
        return E_DRAINING; /* I-G：排空完成后不得再写；fence 后只读 */
    case HO_PHASE_COMMITTED:
        /* 提交后实例已终止：写权永久终止（接口头 I-G：COMMITTED 起 ->
         * E_DESTROYED；E_DESTROYED = 终止态，不表示内存已释放）。 */
        return E_DESTROYED;
    case HO_PHASE_ABORTED:
        return LV_OK; /* 回滚后旧实例重新服务，写恢复 */
    case HO_PHASE__COUNT:
        break;
    }
    return E_INTERNAL;
}

lv_tri lv_ho_safe_point(const lv_ho *h)
{
    lv_tri t;

    if (!ho_valid(h)) {
        return TRI_UNDECIDABLE; /* 对象不可用：判不了，不降格 */
    }
    /* T4：持锁读三条记账的稳定快照。锁外读会在 leave/note 交错时读到混合值
     * （「一条已归零、另一条还是旧值」），把 TRI_LEGAL 判早或判晚。 */
    ho_lock(h);
    t = ho_safe_point_locked(h);
    ho_unlock(h);
    return t;
}

static lv_tri ho_safe_point_locked(const lv_ho *h)
{
    if (!ho_internals_ok(h)) {
        return TRI_PROBLEM; /* 内部状态损坏：确定不安全，不能判 LEGAL */
    }
    switch (h->phase) {
    case HO_PHASE_DRAINING:
    case HO_PHASE_DRAINED:
        /* 三条条件各有载体（§8.5）：在途 / 待写缓冲 / 后台任务。任一条非零
         * 就是明确不安全 -> PROBLEM（不降格为 UNDECIDABLE）。 */
        if (lv_a32_load(&h->old_inflight) != 0u
            || lv_a32_load(&h->new_inflight) != 0u) {
            return TRI_PROBLEM;
        }
        if (lv_a32_load(&h->pending_writes) != 0u) {
            return TRI_PROBLEM; /* 延迟写入陷阱 */
        }
        if (lv_a32_load(&h->background_tasks) != 0u) {
            return TRI_PROBLEM; /* 后台写回陷阱（D-013 第三条） */
        }
        return TRI_LEGAL;
    case HO_PHASE_INIT:
    case HO_PHASE_FENCED:
    case HO_PHASE_COMMITTED:
    case HO_PHASE_ABORTED:
        /* 安全移交点只在「已声明排空、未 fence」这个窗口里有意义。 */
        return TRI_UNDECIDABLE;
    case HO_PHASE__COUNT:
        break;
    }
    return TRI_UNDECIDABLE;
}

lv_err lv_ho_note_pending_write(lv_ho *h, uint32_t n)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    ho_lock(h);
    e = ho_note_pending_write_locked(h, n);
    ho_unlock(h);
    return e;
}

static lv_err ho_note_pending_write_locked(lv_ho *h, uint32_t n)
{
    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
        /* 记账 = 当前未完成的待写缓冲数（绝对值）。接口没有「递减/消费」入口，
         * 若解释为增量则「无待写缓冲」不可达，安全移交点将永远判不安全。 */
        lv_a32_store(&h->pending_writes, n);
        ho_try_finish_drain_locked(h);
        return LV_OK;
    case HO_PHASE_DRAINED:
    case HO_PHASE_FENCED:
        /* 已声明排空完成后再报告待写缓冲 = 延迟写入陷阱；拒绝记账，让调用方
         * 看见违规（I-G：排空完成后不得再发起任何写）。 */
        return E_DRAINING;
    case HO_PHASE_ABORTED:
        return E_NOT_READY; /* 交接已中止，不再做安全点判定 */
    case HO_PHASE_COMMITTED:
        return E_DESTROYED; /* 提交后实例已终止：写权永久终止 */
    case HO_PHASE__COUNT:
        break;
    }
    return E_INTERNAL;
}

lv_err lv_ho_note_background(lv_ho *h, uint32_t n)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    ho_lock(h);
    e = ho_note_background_locked(h, n);
    ho_unlock(h);
    return e;
}

static lv_err ho_note_background_locked(lv_ho *h, uint32_t n)
{
    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
        /* 与待写缓冲分开记账（D-013）：两者是不同性质的延迟写危险，合并后
         * 审计无法分辨是哪种。口径见 handover.h 的「后台任务」边界。 */
        lv_a32_store(&h->background_tasks, n);
        ho_try_finish_drain_locked(h);
        return LV_OK;
    case HO_PHASE_DRAINED:
    case HO_PHASE_FENCED:
        /* 排空完成后仍有后台任务 = 安全声明被推翻；拒绝并暴露。 */
        return E_DRAINING;
    case HO_PHASE_COMMITTED:
        return E_DESTROYED; /* 提交后实例已终止：写权永久终止 */
    case HO_PHASE_ABORTED:
        return E_NOT_READY;
    case HO_PHASE__COUNT:
        break;
    }
    return E_INTERNAL;
}

/* ------------------------------------------------------------------ fence */

lv_err lv_ho_fence(lv_ho *h)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    ho_lock(h);
    e = ho_fence_locked(h);
    ho_unlock(h);
    return e;
}

/* fence 的临界区（持锁执行）。
 *
 * 线性化点：函数内那条**成功的 64 位 CAS**
 *   lv_a64_cas(&serving_word, PK(1,0), PK(0,1))
 * 它是 I-D 的唯一前向转移，也是「serving=1 且归 old」->「serving=1 且归 new」
 * 的单条指令。所有观察者用单条 64 位 load 读同一个字，因此只可能看到 CAS 前或
 * CAS 后的完整值（T3 §8.2 判据；T4 派单第 1 条）。
 *
 * 为什么并发的第二个 fence 不能「也成功」：它必须先拿对象锁，等第一个 fence
 * 的整个临界区结束；拿锁后读到的相位已经是 FENCED -> E_NOT_READY。锁把
 * 「safe_point 检查 + 逆记录 + 转移」合成一个不可分割的检查-动作。 */
static lv_err ho_fence_locked(lv_ho *h)
{
    uint32_t      old_s = 0u;
    uint32_t      new_s = 0u;
    uint32_t      prev_inv_valid;
    uint32_t      prev_inv_old;
    uint32_t      prev_inv_new;
    uint64_t      expected;
    uint64_t      observed;

    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    /* fence 只能从「已声明排空、未 fence」进入（DRAINING/DRAINED）。正常路径
     * 上三条记账归零时已自动进入 DRAINED；这里仍接受 DRAINING + LEGAL，
     * 以免记账归零与相位推进之间的边角让交接卡死。 */
    if (h->phase != (uint32_t)HO_PHASE_DRAINING
        && h->phase != (uint32_t)HO_PHASE_DRAINED) {
        return E_NOT_READY;
    }
    if (ho_safe_point_locked(h) != TRI_LEGAL) {
        return E_NOT_READY; /* 任一条记账非零：明确不安全，拒绝 */
    }
    ho_serving_read(h, &old_s, &new_s);
    if (old_s + new_s != 1u || old_s != 1u) {
        return E_INTERNAL;
    }
    if (h->inv_valid != 0u) {
        return E_INTERNAL; /* 逆记录只允许一次：状态机不允许二次 fence */
    }

    /* I0：效果发生前先登记逆（切回原服务者）。写不进逆则效果不发生。
     * 保存旧值是为了 CAS 失败时能**零字节变更**地返回（持锁下唯一写者，
     * CAS 失败只在锁被破坏/内存损坏时可达）。 */
    prev_inv_valid = h->inv_valid;
    prev_inv_old   = h->inv_old_serving;
    prev_inv_new   = h->inv_new_serving;
    h->inv_old_serving = old_s;
    h->inv_new_serving = new_s;
    h->inv_valid       = 1u;

    /* 唯一向前转移点：**一条** 64 位 CAS，不是两条相邻赋值。
     * 期望值 PK(1,0) 已在上面复核；目标值 PK(0,1)。中间值不存在。 */
    expected = ho_pair_make(1u, 0u);
    observed = lv_a64_cas(&h->serving_word, expected, ho_pair_make(0u, 1u));
    if (observed != expected) {
        /* 持锁下不可达；恢复逆记录后失败返回，保持「失败零字节变更」。 */
        h->inv_valid       = prev_inv_valid;
        h->inv_old_serving = prev_inv_old;
        h->inv_new_serving = prev_inv_new;
        return E_INTERNAL;
    }

    /* I-D 转移完成后才写相位；相位读点都持锁，因此外部只能看到完整的
     * 「FENCED + 新服务者」或完整的「DRAINED + 旧服务者」。 */
    h->phase = (uint32_t)HO_PHASE_FENCED;
    return LV_OK;
}
/* ------------------------------------------------------------------ 阶段 3 */

lv_err lv_ho_commit(lv_ho *h)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    ho_lock(h);
    e = ho_commit_locked(h);
    ho_unlock(h);
    return e;
}

static lv_err ho_commit_locked(lv_ho *h)
{
    uint32_t old_s = 0u;
    uint32_t new_s = 0u;

    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    if (h->phase != (uint32_t)HO_PHASE_FENCED) {
        return E_NOT_READY;
    }
    ho_serving_read(h, &old_s, &new_s);
    if (new_s != 1u || old_s != 0u) {
        return E_INTERNAL; /* I-D：提交时新实例必须恰在服务 */
    }
    h->phase = (uint32_t)HO_PHASE_COMMITTED;
    return LV_OK;
}

lv_err lv_ho_abort(lv_ho *h)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    ho_lock(h);
    e = ho_abort_locked(h);
    ho_unlock(h);
    return e;
}

/* abort 的临界区（持锁执行）。
 *
 * I-D 的并发版本：切回原服务者也必须是**一条** CAS。
 *   lv_a64_cas(&serving_word, cur, PK(inv_old, inv_new))
 * 旧实现是 old_serving = inv_old; new_serving = inv_new; 两条赋值，并发观察者
 * 可以在两条之间看到 (1,1)（serving=2，T3 §8.1 指出的现状）。打包成单字后，
 * 前值 PK(0,1) -> 后值 PK(1,0) 是一条指令，观察者只可能读到两端。 */
static lv_err ho_abort_locked(lv_ho *h)
{
    lv_err   err;
    uint64_t cur;
    uint64_t want;
    uint64_t observed;

    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
    case HO_PHASE_DRAINED:
    case HO_PHASE_FENCED:
        break; /* 未提交阶段均可中止 */
    case HO_PHASE_COMMITTED:
        return E_NOT_READY; /* 已提交：旧实例状态已可销毁，回滚点已过 */
    case HO_PHASE_ABORTED:
        return E_NOT_READY; /* 已中止，不再重复执行逆 */
    case HO_PHASE__COUNT:
        return E_INTERNAL;
    }

    /* 1) LIFO 执行逆记录：把服务者切回原服务者（§8.9 E 步的逆）。
     *    绝不从快照回写 —— 回写会让 I-E 比对恒真。
     *    T4：单条 CAS 完成 (old,new) 的整字回滚。 */
    if (h->inv_valid != 0u) {
        cur  = ho_serving_load(h);
        want = ho_pair_make(h->inv_old_serving, h->inv_new_serving);
        observed = lv_a64_cas(&h->serving_word, cur, want);
        if (observed != cur) {
            /* 持锁下不可达（唯一写者）；不动任何字节地失败。 */
            return E_INTERNAL;
        }
        h->inv_valid = 0u;
    }
    /* 2) 丢弃新实例（§8.9 B 的逆「卸载 v1」）：以 ABORTED 相位表示 ——
     *    enter("new") 从此被拒。旧实例状态保持不变（I-F）。
     *    在途/待写/后台记账不在此清除：它们描述真实存在的请求与执行体。 */
    h->phase = (uint32_t)HO_PHASE_ABORTED;

    /* 3) I-E 验证（状态须被快照覆盖；字节 + 摘要 + 版本）。 */
    err = ho_verify_snapshot(h);
    if (err != LV_OK) {
        return err; /* E_INTERNAL：不把回滚失败报成成功 */
    }
    return LV_OK;
}

lv_err lv_ho_destroy_old(lv_ho *h)
{
    lv_err e;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    /* T4：与 commit 竞争由对象锁串行化。一次 destroy 的线性化点在临界区内：
     * 提交前到达的 destroy 必被相位门拒绝（I-F）；提交后到达的才可能成功。 */
    ho_lock(h);
    e = ho_destroy_old_locked(h);
    ho_unlock(h);
    return e;
}

static lv_err ho_destroy_old_locked(lv_ho *h)
{
    if (!ho_internals_ok(h)) {
        return E_INTERNAL; /* 内部状态损坏：先拒绝且不碰任何字节 */
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
    case HO_PHASE_DRAINED:
    case HO_PHASE_FENCED:
    case HO_PHASE_ABORTED:
        /* I-F：提交前旧实例的状态不可被销毁（含中止后：旧实例重新服务）。 */
        return E_NOT_READY;
    case HO_PHASE_COMMITTED:
        if (h->old_alive == 0u) {
            return E_DESTROYED; /* 已销毁：不假装又销毁一次 */
        }
        h->old_alive = 0u;
        return LV_OK;
    case HO_PHASE__COUNT:
        break;
    }
    return E_INTERNAL;
}

/* ------------------------------------------------------------------ 观测 */

uint32_t lv_ho_inflight(const lv_ho *h)
{
    uint32_t n;

    if (!ho_valid(h)) {
        return 0u;
    }
    /* T4：持锁读两本账的稳定快照（两本账之和；锁外分别读会得到混合时刻）。 */
    ho_lock(h);
    n = ho_inflight_locked(h);
    ho_unlock(h);
    /* 不夹逼：若内部记账损坏，返回值必须暴露它而不是被掩盖。 */
    return n;
}

uint32_t lv_ho_serving(const lv_ho *h)
{
    uint32_t old_s = 0u;
    uint32_t new_s = 0u;

    if (!ho_valid(h)) {
        return 0u;
    }
    /* I-D 的**无锁观察点**：一条 64 位原子 load，再求和。
     * 合法对象恒为 1；若实现有 bug 出现 2（或损坏状态为 0/2/3），这里必须
     * 如实返回，不得夹逼成 1 —— 夹逼会把 I-D 的攻击面藏起来。
     * 并发 fence/abort 下，本函数只会返回 CAS 前（归 old）或 CAS 后（归 new）
     * 的完整值；不存在 serving=0 的中间窗口。 */
    ho_serving_read(h, &old_s, &new_s);
    return old_s + new_s;
}

lv_ho_phase lv_ho_phase_of(const lv_ho *h)
{
    lv_ho_phase p;

    if (!ho_valid(h)) {
        return HO_PHASE__COUNT; /* 非法对象：返回闭集外哨兵，不冒名某个相位 */
    }
    /* 相位由对象锁保护；持锁读 -> 与 fence/abort/commit 的相位写互斥。 */
    ho_lock(h);
    switch (h->phase) {
    case (uint32_t)HO_PHASE_INIT:
    case (uint32_t)HO_PHASE_DRAINING:
    case (uint32_t)HO_PHASE_DRAINED:
    case (uint32_t)HO_PHASE_FENCED:
    case (uint32_t)HO_PHASE_COMMITTED:
    case (uint32_t)HO_PHASE_ABORTED:
        p = (lv_ho_phase)h->phase;
        break;
    default:
        p = HO_PHASE__COUNT; /* 内部状态损坏 */
        break;
    }
    ho_unlock(h);
    return p;
}

lv_ho_class lv_ho_class_of(const lv_ho *h)
{
    /* cls 在 begin 后不变（身份字段，无需加锁；锁只保护可变状态面）。 */
    if (!ho_valid(h) || h->cls >= (uint32_t)HO_CLASS__COUNT) {
        return (lv_ho_class)HO_CLASS__COUNT; /* 非法对象：闭集外哨兵，不冒名某策略 */
    }
    return (lv_ho_class)h->cls;
}

/* ------------------------------------------------------------------ 内部诊断面
 *
 * 除 lv_ho_class_of（已进 handover.h 的观测面）外，以下 9 个符号不进
 * handover.h（接口冻结）；B1 先例：非 static 内部符号，测试以 extern 声明
 * 使用，不是 ABI 面，可随时重命名/删除。用于把 I-E 的「规范字节等价」变成
 * 可执行判据（对比 begin 快照 vs abort 后状态），以及验证快照覆盖与版本记录、
 * 三条记账与槽位名的可观测性。
 *
 * T4 新增第 9 个：lv_ho_serving_pair —— I-D 的**无锁单次读**诊断点。
 * 公共头只有 lv_ho_serving（和），没有「谁在服务」的观察面；并发测试要证明
 * 「观察者只读到两个合法组合」，必须能一次读到 (old,new) 的组合。该函数内部
 * 是**一条** 64 位 load（ho_serving_load），因此它的返回值就是某个 CAS 前后的
 * 完整值，不是两次独立读的拼接。
 */

size_t lv_ho_state_bytes(const lv_ho *h, unsigned char *buf, size_t cap)
{
    unsigned char canon[LV_HO_STATE_BYTES];

    if (!ho_valid(h)) {
        return 0u;
    }
    ho_lock(h);
    ho_state_canon(h, canon);
    ho_unlock(h);
    if (buf != NULL && cap >= LV_HO_STATE_BYTES) {
        (void)memcpy(buf, canon, LV_HO_STATE_BYTES);
    }
    return (size_t)LV_HO_STATE_BYTES;
}

size_t lv_ho_snapshot_bytes(const lv_ho *h, unsigned char *buf, size_t cap)
{
    size_t n = 0u;

    if (!ho_valid(h)) {
        return 0u;
    }
    ho_lock(h);
    if (h->snap_len == LV_HO_STATE_BYTES) {
        if (buf != NULL && cap >= LV_HO_STATE_BYTES) {
            (void)memcpy(buf, h->snap, LV_HO_STATE_BYTES);
        }
        n = (size_t)LV_HO_STATE_BYTES;
    }
    ho_unlock(h);
    return n;
}

uint64_t lv_ho_snapshot_digest(const lv_ho *h)
{
    uint64_t d;

    if (!ho_valid(h)) {
        return 0u;
    }
    ho_lock(h);
    d = h->snap_digest;
    ho_unlock(h);
    return d;
}

uint16_t lv_ho_snapshot_ser_version(const lv_ho *h)
{
    uint16_t v;

    if (!ho_valid(h)) {
        return (uint16_t)0u;
    }
    ho_lock(h);
    v = h->snap_ser_version;
    ho_unlock(h);
    return v;
}

uint16_t lv_ho_snapshot_digest_version(const lv_ho *h)
{
    uint16_t v;

    if (!ho_valid(h)) {
        return (uint16_t)0u;
    }
    ho_lock(h);
    v = h->snap_digest_version;
    ho_unlock(h);
    return v;
}

uint32_t lv_ho_pending_writes(const lv_ho *h)
{
    uint32_t n;

    if (!ho_valid(h)) {
        return 0u;
    }
    ho_lock(h);
    n = lv_a32_load(&h->pending_writes);
    ho_unlock(h);
    return n;
}

uint32_t lv_ho_background_tasks(const lv_ho *h)
{
    uint32_t n;

    if (!ho_valid(h)) {
        return 0u;
    }
    ho_lock(h);
    n = lv_a32_load(&h->background_tasks);
    ho_unlock(h);
    return n;
}

/* I-D 无锁单次读诊断点（见上方内部诊断面注释）。
 * h 不可用或输出指针为 NULL 时输出 0（与 lv_ho_serving 的惰性口径一致）。 */
void lv_ho_serving_pair(const lv_ho *h, uint32_t *old_out, uint32_t *new_out)
{
    uint32_t old_s = 0u;
    uint32_t new_s = 0u;

    if (ho_valid(h)) {
        ho_serving_read(h, &old_s, &new_s);
    }
    if (old_out != NULL) {
        *old_out = old_s;
    }
    if (new_out != NULL) {
        *new_out = new_s;
    }
}

/* 槽位名读点：slot 是对象身份（B8 槽位表的键来源），此前只写不读。
 * 返回对象内部字符串（生命周期随 arena）；非法对象返回 NULL。身份字段不变，
 * 无需加锁。 */
const char *lv_ho_slot_name(const lv_ho *h)
{
    return ho_valid(h) ? h->slot : NULL;
}
