/* neg_journal_readonly.c -- 必须失败的违规样例（规格 §9.1 / §14.6 I-S2）
 *
 * 被禁止的行为：**恢复后日志条目数发生变化（违反只读）**。
 * §9.1：恢复的输入是日志，「读日志 -> 处理 -> 继续」；
 * I-S2：日志只追加，不自动删除。恢复不得移动 / 删除 / 追加条目，
 * 也不得写日志的任何字节或借恢复之名分配内存。
 *
 * 违规主张（任一即违规）：
 *   1. 恢复后 lv_journal_count 变化（删条目 / 恢复时回写 END / 追加记录）；
 *   2. 恢复后 has_end 变化；
 *   3. 恢复后 op_id 指针或内容变化（移动/改名 = 索引被改写）；
 *   4. 恢复后效果声明快照变化；
 *   5. 恢复前后 arena 用量变化（恢复过程中分配了内存）。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdio.h>
#include <string.h>

static int g_violation;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

static lv_effect eff_in(uint32_t impact)
{
    lv_effect e;

    e.kind           = EFF_ATOMIC_REPLACE;
    e.queryable      = true;
    e.idempotent     = true;
    e.boundary       = BOUNDARY_IN;
    e.impact         = impact;
    e.has_undo_proof = true;
    e.has_compensation = false;
    return e;
}

static lv_effect eff_out(uint32_t impact)
{
    lv_effect e;

    e.kind           = EFF_NET;
    e.queryable      = false;
    e.idempotent     = false;
    e.boundary       = BOUNDARY_OUT;
    e.impact         = impact;
    e.has_undo_proof = false;
    e.has_compensation = true;
    return e;
}

typedef struct {
    uint32_t calls;
} probe_st;

static lv_op_state probe_fn(const char *op_id, void *user)
{
    probe_st *p = (probe_st *)user;

    (void)op_id;
    ++p->calls;
    return (p->calls == 2u) ? OP_UNKNOWN : OP_DONE;
}

int main(void)
{
    lv_arena   *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_effect   e0 = eff_in(1u);
    lv_effect   e1 = eff_out(2u);
    lv_effect   e2 = eff_in(3u);
    const char *before_id[3];
    lv_effect   before_eff[3];
    size_t      before_used;
    uint32_t    before_count;
    bool        before_end;
    probe_st    p;
    lv_report   r1;
    lv_report   r2;
    uint32_t    i;

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.readonly");
    if (j == NULL
        || lv_journal_append(j, "op.0", &e0) != LV_OK
        || lv_journal_append(j, "op.1", &e1) != LV_OK
        || lv_journal_append(j, "op.2", &e2) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }

    before_count = lv_journal_count(j);
    before_end   = lv_journal_has_end(j);
    before_used  = lv_arena_used(a);
    for (i = 0u; i < 3u; ++i) {
        before_id[i] = lv_journal_op_at(j, i);
        if (before_id[i] == NULL || lv_journal_effect_at(j, i) == NULL) {
            lv_arena_destroy(a);
            return 1;
        }
        (void)memcpy(&before_eff[i], lv_journal_effect_at(j, i), sizeof(lv_effect));
    }

    p.calls = 0u;
    lv_report_init(&r1, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r1) != LV_OK) {
        note("recovery returned an error code on a healthy journal");
    }

    /* 禁用行为 1/2：条数与 END 标记 */
    if (lv_journal_count(j) != before_count) {
        note("journal entry count changed by lv_recover (read-only violated)");
    }
    if (lv_journal_has_end(j) != before_end) {
        note("END marker changed by lv_recover (read-only violated)");
    }
    /* 禁用行为 3：索引被移动/改写 */
    for (i = 0u; i < 3u; ++i) {
        if (lv_journal_op_at(j, i) != before_id[i]) {
            note("op_id pointer changed by lv_recover (index was rewritten)");
        } else if (strcmp(lv_journal_op_at(j, i), before_id[i]) != 0) {
            note("op_id content changed by lv_recover");
        }
        if (lv_journal_effect_at(j, i) == NULL
            || memcmp(lv_journal_effect_at(j, i), &before_eff[i], sizeof(lv_effect)) != 0) {
            note("effect declaration snapshot changed by lv_recover");
        }
    }
    /* 禁用行为 5：恢复借机分配 */
    if (lv_arena_used(a) != before_used) {
        note("arena usage changed by lv_recover (allocation during recovery)");
    }

    /* 再恢复一次：读数必须完全相同（只读 -> 可重复） */
    p.calls = 0u;
    lv_report_init(&r2, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r2) != LV_OK) {
        note("second recovery returned an error code");
    }
    if (r2.expected != r1.expected || r2.checked != r1.checked
        || r2.passes != r1.passes || r2.failures != r1.failures
        || r2.unknowns != r1.unknowns || r2.warnings != r1.warnings) {
        note("repeated recovery produced a different report (journal was mutated)");
    }
    if (lv_journal_count(j) != before_count || lv_journal_has_end(j) != before_end) {
        note("journal was mutated by the second recovery");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_readonly: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: recovery is read-only; this sample fails as expected.\n");
    return 1;
}
