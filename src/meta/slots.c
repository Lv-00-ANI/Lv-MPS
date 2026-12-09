/* src/meta/slots.c -- B11 槽位表：交接（服务权）× 宿主（可调用实例）的绑定强制点
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 问题（audit/spec-gaps.md G80）：handover 只表达服务权，不标识宿主槽位；
 * lv_host 三态不随交接变化。于是「交接后旧实例不得再服务」只能由调用方自己
 * 写分发门（handover.h 的调用方义务段），内核看不到「一个槽位被两个实例同时
 * 服务」。收尾批次的集成测试用「无门时 FENCED 两侧都 call 成功」证明了缺口可达。
 *
 * 本层 = handover 的**外部强制点**。handover 继续只表达服务权；槽位表把
 * 「槽位 -> 当前服务实例」变成内核对象：
 *
 *   - 一个槽位同一时刻只有一个绑定（绑定字是一个 64 位原子的 role 字段）；
 *   - fence 的换绑是**一条** lv_a64_cas（与 T4 的 I-D 线性化点同法）；
 *   - 经槽位表分发的 call 先校验绑定，再经 handover 的 enter/leave 准入；
 *   - abort 用一条 CAS 把绑定恢复为 old；
 *   - 每槽一把叶锁把 check-action 做成不可分割的临界区，绑定观察是一条 load。
 *
 * 五条判据逐条落在哪里（派单表 -> 实现）：
 *
 *   判据 1（一个槽位同一时刻只绑定一个实例）
 *     slots_bind：槽位锁内检查 role == NONE，否则 E_NOT_READY；安装是
 *     (gen,0) -> (gen+1,A) 的**一条** CAS。
 *     slots_begin：同一检查；槽位已有交接（ho != NULL）也 E_NOT_READY。
 *     结构判据：绑定字只有一个 role 字段；合法角色闭集 {0,1,2}，所以
 *     「两个实例同时是当前绑定」在表示上不可表达（lv_slots_bound_count 按
 *     构造只返回 0/1）。
 *
 *   判据 2（交接 fence 时原子换绑）
 *     slots_fence：槽位锁临界区内，先 lv_ho_fence（服务权转移），成功后
 *     **一条** lv_a64_cas 把 (gen,A) 换成 (gen+1,B)。所有经槽位表的 call
 *     都要在槽位锁内读绑定字 -> 看不到「服务权已转移、绑定未换」的中间态；
 *     槽位锁外的观察者（lv_slots_bound_count / lv_slots__observe）用一条
 *     64 位 load，只可能读到换绑前或换绑后的完整值。
 *
 *   判据 3（通过槽位表的 call 必须校验绑定）
 *     slots_call：槽位锁内读绑定字并与调用方 id 比对；不是当前绑定者 ->
 *     E_NOT_READY，且不触达实例回调（回调计数可证明）。
 *
 *   判据 4（abort 后绑定恢复）
 *     slots_abort：槽位锁临界区内 lv_ho_abort；成功后若绑定是 (gen,B) 则
 *     **一条** CAS 回 (gen+1,A)。abort 之前的绑定本来就是 A，不写。
 *
 *   判据 5（并发安全）
 *     每槽一把 lv_mutex（create 时从 arena 一次付清）串行化 bind/unbind/
 *     begin/fence/abort/call 准入与 current 快照；绑定字单字 CAS；表本身用
 *     lv_rwlock 保护槽位数组的发布（create 时一次分配，之后只增不删、条目
 *     地址稳定）。锁序固定为**表读写锁 -> 槽位锁 -> handover 对象锁**：
 *     - 表读写锁只在查找/创建槽位时持有，**不与槽位锁嵌套**（查完即释放）；
 *     - 槽位锁临界区内调用 handover 入口（fence/abort/enter/leave/phase_of），
 *       顺序恒为 slot -> ho；handle 不持有任何锁，handover 也不回调本层，
 *       因此不存在反向获取，不存在锁序环；
 *     - 回调在槽位锁**之外**执行（回调内不得对同一槽位做修改操作；本层不
 *       承诺可重入 —— 与 handover 的「临界区内不调公开入口」同一条纪律）。
 *
 * 与 I-D 的关系（为什么这不只是「加一层壳」）：
 *   slots_call 在回调前后做 lv_ho_enter / lv_ho_leave（who = 绑定角色）。
 *   于是「一次在途服务」进入 handover 的安全点记账（§8.5 的三条之外多一条
 *   真实请求）：
 *     - 旧实例有在途 call -> 排空未完成 -> fence 的安全点判 PROBLEM -> 拒绝；
 *     - fence 之后到达的旧实例 call：绑定已不是它 -> E_NOT_READY；即使绑定
 *       校验与 enter 之间有窗口，enter("old") 在 FENCED/COMMITTED 也必被拒；
 *     - fence 之前到达的新实例 call：绑定不是它 / enter("new") 必被拒。
 *   两层合起来给出：**不存在经槽位表分发、由非服务者服务完成的 call**。
 *   这不是「调用方记得写门」—— 门就是内核对象本身。
 *
 * 边界（不扩大承诺，写进报告 §B.4）：
 *   - 本层强制「**经槽位表分发**的服务调用」的绑定唯一性。宿主 ABI 仍是直接
 *     call 的：绕过 lv_slots_call 直接 lv_host_call 不受本层约束（内核不能
 *     阻止调用方不调用内核接口）。升级的含义是：唯一性判定与换绑机制由内核
 *     提供，绕过它成为**显式**的绕过，而不是隐藏的调用方义务。
 *   - 交接进行中不允许 unbind：绑定由进行中的交接拥有（终止/恢复走
 *     commit/abort；终态后才允许解绑）。
 *   - 直接 lv_ho_fence 绕过 lv_slots_fence 时，槽位**失败关闭**：服务权已归
 *     new 而绑定仍归 old，两侧 call 都被拒（不会两侧同时服务）；可用
 *     lv_slots_abort 恢复。这是「换绑与服务权转移不可分离」的强制点。
 *
 * 热路径 / 分配：唯一分配在 create（表、槽位记录、每槽互斥量、表读写锁）与
 * slots_begin 的 lv_ho_begin（handover 对象从调用方给的 arena）。bind/unbind/
 * fence/abort/call 零分配。
 *
 * 错误码：只用 lv_mps.h 既有闭集，发射点见 audit/report-B11.md §G。
 */
#include "meta/slots.h"

#include "kernel/sync.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ 形态 */

#define LV_SLOTS_MAGIC 0x534C4F54u /* "SLOT" */

/* 绑定字的角色闭集（低 32 位）：
 *   0 = 未绑定；1 = 绑定实例 A（普通绑定唯一的实例 / 交接的 old）；
 *   2 = 绑定实例 B（交接的 new）。
 * 高 32 位是代际：每次改变绑定 +1。代际让「读到的 (gen,role)」不会在
 * unbind -> bind 复用同名角色后被误认成同一次绑定（ABA 防护）；它只影响
 * 内部判定，不改变 role 的观察语义。 */
#define LV_SLOT_ROLE_NONE 0u
#define LV_SLOT_ROLE_A    1u
#define LV_SLOT_ROLE_B    2u

typedef struct {
    char            name[LV_SLOT_NAME_CAP];
    bool            used;
    lv_mutex       *mu;             /* 每槽叶锁（create 时付清；无销毁接口） */
    lv_atomic_u64   bind;           /* (gen << 32) | role：单字绑定载体 */
    lv_ho          *ho;             /* NULL = 普通槽位；begin 后不变 */
    bool            inst_valid[2];  /* role 1/2 的实例记录是否有效 */
    char            inst_id[2][LV_SLOT_ID_CAP];
    lv_slot_call_fn inst_call[2];
    void           *inst_self[2];
} slots_entry;

struct lv_slots {
    uint32_t      magic;
    lv_arena     *arena;
    lv_rwlock    *table_mu;   /* 保护槽位数组的发布；不与槽位锁嵌套 */
    slots_entry  *slots;
    uint32_t      capacity;
    uint32_t      count;      /* 已发布槽位数（used == true 的前缀） */
};

/* ------------------------------------------------------------------ 小工具 */

static bool slots_valid(const lv_slots *t)
{
    return t != NULL && t->magic == LV_SLOTS_MAGIC;
}

/* 单字绑定字的构造/解析（与 T4 的 ho_pair_make/split 同法：值只经这两个
 * 函数生成与解读，布局不散落）。 */
static uint64_t slots_bind_make(uint32_t gen, uint32_t role)
{
    return ((uint64_t)gen << 32u) | (uint64_t)role;
}

static uint32_t slots_bind_gen(uint64_t word)
{
    return (uint32_t)(word >> 32u);
}

static uint32_t slots_bind_role(uint64_t word)
{
    return (uint32_t)(word & 0xFFFFFFFFu);
}

/* 槽位名：与 handover 的槽位名口径一致（G31：语法未定义，只拒绝空串与超长；
 * 不发明字符集约束）。 */
static bool slots_slot_name_ok(const char *name)
{
    size_t n = 0u;

    if (name == NULL) {
        return false;
    }
    while (name[n] != '\0') {
        ++n;
        if (n >= (size_t)LV_SLOT_NAME_CAP) {
            return false;
        }
    }
    return n != 0u;
}

/* 实例 id：与登记表/存储层的实例 id 同口径（G21：1..63，拒绝 '/' 与不可打印）。 */
static bool slots_inst_id_ok(const char *id)
{
    size_t n = 0u;
    size_t i;

    if (id == NULL) {
        return false;
    }
    while (id[n] != '\0') {
        ++n;
        if (n >= (size_t)LV_SLOT_ID_CAP) {
            return false;
        }
    }
    if (n == 0u) {
        return false;
    }
    for (i = 0u; i < n; ++i) {
        unsigned char c = (unsigned char)id[i];

        if (c == (unsigned char)'/' || c < 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    return true;
}

static bool slots_inst_ok(const lv_slot_inst *inst)
{
    return inst != NULL && slots_inst_id_ok(inst->id) && inst->call != NULL;
}

static void slots_inst_store(slots_entry *e, uint32_t idx, const lv_slot_inst *inst)
{
    (void)memcpy(e->inst_id[idx], inst->id, strlen(inst->id) + 1u);
    e->inst_call[idx] = inst->call;
    e->inst_self[idx] = inst->self;
    e->inst_valid[idx] = true;
}

static void slots_inst_clear(slots_entry *e, uint32_t idx)
{
    (void)memset(e->inst_id[idx], 0, sizeof e->inst_id[idx]);
    e->inst_call[idx] = NULL;
    e->inst_self[idx] = NULL;
    e->inst_valid[idx] = false;
}

/* 槽位查找：调用方不持表锁；返回的条目地址稳定（数组一次分配、永不移动）。
 * 这是**只读**路径（call / 观测 / fence / abort / unbind）的入口。 */
static slots_entry *slots_find(const lv_slots *t, const char *name)
{
    slots_entry *found = NULL;
    uint32_t     i;

    lv_rwlock_rdlock(t->table_mu);
    for (i = 0u; i < t->count; ++i) {
        if (strcmp(name, t->slots[i].name) == 0) {
            found = &t->slots[i];
            break;
        }
    }
    lv_rwlock_unlock(t->table_mu);
    return found;
}

/* 槽位查找或创建（bind / begin 用）。创建只在本函数内、持表写锁时发生；
 * 槽位的互斥量在 create 时已经付清，因此这里零分配。 */
static slots_entry *slots_get_or_create(lv_slots *t, const char *name)
{
    slots_entry *found = NULL;
    uint32_t     i;

    lv_rwlock_wrlock(t->table_mu);
    for (i = 0u; i < t->count; ++i) {
        if (strcmp(name, t->slots[i].name) == 0) {
            found = &t->slots[i];
            break;
        }
    }
    if (found == NULL && t->count < t->capacity) {
        found = &t->slots[t->count];
        (void)memcpy(found->name, name, strlen(name) + 1u);
        found->used = true;
        t->count += 1u;
    }
    lv_rwlock_unlock(t->table_mu);
    return found;
}

/* 绑定字的单条 CAS；成功判据 = 返回的旧值 == 期望值（sync.h 的契约）。
 * 调用方必须持槽位锁：锁把 check-action 做成不可分割的临界区。 */
static bool slots_bind_cas(slots_entry *e, uint32_t expect_gen, uint32_t expect_role,
                           uint32_t next_gen, uint32_t next_role)
{
    uint64_t expected = slots_bind_make(expect_gen, expect_role);
    uint64_t observed = lv_a64_cas(&e->bind, expected,
                                   slots_bind_make(next_gen, next_role));

    return observed == expected;
}

/* ------------------------------------------------------------------ 创建 */

lv_slots *lv_slots_create(lv_arena *a, uint32_t capacity)
{
    lv_slots *t;
    uint32_t  i;

    if (a == NULL || capacity == 0u) {
        return NULL;
    }
    t = (lv_slots *)lv_arena_alloc(a, sizeof *t, _Alignof(struct lv_slots));
    if (t == NULL) {
        return NULL;
    }
    (void)memset(t, 0, sizeof *t);

    t->slots = (slots_entry *)lv_arena_alloc(
        a, (size_t)capacity * sizeof(slots_entry), _Alignof(slots_entry));
    if (t->slots == NULL) {
        return NULL;
    }
    (void)memset(t->slots, 0, (size_t)capacity * sizeof(slots_entry));

    /* 每槽互斥量一次付清：之后全部路径零分配（与 handover begin 付清互斥量
     * 同法）。锁对象的生命周期 = arena 的生命周期（sync.h 无销毁接口）。 */
    for (i = 0u; i < capacity; ++i) {
        t->slots[i].mu = lv_mutex_create(a);
        if (t->slots[i].mu == NULL) {
            return NULL;
        }
        lv_a64_init(&t->slots[i].bind, slots_bind_make(0u, LV_SLOT_ROLE_NONE));
    }

    t->table_mu = lv_rwlock_create(a);
    if (t->table_mu == NULL) {
        return NULL;
    }
    t->arena    = a;
    t->capacity = capacity;
    t->magic    = LV_SLOTS_MAGIC;
    return t;
}

/* ------------------------------------------------------------------ 普通绑定 */

lv_err lv_slots_bind(lv_slots *t, const char *slot, const lv_slot_inst *inst)
{
    slots_entry *e;
    uint64_t     word;
    uint32_t     gen;
    uint32_t     role;

    if (!slots_valid(t) || !slots_slot_name_ok(slot) || !slots_inst_ok(inst)) {
        return E_INTERNAL;
    }
    e = slots_get_or_create(t, slot);
    if (e == NULL) {
        return E_ARENA_FULL;
    }

    lv_mutex_lock(e->mu);
    word = lv_a64_load(&e->bind);
    gen  = slots_bind_gen(word);
    role = slots_bind_role(word);
    if (e->ho != NULL || role != LV_SLOT_ROLE_NONE) {
        /* 判据 1：已有绑定（或已由交接接管）时拒绝 —— 不论 id 是否相同。
         * 换绑只能经 fence；解绑只能由当前绑定者发起。 */
        lv_mutex_unlock(e->mu);
        return E_NOT_READY;
    }
    slots_inst_store(e, 0u, inst);
    if (!slots_bind_cas(e, gen, LV_SLOT_ROLE_NONE, gen + 1u, LV_SLOT_ROLE_A)) {
        slots_inst_clear(e, 0u);
        lv_mutex_unlock(e->mu);
        return E_INTERNAL; /* 持锁下不可达（唯一写者）：如实报损坏，不假装成功 */
    }
    lv_mutex_unlock(e->mu);
    return LV_OK;
}

lv_err lv_slots_unbind(lv_slots *t, const char *slot, const char *inst_id)
{
    slots_entry *e;
    uint64_t     word;
    uint32_t     gen;
    uint32_t     role;

    if (!slots_valid(t) || !slots_slot_name_ok(slot) || !slots_inst_id_ok(inst_id)) {
        return E_INTERNAL;
    }
    e = slots_find(t, slot);
    if (e == NULL) {
        return E_STALE_HANDLE;
    }

    lv_mutex_lock(e->mu);
    word = lv_a64_load(&e->bind);
    gen  = slots_bind_gen(word);
    role = slots_bind_role(word);
    if (role == LV_SLOT_ROLE_NONE || strcmp(e->inst_id[role - 1u], inst_id) != 0) {
        lv_mutex_unlock(e->mu);
        return E_NOT_READY; /* 未绑定 / 不是当前绑定者 */
    }
    if (e->ho != NULL) {
        /* 交接进行中绑定归交接所有：只允许在终态（COMMITTED/ABORTED）解绑。
         * 若在交接中解绑，fence 就无法「从 old 换到 new」，槽位会卡在失败关闭。 */
        lv_ho_phase ph = lv_ho_phase_of(e->ho);

        if (ph != HO_PHASE_COMMITTED && ph != HO_PHASE_ABORTED) {
            lv_mutex_unlock(e->mu);
            return E_NOT_READY;
        }
    }
    if (!slots_bind_cas(e, gen, role, gen + 1u, LV_SLOT_ROLE_NONE)) {
        lv_mutex_unlock(e->mu);
        return E_INTERNAL;
    }
    slots_inst_clear(e, role - 1u);
    lv_mutex_unlock(e->mu);
    return LV_OK;
}

/* ------------------------------------------------------------------ 交接绑定 */

lv_err lv_slots_begin(lv_slots *t, lv_arena *a, const char *slot, lv_ho_class cls,
                      const lv_slot_inst *old_inst, const lv_slot_inst *new_inst,
                      lv_ho **out_ho)
{
    slots_entry *e;
    lv_ho       *h = NULL;
    lv_err       rc;
    uint64_t     word;
    uint32_t     gen;

    if (out_ho != NULL) {
        *out_ho = NULL; /* 失败不留下可误用的旧值 */
    }
    if (!slots_valid(t) || a == NULL || !slots_slot_name_ok(slot) || out_ho == NULL
        || !slots_inst_ok(old_inst) || !slots_inst_ok(new_inst)) {
        return E_INTERNAL;
    }
    if (strcmp(old_inst->id, new_inst->id) == 0) {
        return E_INTERNAL; /* 一个槽位两个角色必须是不同实例（身份不可合并） */
    }
    e = slots_get_or_create(t, slot);
    if (e == NULL) {
        return E_ARENA_FULL;
    }

    lv_mutex_lock(e->mu);
    word = lv_a64_load(&e->bind);
    gen  = slots_bind_gen(word);
    if (e->ho != NULL || slots_bind_role(word) != LV_SLOT_ROLE_NONE) {
        lv_mutex_unlock(e->mu);
        return E_NOT_READY; /* 已有绑定 / 已建过交接 */
    }
    /* handover 对象的分配在槽位锁内：此刻槽位不可分发（role==0），因此没有
     * 并发 call 会在等待；与其它槽位的 begin 并发时共用调用方 arena，而
     * arena 不是线程安全的 —— 这是调用方义务（与 B10 的 scratch arena 同口径）。 */
    rc = lv_ho_begin(a, slot, cls, &h);
    if (rc != LV_OK) {
        lv_mutex_unlock(e->mu);
        return rc;
    }
    slots_inst_store(e, 0u, old_inst);
    slots_inst_store(e, 1u, new_inst);
    e->ho = h;
    if (!slots_bind_cas(e, gen, LV_SLOT_ROLE_NONE, gen + 1u, LV_SLOT_ROLE_A)) {
        e->ho = NULL;
        slots_inst_clear(e, 0u);
        slots_inst_clear(e, 1u);
        lv_mutex_unlock(e->mu);
        return E_INTERNAL;
    }
    lv_mutex_unlock(e->mu);
    *out_ho = h;
    return LV_OK;
}

/* ------------------------------------------------------------------ fence / abort */

lv_err lv_slots_fence(lv_slots *t, const char *slot)
{
    slots_entry *e;
    lv_err       rc;
    uint64_t     word;
    uint32_t     gen;
    uint32_t     role;

    if (!slots_valid(t) || !slots_slot_name_ok(slot)) {
        return E_INTERNAL;
    }
    e = slots_find(t, slot);
    if (e == NULL) {
        return E_STALE_HANDLE;
    }

    lv_mutex_lock(e->mu);
    if (e->ho == NULL) {
        lv_mutex_unlock(e->mu);
        return E_NOT_READY; /* 普通槽位没有可换绑的交接 */
    }
    word = lv_a64_load(&e->bind);
    gen  = slots_bind_gen(word);
    role = slots_bind_role(word);
    if (role != LV_SLOT_ROLE_A) {
        lv_mutex_unlock(e->mu);
        return E_NOT_READY; /* 只能从「old 是当前绑定」换绑（重复 fence / 失败关闭态） */
    }
    /* 判据 2：服务权转移与换绑在同一个槽位锁临界区内完成。临界区外的
     * call 必须先过槽位锁才能读绑定字，因此看不到中间态。 */
    rc = lv_ho_fence(e->ho);
    if (rc != LV_OK) {
        lv_mutex_unlock(e->mu);
        return rc; /* 交接拒绝：绑定不变 */
    }
    if (!slots_bind_cas(e, gen, LV_SLOT_ROLE_A, gen + 1u, LV_SLOT_ROLE_B)) {
        lv_mutex_unlock(e->mu);
        return E_INTERNAL; /* 持锁下不可达；如实报损坏（服务权已转移，槽位失败关闭） */
    }
    lv_mutex_unlock(e->mu);
    return LV_OK;
}

lv_err lv_slots_abort(lv_slots *t, const char *slot)
{
    slots_entry *e;
    lv_err       rc;
    uint64_t     word;
    uint32_t     gen;
    uint32_t     role;

    if (!slots_valid(t) || !slots_slot_name_ok(slot)) {
        return E_INTERNAL;
    }
    e = slots_find(t, slot);
    if (e == NULL) {
        return E_STALE_HANDLE;
    }

    lv_mutex_lock(e->mu);
    if (e->ho == NULL) {
        lv_mutex_unlock(e->mu);
        return E_NOT_READY;
    }
    /* 判据 4：先执行 handover 的逆（服务权回 old），成功后再用一条 CAS 把
     * 绑定恢复。abort 失败（已提交/已中止/内部损坏）时不改绑定、不声称恢复。 */
    rc = lv_ho_abort(e->ho);
    if (rc != LV_OK) {
        lv_mutex_unlock(e->mu);
        return rc;
    }
    word = lv_a64_load(&e->bind);
    gen  = slots_bind_gen(word);
    role = slots_bind_role(word);
    if (role == LV_SLOT_ROLE_B) {
        if (!slots_bind_cas(e, gen, LV_SLOT_ROLE_B, gen + 1u, LV_SLOT_ROLE_A)) {
            lv_mutex_unlock(e->mu);
            return E_INTERNAL;
        }
    }
    lv_mutex_unlock(e->mu);
    return LV_OK;
}

/* ------------------------------------------------------------------ 分发 */

lv_err lv_slots_call(lv_slots *t, const char *slot, const char *inst_id,
                     uint64_t op, uint64_t arg)
{
    slots_entry    *e;
    lv_slot_call_fn fn;
    void           *self;
    lv_ho          *ho;
    const char     *who;
    lv_err          rc;
    uint64_t        word;
    uint32_t        role;

    if (!slots_valid(t) || !slots_slot_name_ok(slot) || !slots_inst_id_ok(inst_id)) {
        return E_INTERNAL;
    }
    e = slots_find(t, slot);
    if (e == NULL) {
        return E_STALE_HANDLE;
    }

    /* 判据 3：槽位锁内读绑定字 + 比对 id，然后**在锁外**执行回调。
     * 绑定校验的线性化点是这条 load；fence/abort 的换绑与它互斥。 */
    lv_mutex_lock(e->mu);
    word = lv_a64_load(&e->bind);
    role = slots_bind_role(word);
    if (role == LV_SLOT_ROLE_NONE
        || !e->inst_valid[role - 1u]
        || strcmp(e->inst_id[role - 1u], inst_id) != 0) {
        lv_mutex_unlock(e->mu);
        return E_NOT_READY; /* 不是当前绑定者：不触达回调 */
    }
    fn   = e->inst_call[role - 1u];
    self = e->inst_self[role - 1u];
    ho   = e->ho;
    lv_mutex_unlock(e->mu);

    /* 交接槽位：准入也由 handover 判（D-014：DRAINING 起旧实例不再接新请求；
     * fence 前新实例不得接请求）。这条准入与排空安全点共用同一本账。 */
    who = (role == LV_SLOT_ROLE_A) ? "old" : "new";
    if (ho != NULL) {
        rc = lv_ho_enter(ho, who);
        if (rc != LV_OK) {
            return rc; /* 准入被拒：E_NOT_READY（或损坏时的 E_INTERNAL） */
        }
    }
    rc = fn(self, op, arg);
    if (ho != NULL) {
        lv_err lr = lv_ho_leave(ho, who);

        if (lr != LV_OK) {
            return lr; /* 记账损坏不降格成成功 */
        }
    }
    return rc;
}

/* ------------------------------------------------------------------ 观测 */

lv_err lv_slots_current(const lv_slots *t, const char *slot,
                        char out_id[LV_SLOT_ID_CAP])
{
    slots_entry *e;
    uint64_t     word;
    uint32_t     role;
    lv_err       rc = LV_OK;

    if (out_id != NULL) {
        out_id[0] = '\0';
    }
    if (!slots_valid(t) || !slots_slot_name_ok(slot) || out_id == NULL) {
        return E_INTERNAL;
    }
    e = slots_find(t, slot);
    if (e == NULL) {
        return E_STALE_HANDLE;
    }
    lv_mutex_lock(e->mu);
    word = lv_a64_load(&e->bind);
    role = slots_bind_role(word);
    if (role != LV_SLOT_ROLE_NONE && e->inst_valid[role - 1u]) {
        (void)memcpy(out_id, e->inst_id[role - 1u], strlen(e->inst_id[role - 1u]) + 1u);
    }
    lv_mutex_unlock(e->mu);
    return rc;
}

uint32_t lv_slots_bound_count(const lv_slots *t, const char *slot)
{
    slots_entry *e;
    uint64_t     word;
    uint32_t     role;

    if (!slots_valid(t) || !slots_slot_name_ok(slot)) {
        return 0u;
    }
    e = slots_find(t, slot);
    if (e == NULL) {
        return 0u;
    }
    /* 判据 1 的观察点：**一条** 64 位 load。role 字段只有一个，因此返回值
     * 按构造只可能是 0 或 1（不是「通常 1」，是取值域里没有 2）。 */
    word = lv_a64_load(&e->bind);
    role = slots_bind_role(word);
    return (role == LV_SLOT_ROLE_NONE) ? 0u : 1u;
}

lv_ho *lv_slots_handover(const lv_slots *t, const char *slot)
{
    slots_entry *e;
    lv_ho       *h;

    if (!slots_valid(t) || !slots_slot_name_ok(slot)) {
        return NULL;
    }
    e = slots_find(t, slot);
    if (e == NULL) {
        return NULL;
    }
    lv_mutex_lock(e->mu);
    h = e->ho;
    lv_mutex_unlock(e->mu);
    return h;
}

/* ------------------------------------------------------------------ 内部诊断面
 *
 * 非公共面（不进 slots.h；测试以 extern 声明使用，与 handover 的
 * lv_ho_serving_pair 同法）。一条 64 位 atomic load 读绑定字并拆成
 * (gen, role) —— 这是判据 1/2/5 的**无锁观察点**：合法槽位 role ∈ {0,1,2}，
 * 一次换绑只可能读到转移前或转移后的完整值；「两条 store」的实现会在中间
 * 读到 role=0 的窗口，测试据此区分单条 CAS 与两步赋值。
 */
void lv_slots__observe(const lv_slots *t, const char *slot,
                       uint32_t *gen_out, uint32_t *role_out)
{
    slots_entry *e;
    uint64_t     word;

    if (gen_out != NULL) {
        *gen_out = 0u;
    }
    if (role_out != NULL) {
        *role_out = LV_SLOT_ROLE_NONE;
    }
    if (!slots_valid(t) || !slots_slot_name_ok(slot)) {
        return;
    }
    e = slots_find(t, slot);
    if (e == NULL) {
        return;
    }
    word = lv_a64_load(&e->bind);
    if (gen_out != NULL) {
        *gen_out = slots_bind_gen(word);
    }
    if (role_out != NULL) {
        *role_out = slots_bind_role(word);
    }
}
