/* neg_registry_concurrent_capacity_stranded.c -- T2 负例③：
 * 容量按分片切份额（或每片各留空闲链），造成"分片假满"
 *
 * 被禁止的实现：把全局容量 capacity 平均切给 N 个分片（每片 capacity/N 个槽位），
 * 或让每片只回收自己的空闲槽。两种做法都让「容量满」变成「某个分片满」：
 * 全局在册数 < capacity 时仍返回 E_ARENA_FULL。
 * registry.h 的容量口径是**当前登记数**（tests/unit/test_registry.c 已钉死：
 * 容量 3、登记 a/b/c、END b 之后再登记 d 必须成功 —— b 与 d 的哈希分片通常不同，
 * 只有全局槽位供给才能成立）。
 *
 * 本负例做两件事：
 *   A 对照组（库）：容量 8；8 线程并发登记 -> 并发 END -> 并发再登记（新 id）。
 *     三波都必须全部成功（8/8/8）。不成立 -> exit 0（套件红）。
 *   B 变异体：本地"两片各 4 槽"的切片表；8 个 id 全部落同一片：
 *     前 4 个成功，后 4 个 E_ARENA_FULL —— 此刻全局在册 4 < 容量 8，是假满。
 *     若变异体没有假满，说明样例失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定：exit 1 = 对照组成立且变异体展示违规；exit 0 = 任一组不如期。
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

/* ---------- A 对照组：容量是全局在册数，跨分片可复用 ---------- */

static lv_registry *g_reg;
static lv_atomic_u32 g_ok;
static lv_atomic_u32 g_bad;
static uint32_t g_phase; /* 0=登记第一波；1=END；2=登记第二波 */
/* 每线程自己的 id 副本：END 波次必须归还**本线程在第一波登记的那个 id**
 * （共享一个 id 缓冲区会让所有线程 END 同一个 id —— 那是样例自身的错）。 */
static char g_ids[NTHREADS][32];

static void *ctrl_worker(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    lv_err e;

    gate_wait();
    if (g_phase == 0u || g_phase == 2u) {
        (void)snprintf(g_ids[tid], sizeof g_ids[tid], "p%u-t%u",
                       (unsigned)g_phase, (unsigned)tid);
        e = lv_reg_insert(g_reg, g_ids[tid], 1u);
    } else {
        lv_end_record rec;

        e = lv_reg_end(g_reg, g_ids[tid], END_RELEASE, &rec);
    }
    if (e == LV_OK) {
        (void)lv_a32_add(&g_ok, 1u);
    } else {
        (void)lv_a32_add(&g_bad, 1u);
    }
    return NULL;
}

static int wave(uint32_t phase)
{
    pthread_t t[NTHREADS];
    uint32_t made = 0u;
    uint32_t i;

    g_phase = phase;
    lv_a32_init(&g_go, 0u);
    lv_a32_init(&g_ok, 0u);
    lv_a32_init(&g_bad, 0u);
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
    return made == NTHREADS && lv_a32_load(&g_ok) == NTHREADS &&
           lv_a32_load(&g_bad) == 0u;
}

static int control_holds(void)
{
    lv_arena *a = lv_arena_create(256u * 1024u);
    int ok;

    if (a == NULL) {
        return 0;
    }
    g_reg = lv_reg_create(a, NTHREADS); /* 容量 = 8 */
    if (g_reg == NULL) {
        lv_arena_destroy(a);
        return 0;
    }
    /* 第一波登记 8 个：容量恰好填满 */
    ok = wave(0u);
    if (!ok) {
        (void)fprintf(stderr, "FAIL: 对照组第一波（8 并发登记）不成立\n");
        lv_arena_destroy(a);
        return 0;
    }
    /* 第二波 END 全部 8 个：槽位全部归还全局空闲栈 */
    ok = wave(1u);
    if (!ok) {
        (void)fprintf(stderr, "FAIL: 对照组第二波（8 并发 END）不成立\n");
        lv_arena_destroy(a);
        return 0;
    }
    /* 第三波登记 8 个**新** id：哈希分片与第一波不同，必须仍能全部成功 */
    ok = wave(2u);
    if (!ok) {
        (void)fprintf(stderr,
                      "FAIL: 对照组第三波（跨分片复用空闲槽）不成立 —— 全局容量口径已被破坏\n");
        lv_arena_destroy(a);
        return 0;
    }
    if (lv_reg_active_count(g_reg) != 0u) {
        (void)fprintf(stderr, "FAIL: 对照组 active_count 非 0\n");
        lv_arena_destroy(a);
        return 0;
    }
    lv_arena_destroy(a);
    return 1;
}

/* ---------- B 变异体：容量按分片切份额 -> 分片假满 ---------- */

#define MUT_SHARDS   2u
#define MUT_PER_SHARD 4u /* 2 * 4 = 全局容量 8 */

/* 模拟"只按第一字符选片"的实现：8 个 id 全部落片 0，片 0 只有 4 个槽位。 */
static int mutant_shard_of(const char *id)
{
    return (id[0] == 'z') ? 1 : 0; /* 本用例的 id 全以 'a' 开头 -> 全在片 0 */
}

static int mutant_shows_violation(void)
{
    uint32_t used[MUT_SHARDS];
    uint32_t global_live = 0u;
    uint32_t false_full = 0u;
    uint32_t i;

    (void)memset(used, 0, sizeof used);
    for (i = 0u; i < 8u; ++i) {
        char id[32];
        int sh;

        (void)snprintf(id, sizeof id, "a%u", (unsigned)i);
        sh = mutant_shard_of(id);
        if (used[sh] < MUT_PER_SHARD) {
            used[sh] += 1u;
            global_live += 1u;
        } else {
            /* 全局在册 global_live < 8，却因本片满而拒绝 —— 假满 */
            false_full += 1u;
        }
    }
    if (false_full == 0u) {
        (void)fprintf(stderr, "FAIL: 变异体未被检出（分片切片竟然没有产生假满）\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 容量按分片切片（2 片 * 4 槽）时，8 个 id 全落片 0："
                  "全局在册 %u < 容量 8，却有 %u 次 E_ARENA_FULL（分片假满）。"
                  "样例如期失败。\n",
                  (unsigned)global_live, (unsigned)false_full);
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
