/* lv-MPS 槽位表 -- 交接（服务权）× 宿主（可调用实例）的绑定强制点
 *
 * 规格依据（LV-MPS-ENG-SPEC-001@v1.2）：
 *   S8.1-S8.5  三阶段交接：服务权转移 / 排空 / 安全移交点
 *   S8.2       「旧实例停止接新任务，在途仍可继续（含写）」
 *   S14.3 I-D  「切换前后，任一时刻恰有一个实例服务同一槽位」（并发版本见
 *              audit/report-T4.md §3.1：线性化点两侧各自成立）
 *   audit/spec-gaps.md G80  交接与宿主之间没有跨层绑定载体
 *   audit/spec-gaps.md G31  槽位名语法/长度/唯一性规格未定义
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 *
 * ---------------------------------------------------------------------------
 * 背景：G80 原状与本层的定位
 * ---------------------------------------------------------------------------
 * handover 只表达「服务权」，不标识宿主槽位；宿主三态不随交接变化。
 * 「交接后旧实例不得再服务」因此只能由调用方自己写分发门（handover.h 的
 * 调用方义务段）—— 内核看不到「同一个槽位被两个实例同时服务」。
 *
 * 本层是 handover 的**外部强制点**，把「槽位 -> 当前服务实例」变成内核对象：
 *
 *   handover  —— 继续只表达服务权（相位 / 排空 / 安全点 / I-D 单字原子）
 *   槽位表    —— 强制「谁能接 call」：唯一绑定 + 分发点校验 + 换绑原子性
 *
 * 五条判据与机制（逐条对应派单表）：
 *
 *   1 一个槽位同一时刻只绑定一个实例
 *       绑定字只有 role ∈ {0=未绑定, 1=实例 A, 2=实例 B}；bind 在已有绑定时
 *       返回 E_NOT_READY（不论 id 是否相同）；绑定字是**一个** 64 位原子。
 *   2 交接 fence 时原子换绑
 *       lv_slots_fence 的槽位锁临界区内：lv_ho_fence 成功后，**一条**
 *       lv_a64_cas 把绑定字 (gen,1) 换成 (gen+1,2)。观察者只可能读到换绑前
 *       或换绑后的完整值 —— 中间值（role 0/2 与 gen 的组合之外的任何形态）
 *       不在写集合里。
 *   3 通过槽位表的 call 必须校验绑定
 *       lv_slots_call 在槽位锁内读绑定字并比对调用方给出的实例 id；不符 ->
 *       E_NOT_READY（不触达实例回调）。
 *   4 abort 后绑定恢复
 *       lv_slots_abort 的临界区内：lv_ho_abort 成功后，若绑定是 (gen,2) 则
 *       **一条** CAS 回到 (gen+1,1)；abort 之前 binding 本就是 1，不写。
 *   5 并发安全
 *       每槽一把叶锁串行化 check-action；绑定字单字 CAS；全部写路径都在槽位
 *       锁内；绑定观察是**一条** 64 位 load（lv_slots_bound_count）。
 *
 * 与 I-D 的关系（为什么这不只是「加一层」）：
 *   经槽位表分发的每个 call 在回调前后各做一次 lv_ho_enter / lv_ho_leave
 *   （who = 绑定角色）。于是「一次在途服务」自动进入 handover 的安全点记账：
 *     - 旧实例有在途 call 时排空未完成 -> fence 被安全点拒绝（E_NOT_READY）；
 *     - fence 之后到达的旧实例 call：绑定已不是它 -> E_NOT_READY；即使绑定校验
 *       与 enter 之间有窗口，enter("old") 在 FENCED/COMMITTED 必被拒；
 *     - fence 之前到达的新实例 call：绑定不是它 / enter("new") 必被拒。
 *   两层合起来给出：**不存在经槽位表分发、由非服务者服务完成的 call**。
 *   这不是「调用方记得写门」：门就是内核对象本身。
 *
 * 层的边界（必须精确，不扩大承诺）：
 *   - 本层强制的是「**经槽位表分发**的服务调用」的绑定唯一性。宿主 ABI
 *     （plugin/plugin.h）仍是直接 call 的：绕过 lv_slots_call 直接 lv_host_call
 *     不受本层约束 —— 内核不能阻止调用方不调用内核接口。G80 的升级含义是：
 *     「能被交接」所需的唯一性判定与换绑机制由内核提供（调用方不再自己发明
 *     分发门）；一旦绕过，就是**显式**的绕过，而不是隐藏的调用方义务。
 *   - 本层不改 handover 的语义，也不替它做排空判定：排空/安全点仍由 handover
 *     的三条记账决定（槽位表的 call 记账是它的第四条输入：在途服务）。
 *
 * 层向：本头属 meta 层，只依赖 lv_mps.h 与 meta/handover.h；**不 include
 * plugin/plugin.h**（依赖方向 kernel -> manifest -> meta -> plugin/bridge）。
 * 宿主适配（把 lv_host_call 包成 lv_slot_inst）由上层或测试用 trampoline 提供。
 *
 * 错误码：只用 lv_mps.h 的既有闭集（S14.7「未发射的码不加」）：
 *   E_INTERNAL     非法入参（NULL/空串/超长/非法字符/相同 id/回调 NULL）、
 *                  内部 CAS 不可达失败、handover 传入的 E_INTERNAL 原样上抛
 *   E_NOT_READY    槽位已有绑定 / 已有交接 / 未绑定 / 身份不符 /
 *                  交接进行中解绑 / 分发时不是当前绑定者或 handover 准入被拒 /
 *                  fence/abort 的前置相位不满足（handover 的 E_NOT_READY 上抛）
 *   E_STALE_HANDLE 槽位不存在
 *   E_ARENA_FULL   表容量满 / lv_ho_begin 的 arena 不足（上抛）
 *
 * 生命周期：槽位表与其中全部槽位从 create 的 arena 分配；没有 destroy
 * （与 sync.h 的锁对象同一条契约：arena reset/destroy 之前必须没有线程还在
 * 表上或槽位回调里）。实例（lv_slot_inst 的 self）**不归本层所有**：bind 只
 * 拷贝 id 与回调指针，生命周期由调用方保证到 unbind/arena 销毁为止。
 */
#ifndef LV_MPS_META_SLOTS_H
#define LV_MPS_META_SLOTS_H

#include "lv_mps.h"
#include "meta/handover.h"

/* 槽位名缓冲（含 NUL）：与 handover 的槽位名口径一致（G31：语法未定义，
 * 本层只拒绝空串与超长，不发明字符集约束）。 */
#define LV_SLOT_NAME_CAP 64u

/* 实例 id 缓冲（含 NUL）：与登记表/存储层实例 id 同口径（G21：1..63 字符，
 * 拒绝 '/' 与不可打印字符）。 */
#define LV_SLOT_ID_CAP 64u

typedef struct lv_slots lv_slots;

/* 服务实例的可调用面：槽位表只认识「id + 回调 + 不透明 self」，
 * 不感知插件/宿主（层向见文件头）。op / arg 由调用方语义定义，本层原样转发。
 * 回调返回值原样返回给 lv_slots_call 的调用方（本层不翻译业务错误码）。 */
typedef lv_err (*lv_slot_call_fn)(void *self, uint64_t op, uint64_t arg);

typedef struct {
    const char     *id;    /* 实例身份（槽位内唯一；1..63，无 '/'，可打印） */
    lv_slot_call_fn call;  /* 非 NULL */
    void           *self;  /* 不透明句柄；可为 NULL（由回调自己解释） */
} lv_slot_inst;

/* 创建槽位表：capacity 个槽位（0 -> NULL）。全部内存（表 / 槽位记录 / 每槽
 * 互斥量 / 表读写锁）在 create 一次付清，之后 bind/begin/fence/call 零分配。 */
lv_slots *lv_slots_create(lv_arena *a, uint32_t capacity);

/* 普通绑定（无交接）：槽位当前未绑定 -> 安装并成为唯一服务者；已有绑定 ->
 * E_NOT_READY（不论 id 是否相同 —— 排他由内核强制，换绑必须经 fence）。
 * 槽位是新的则按需创建；表满 -> E_ARENA_FULL。 */
lv_err lv_slots_bind(lv_slots *t, const char *slot, const lv_slot_inst *inst);

/* 解绑：只有当前绑定者（id 相符）能解绑；未绑定/身份不符 -> E_NOT_READY。
 * 交接槽位只允许在终态（COMMITTED / ABORTED）解绑，交接进行中 -> E_NOT_READY
 * （绑定由一个进行中的交接拥有；要停止服务请用 abort，要结束交接用 commit）。
 * 解绑不等待在途 call：call 的准入口径是「准入时绑定有效」，需要排空请用交接。 */
lv_err lv_slots_unbind(lv_slots *t, const char *slot, const char *inst_id);

/* 交接绑定（本层的核心入口）：
 *   在槽位上建 handover（INIT）、登记 old/new 两个实例、把 old 绑定为当前
 *   服务者，并返回 handover 句柄供协议使用（enter / leave / drain /
 *   note_pending_write / note_background / safe_point / old_write / commit /
 *   destroy_old 等仍走 handover.h）。
 *
 * 前置：槽位未绑定、未建过交接；old/new 的 id 均合法且**互不相同**；
 *       a 非 NULL（handover 对象从这里分配）。
 * 失败：槽位已有交接/绑定 -> E_NOT_READY；handover 参数非法或 arena 不足 ->
 *       原样上抛（E_INTERNAL / E_ARENA_FULL）；槽位保持原状，*out_ho = NULL。
 *
 * 交接期间的 fence/abort **必须**走 lv_slots_fence / lv_slots_abort：
 *   直接调 lv_ho_fence 会先转移服务权、绑定仍归 old —— 之后两侧 call 都被拒
 *   （失败关闭），只能 abort 恢复。这是「换绑与服务权转移不可分离」的强制点。 */
lv_err lv_slots_begin(lv_slots *t, lv_arena *a, const char *slot, lv_ho_class cls,
                      const lv_slot_inst *old_inst, const lv_slot_inst *new_inst,
                      lv_ho **out_ho);

/* fence 的唯一换绑点：
 *   槽位锁临界区内 -> 校验「当前绑定 = old」 -> lv_ho_fence（服务权转移） ->
 *   成功则**一条** 64 位 CAS 把绑定 (gen,old) 换成 (gen+1,new)。
 * 返回：LV_OK = 交接已 fence 且绑定已换到 new（两侧同时成功或同时不成功）；
 *       handover 拒绝（相位不满足 / 安全点不合法）时原样返回其错误码，绑定不变。
 * 并发：所有经槽位表的 call 在槽位锁内读绑定字，因此看不到「服务权已转移但
 *       绑定未换」的中间态 —— 对外是原子的。 */
lv_err lv_slots_fence(lv_slots *t, const char *slot);

/* abort：与 handover 的 abort 一致（§8.9 E 步的逆）。
 *   槽位锁临界区内 -> lv_ho_abort（服务权回到 old） -> 成功且绑定是 new 时，
 *   **一条** CAS 把绑定恢复为 (gen+1,old)。
 * 返回：handover 的 E_NOT_READY（已提交/已中止）或 E_INTERNAL 原样上抛；
 *       失败时绑定不变（不声称「已恢复」）。 */
lv_err lv_slots_abort(lv_slots *t, const char *slot);

/* 分发（判据 3 的落点）：
 *   - 槽位不存在 -> E_STALE_HANDLE；
 *   - 实例不是当前绑定者 -> E_NOT_READY（不触达回调）；
 *   - 交接槽位：先经 lv_ho_enter(who = 绑定角色) 做准入。准入被拒（旧实例在
 *     DRAINING 起不再接新请求 / 新实例在 fence 前不得接请求 / 已中止丢弃的
 *     新实例）-> 原样返回（E_NOT_READY）。准入成功后回调，再 lv_ho_leave。
 *   - 回调错误码原样返回；leave 失败（只可能是内部损坏）返回 E_INTERNAL，
 *     不把一次记账损坏报成成功。
 * 回调在槽位锁之外执行（不得在回调里对同一槽位做修改操作；本层不承诺可重入）。
 * 普通绑定槽位没有交接准入，绑定匹配即分发。 */
lv_err lv_slots_call(lv_slots *t, const char *slot, const char *inst_id,
                     uint64_t op, uint64_t arg);

/* 观测：当前绑定实例 id。槽位存在但未绑定 -> LV_OK + 空串（「没有服务者」
 * 不是「空实例」，与继承的「对象不存在」区分）；槽位不存在 -> E_STALE_HANDLE。
 * 本函数持槽位锁取「role + id」的一致快照。 */
lv_err lv_slots_current(const lv_slots *t, const char *slot,
                        char out_id[LV_SLOT_ID_CAP]);

/* 观测：当前绑定数 0/1。**一条** 64 位原子 load —— 合法槽位在任何时刻只有
 * 一个 role 字段，因此返回值按构造不可能是 2（判据 1 的观察点）。
 * 槽位不存在 -> 0。 */
uint32_t lv_slots_bound_count(const lv_slots *t, const char *slot);

/* 交接句柄只读访问：返回 NULL = 槽位不存在 / 不是交接槽位。
 * 这是阶段协议其余入口的引用面（见 lv_slots_begin 注释的强制点说明）。 */
lv_ho *lv_slots_handover(const lv_slots *t, const char *slot);

/* 复核裁定（D-029，协调者）：
 *
 * 1) lv_slots_call 有**准入记账副作用**：它在回调前后调 handover 的 enter/leave。
 *    这不是纯读 —— 因为「在途请求」必须包含 call，否则 fence 可能在有调用在途时通过。
 *    调用方不得把 call 当作无副作用的查询。
 * 2) 交接期间（begin 之后、commit/abort 之前）**禁止 unbind**：否则槽位会在转移中途变成无服务者。
 * 3) lv_slots_handover 是**诊断用逃逸口**：拿到它就能绕过绑定校验直接操作 handover。
 *    契约：不得用它绕过分发门；它存在是为了观测与测试，不是为了提供第二条服务路径。
 * 4) 强制边界（不扩大承诺）：本表强制的是「**经表分发**的服务」。
 *    直接调 lv_host_call 不受约束（宿主 ABI 无槽位参数，plugin.h 冻结）；
 *    外部自行 lv_ho_begin 同名 handover 本表不可见。
 */

#endif /* LV_MPS_META_SLOTS_H */
