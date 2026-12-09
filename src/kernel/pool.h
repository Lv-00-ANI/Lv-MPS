/* lv-MPS 资源池 -- Poolable 类型谓词、句柄颁发与校验、E_POOL_* 错误码发射点
 *
 * 纪律：类型只在此声明一次（S15.9）。论域版本 DOMAIN-1。
 *
 * Poolable T = queryable 且 releasable 且 serializable（规格 S4.5）
 * 非 Poolable 类型不得入池 -> E_NOT_POOLABLE
 * 池容量满 -> E_POOL_FULL（与句柄表的 E_ARENA_FULL 分开）
 * 池代际不匹配 -> E_POOL_EPOCH（与句柄失效的 E_STALE_HANDLE 分开）
 * 池不可达 -> E_POOL_GONE
 */
#ifndef LV_MPS_POOL_H
#define LV_MPS_POOL_H

#include "lv_mps.h"

typedef struct lv_pool lv_pool;

/* epoch 必须是本池的启动代际；池重启后必须用新 epoch 重建 */
lv_pool *lv_pool_create(lv_arena *a, uint32_t capacity, uint64_t epoch);

/* 声明一个类型是否 Poolable。三个谓词缺一不可（规格 S4.5）。
 * 未声明的类型一律视为非 Poolable。 */
lv_err lv_pool_declare_type(lv_pool *p, uint32_t type,
                            bool queryable, bool releasable, bool serializable);

/* 查询该类型是否 Poolable：TRI_LEGAL 是 / TRI_PROBLEM 否 / TRI_UNDECIDABLE 未声明 */
lv_tri lv_pool_is_poolable(const lv_pool *p, uint32_t type);

/* 申请：颁发带本池 epoch 的句柄。
 *   非 Poolable        -> E_NOT_POOLABLE
 *   容量满             -> E_POOL_FULL（不静默截断、不淘汰）
 *   池已销毁           -> E_POOL_GONE
 */
lv_err lv_pool_acquire(lv_pool *p, uint32_t type, lv_handle *out);

/* 归还：句柄必须属于本池且未归还过。
 *   池 epoch 不符   -> E_POOL_EPOCH
 *   gen 不符/已归还 -> E_STALE_HANDLE
 */
lv_err lv_pool_release(lv_pool *p, const lv_handle *h);

/* 校验：只验不取。同上错误码。 */
lv_err lv_pool_validate(const lv_pool *p, const lv_handle *h);

/* 池销毁：之后所有操作返回 E_POOL_GONE（不是崩溃） */
void lv_pool_destroy(lv_pool *p);

uint32_t lv_pool_in_use(const lv_pool *p);
uint32_t lv_pool_capacity(const lv_pool *p);
uint64_t lv_pool_epoch(const lv_pool *p);

/* 并发契约（D-027）：
 *   - 槽位按 resource_id 分 8 片，声明表按 type 分 8 片，每片一把锁
 *   - **槽位不按 type 分片**：handle.type 不是有效性谓词（§7.3 只校验存在+epoch+gen），
 *     按 type 选片会误杀合法句柄
 *   - 所有接口线程安全；峰值持锁数 <= 1
 *   - in_use 走原子总数（方案 A），单次调用精确
 */

#endif /* LV_MPS_POOL_H */