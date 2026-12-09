/* lv-MPS 并发原语 -- 原子、锁、内存序的唯一封装点
 *
 * 纪律：类型只在此声明一次（S15.9）。论域版本 DOMAIN-1。
 *
 * 为什么要有这一层而不是直接用 pthread/stdatomic：
 *   1. 单点替换：将来换平台或换实现只改这一个文件
 *   2. 语义集中：内存序的选择应当是一个被审查的决策，不是散落在 30 处
 *   3. 可测：可以注入受控调度做确定性交错测试
 */
#ifndef LV_MPS_SYNC_H
#define LV_MPS_SYNC_H

#include "lv_mps.h"
#include <stdatomic.h>

/* ---------- 原子 u64（用于 epoch 计数器等） ---------- */
/* 载体用 C11 _Atomic（B8v 序）：volatile 不是原子类型，对非原子对象做原子访问是 UB。
 * 实现可以用 stdatomic 宏，也可以用 __atomic_* 内建（两者对 _Atomic 对象都合法）。 */
typedef struct { _Atomic uint64_t v; } lv_atomic_u64;
typedef struct { _Atomic uint32_t v; } lv_atomic_u32;

void     lv_a64_init(lv_atomic_u64 *a, uint64_t v);
uint64_t lv_a64_load(const lv_atomic_u64 *a);
void     lv_a64_store(lv_atomic_u64 *a, uint64_t v);
/* lv_a64_add / lv_a32_add / lv_a32_sub 返回**运算后的新值**（不是旧值，不是增量）。 */
/* 返回旧值；失败（cas 不匹配）时返回当时读到的值，调用方需比对期望 */
uint64_t lv_a64_cas(lv_atomic_u64 *a, uint64_t expected, uint64_t desired);
uint64_t lv_a64_add(lv_atomic_u64 *a, uint64_t delta);

void     lv_a32_init(lv_atomic_u32 *a, uint32_t v);
uint32_t lv_a32_load(const lv_atomic_u32 *a);
void     lv_a32_store(lv_atomic_u32 *a, uint32_t v);
uint32_t lv_a32_add(lv_atomic_u32 *a, uint32_t delta);
uint32_t lv_a32_sub(lv_atomic_u32 *a, uint32_t delta);
/* lv_a32_dec_to_zero：返回「本次减一是否使值为 0」。
 * 语义关键：只有让值变成 0 的那一次返回 true，其它返回 false。 */
bool     lv_a32_dec_to_zero(lv_atomic_u32 *a);

/* ---------- 互斥量与读写锁 ---------- */
typedef struct lv_mutex lv_mutex;
typedef struct lv_rwlock lv_rwlock;

lv_mutex *lv_mutex_create(lv_arena *a);
void      lv_mutex_lock(lv_mutex *m);
void      lv_mutex_unlock(lv_mutex *m);

lv_rwlock *lv_rwlock_create(lv_arena *a);
void       lv_rwlock_rdlock(lv_rwlock *r);
void       lv_rwlock_wrlock(lv_rwlock *r);
void       lv_rwlock_unlock(lv_rwlock *r);

/* ---------- 线程标识（用于「单写者断言」） ---------- */
typedef uint64_t lv_tid;
lv_tid lv_thread_id(void);

/* 单写者断言：在调试构建下，若对象被非 owner 线程访问则立即失败。
 * 这把「单写者」从纪律变成可执行检查。 */
typedef struct { lv_tid owner; } lv_owner_guard;

/* 单写者断言。**check 失败不崩溃、返回 false**，由调用方决定处置（拒绝/记录/中止）。
 * 为什么不崩溃：内核的崩溃域不能因为一个断言而整片失效（与 I2 同源）。 */
void lv_owner_bind(lv_owner_guard *g);
bool lv_owner_check(const lv_owner_guard *g);

#endif /* LV_MPS_SYNC_H */