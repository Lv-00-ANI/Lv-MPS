/* neg_registry_concurrent_dup_lost_update.c -- T2 负例①：
 * 把「查重」与「登记」拆成两段（查重不在登记所在的那把分片锁的同一临界区内）
 *
 * 被禁止的实现（一种退化分片）：分片锁只保护"查重"，或者查重后释放锁、再拿锁去登记。
 * 后果：两个线程同时对同一 id 登记时都查到"不存在"，于是都写入自己的登记项 ——
 * 同一 id 出现两条登记项。id 是身份（registry.h：「同 id 重复登记返回 E_TYPE_MISMATCH，
 * id 是身份，不是可覆盖的标签」），身份被分裂后 lookup 只能看到其中一条，另一条
 * 永远无法通过 id 找到（静默泄漏的登记项）。
 *
 * 本负例做两件事：
 *   A 对照组（库）：8 线程同时对同一 id 调 lv_reg_insert，必须**恰好 1 个 LV_OK、
 *     7 个 E_TYPE_MISMATCH**（5 轮重复，每轮都精确）。若对照组不成立（例如登记表
 *     被拆成两段临界区后出现 2 个成功），说明库的实现已退化 -> exit 0（套件红）。
 *   B 变异体：本地模拟"查重与登记之间可被打断"的寄存器表 —— 8 个线程先各自查重
 *     （都看到空），用 barrier 对齐到"已检查、未登记"的窗口，再各自登记。
 *     事后统计同一 id 的登记项条数：必然 8 条（7 对重复）。
 *     若变异体竟然只有 1 条，说明样例失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定（与本项目 tests/negative 一致）：
 *   exit 1 = 库实现满足性质 且 变异体展示出被禁止的行为 ==> 样例如期失败，make 判 OK
 *   exit 0 = 任一组不如期 ==> make 判 "FAIL: unexpectedly passed"，要求修样例或实现
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/registry.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NTHREADS    8u
#define ROUNDS      5u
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

/* ---------- A 对照组：库的同 id 竞争必须恰好一个赢家 ---------- */

static lv_registry *g_ctrl_reg;
static lv_atomic_u32 g_ctrl_ok;
static lv_atomic_u32 g_ctrl_mismatch;
static lv_atomic_u32 g_ctrl_other;
static char g_ctrl_id[32];

static void *ctrl_worker(void *arg)
{
    lv_err e;

    (void)arg;
    gate_wait();
    e = lv_reg_insert(g_ctrl_reg, g_ctrl_id, 1u);
    if (e == LV_OK) {
        (void)lv_a32_add(&g_ctrl_ok, 1u);
    } else if (e == E_TYPE_MISMATCH) {
        (void)lv_a32_add(&g_ctrl_mismatch, 1u);
    } else {
        (void)lv_a32_add(&g_ctrl_other, 1u);
    }
    return NULL;
}

static int control_holds(void)
{
    pthread_t t[NTHREADS];
    lv_arena *a;
    uint32_t round;

    for (round = 0u; round < ROUNDS; ++round) {
        uint32_t made = 0u;
        uint32_t i;

        a = lv_arena_create(256u * 1024u);
        if (a == NULL) {
            return 0;
        }
        g_ctrl_reg = lv_reg_create(a, NTHREADS);
        if (g_ctrl_reg == NULL) {
            lv_arena_destroy(a);
            return 0;
        }
        (void)snprintf(g_ctrl_id, sizeof g_ctrl_id, "dup-%u", (unsigned)round);
        lv_a32_init(&g_go, 0u);
        lv_a32_init(&g_ctrl_ok, 0u);
        lv_a32_init(&g_ctrl_mismatch, 0u);
        lv_a32_init(&g_ctrl_other, 0u);
        for (i = 0u; i < NTHREADS; ++i) {
            if (pthread_create(&t[i], NULL, ctrl_worker, NULL) != 0) {
                break;
            }
            made += 1u;
        }
        lv_a32_store(&g_go, 1u);
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(t[i], NULL);
        }
        {
            uint32_t ok = lv_a32_load(&g_ctrl_ok);
            uint32_t mm = lv_a32_load(&g_ctrl_mismatch);
            uint32_t other = lv_a32_load(&g_ctrl_other);

            lv_arena_destroy(a);
            if (made != NTHREADS || ok != 1u || mm != NTHREADS - 1u || other != 0u) {
                (void)fprintf(stderr,
                              "FAIL: 对照组第 %u 轮不成立（made=%u ok=%u mismatch=%u other=%u，"
                              "期望 8/1/7/0）——同 id 竞争的单赢家性质已被破坏\n",
                              (unsigned)(round + 1u), (unsigned)made, (unsigned)ok,
                              (unsigned)mm, (unsigned)other);
                return 0;
            }
        }
    }
    return 1;
}

/* ---------- B 变异体：查重与登记之间有窗口 ---------- */

static pthread_barrier_t g_bar;
static char g_mut_table[NTHREADS][32]; /* 变异体登记表：每线程一条（模拟"都登记成功"） */
static char g_mut_id[32];

static void *mutant_worker(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    uint32_t i;
    int present = 0;

    /* "查重"：扫描共享登记表（此时表为空） */
    for (i = 0u; i < NTHREADS; ++i) {
        if (g_mut_table[i][0] != '\0' && strcmp(g_mut_table[i], g_mut_id) == 0) {
            present = 1;
        }
    }
    (void)pthread_barrier_wait(&g_bar); /* 窗口：全部线程都停在"已检查、未登记" */
    if (!present) {
        /* "登记"：各线程写自己那一条（等价于都向共享表插入同一 id） */
        (void)snprintf(g_mut_table[tid], sizeof g_mut_table[tid], "%s", g_mut_id);
    }
    return NULL;
}

static int mutant_shows_violation(void)
{
    pthread_t t[NTHREADS];
    uint32_t made = 0u;
    uint32_t i;
    uint32_t entries = 0u;

    if (pthread_barrier_init(&g_bar, NULL, NTHREADS) != 0) {
        return 0;
    }
    (void)memset(g_mut_table, 0, sizeof g_mut_table);
    (void)snprintf(g_mut_id, sizeof g_mut_id, "%s", "dup-race");
    for (i = 0u; i < NTHREADS; ++i) {
        if (pthread_create(&t[i], NULL, mutant_worker, (void *)(uintptr_t)i) != 0) {
            break;
        }
        made += 1u;
    }
    for (i = 0u; i < made; ++i) {
        (void)pthread_join(t[i], NULL);
    }
    (void)pthread_barrier_destroy(&g_bar);
    if (made != NTHREADS) {
        return 0;
    }
    for (i = 0u; i < NTHREADS; ++i) {
        if (strcmp(g_mut_table[i], g_mut_id) == 0) {
            entries += 1u;
        }
    }
    if (entries <= 1u) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（同一 id 只有 %u 条登记项，期望 8 条）\n",
                      (unsigned)entries);
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 查重与登记分处两段时，同一 id 产生 %u 条登记项（期望恰好 1 条）；"
                  "id 的身份被分裂。样例如期失败。\n",
                  (unsigned)entries);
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
