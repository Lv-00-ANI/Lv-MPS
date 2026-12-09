/* lv-MPS 公共头 —— 论域类型的唯一声明点
 *
 * 纪律：任何一个类型只能在这里声明一次；其他文件只消费（规格 §15.9 定义权）。
 * 论域版本：DOMAIN-1（见 audit/domain-registry.md）
 */
#ifndef LV_MPS_H
#define LV_MPS_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* ---------- 三态（规格 §13.0） ---------- */
typedef enum {
    TRI_LEGAL = 0,        /* 合法：全部判据通过 */
    TRI_PROBLEM = 1,      /* 有问题：有一条明确违反 */
    TRI_UNDECIDABLE = 2,  /* 无法判定：输入缺失 / 解释不唯一 / 外部不可得 / 递归不收敛 */
} lv_tri;

/* ---------- 错误码（规格 §14.7，闭集） ---------- */
typedef enum {
    LV_OK = 0,

    /* 句柄 / 对象 */
    E_STALE_HANDLE   = 10,
    E_TYPE_MISMATCH  = 11,
    E_OWNER_MISMATCH = 12,

    /* 约束 */
    E_OUT_OF_SCOPE       = 20,
    E_UNJUDGED           = 21,
    E_CONSTRAINT_CHANGED = 22,
    E_LEASE_EXPIRED      = 23,

    /* 生命周期 */
    E_NOT_READY = 30,
    E_DRAINING  = 31,
    E_DESTROYED = 32,

    /* 资源池 */
    E_POOL_GONE    = 40,
    E_POOL_EPOCH   = 41,
    E_POOL_FULL    = 42,
    E_NOT_POOLABLE = 43,

    /* 判定 */
    E_DEPTH_EXCEEDED = 50,
    E_ARENA_FULL     = 51,
    E_INTERNAL       = 255
} lv_err;

/* ---------- 句柄（规格 §7.3，跨进程） ---------- */
typedef struct {
    uint64_t pool_epoch;
    uint64_t resource_id;
    uint32_t gen;
    uint32_t type;
} lv_handle;

/* ---------- 资源种类（闭集六值，规格 §3.7.1） ---------- */
typedef enum {
    KIND_READ = 0, KIND_WRITE = 1, KIND_EXEC = 2,
    KIND_NET  = 3, KIND_META  = 4, KIND_PERM = 5,
    KIND__COUNT = 6
} lv_kind;

/* ---------- 生命周期八态（规格 §7.6） ---------- */
typedef enum {
    ST_CREATED=0, ST_LOADING=1, ST_READY=2, ST_RUNNING=3,
    ST_DRAINING=4, ST_DRAINED=5, ST_FAILED=6, ST_DESTROYED=7,
    ST__COUNT=8
} lv_state;

/* ---------- 作业区（per-call arena，规格 §7.7） ---------- */
typedef struct lv_arena lv_arena;

lv_arena *lv_arena_create(size_t capacity);
void      lv_arena_destroy(lv_arena *a);
void     *lv_arena_alloc(lv_arena *a, size_t n, size_t align);
void      lv_arena_reset(lv_arena *a);
size_t    lv_arena_used(const lv_arena *a);

/* ---------- 句柄表（规格 §7.3 代际级联） ----------
 *
 * 并发/所有权契约（D-026，多线程内核）：
 *   - 一张 lv_handletab **只属于创建它的线程**（单 owner）
 *   - 跨线程只传 lv_handle 纯值，不传表指针
 *   - 非 owner 线程调用表操作 -> E_OWNER_MISMATCH（不崩溃、不静默放行）
 *   - epoch 命名空间是全局的（CAS 发号器），表对象不是
 * 选择单 owner 无锁而非加锁的理由：热路径每次 insert/get 不能有表级争用点；
 * 且锁本身要从非线程安全的 arena 分配，会形成循环依赖。
 */
typedef struct lv_handletab lv_handletab;

/* 每张句柄表携带自己的 pool_epoch；insert 时写入句柄，get 时必须匹配。
 * 两张不同 epoch 的表互不接受对方的句柄（防止跨池碰撞）。 */
/* lv_ht_create 自动分配一个进程内唯一的 pool_epoch（单调递增计数器）。
 *
 * 配额耗尽：自动分配域为 [1, UINT64_MAX)。计数器到顶后本函数返回 NULL。
 * 注意：显式 create_epoch(UINT64_MAX-1) 或 bump_epoch 到高位会把计数器推到顶，
 *       从而永久耗尽自动配额（这是「显式值也推进计数器」的自然推论）。
 *       需要继续用自动分配时，只能重启进程（epoch 空间是进程级的）。
 * 理由：硬编码常量会让两张表互相接受对方句柄（跨池碰撞）。
 *       把「调用方须保证 epoch 互不相同」从约定变成机制。
 * 需要指定 epoch 时用 lv_ht_create_epoch。 */
lv_handletab *lv_ht_create(lv_arena *a, uint32_t capacity);
lv_handletab *lv_ht_create_epoch(lv_arena *a, uint32_t capacity, uint64_t pool_epoch);
uint64_t      lv_ht_epoch(const lv_handletab *ht);
lv_err lv_ht_insert(lv_handletab *ht, uint32_t type, lv_handle *out);
lv_err lv_ht_get(lv_handletab *ht, const lv_handle *h, uint32_t *type_out);
lv_err lv_ht_remove(lv_handletab *ht, const lv_handle *h);
lv_err lv_ht_bump_epoch(lv_handletab *ht, uint64_t new_epoch);

/* ---------- 三态报告（规格 §13.1 expected 基数） ----------
 *
 * 每个被检查的项必须恰好调用 pass / fail / unknown 三者之一。
 * 不变量 I-R3：checked == passes + failures + unknowns
 * 调用方不得直接写 checked（它是导出量，不是状态）。
 */
typedef struct {
    uint32_t checked;    /* = passes + failures + unknowns（由 API 维护） */
    uint32_t expected;
    uint32_t passes;
    uint32_t failures;
    uint32_t unknowns;
    uint32_t warnings;
} lv_report;

void   lv_report_init(lv_report *r, uint32_t expected);
void   lv_report_pass(lv_report *r);
void   lv_report_fail(lv_report *r);
void   lv_report_unknown(lv_report *r);
void   lv_report_warn(lv_report *r);
lv_tri lv_report_project(const lv_report *r);  /* 只允许调用一次，由调用方保证 */

const char *lv_err_name(lv_err e);
const char *lv_tri_name(lv_tri t);

#endif /* LV_MPS_H */