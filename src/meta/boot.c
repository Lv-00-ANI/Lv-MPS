/* src/meta/boot.c -- B5-b 自举：六步 A-F、统一流程、A0-A3 四判据
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 本文件实现 src/meta/boot.h 的全部函数（接口头冻结，本包未做任何改动）。
 *
 * 规格依据与落地：
 *   §8.9  自举六步与统一流程：A 是起点（v0 在 boot_v0 下运行，不在接口内），
 *         B..F 映射为 LOAD/SERIALIZE/TAKEOVER/SERVE/COMMIT。步必须顺序推进，
 *         跳步/回退/重复一律 E_NOT_READY。六步表的逆：B 卸载 v1 / C 回到旧值 /
 *         D 回到空态 / E 切回原服务者 / F 反向提交（不在上下文内）—— 故
 *         committed 之后 abort 返回 E_NOT_READY（提交是登记点，见报告降级说明）。
 *   §8.10 循环论证：本层不判「引导者是否由自己升级」，只承载四判据的证据。
 *   §8.11 细节一：状态 S 必须进受治理域（note_state 记录 S 的 key）；未记录 key
 *         时 A3 不得判 LEGAL（判 UNDECIDABLE）——否则 I-E 的撤销校验是假通过。
 *         例外：摘要逐字相同是「确定的假」，按 D-15 支配不确定，判 PROBLEM。
 *   §8.11 细节二：逆要回到旧值，不是删除。begin 时把可变状态整份存为旧值快照
 *         init；abort 用 b->cur = b->init 整份恢复，不是 memset/清零。
 *   §1.4  A0-A3：A1/A2/A3 需要外部输入（note_*），本层只记账不发明语义（A2 的
 *         「符合旧版规格」由外部 conforms_old_spec 承载，不由本层定义）。A0 由
 *         LOAD 步是否完成承载：本层没有独立 A0 证据通道（报告登记为缺口）。
 *   §13.0 三态不降格：证据不足必须 UNDECIDABLE；能确定时必须确定；确定的假
 *         （A3 摘要相同）支配不确定（spec-gaps D-15）。
 *
 * 纪律：
 *   - 热路径零 malloc：所有存储来自 begin 的调用方 arena；advance/check/abort
 *     不再分配（单测用 lv_arena_used 不变量钉住）。证据字符串写入采用
 *     「新串 + 指针替换」（产生新对象），旧串不被改写 —— 与「逆回到旧值」兼容：
 *     init 快照持有 begin 时的指针（当前为 NULL），abort 恢复指针而不是删除。
 *   - 仅六步游标原地推进（事务游标语义，见报告降级说明）：
 *     单线程；除 state_key() 返回的只读指针外不暴露内部别名；该指针指向的串
 *     本身在写入后不再被改写，故读取安全。
 *   - arena 生命周期：boot 对象与其字符串都分配在调用方 arena 上；调用方在最后一
 *     次 boot 调用之前不得 reset/destroy 该 arena（与 blocks.c 同类契约）。
 */
#include "meta/boot.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ 形态 */

/* 可变状态。begin 时整份复制为 init（旧值快照）；abort 时整份恢复。
 * 用「指针 + 置空」表示证据有无：指针非 NULL = 已记录（不可变字符串对象），
 * 避免用可写的定长缓冲原地改串（§8.11 细节二：旧值不被抹掉）。 */
typedef struct {
    int32_t     step;              /* -1 = A 起点；0..4 = B..F 已完成 */
    const char *state_key;         /* 受治理状态 S 的 key；NULL = 未记录 */
    bool        selfcheck_set;     /* A1 证据是否已记录 */
    bool        selfcheck_ok;      /* A1 证据值（仅 selfcheck_set 时有效） */
    const char *artifact_digest;   /* A2/A3 证据：新版产物摘要；NULL = 未记录 */
    bool        conforms_old_spec; /* A2 证据值，与 artifact 同一次记录（接口捆绑） */
    const char *old_digest;        /* A3 证据：旧版产物摘要；NULL = 未记录 */
} lv_boot_state;

struct lv_boot {
    lv_arena   *arena;   /* 分配所有者；本层不复位、不销毁 */
    const char *old_ver; /* 旧版版本标识（身份记录，见报告缺口） */
    const char *new_ver; /* 新版版本标识（身份记录，见报告缺口） */
    lv_boot_state cur;   /* 当前状态 */
    lv_boot_state init;  /* begin 时的整份旧值（§8.11 细节二：逆的目标） */
};

/* ------------------------------------------------------------------ 内部工具 */

/* 从调用方 arena 复制一个不可变字符串对象。失败返回 NULL（不部分写入）。
 * 空串不是合法标识（key/digest/version 都不是空串），由调用方先行拒绝。 */
static const char *boot_strdup(lv_arena *a, const char *s)
{
    size_t n;
    char *p;

    if (a == NULL || s == NULL) {
        return NULL;
    }
    n = strlen(s);
    if (n == 0u || n == SIZE_MAX) {
        return NULL;
    }
    p = (char *)lv_arena_alloc(a, n + 1u, 1u);
    if (p == NULL) {
        return NULL;
    }
    memcpy(p, s, n + 1u);
    return p;
}

/* 证据/推进写入的公共门：
 *   NULL 对象        -> E_INTERNAL（非法入参）
 *   已到 COMMIT（F） -> E_NOT_READY（提交是登记点，事务关闭，不再接受写入） */
static lv_err boot_write_gate(const lv_boot *b)
{
    if (b == NULL) {
        return E_INTERNAL;
    }
    if (b->cur.step == (int32_t)BOOT_STEP_COMMIT) {
        return E_NOT_READY;
    }
    return LV_OK;
}

/* ------------------------------------------------------------------ 六步 */

lv_boot *lv_boot_begin(lv_arena *a, const char *old_ver, const char *new_ver)
{
    lv_boot *b;
    const char *ov;
    const char *nv;

    /* 入参非法 -> NULL，不写任何输出（接口约定） */
    if (a == NULL || old_ver == NULL || new_ver == NULL) {
        return NULL;
    }
    if (old_ver[0] == '\0' || new_ver[0] == '\0') {
        return NULL;
    }

    b = (lv_boot *)lv_arena_alloc(a, sizeof *b, 8u);
    if (b == NULL) {
        return NULL;
    }
    memset(b, 0, sizeof *b);
    b->arena = a;

    ov = boot_strdup(a, old_ver);
    if (ov == NULL) {
        return NULL;
    }
    nv = boot_strdup(a, new_ver);
    if (nv == NULL) {
        return NULL;
    }
    b->old_ver = ov;
    b->new_ver = nv;

    /* A 起点：尚未完成任何一步（step = -1，不在五步内） */
    b->cur.step = -1;
    b->init = b->cur; /* 旧值快照：此刻的可变状态整份存下，供 abort 恢复 */
    return b;
}

lv_err lv_boot_advance(lv_boot *b, lv_boot_step to)
{
    if (b == NULL) {
        return E_INTERNAL;
    }
    /* 非六步之一（含 BOOT__COUNT / 非法造型）是非法入参，不是跳步 */
    if ((unsigned)to >= (unsigned)BOOT__COUNT) {
        return E_INTERNAL;
    }
    if (b->cur.step == (int32_t)BOOT_STEP_COMMIT) {
        return E_NOT_READY; /* F 之后没有下一步 */
    }
    if ((int32_t)to != b->cur.step + 1) {
        return E_NOT_READY; /* 跳步 / 重复 / 回退：只允许 +1 顺序推进 */
    }
    b->cur.step = (int32_t)to;
    return LV_OK;
}

lv_boot_step lv_boot_step_of(const lv_boot *b)
{
    /* A 起点不在接口内：用 BOOT__COUNT 作「尚未完成任何一步」的哨兵。
     * NULL 与 A 共用该哨兵（本函数无错误通道，且两者都不在任何已达成步上）。 */
    if (b == NULL || b->cur.step < 0) {
        return BOOT__COUNT;
    }
    return (lv_boot_step)b->cur.step;
}

/* ------------------------------------------------------------------ 状态 S */

lv_err lv_boot_note_state(lv_boot *b, const char *state_key)
{
    const char *copy;
    lv_err gate;

    if (state_key == NULL) {
        return E_INTERNAL;
    }
    gate = boot_write_gate(b);
    if (gate != LV_OK) {
        return gate;
    }
    if (state_key[0] == '\0') {
        return E_INTERNAL;
    }
    copy = boot_strdup(b->arena, state_key);
    if (copy == NULL) {
        return E_ARENA_FULL; /* arena 不足：原子失败，状态零变更 */
    }
    b->cur.state_key = copy;
    return LV_OK;
}

const char *lv_boot_state_key(const lv_boot *b)
{
    if (b == NULL) {
        return NULL;
    }
    return b->cur.state_key; /* NULL = 未记录（未进受治理域） */
}

/* ------------------------------------------------------------------ 判据证据 */

lv_err lv_boot_note_selfcheck_ok(lv_boot *b, bool ok)
{
    lv_err gate = boot_write_gate(b);

    if (gate != LV_OK) {
        return gate;
    }
    b->cur.selfcheck_set = true;
    b->cur.selfcheck_ok = ok;
    return LV_OK;
}

lv_err lv_boot_note_artifact(lv_boot *b, const char *digest, bool conforms_old_spec)
{
    const char *copy;
    lv_err gate;

    if (digest == NULL) {
        return E_INTERNAL;
    }
    gate = boot_write_gate(b);
    if (gate != LV_OK) {
        return gate;
    }
    if (digest[0] == '\0') {
        return E_INTERNAL;
    }
    copy = boot_strdup(b->arena, digest);
    if (copy == NULL) {
        return E_ARENA_FULL;
    }
    /* artifact 与 conforms 是同一次记录（接口捆绑）：A2 的「未记录」只有一种形态 */
    b->cur.artifact_digest = copy;
    b->cur.conforms_old_spec = conforms_old_spec;
    return LV_OK;
}

lv_err lv_boot_note_old_digest(lv_boot *b, const char *old_digest)
{
    const char *copy;
    lv_err gate;

    if (old_digest == NULL) {
        return E_INTERNAL;
    }
    gate = boot_write_gate(b);
    if (gate != LV_OK) {
        return gate;
    }
    if (old_digest[0] == '\0') {
        return E_INTERNAL;
    }
    copy = boot_strdup(b->arena, old_digest);
    if (copy == NULL) {
        return E_ARENA_FULL;
    }
    b->cur.old_digest = copy;
    return LV_OK;
}

/* ------------------------------------------------------------------ 四判据 */

/* A0 新版可被加载（形态合法）。
 * 证据通道：LOAD 步是否完成（本层没有独立的 load 证据录入函数）。
 *   - 未 LOAD（含 NULL / A 起点 / abort 之后）：UNDECIDABLE —— 未验不得判通过。
 *   - LOAD 步已完成：LEGAL（加载动作的成败由调用方在 advance(LOAD) 之前保证，
 *     本层只承载「该步已达成」这一事实）。
 *   - PROBLEM 在本层不可达：spec §1.4 的 A0 失败样例「清单缺字段」由 schema 层
 *     判定；本层不重复发明「什么算形态合法」。见报告缺口 G-A0-1。 */
lv_tri lv_boot_check_a0(const lv_boot *b)
{
    if (b == NULL) {
        return TRI_UNDECIDABLE;
    }
    if (b->cur.step < (int32_t)BOOT_STEP_LOAD) {
        return TRI_UNDECIDABLE;
    }
    return TRI_LEGAL;
}

/* A1 新版可运行（自检通过）。证据不足 -> UNDECIDABLE；自检失败项非空 ->
 * PROBLEM（确定的假，不降格成不确定）。 */
lv_tri lv_boot_check_a1(const lv_boot *b)
{
    if (b == NULL || !b->cur.selfcheck_set) {
        return TRI_UNDECIDABLE;
    }
    return b->cur.selfcheck_ok ? TRI_LEGAL : TRI_PROBLEM;
}

/* A2 新版产出的产物符合旧版规格。判据完全由外部输入承载：
 *   artifact 与 conforms_old_spec 同一次记录；未记录 -> UNDECIDABLE。
 * 本层不发明「什么算符合」（定义权不在本层）。 */
lv_tri lv_boot_check_a2(const lv_boot *b)
{
    if (b == NULL || b->cur.artifact_digest == NULL) {
        return TRI_UNDECIDABLE;
    }
    return b->cur.conforms_old_spec ? TRI_LEGAL : TRI_PROBLEM;
}

/* A3 新版产出不是对旧版的逐字复制（digest 比对）。
 * 优先级（D-15：确定的假支配不确定）：
 *   1) artifact 与 old_digest 都记录且逐字相同 -> PROBLEM（确定是复制）；
 *   2) 缺 state_key（S 未进受治理域，§8.11 细节一）/ 缺 artifact / 缺 old_digest
 *      -> UNDECIDABLE（不得判通过）；
 *   3) 其余 -> LEGAL（摘要不同 = 不是逐字复制）。 */
lv_tri lv_boot_check_a3(const lv_boot *b)
{
    if (b == NULL) {
        return TRI_UNDECIDABLE;
    }
    if (b->cur.artifact_digest != NULL && b->cur.old_digest != NULL
        && strcmp(b->cur.artifact_digest, b->cur.old_digest) == 0) {
        return TRI_PROBLEM;
    }
    if (b->cur.state_key == NULL || b->cur.artifact_digest == NULL
        || b->cur.old_digest == NULL) {
        return TRI_UNDECIDABLE;
    }
    return TRI_LEGAL;
}

/* ------------------------------------------------------------------ 逆 */

lv_err lv_boot_abort(lv_boot *b)
{
    if (b == NULL) {
        return E_INTERNAL;
    }
    /* §8.9 六步表：F（提交）的逆是「反向提交（不在上下文内）」。
     * 提交点之后没有上下文内可执行的逆，故显式拒绝而不是假装回滚。 */
    if (b->cur.step == (int32_t)BOOT_STEP_COMMIT) {
        return E_NOT_READY;
    }
    /* §8.11 细节二：整份恢复 begin 时的旧值（不是 memset/删除）。
     * 重复 abort 幂等（A.7 第 6 条）：init 不被本次恢复修改。 */
    b->cur = b->init;
    return LV_OK;
}

/* ------------------------------------------------------------------ 名称表 */

const char *lv_boot_step_name(lv_boot_step s)
{
    switch (s) {
    case BOOT_STEP_LOAD:      return "LOAD";
    case BOOT_STEP_SERIALIZE: return "SERIALIZE";
    case BOOT_STEP_TAKEOVER:  return "TAKEOVER";
    case BOOT_STEP_SERVE:     return "SERVE";
    case BOOT_STEP_COMMIT:    return "COMMIT";
    case BOOT__COUNT:         return "A_START"; /* A 起点（step_of 的哨兵） */
    }
    return "UNKNOWN_STEP"; /* 非法造型：稳定哨兵，不返回 NULL、不冒名五步之一 */
}
