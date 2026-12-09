/* lv-MPS registry layer -- 实例登记、生命周期强制、模块组分类、END 处置
 *
 * 纪律：类型只在此声明一次（规格 §15.9 定义权）。
 * 论域版本：DOMAIN-1
 *
 * 三条职责边界（规格 §3.7.2 元系统只做四件事的落地）：
 *   1. 检查类型（由 schema 层完成，本层只管 type tag 非零）
 *   2. 登记归属（本层：id -> type + 状态）
 *   3. 处置 END（本层：三选一，只通知不执行）
 *   4. 登记效果处置方式（B4 由约束集层完成，本层留接口）
 */
#ifndef LV_MPS_REGISTRY_H
#define LV_MPS_REGISTRY_H

#include "lv_mps.h"

/* ---------- END 处置三选一（规格 §7.2） ---------- */
typedef enum {
    END_RELEASE  = 0,   /* 无声明：通知对象释放（内核不执行释放） */
    END_TRANSFER = 1,   /* 声明接收方：从登记表移除，通知接收方登记 */
    END_POOL     = 2,   /* 声明放资源池：转移到池，池接管（唯一可恢复） */
    END__COUNT   = 3
} lv_end_kind;

typedef struct {
    char     id[64];      /* 被处置实例 id */
    lv_end_kind kind;     /* 处置方式 */
    bool     recoverable; /* 仅 END_POOL 为 true */
} lv_end_record;

/* ---------- 登记表 ---------- */
typedef struct lv_registry lv_registry;

/* capacity 上限 0xFFFFF，超限返回 NULL（不静默截断） */
lv_registry *lv_reg_create(lv_arena *a, uint32_t capacity);

/* 登记一个新实例，初始状态 ST_CREATED。type 为 0 视为非法（返回 E_TYPE_MISMATCH）。
 * 同 id 重复登记返回 E_TYPE_MISMATCH（id 是身份，不是可覆盖的标签）。 */
lv_err lv_reg_insert(lv_registry *r, const char *id, uint32_t type);

/* 查询。未登记返回 E_STALE_HANDLE；id 过长返回 E_INTERNAL。 */
lv_err lv_reg_lookup(const lv_registry *r, const char *id,
                     lv_state *out_state, uint32_t *out_type);

/* 状态转移：由内核强制，插件不得自己跳转（规格 §7.6）。
 * 非法转移返回 E_NOT_READY（不是静默忽略，也不崩溃）。
 * 从终止态（DESTROYED/FAILED）出发的任何转移返回 E_DESTROYED。 */
lv_err lv_reg_transition(lv_registry *r, const char *id, lv_state to);

/* END 处置：按 kind 产生 lv_end_record，并把实例移出可服务集合。
 * 内核只通知，不执行释放 —— 这一条由『返回记录而不是执行动作』保证。
 * 对非法 kind 返回 E_INTERNAL；对未登记 id 返回 E_STALE_HANDLE。 */
lv_err lv_reg_end(lv_registry *r, const char *id, lv_end_kind kind, lv_end_record *out);

/* 当前处于可服务状态（READY/RUNNING）的实例数 */
uint32_t lv_reg_active_count(const lv_registry *r);

/* ---------- 模块组：分类器，不是容器（规格 §4.3） ---------- */
typedef struct lv_module_group lv_module_group;

lv_module_group *lv_mg_create(lv_arena *a, const char *name);

/* 协议集：判定集。重复加入返回 E_TYPE_MISMATCH；超过 64 条返回 E_ARENA_FULL。 */
lv_err lv_mg_add_protocol(lv_module_group *mg, const char *proto_id);

/* 分类：插件声明的 implements 与该模块组协议集的交集是否非空。
 *   TRI_LEGAL       至少实现一条本组协议 -> 是本组成员
 *   TRI_PROBLEM     一条都不实现 -> 不是本组成员
 *   TRI_UNDECIDABLE 协议集为空（判定集不具备判定条件）
 * 不持有成员引用：只按声明判，不看目录、不记成员名单。 */
lv_tri lv_mg_classify(const lv_module_group *mg,
                      const char *const *implements, uint32_t n_implements);

const char *lv_end_kind_name(lv_end_kind k);
const char *lv_state_name(lv_state s);

/* 并发契约（D-027，T2 后）：
 *   - 按 id 哈希 8 分片，每片一把锁；同一 id 永远落同一分片
 *   - 所有接口**线程安全**，可被任意线程并发调用
 *   - 峰值持锁数 <= 1（无跨片双锁路径）
 *   - active_count 走原子总数（方案 A）：单次调用精确，
 *     但与分片的可见性不在同一时刻（外部观察者可能看到极短滞后）
 */

#endif /* LV_MPS_REGISTRY_H */