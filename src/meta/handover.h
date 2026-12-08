/* lv-MPS 交接层 -- 三阶段交接、安全移交点、fence 唯一转移点
 *
 * 纪律：类型只在此声明一次（S15.9）。论域版本 DOMAIN-1。
 *
 * 四条不变量（S14.3）：
 *   I-D 切换前后，任一时刻恰有一个实例服务同一槽位（fence 是唯一转移点）
 *   I-E 中止后任务状态与开始前一致（用规范字节等价；状态须被快照覆盖）
 *   I-F 提交前旧实例的状态不可被销毁
 *   I-G 旧实例声明排空完成后，不得再发起任何写
 */
#ifndef LV_MPS_HANDOVER_H
#define LV_MPS_HANDOVER_H

#include "lv_mps.h"

/* 交接策略声明（清单 handover_class 的运行时形态，规格 S8.4） */
typedef enum {
    HO_STATELESS    = 0,  /* 无持久运行时状态：直接切换，不排空 */
    HO_SERIALIZABLE = 1,  /* 状态可序列化：排空后序列化交接 */
    HO_REINIT_ONLY  = 2,  /* 不可序列化：排空后重新初始化 */
    HO__COUNT       = 3
} lv_ho_class;

typedef enum {
    HO_PHASE_INIT      = 0,  /* 新实例已创建，静态部分已加载 */
    HO_PHASE_DRAINING  = 1,  /* 旧实例停止接新任务，等在途归零 */
    HO_PHASE_FENCED    = 2,  /* 已 fence：新实例服务，旧实例只读 */
    HO_PHASE_COMMITTED = 3,  /* 已提交：旧实例可销毁 */
    HO_PHASE_ABORTED   = 4,  /* 已中止：状态回到开始前 */
    HO__COUNT          = 5
} lv_ho_phase;

typedef struct lv_ho lv_ho;

/* 阶段 1：新实例创建。slot 是槽位名（同一槽位只能有一个服务者）。 */
lv_err lv_ho_begin(lv_arena *a, const char *slot, lv_ho_class cls, lv_ho **out);

/* 服务者记账：进入/离开一个请求。who 只能是 "old" 或 "new"。
 * 非法 who 或阶段不符返回 E_NOT_READY。 */
lv_err lv_ho_enter(lv_ho *h, const char *who);
lv_err lv_ho_leave(lv_ho *h, const char *who);

/* 声明旧实例开始排空（进入 DRAINING）。此后旧实例新请求被拒。 */
lv_err lv_ho_drain(lv_ho *h);

/* 旧实例发起写：排空声中之后必须返回 E_DRAINING（I-G）；否则 LV_OK。 */
lv_err lv_ho_old_write(lv_ho *h);

/* 安全移交点：在途归零 且 无待写缓冲 且 无后台任务。
 *   TRI_LEGAL       可以 fence
 *   TRI_PROBLEM     有在途请求或待写缓冲（明确不安全）
 *   TRI_UNDECIDABLE 阶段不对（还没开始排空）
 */
lv_tri lv_ho_safe_point(const lv_ho *h);

/* 待写缓冲记账：排空判定需要它，不能靠「一段时间没写」猜。 */
lv_err lv_ho_note_pending_write(lv_ho *h, uint32_t n);

/* fence：唯一转移点。要求 safe_point == TRI_LEGAL，且此刻恰有一个服务者。
 * 完成前后都必须满足 I-D（服务者数恒为 1）。 */
lv_err lv_ho_fence(lv_ho *h);

/* 阶段 3 */
lv_err lv_ho_commit(lv_ho *h);   /* FENCED -> COMMITTED */
lv_err lv_ho_abort(lv_ho *h);    /* 任意未提交阶段 -> ABORTED，状态回到开始前（I-E） */

/* I-F：提交前销毁旧实例必须被拒（E_NOT_READY），提交后才允许。 */
lv_err lv_ho_destroy_old(lv_ho *h);

/* 观测 */
uint32_t    lv_ho_inflight(const lv_ho *h);
uint32_t    lv_ho_serving(const lv_ho *h);   /* 不变式：恒为 0 或 1，永不为 2 */
lv_ho_phase lv_ho_phase_of(const lv_ho *h);
const char *lv_ho_phase_name(lv_ho_phase p);
const char *lv_ho_class_name(lv_ho_class c);

#endif /* LV_MPS_HANDOVER_H */