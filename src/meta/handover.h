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
    HO_STATELESS    = 0,  /* 无持久运行时状态：drain 不等待（三条记账恒为 0），但仍走同一转移点 */
    HO_SERIALIZABLE = 1,  /* 状态可序列化：排空后序列化交接 */
    HO_REINIT_ONLY  = 2,  /* 不可序列化：排空后重新初始化 */
    HO_CLASS__COUNT = 3
} lv_ho_class;

typedef enum {
    HO_PHASE_INIT      = 0,  /* 新实例已创建，静态部分已加载 */
    HO_PHASE_DRAINING  = 1,  /* 旧实例停止接新任务，在途仍可继续（含写） */
    HO_PHASE_DRAINED   = 2,  /* 排空完成：在途 0 且缓冲 0 且无后台任务 */
    HO_PHASE_FENCED    = 3,  /* 已 fence：新实例服务，旧实例只读 */
    HO_PHASE_COMMITTED = 4,  /* 已提交：旧实例可销毁 */
    HO_PHASE_ABORTED   = 5,  /* 已中止：状态回到开始前 */
    HO_PHASE__COUNT    = 6
} lv_ho_phase;

typedef struct lv_ho lv_ho;

/* 阶段 1：新实例创建。slot 是槽位名。
 *
 * 调用方义务（本层无载体，同 G9 一族的「同 epoch 只对应一个池实例」）：
 *   **同一槽位在任一时刻只能存在一个 handover 对象。**
 * 本对象只能在自身内部保证 I-D（serving 恰好 1），无法观测别的对象；
 * 两个对象用同一 slot 名会各自 serving==1、各自 fence 成功，而全局违反 I-D。
 * 经桥/注册表层持有槽位表才能强制，属 B8 范围。 */
lv_err lv_ho_begin(lv_arena *a, const char *slot, lv_ho_class cls, lv_ho **out);

/* 服务者记账：进入/离开一个请求。who 只能是 "old" 或 "new"。
 * 非法 who 或阶段不符返回 E_NOT_READY。 */
lv_err lv_ho_enter(lv_ho *h, const char *who);
lv_err lv_ho_leave(lv_ho *h, const char *who);

/* 声明旧实例开始排空（进入 DRAINING）。此后旧实例新请求被拒。 */
lv_err lv_ho_drain(lv_ho *h);

/* 旧实例发起写。
 *
 * I-G 的触发点是「排空完成」（HO_PHASE_DRAINED 起），不是「开始排空」：
 *   规格 S8.2「旧实例继续服务已绑定给它的任务，直到排空」——
 *   这些在途任务在 DRAINING 期间可能必须写，若在 DRAINING 起点就拒写，
 *   等于让排空永远无法完成。
 *   规格 S14.3 I-G 的原文也是「声明『排空完成』后不得再发起任何写」。
 *
 *   INIT / DRAINING        -> LV_OK
 *   DRAINED / FENCED       -> E_DRAINING
 *   COMMITTED 起（旧实例写权永久终止） -> E_DESTROYED
 */
lv_err lv_ho_old_write(lv_ho *h);

/* 安全移交点：三条**各有自己的记账载体**，缺一条不可判：
 *   在途归零      <- lv_ho_enter / lv_ho_leave
 *   无待写缓冲    <- lv_ho_note_pending_write
 *   无后台任务    <- lv_ho_note_background
 * 规格 S8.5 点名的「延迟写入陷阱」正是第三条缺失时的后果。
 *   TRI_LEGAL       可以 fence
 *   TRI_PROBLEM     有在途请求或待写缓冲（明确不安全）
 *   TRI_UNDECIDABLE 阶段不对（还没开始排空）
 */
lv_tri lv_ho_safe_point(const lv_ho *h);

/* 待写缓冲记账（绝对值，不是增量）：排空判定需要它，不能靠「一段时间没写」猜。 */
lv_err lv_ho_note_pending_write(lv_ho *h, uint32_t n);

/* 后台任务记账（绝对值，不是增量）。与待写缓冲**分开记账**，不合并：
 * 两者是不同性质的延迟写危险，合并后审计无法分辨是哪种。
 *
 * 「后台任务」的边界（判定口径，避免实现层发明概念）：
 *   计入：在实例生命周期内**可能写受治理状态**的异步执行体
 *         （后台线程 / 作业 / 定时器回调 / 仍会 flush 的 IO 泵）
 *   不计入：纯只读后台任务（它不可能造成交接后的写覆盖）
 * 判据是「是否可能写状态」，不是「是不是异步」。
 */
lv_err lv_ho_note_background(lv_ho *h, uint32_t n);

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
/* 服务者计数。I-D 要求合法对象**恰好为 1**（不是「0 或 1」）。
 * 实现契约：损坏时**如实返回实际值、不做夹逼** ——
 * 夹逼会让 I-D 的违反者看起来合法，等于让检查失效。
 * 因此返回值 0 或 2 都是 I-D 被违反的证据，调用方应当报警而不是修正。 */
uint32_t    lv_ho_serving(const lv_ho *h);
lv_ho_phase lv_ho_phase_of(const lv_ho *h);
lv_ho_class lv_ho_class_of(const lv_ho *h);   /* 观测：本交接声明的策略 */
const char *lv_ho_phase_name(lv_ho_phase p);
const char *lv_ho_class_name(lv_ho_class c);

/* 关于 E_DESTROYED 的语义（与 registry 终止态一致，避免「未释放却报已销毁」的质疑）：
 * 本项目的 E_DESTROYED 表示**实例已终止（终止态不可复活，写权永久终止）**，
 * 不表示「内存已释放」。registry 的 ST_DESTROYED 也是同一含义：
 * 登记项可以仍在（直到 END 注销），但实例已不可用。
 * 因此「COMMITTED 后写 -> E_DESTROYED」不是误报，是终止态的正确表达。
 */

/* 所有修改入口的统一前置约定（v-b5 F1 反例的接口层依据）：
 * `lv_ho` 内部状态若落在闭集之外（内存被破坏），任何入口都必须返回 E_INTERNAL，
 * **不得把它当成某个合法相位处理、更不得静默改写它** ——
 * 改写损坏证据等于把一次可诊断的损坏变成一次成功的假回滚。
 * 判据：对 phase 取闭集外的值，每个修改入口都返回 E_INTERNAL 且对象字节不变。
 *
 * **保证的边界（必须精确，不要扩大）**：
 *   闭集**头字段**损坏（phase / cls / serving / 逆记录 / 快照头）
 *     -> 前置自检命中，对象**零字节变更**。
 *   闭集**内容**损坏（快照内容 / 当前状态面被改）
 *     -> 只能靠「回滚后与快照比对」发现，因此 abort 可能已执行逆并改了相位，
 *        然后返回 E_INTERNAL。这是「先回滚再验证」的固有顺序，不是缺陷。
 *     -> 要做到内容损坏也零变更，需要「先试算逆、验证通过才落盘」的两阶段 abort，
 *        那是 B7 收尾策略的职责，不在本层发明。
 */

/* 并发契约（D-028，T4 后）：
 *
 * - 服务者转移的**线性化点**是一条约 64 位 CAS。两个服务者标志被打包成单字，
 *   中间值（都 0 / 都 1）不在写集合里，所以不存在中间态 —— 不是「窗口窄」，是「不存在」。
 * - 观察者（lv_ho_serving）只做一条 64 位 load，所以只能读到「fence 前」或「fence 后」两种组合。
 * - 每对象一把互斥量；**锁内不得调 journal / bridge / host**（避免锁序环）。
 * - 日志交接记录必须在释放锁之后、由同一线程写（写入者身份=线程，否则归并序不等于时间序）。
 * - 三条记账（在途/待写缓冲/后台任务）是原子计数；safe_point 的三条判定与
 *   DRAINING -> DRAINED 推进在同一临界区内完成。
 *
 * 不变量的并发版本见 audit/report-T4.md §3（每条含：原表述 / 并发失效原因 / 新表述 / 判据）。
 * 其中 I-D 的并发表述是：**线性化点两侧各自成立**，而不是「任一时刻」。
 */

#endif /* LV_MPS_HANDOVER_H */