/* neg_journal_concurrent_lost_entry.c -- T3 负例①：日志的「单写者假设」
 *
 * 被禁止的实现：**多写入者共享同一条记账链**（单写者假设）。
 *   表现形态：块链只有一条 tail，追加时用普通整数 ++blk->used / ++count。
 *   八条写入路径同时「读 used -> 写操作 -> 写 used+1」会互相覆盖：条目丢在同一个
 *   槽位里、计数丢更新。规格 §10.5 早就裁定「每写入者一个子文件」，就是因为
 *   单文件/单账在并发下只有两种结局：丢条目，或靠一把全局锁退化成单线程。
 *
 * 本负例做两件事：
 *   A 对照组（真库）：8 个写入者各 100 条 -> 总数**恰 800**，且 800 条逐条完整
 *     （每条 op_id 恰好出现一次）。对照组不成立 -> exit 0（样例失去判别力）。
 *   B 变异体（本地模型）：8 线程向同一条共享链追加，先是「全部读到同一槽号再各自写」
 *     的确定性窗口（barrier），再做无 barrier 的 8x100 压力；条目数必然 < 800。
 *     变异体若竟然不丢条目 -> exit 0。
 *
 * EXIT-CODE 约定（与本项目 tests/negative 一致）：
 *   exit 1 = 库实现满足性质 且 变异体展示出被禁止的行为 ==> 样例如期失败，make 判 OK
 *   exit 0 = 任一组不如期 ==> make 判 "FAIL: unexpectedly passed"
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/recovery.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NTHREADS    8u
#define PER_THREAD  100u
#define TOTAL       (NTHREADS * PER_THREAD)
#define SPIN_BUDGET 200000000u

static lv_atomic_u32 g_go;

static void gate_wait(void)
{
    uint32_t i;

    for (i = 0u; i < SPIN_BUDGET; i++) {
        if (lv_a32_load(&g_go) != 0u) {
            return;
        }
    }
}

static lv_effect eff_in(uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind = EFF_ATOMIC_REPLACE;
    e.queryable = true;
    e.idempotent = true;
    e.boundary = BOUNDARY_IN;
    e.impact = impact;
    e.has_undo_proof = true;
    e.has_compensation = false;
    return e;
}

/* ---------- A 对照组：真库的每写入者子账 ---------- */

static lv_journal *g_ctrl_j;
static lv_atomic_u32 g_ctrl_ok;
static lv_atomic_u32 g_ctrl_bad;

static void *ctrl_worker(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    uint32_t i;

    gate_wait();
    for (i = 0u; i < PER_THREAD; ++i) {
        char      op[32];
        lv_effect e = eff_in(tid * PER_THREAD + i + 1u);

        (void)snprintf(op, sizeof op, "w%u-%u", (unsigned)tid, (unsigned)i);
        if (lv_journal_append(g_ctrl_j, op, &e) == LV_OK) {
            (void)lv_a32_add(&g_ctrl_ok, 1u);
        } else {
            (void)lv_a32_add(&g_ctrl_bad, 1u);
        }
    }
    return NULL;
}

static int control_holds(void)
{
    lv_arena *a = lv_arena_create((size_t)4u * 1024u * 1024u);
    pthread_t t[NTHREADS];
    uint8_t   seen[NTHREADS][PER_THREAD];
    uint32_t  made = 0u;
    uint32_t  i;
    uint32_t  k;
    uint32_t  missing = 0u;
    uint32_t  dup = 0u;

    if (a == NULL) {
        return 0;
    }
    g_ctrl_j = lv_journal_open(a, "task.conc-control");
    if (g_ctrl_j == NULL) {
        lv_arena_destroy(a);
        return 0;
    }
    lv_a32_init(&g_go, 0u);
    lv_a32_init(&g_ctrl_ok, 0u);
    lv_a32_init(&g_ctrl_bad, 0u);
    (void)memset(seen, 0, sizeof seen);
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, ctrl_worker, (void *)(uintptr_t)i) != 0) {
            break;
        }
        made += 1u;
    }
    lv_a32_store(&g_go, 1u);
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }

    if (made != NTHREADS || lv_a32_load(&g_ctrl_ok) != TOTAL
        || lv_a32_load(&g_ctrl_bad) != 0u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组不成立（made=%u ok=%u bad=%u，期望 8/%u/0）——"
                      "真库的每写入者子账已退化\n",
                      (unsigned)made, (unsigned)lv_a32_load(&g_ctrl_ok),
                      (unsigned)lv_a32_load(&g_ctrl_bad), (unsigned)TOTAL);
        lv_arena_destroy(a);
        return 0;
    }
    if (lv_journal_count(g_ctrl_j) != TOTAL) {
        (void)fprintf(stderr, "FAIL: 对照组总数 = %u，期望恰 %u\n",
                      (unsigned)lv_journal_count(g_ctrl_j), (unsigned)TOTAL);
        lv_arena_destroy(a);
        return 0;
    }
    /* 逐条完整性：800 条 op_id 必须恰好各出现一次 */
    for (k = 0u; k < TOTAL; ++k) {
        const char *op = lv_journal_op_at(g_ctrl_j, k);
        unsigned    tid = 0u;
        unsigned    idx = 0u;

        if (op == NULL || sscanf(op, "w%u-%u", &tid, &idx) != 2
            || tid >= NTHREADS || idx >= PER_THREAD) {
            ++missing;
            continue;
        }
        seen[tid][idx] += 1u;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        for (k = 0u; k < PER_THREAD; ++k) {
            if (seen[i][k] == 0u) {
                ++missing;
            } else if (seen[i][k] > 1u) {
                ++dup;
            }
        }
    }
    lv_arena_destroy(a);
    if (missing != 0u || dup != 0u) {
        (void)fprintf(stderr,
                      "FAIL: 对照组条目不完整（missing=%u dup=%u）——"
                      "并发追加已出现丢条目/重复\n",
                      (unsigned)missing, (unsigned)dup);
        return 0;
    }
    return 1;
}

/* ---------- B 变异体：共享单账（普通整数读改写） ---------- */

#define MUT_CAP 1024u

static char         g_mut_slot[MUT_CAP][32];
static uint32_t     g_mut_used;   /* 普通 uint32：单写者假设 */
static uint32_t     g_mut_count;  /* 普通 uint32：非原子 ++ */
static pthread_barrier_t g_mut_bar;

/* 确定性窗口：8 个线程都读到同一个 used，然后各写各的 —— 重复占用同一槽位。 */
static void *mut_same_slot_worker(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    uint32_t slot;

    slot = g_mut_used;                 /* 读：所有人都读到 0 */
    (void)pthread_barrier_wait(&g_mut_bar);
    (void)snprintf(g_mut_slot[slot % MUT_CAP], sizeof g_mut_slot[0], "w%u", (unsigned)tid);
    g_mut_used = slot + 1u;            /* 写：最后写入者胜，前 7 次丢更新 */
    g_mut_count += 1u;
    return NULL;
}

static uint32_t mut_count_entries(uint32_t upto)
{
    uint32_t i;
    uint32_t n = 0u;

    for (i = 0u; i < upto && i < MUT_CAP; ++i) {
        if (g_mut_slot[i][0] != '\0') {
            n += 1u;
        }
    }
    return n;
}

/* 每轮用 barrier 把所有线程的「读 used」对齐到同一时刻，再让它们各自写回
 * used+1 —— 这正是普通整数读改写在并发下的真实形态（窗口 = 读到写之间）。
 * 8 个线程每轮只推进 1 个槽号，100 轮后落地 100 条而不是 800 条。 */
static void *mut_round_worker(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    uint32_t i;

    for (i = 0u; i < PER_THREAD; ++i) {
        uint32_t slot = g_mut_used;     /* 读：本轮所有人读到同一个值 */

        (void)pthread_barrier_wait(&g_mut_bar);
        (void)snprintf(g_mut_slot[slot % MUT_CAP], sizeof g_mut_slot[0],
                       "w%u-%u", (unsigned)tid, (unsigned)i);
        g_mut_used = slot + 1u;         /* 写：8 次写同一个值，丢 7 次更新 */
        g_mut_count += 1u;              /* 普通整数 ++：同样丢更新 */
    }
    return NULL;
}

static int mutant_shows_violation(void)
{
    pthread_t t[NTHREADS];
    uint32_t  made = 0u;
    uint32_t  i;
    uint32_t  same_slot_entries;
    uint32_t  stress_entries;
    uint32_t  stress_count;

    /* 阶段 1（确定性）：8 线程读到同一 used 再各自写 -> 只有 1 条落地 */
    (void)memset(g_mut_slot, 0, sizeof g_mut_slot);
    g_mut_used = 0u;
    g_mut_count = 0u;
    if (pthread_barrier_init(&g_mut_bar, NULL, NTHREADS) != 0) {
        return 0;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, mut_same_slot_worker, (void *)(uintptr_t)i) != 0) {
            break;
        }
        made += 1u;
    }
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    (void)pthread_barrier_destroy(&g_mut_bar);
    if (made != NTHREADS) {
        return 0;
    }
    same_slot_entries = mut_count_entries(NTHREADS);
    if (same_slot_entries >= NTHREADS) {
        (void)fprintf(stderr,
                      "FAIL: 变异体阶段 1 未被检出（落地 %u 条，期望 < %u 条）\n",
                      (unsigned)same_slot_entries, (unsigned)NTHREADS);
        return 0;
    }

    /* 阶段 2（逐轮对齐的确定性丢更新）：8x100 次无锁追加 -> 落地条目数 < 800 */
    (void)memset(g_mut_slot, 0, sizeof g_mut_slot);
    g_mut_used = 0u;
    g_mut_count = 0u;
    if (pthread_barrier_init(&g_mut_bar, NULL, NTHREADS) != 0) {
        return 0;
    }
    made = 0u;
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, mut_round_worker, (void *)(uintptr_t)i) != 0) {
            break;
        }
        made += 1u;
    }
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    (void)pthread_barrier_destroy(&g_mut_bar);
    if (made != NTHREADS) {
        return 0;
    }
    stress_entries = mut_count_entries(TOTAL);
    stress_count = g_mut_count;
    if (stress_entries >= TOTAL && stress_count >= TOTAL) {
        (void)fprintf(stderr,
                      "FAIL: 变异体阶段 2 未被检出（entries=%u count=%u，期望 < %u）\n",
                      (unsigned)stress_entries, (unsigned)stress_count, (unsigned)TOTAL);
        return 0;
    }

    (void)fprintf(stderr,
                  "VIOLATION: 单写者假设下 8 个写入者各 100 条，只落地 %u 条（应为 %u）；"
                  "共享 used/计数用普通整数读改写，丢条目 %u 条。样例如期失败。\n",
                  (unsigned)stress_entries, (unsigned)TOTAL,
                  (unsigned)(TOTAL - stress_entries));
    (void)fprintf(stderr,
                  "VIOLATION: 确定性窗口里 8 次追加只落地 %u 条（共用同一 used 槽号）。\n",
                  (unsigned)same_slot_entries);
    return 1;
}

int main(void)
{
    if (!control_holds()) {
        return 0;
    }
    if (!mutant_shows_violation()) {
        return 0;
    }
    return 1;
}
