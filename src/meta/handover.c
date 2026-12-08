/* src/meta/handover.c -- B5-a 交接三阶段（规格 §8.1-§8.5 / §8.9 / §8.11 / §14.3）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 阶段机（规格三阶段的排空细化）：
 *
 *   INIT --drain--> DRAINING --fence(safe_point==LEGAL)--> FENCED --commit--> COMMITTED
 *     \                \                                      \               (终态)
 *      \                \--abort--> ABORTED <-----------------/                (终态)
 *       \--abort--> ABORTED
 *
 *   INIT    : 新实例已创建（new_alive=1），旧实例仍服务；尚未声明排空。
 *   DRAINING: 旧实例停止接新请求；等在途归零 + 待写缓冲归零（§8.5）。
 *   FENCED  : 安全移交点已过；新实例服务，旧实例只读（§8.2 / A.6 #5）。
 *   COMMITTED: 旧实例可销毁（I-F 的解除点）。
 *   ABORTED : 回滚完成；旧实例重新服务，新实例被丢弃（§8.9 B 的逆「卸载 v1」）。
 *
 * 四条不变量与载体（§14.3）：
 *   I-D 服务者恰好一个：用两个显式标志 old_serving / new_serving 表示，禁用单值
 *       "server" 字段 —— 单值表示会让「serving 变 2」在结构上不可能发生，使 I-D
 *       成为恒真空断言；两个标志让 fence 的「只取不放」错误暴露为 serving==2。
 *       fence 是唯一的向前转移点：在同一函数体内先旧后新（或先新后旧）都会在中间
 *       出现 0/2，故交换写死为两条相邻赋值，中间态不跨越任何可观察 API 调用。
 *       abort 是 fence 的逆（§8.9 E 步「切回原服务者」），不是第二个向前转移点。
 *   I-E 中止后任务状态与开始前一致：受治理状态面 = {old_serving, new_serving,
 *       old_alive}（3 x u32，规范小端字节）。begin 时快照（字节 + FNV-1a 64 摘要 +
 *       序列化版本 + 摘要版本）；abort 先 LIFO 执行逆记录（绝不从快照回写 —— 回写
 *       会让比对恒真，违反 D 块教训），再以「当前字节 vs 快照字节」逐字节 + 摘要
 *       双重比对；不一致返回 E_INTERNAL，绝不把失败报成成功。
 *       为什么不含 inflight / pending_writes：它们是「真实存在的在途请求与未刷盘
 *       写入」的记账量，不是任务归属状态。abort 把它们抹回 0 是「清空」反模式：
 *       会隐藏真实工作，且之后 leave() 必然失配。故 abort 不改变它们（见报告 I-E
 *       边界说明与「会破坏的三种情况」）。
 *       为什么不含 phase：phase 是交接编排状态，abort 的终态就是 ABORTED，本来
 *       就不等于「开始前」。
 *   I-F 提交前旧实例状态不可销毁：destroy_old 只在 COMMITTED 之后允许；其余相位
 *       一律 E_NOT_READY；已销毁再销毁返回 E_DESTROYED。
 *   I-G 旧实例声明排空后不得再写：old_write 在 DRAINING / FENCED / COMMITTED 返回
 *       E_DRAINING；COMMITTED 且旧实例已销毁返回 E_DESTROYED；INIT / ABORTED 为
 *       LV_OK（旧实例仍是服务者）。注意：接口函数注释把触发点定在「排空声明之后」，
 *       规格 I-G 字面是「排空完成之后」，实现按接口（更严），该不一致已上报。
 *
 * 安全移交点（§8.5）：safe_point = 在途归零 且 无待写缓冲。「无后台任务」这一条
 * 在本接口没有载体（只有 note_pending_write），实现只判两条可判条件；接口缺口
 * 已上报，不得把「判不了」伪装成「已判过」。
 *
 * 三态纪律：能确定时必须确定。DRAINING 下在途或缓冲非零 -> TRI_PROBLEM（明确
 * 不安全，不降格成 UNDECIDABLE）；只有相位不对（INIT/FENCED/COMMITTED/ABORTED）
 * 或对象不可用才判 TRI_UNDECIDABLE。
 *
 * 零 malloc：唯一分配在 begin（对象从调用方 arena 取）；此后所有路径零分配。
 *
 * 错误码：非法入参（NULL 指针 / 非法 class / 槽位名非法）-> E_INTERNAL（与 B3
 * 登记表一致）；阶段不符 / 非法 who -> E_NOT_READY（接口注释明确）；排空后写 ->
 * E_DRAINING；旧实例已销毁 -> E_DESTROYED；arena 不足 -> E_ARENA_FULL。
 */

#include "meta/handover.h"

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

/* ------------------------------------------------------------------ 形态 */

struct lv_ho {
    /* 身份与版本 */
    uint32_t magic;
    uint16_t ser_version;
    uint16_t digest_version;
    lv_arena *arena;                 /* 对象所在 arena（只读记账，不释放） */
    char     slot[LV_HO_SLOT_MAX];   /* 槽位名（同一槽位只应有一个交接对象） */
    uint32_t cls;                    /* lv_ho_class（原样保存；策略影响见报告） */
    uint32_t phase;                  /* lv_ho_phase */

    /* I-D 载体：两个显式服务者标志；恒有 old_serving + new_serving == 1 */
    uint32_t old_serving;
    uint32_t new_serving;

    /* I-F 载体：旧实例状态是否仍被持有（COMMITTED 后 destroy_old 置 0） */
    uint32_t old_alive;
    uint32_t new_alive;              /* begin 创建；abort 丢弃 */

    /* 记账量（不属于 I-E 状态面；abort 不清空） */
    uint32_t old_inflight;
    uint32_t new_inflight;
    uint32_t pending_writes;         /* 待写缓冲数（绝对值，非增量） */

    /* I0 逆记录：fence 的唯一受治理效果（服务者转移）的逆。
     * 每个交接对象最多 fence 一次，故单槽足够；写不进逆则效果不发生。 */
    uint32_t inv_valid;
    uint32_t inv_old_serving;
    uint32_t inv_new_serving;

    /* I-E 快照：begin 时的受治理状态（规范字节 + 摘要 + 两个版本） */
    uint32_t snap_len;
    uint16_t snap_ser_version;
    uint16_t snap_digest_version;
    uint64_t snap_digest;
    unsigned char snap[LV_HO_STATE_BYTES];
};

/* ------------------------------------------------------------------ 小工具 */

static bool ho_valid(const lv_ho *h)
{
    return h != NULL && h->magic == LV_HO_MAGIC;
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
 * 比较）。字段顺序固定为 old_serving / new_serving / old_alive。 */
static void ho_state_canon(const lv_ho *h, unsigned char out[LV_HO_STATE_BYTES])
{
    uint32_t v[LV_HO_STATE_U32S];
    size_t   i;
    size_t   j;

    v[0] = h->old_serving;
    v[1] = h->new_serving;
    v[2] = h->old_alive;
    for (i = 0u; i < LV_HO_STATE_U32S; ++i) {
        for (j = 0u; j < 4u; ++j) {
            out[i * 4u + j] = (unsigned char)((v[i] >> (8u * j)) & 0xFFu);
        }
    }
}

static bool ho_state_consistent(const lv_ho *h)
{
    /* I-D 的内部自检：恰有一个服务者。允许 abort 后 old_alive=1 等组合，
     * 但服务者计数必须是 1。 */
    return h->old_serving + h->new_serving == 1u;
}

/* I-E 验证：当前受治理状态 vs begin 快照。必须「字节 + 摘要 + 两个版本」全等。 */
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

/* ------------------------------------------------------------------ 名称表 */

const char *lv_ho_phase_name(lv_ho_phase p)
{
    switch (p) {
    case HO_PHASE_INIT:      return "INIT";
    case HO_PHASE_DRAINING:  return "DRAINING";
    case HO_PHASE_FENCED:    return "FENCED";
    case HO_PHASE_COMMITTED: return "COMMITTED";
    case HO_PHASE_ABORTED:   return "ABORTED";
    case HO_PHASE__COUNT:          break;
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
    h->arena          = a;
    (void)memcpy(h->slot, slot, n + 1u);
    h->cls            = (uint32_t)cls;
    h->phase          = (uint32_t)HO_PHASE_INIT;

    /* 开始前：旧实例是唯一服务者且状态被持有；新实例已创建（阶段 1）。 */
    h->old_serving = 1u;
    h->new_serving = 0u;
    h->old_alive   = 1u;
    h->new_alive   = 1u;

    /* I-E 快照：必须在任何效果之前取（状态须被快照覆盖，§8.11 细节一）。 */
    ho_state_canon(h, canon);
    h->snap_len            = (uint32_t)LV_HO_STATE_BYTES;
    h->snap_ser_version    = h->ser_version;
    h->snap_digest_version = h->digest_version;
    h->snap_digest         = ho_digest(canon, LV_HO_STATE_BYTES);
    (void)memcpy(h->snap, canon, LV_HO_STATE_BYTES);

    *out = h;
    return LV_OK;
}

/* ------------------------------------------------------------------ 请求记账 */

lv_err lv_ho_enter(lv_ho *h, const char *who)
{
    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    if (who == NULL) {
        return E_NOT_READY; /* 接口契约：非法 who（含空指针）-> E_NOT_READY */
    }

    if (strcmp(who, "old") == 0) {
        switch (h->phase) {
        case HO_PHASE_INIT:
        case HO_PHASE_DRAINING:
        case HO_PHASE_ABORTED:
            /* 旧实例是服务者；DRAINING 中仍可完成已绑定的任务，但不接新请求 ——
             * 故 DRAINING 拒绝 enter（「进入一个请求」= 新请求）。 */
            if (h->phase == HO_PHASE_DRAINING) {
                return E_NOT_READY;
            }
            if (h->old_serving != 1u) {
                return E_INTERNAL; /* I-D 内部状态损坏 */
            }
            h->old_inflight += 1u;
            return LV_OK;
        case HO_PHASE_FENCED:
        case HO_PHASE_COMMITTED:
            return E_NOT_READY; /* fence 后旧实例只读，不再接请求 */
        case HO_PHASE__COUNT:
            break;
        }
        return E_INTERNAL;
    }

    if (strcmp(who, "new") == 0) {
        switch (h->phase) {
        case HO_PHASE_FENCED:
        case HO_PHASE_COMMITTED:
            if (h->new_serving != 1u) {
                return E_INTERNAL;
            }
            h->new_inflight += 1u;
            return LV_OK;
        case HO_PHASE_INIT:
        case HO_PHASE_DRAINING:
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
    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    if (who == NULL) {
        return E_NOT_READY; /* 接口契约：非法 who（含空指针）-> E_NOT_READY */
    }

    if (strcmp(who, "old") == 0) {
        switch (h->phase) {
        case HO_PHASE_INIT:
        case HO_PHASE_DRAINING:
        case HO_PHASE_ABORTED:
            if (h->old_inflight == 0u) {
                return E_NOT_READY; /* 无对应的 enter：不静默下溢 */
            }
            h->old_inflight -= 1u;
            return LV_OK;
        case HO_PHASE_FENCED:
        case HO_PHASE_COMMITTED:
            return E_NOT_READY; /* 旧实例已不服务；fence 已要求旧实例在途为 0 */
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
            if (h->new_inflight == 0u) {
                return E_NOT_READY;
            }
            h->new_inflight -= 1u;
            return LV_OK;
        case HO_PHASE_INIT:
        case HO_PHASE_DRAINING:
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
    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    if (h->phase != (uint32_t)HO_PHASE_INIT) {
        return E_NOT_READY; /* 重复 drain / 已 fence / 终态 */
    }
    if (!ho_state_consistent(h) || h->old_serving != 1u) {
        return E_INTERNAL;
    }
    h->phase = (uint32_t)HO_PHASE_DRAINING;
    return LV_OK;
}

lv_err lv_ho_old_write(lv_ho *h)
{
    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_ABORTED:
        return LV_OK; /* 旧实例仍是服务者，可写 */
    case HO_PHASE_DRAINING:
    case HO_PHASE_FENCED:
        return E_DRAINING; /* I-G：排空声明后不得再写；fence 后只读 */
    case HO_PHASE_COMMITTED:
        if (h->old_alive == 0u) {
            return E_DESTROYED; /* 旧实例已销毁 */
        }
        return E_DRAINING; /* 未销毁时仍只读 */
    case HO_PHASE__COUNT:
        break;
    }
    return E_INTERNAL;
}

lv_tri lv_ho_safe_point(const lv_ho *h)
{
    if (!ho_valid(h)) {
        return TRI_UNDECIDABLE; /* 对象不可用：判不了，不降格 */
    }
    if (!ho_state_consistent(h)) {
        return TRI_PROBLEM; /* I-D 已确定被破坏：不能判安全 */
    }
    switch (h->phase) {
    case HO_PHASE_DRAINING:
        if (h->old_inflight != 0u || h->new_inflight != 0u) {
            return TRI_PROBLEM; /* 有在途请求：明确不安全 */
        }
        if (h->pending_writes != 0u) {
            return TRI_PROBLEM; /* 有延迟写入：明确不安全（§8.5 延迟写入陷阱） */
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
    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
        /* 记账 = 当前未完成的待写缓冲数（绝对值）。接口没有「递减/消费」入口，
         * 若解释为增量则「无待写缓冲」不可达，安全移交点将永远判不安全。 */
        h->pending_writes = n;
        return LV_OK;
    case HO_PHASE_FENCED:
        /* 安全点已过才报告待写缓冲 = 延迟写入陷阱；拒绝记账，让调用方看见违规。 */
        return E_NOT_READY;
    case HO_PHASE_COMMITTED:
        return (h->old_alive == 0u) ? E_DESTROYED : E_NOT_READY;
    case HO_PHASE_ABORTED:
        return E_NOT_READY; /* 交接已中止，不再做安全点判定 */
    case HO_PHASE__COUNT:
        break;
    }
    return E_INTERNAL;
}

/* ------------------------------------------------------------------ fence */

lv_err lv_ho_fence(lv_ho *h)
{
    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    if (h->phase != (uint32_t)HO_PHASE_DRAINING) {
        return E_NOT_READY; /* fence 只能从 DRAINING 进入（唯一向前转移点） */
    }
    if (lv_ho_safe_point(h) != TRI_LEGAL) {
        return E_NOT_READY; /* 在途未归零 / 有待写缓冲：明确不安全，拒绝 */
    }
    if (!ho_state_consistent(h) || h->old_serving != 1u) {
        return E_INTERNAL;
    }
    if (h->inv_valid != 0u) {
        return E_INTERNAL; /* 逆记录只允许一次：状态机不允许二次 fence */
    }

    /* I0：效果发生前先登记逆（切回原服务者）。写不进逆则效果不发生。 */
    h->inv_old_serving = h->old_serving;
    h->inv_new_serving = h->new_serving;
    h->inv_valid       = 1u;

    /* 唯一向前转移点：先放后取。函数体内无对外调用，中间态不可观察；
     * 「完成前后恰有一个服务者」由 begin/drain 的前置自检 + 本函数的两条
     * 字面赋值结构性保证，并由单测在每个相位上重新验证。 */
    h->old_serving = 0u;
    h->new_serving = 1u;
    h->phase       = (uint32_t)HO_PHASE_FENCED;
    return LV_OK;
}

/* ------------------------------------------------------------------ 阶段 3 */

lv_err lv_ho_commit(lv_ho *h)
{
    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    if (h->phase != (uint32_t)HO_PHASE_FENCED) {
        return E_NOT_READY;
    }
    if (h->new_serving != 1u || h->old_serving != 0u) {
        return E_INTERNAL; /* I-D：提交时新实例必须恰在服务 */
    }
    h->phase = (uint32_t)HO_PHASE_COMMITTED;
    return LV_OK;
}

lv_err lv_ho_abort(lv_ho *h)
{
    lv_err err;

    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
    case HO_PHASE_FENCED:
        break; /* 未提交阶段均可中止 */
    case HO_PHASE_COMMITTED:
        return E_NOT_READY; /* 已提交：旧实例状态已可销毁，回滚点已过 */
    case HO_PHASE_ABORTED:
        return E_NOT_READY; /* 已中止，不再重复执行逆 */
    case HO_PHASE__COUNT:
        return E_INTERNAL;
    default:
        return E_INTERNAL; /* phase 字段损坏 */
    }

    /* 1) LIFO 执行逆记录：把服务者切回原服务者（§8.9 E 步的逆）。
     *    绝不从快照回写 —— 回写会让 I-E 比对恒真。 */
    if (h->inv_valid != 0u) {
        h->old_serving = h->inv_old_serving;
        h->new_serving = h->inv_new_serving;
        h->inv_valid   = 0u;
    }
    /* 2) 丢弃新实例（§8.9 B 的逆「卸载 v1」）；旧实例状态保持不变（I-F）。
     *    在途/待写记账不在此清除：它们描述真实存在的请求与缓冲。 */
    h->new_alive = 0u;
    h->phase     = (uint32_t)HO_PHASE_ABORTED;

    /* 3) I-E 验证（状态须被快照覆盖；字节 + 摘要 + 版本）。 */
    err = ho_verify_snapshot(h);
    if (err != LV_OK) {
        return err; /* E_INTERNAL：不把回滚失败报成成功 */
    }
    return LV_OK;
}

lv_err lv_ho_destroy_old(lv_ho *h)
{
    if (!ho_valid(h)) {
        return E_INTERNAL;
    }
    switch (h->phase) {
    case HO_PHASE_INIT:
    case HO_PHASE_DRAINING:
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
    if (!ho_valid(h)) {
        return 0u;
    }
    /* 不夹逼：若内部记账损坏，返回值必须暴露它而不是被掩盖。 */
    return h->old_inflight + h->new_inflight;
}

uint32_t lv_ho_serving(const lv_ho *h)
{
    if (!ho_valid(h)) {
        return 0u;
    }
    /* I-D：合法对象恒为 1。若实现有 bug 出现 2，这里必须如实返回 2，
     * 不得夹逼成 1 —— 夹逼会把 I-D 的攻击面藏起来。 */
    return h->old_serving + h->new_serving;
}

lv_ho_phase lv_ho_phase_of(const lv_ho *h)
{
    if (!ho_valid(h)) {
        return HO_PHASE__COUNT; /* 非法对象：返回闭集外哨兵，不冒名某个相位 */
    }
    switch (h->phase) {
    case (uint32_t)HO_PHASE_INIT:
    case (uint32_t)HO_PHASE_DRAINING:
    case (uint32_t)HO_PHASE_FENCED:
    case (uint32_t)HO_PHASE_COMMITTED:
    case (uint32_t)HO_PHASE_ABORTED:
        return (lv_ho_phase)h->phase;
    default:
        break;
    }
    return HO_PHASE__COUNT; /* 内部状态损坏 */
}

/* ------------------------------------------------------------------ 内部诊断面
 *
 * 不进 handover.h（接口冻结）；B1 先例：非 static 内部符号，测试以 extern 声明
 * 使用，不是 ABI 面，可随时重命名/删除。用于把 I-E 的「规范字节等价」变成
 * 可执行判据（对比 begin 快照 vs abort 后状态），以及验证快照覆盖与版本记录。
 */

size_t lv_ho_state_bytes(const lv_ho *h, unsigned char *buf, size_t cap)
{
    unsigned char canon[LV_HO_STATE_BYTES];

    if (!ho_valid(h)) {
        return 0u;
    }
    ho_state_canon(h, canon);
    if (buf != NULL && cap >= LV_HO_STATE_BYTES) {
        (void)memcpy(buf, canon, LV_HO_STATE_BYTES);
    }
    return (size_t)LV_HO_STATE_BYTES;
}

size_t lv_ho_snapshot_bytes(const lv_ho *h, unsigned char *buf, size_t cap)
{
    if (!ho_valid(h) || h->snap_len != LV_HO_STATE_BYTES) {
        return 0u;
    }
    if (buf != NULL && cap >= LV_HO_STATE_BYTES) {
        (void)memcpy(buf, h->snap, LV_HO_STATE_BYTES);
    }
    return (size_t)LV_HO_STATE_BYTES;
}

uint64_t lv_ho_snapshot_digest(const lv_ho *h)
{
    return ho_valid(h) ? h->snap_digest : 0u;
}

uint16_t lv_ho_snapshot_ser_version(const lv_ho *h)
{
    return ho_valid(h) ? h->snap_ser_version : (uint16_t)0u;
}

uint16_t lv_ho_snapshot_digest_version(const lv_ho *h)
{
    return ho_valid(h) ? h->snap_digest_version : (uint16_t)0u;
}

uint32_t lv_ho_pending_writes(const lv_ho *h)
{
    return ho_valid(h) ? h->pending_writes : 0u;
}

lv_ho_class lv_ho_class_of(const lv_ho *h)
{
    if (!ho_valid(h) || h->cls >= (uint32_t)HO_CLASS__COUNT) {
        return (lv_ho_class)HO_CLASS__COUNT; /* 非法对象：闭集外哨兵 */
    }
    return (lv_ho_class)h->cls;
}
