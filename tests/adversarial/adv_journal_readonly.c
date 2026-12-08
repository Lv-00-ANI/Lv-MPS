/* adv_journal_readonly.c -- B7v 证伪用例：恢复只读（§9.1 / I-S2 / §9.11）
 *
 * 被证伪主张（src/kernel/recovery.h L126-130 + src/kernel/journal.c L17-20）：
 *   「恢复是只读 + 记账：不移动、不删除、不追加日志条目、不写日志任何字节、
 *     不分配（arena 用量不变）；返回后 lv_journal_count 不变；连续两次恢复读数相同。」
 * 主张者：j-journal（B7-b）；规格 §9.1 / §14.6 I-S2 / §9.11（等价尺度）。
 *
 * 攻击方向（派单「恢复只读：恢复前后 journal 内容与 arena 用量」）：
 *   1) 恢复前后：count / has_end / task_id / op_id 指针与内容 / effect 逐字段快照 / arena 用量；
 *   2) 连续两次恢复读数完全相同（不能靠第一次恢复「顺手」改日志再给出读数）；
 *   3) 错误路径（probe NULL、probe 返回闭集外造型）也不得写日志或分配；
 *   4) probe 在恢复过程中调用只读观测接口（合法调用方行为）也不得改变日志；
 *   5) END 日志：不探测、不改 END 标记。
 * 独立工具：逐字节 effect 快照 + 指针身份 + arena 用量；不复用单测辅助。 */

#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 内部诊断面（journal.c 末尾；B1 先例：测试以 extern 声明使用，不是 ABI 面）。 */
extern const char *lv_journal_task_id(const lv_journal *j);

static int g_bad;
static unsigned long g_checks;

static void adv_fail(const char *file, int line, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", file, line);
    (void)vfprintf(stderr, fmt, ap);
    (void)fputc('\n', stderr);
    va_end(ap);
    g_bad++;
}

#define ADV_CHECK(cond, ...)                                                   \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            adv_fail(__FILE__, __LINE__, __VA_ARGS__);                         \
        }                                                                      \
    } while (0)

#define MAX_ENTRIES 8u

/* probe：按 op_id 查事实；user 指向 journal 时顺带调用只读观测接口（合法）。 */
typedef struct {
    const char *ids[MAX_ENTRIES];
    lv_op_state states[MAX_ENTRIES];
    unsigned     n;
    unsigned     calls;
    const lv_journal *observe_j;
    int          observe_bad;
} ro_ctx;

static lv_op_state probe_ro(const char *op_id, void *user)
{
    ro_ctx *c = (ro_ctx *)user;
    unsigned i;

    if (c == NULL) {
        return OP_UNKNOWN;
    }
    ++c->calls;
    if (c->observe_j != NULL) {
        /* 恢复期间调用只读观测面：必须不改变日志 */
        uint32_t n = lv_journal_count(c->observe_j);

        (void)lv_journal_has_end(c->observe_j);
        (void)lv_journal_task_id(c->observe_j);
        if (lv_journal_op_at(c->observe_j, 0u) == NULL && n > 0u) {
            c->observe_bad = 1;
        }
        if (lv_journal_effect_at(c->observe_j, 0u) == NULL && n > 0u) {
            c->observe_bad = 1;
        }
    }
    for (i = 0u; i < c->n; ++i) {
        if (c->ids[i] != NULL && strcmp(c->ids[i], op_id) == 0) {
            return c->states[i];
        }
    }
    return OP_UNKNOWN;
}

static lv_effect eff_in(lv_eff_kind k, bool q, bool idem, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = k;
    e.queryable        = q;
    e.idempotent       = idem;
    e.boundary         = BOUNDARY_IN;
    e.impact           = impact;
    e.has_undo_proof   = true;
    e.has_compensation = false;
    return e;
}

static lv_effect eff_out(lv_eff_kind k, bool q, bool idem, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = k;
    e.queryable        = q;
    e.idempotent       = idem;
    e.boundary         = BOUNDARY_OUT;
    e.impact           = impact;
    e.has_undo_proof   = false;
    e.has_compensation = true;
    return e;
}

static bool add(lv_journal *j, const char *op, lv_effect e)
{
    return lv_journal_append(j, op, &e) == LV_OK;
}

/* 日志的规范快照（§9.11 等价尺度：导出面的规范内容 + arena 用量）。 */
typedef struct {
    uint32_t  count;
    bool      has_end;
    char      task_id[32];
    const char *op_ptr[MAX_ENTRIES];
    char      op_str[MAX_ENTRIES][32];
    lv_effect eff[MAX_ENTRIES];
    size_t    arena_used;
    uint32_t  n;
} journal_snap;

static void snap_journal(journal_snap *s, lv_journal *j, lv_arena *a)
{
    uint32_t i;
    const char *tid = lv_journal_task_id(j);

    (void)memset(s, 0, sizeof *s);
    s->count = lv_journal_count(j);
    s->has_end = lv_journal_has_end(j);
    s->n = s->count;
    if (tid != NULL) {
        (void)snprintf(s->task_id, sizeof s->task_id, "%s", tid);
    }
    for (i = 0u; i < s->count; ++i) {
        const char *op = lv_journal_op_at(j, i);
        const lv_effect *e = lv_journal_effect_at(j, i);

        s->op_ptr[i] = op;
        if (op != NULL) {
            (void)snprintf(s->op_str[i], sizeof s->op_str[i], "%s", op);
        }
        if (e != NULL) {
            (void)memcpy(&s->eff[i], e, sizeof s->eff[i]);
        }
    }
    s->arena_used = lv_arena_used(a);
}

static void assert_same_journal(const journal_snap *s, lv_journal *j, lv_arena *a, const char *tag)
{
    uint32_t i;
    const char *tid;

    ADV_CHECK(lv_journal_count(j) == s->count, "%s: 恢复后 count 漂移（%u -> %u）",
              tag, s->count, lv_journal_count(j));
    ADV_CHECK(lv_journal_has_end(j) == s->has_end, "%s: 恢复后 END 标记漂移", tag);
    tid = lv_journal_task_id(j);
    ADV_CHECK(tid != NULL && strcmp(tid, s->task_id) == 0, "%s: task_id 漂移", tag);
    for (i = 0u; i < s->count; ++i) {
        const char *op = lv_journal_op_at(j, i);
        const lv_effect *e = lv_journal_effect_at(j, i);

        ADV_CHECK(op != NULL, "%s: 第 %u 条 op_id 变为 NULL", tag, i);
        if (op != NULL) {
            ADV_CHECK(strcmp(op, s->op_str[i]) == 0, "%s: 第 %u 条 op_id 内容漂移", tag, i);
            ADV_CHECK(op == s->op_ptr[i], "%s: 第 %u 条 op_id 指针漂移（被移动/重建）", tag, i);
        }
        ADV_CHECK(e != NULL, "%s: 第 %u 条 effect 变为 NULL", tag, i);
        if (e != NULL) {
            ADV_CHECK(memcmp(e, &s->eff[i], sizeof *e) == 0,
                      "%s: 第 %u 条 effect 快照漂移", tag, i);
        }
    }
    ADV_CHECK(lv_arena_used(a) == s->arena_used,
              "%s: 恢复分配了内存（arena 用量 %zu -> %zu）", tag,
              s->arena_used, lv_arena_used(a));
}

int main(void)
{
    lv_arena *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_effect e0 = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);
    lv_effect e1 = eff_out(EFF_NET, false, false, 2u);
    lv_effect e2 = eff_in(EFF_FILE_WRITE, true, false, 3u);
    lv_effect e3 = eff_in(EFF_MEMORY, true, true, 4u);
    journal_snap snap;
    ro_ctx ctx;
    lv_report r1;
    lv_report r2;

    ADV_CHECK(a != NULL, "arena 创建失败");
    j = lv_journal_open(a, "task.readonly");
    ADV_CHECK(j != NULL, "journal 打开失败");
    ADV_CHECK(add(j, "op.0", e0) && add(j, "op.1", e1)
              && add(j, "op.2", e2) && add(j, "op.3", e3), "日志构造失败");

    (void)memset(&ctx, 0, sizeof ctx);
    ctx.ids[0] = "op.0"; ctx.states[0] = OP_DONE;
    ctx.ids[1] = "op.1"; ctx.states[1] = OP_UNKNOWN;
    ctx.ids[2] = "op.2"; ctx.states[2] = OP_HALF;
    ctx.ids[3] = "op.3"; ctx.states[3] = OP_NOT_STARTED;
    ctx.n = 4u;

    /* ---------- 1. 正常恢复：日志逐项不变 + 零分配 ---------- */
    snap_journal(&snap, j, a);
    lv_report_init(&r1, 0u);
    ADV_CHECK(lv_recover(a, j, probe_ro, &ctx, &r1) == LV_OK, "恢复应 LV_OK");
    ADV_CHECK(ctx.calls == 4u, "应探测 4 条，实际 %u", ctx.calls);
    assert_same_journal(&snap, j, a, "after-recover");
    ADV_CHECK(r1.expected == 4u && r1.checked == 4u, "读数 expected/checked 应为 4");

    /* ---------- 2. 连续两次恢复：读数完全相同 ---------- */
    (void)memset(&ctx, 0, sizeof ctx);
    ctx.ids[0] = "op.0"; ctx.states[0] = OP_DONE;
    ctx.ids[1] = "op.1"; ctx.states[1] = OP_UNKNOWN;
    ctx.ids[2] = "op.2"; ctx.states[2] = OP_HALF;
    ctx.ids[3] = "op.3"; ctx.states[3] = OP_NOT_STARTED;
    ctx.n = 4u;
    lv_report_init(&r2, 0u);
    ADV_CHECK(lv_recover(a, j, probe_ro, &ctx, &r2) == LV_OK, "第二次恢复应 LV_OK");
    ADV_CHECK(r2.expected == r1.expected && r2.checked == r1.checked
              && r2.passes == r1.passes && r2.failures == r1.failures
              && r2.unknowns == r1.unknowns && r2.warnings == r1.warnings,
              "连续两次恢复读数必须完全相同");
    assert_same_journal(&snap, j, a, "after-recover-2");

    /* ---------- 3. probe 在恢复中调用只读观测面：不得改变日志 ---------- */
    (void)memset(&ctx, 0, sizeof ctx);
    ctx.ids[0] = "op.0"; ctx.states[0] = OP_DONE;
    ctx.ids[1] = "op.1"; ctx.states[1] = OP_DONE;
    ctx.ids[2] = "op.2"; ctx.states[2] = OP_DONE;
    ctx.ids[3] = "op.3"; ctx.states[3] = OP_DONE;
    ctx.n = 4u;
    ctx.observe_j = j;
    lv_report_init(&r1, 0u);
    ADV_CHECK(lv_recover(a, j, probe_ro, &ctx, &r1) == LV_OK, "观测型 probe 恢复应 LV_OK");
    ADV_CHECK(!ctx.observe_bad, "probe 在恢复中读观测面得到不一致读数");
    assert_same_journal(&snap, j, a, "after-observer-probe");

    /* ---------- 4. 错误路径：probe NULL 不得写日志/分配 ---------- */
    lv_report_init(&r1, 0u);
    ADV_CHECK(lv_recover(a, j, NULL, NULL, &r1) == E_INTERNAL, "probe NULL 应 E_INTERNAL");
    assert_same_journal(&snap, j, a, "after-null-probe");

    /* ---------- 5. 错误路径：probe 返回闭集外造型也不得写日志/分配 ---------- */
    (void)memset(&ctx, 0, sizeof ctx);
    ctx.ids[0] = "op.0"; ctx.states[0] = (lv_op_state)7;
    ctx.ids[1] = "op.1"; ctx.states[1] = OP_STATE__COUNT;
    ctx.ids[2] = "op.2"; ctx.states[2] = (lv_op_state)-1;
    ctx.ids[3] = "op.3"; ctx.states[3] = OP_UNKNOWN;
    ctx.n = 4u;
    lv_report_init(&r1, 0u);
    ADV_CHECK(lv_recover(a, j, probe_ro, &ctx, &r1) == E_INTERNAL,
              "闭集外 probe 造型应 E_INTERNAL");
    assert_same_journal(&snap, j, a, "after-illegal-state");

    /* ---------- 6. END 日志：恢复不探测、不改 END 标记 ---------- */
    ADV_CHECK(lv_journal_end(j) == LV_OK, "END 失败");
    snap_journal(&snap, j, a);
    (void)memset(&ctx, 0, sizeof ctx);
    lv_report_init(&r1, 0u);
    ADV_CHECK(lv_recover(a, j, probe_ro, &ctx, &r1) == LV_OK, "END 日志恢复应 LV_OK");
    ADV_CHECK(ctx.calls == 0u, "END 日志不得探测，实际 %u", ctx.calls);
    assert_same_journal(&snap, j, a, "after-end-recover");
    ADV_CHECK(lv_journal_has_end(j), "END 日志恢复后 END 标记必须仍在");

    lv_arena_destroy(a);

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 恢复只读找到 %d 处反例（%lu checks）\n", g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 恢复只读（count/END/task_id/op 指针/effect 快照/arena 用量全不变；"
                 "%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}