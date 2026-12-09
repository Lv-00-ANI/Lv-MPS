/* neg_handle_concurrent_owner_unchecked.c -- T1-b 变异 M4 的负例：
 * 跨线程访问句柄表时没有单写者断言（也没有锁）
 *
 * 被禁止的实现（变异 M4）：把 handle.c 里的
 *     if (!lv_ht_owner_ok(ht)) return E_OWNER_MISMATCH;
 * 全部删掉（lv_owner_guard 仍在表里，但没有任何入口检查它）。
 * 后果：一个由线程 A 创建的表被线程 B 并发 insert/get/remove/bump_epoch 时，
 * 库**继续执行**而不是拒绝 —— 表的非原子状态（slots / free_head / live /
 * pool_epoch）被两个线程同时读写，属于数据竞争：可能静默损坏（同一槽位被分配
 * 两次、代际错乱），也可能只是"偶发看起来正常"。这类失效不会崩溃，只会写坏状态。
 *
 * 本负例做两件事：
 *   A 对照组（库）：
 *     1) 裸 lv_owner_guard：主线程 bind，worker 的 lv_owner_check 必须 false，
 *        主线程自己必须 true；
 *     2) 主线程建表并插入句柄后，worker 的 insert/get/remove/bump_epoch 必须
 *        全部返回 E_OWNER_MISMATCH(12)，lv_ht_epoch 必须返回 0（哨兵）；
 *     3) worker 返回后，主线程的句柄仍有效、表 epoch 未变（拒绝不得半更新）。
 *     若对照组失败，说明单写者断言被破坏 -> exit 0（套件红）。
 *   B 变异体：本地模拟"没有 owner 检查"的表：worker 直接改其状态并报告"接受"。
 *     若无断言的表竟然拒绝了跨线程访问 / 没有接受，说明样例失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定：exit 1 = 样例如期失败；exit 0 = 任一组不如期（make 判红）。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---------- A 对照组：库必须拒绝跨线程访问 ---------- */
static lv_owner_guard g_guard;
static lv_handletab *g_ht;

typedef struct {
    lv_err insert_r;
    lv_err get_r;
    lv_err remove_r;
    lv_err bump_r;
    uint64_t epoch;
    int guard_ok;
} cross_result;

static void *cross_worker(void *p)
{
    cross_result *r = (cross_result *)p;
    lv_handle out;
    uint32_t type = 0u;

    memset(&out, 0, sizeof(out));
    r->insert_r = lv_ht_insert(g_ht, KIND_WRITE, &out);
    r->get_r = lv_ht_get(g_ht, &out, &type);
    r->remove_r = lv_ht_remove(g_ht, &out);
    r->bump_r = lv_ht_bump_epoch(g_ht, 0x5A5A5A5A5A5A5A5Aull);
    r->epoch = lv_ht_epoch(g_ht);
    r->guard_ok = lv_owner_check(&g_guard) ? 1 : 0;
    return NULL;
}

static int control_owner_rejected(void)
{
    lv_arena *a;
    lv_handletab *ht;
    lv_handle h;
    uint64_t epoch;
    pthread_t t;
    cross_result r;

    a = lv_arena_create(64u * 1024u);
    if (a == NULL) {
        (void)fprintf(stderr, "FAIL: arena 创建失败，无法判定\n");
        return 0;
    }
    ht = lv_ht_create(a, 4u);
    if (ht == NULL) {
        (void)fprintf(stderr, "FAIL: 句柄表创建失败\n");
        lv_arena_destroy(a);
        return 0;
    }
    if (lv_ht_insert(ht, KIND_READ, &h) != LV_OK) {
        (void)fprintf(stderr, "FAIL: 主线程 insert 失败\n");
        lv_arena_destroy(a);
        return 0;
    }
    epoch = lv_ht_epoch(ht);

    /* 1) 裸 guard 的跨线程判定 */
    lv_owner_bind(&g_guard);
    g_ht = ht;
    memset(&r, 0, sizeof(r));
    if (pthread_create(&t, NULL, cross_worker, &r) != 0) {
        (void)fprintf(stderr, "spawn failed\n");
        lv_arena_destroy(a);
        return 0;
    }
    (void)pthread_join(t, NULL);

    /* 2) 五个入口必须全部拒绝，且不读表内存 */
    if (r.insert_r != E_OWNER_MISMATCH || r.get_r != E_OWNER_MISMATCH ||
        r.remove_r != E_OWNER_MISMATCH || r.bump_r != E_OWNER_MISMATCH) {
        (void)fprintf(stderr,
                      "FAIL: 跨线程访问未被拒绝（insert=%d get=%d remove=%d "
                      "bump=%d，期望全为 E_OWNER_MISMATCH=12）\n",
                      (int)r.insert_r, (int)r.get_r, (int)r.remove_r,
                      (int)r.bump_r);
        lv_arena_destroy(a);
        return 0;
    }
    if (r.epoch != 0u) {
        (void)fprintf(stderr, "FAIL: 跨线程 lv_ht_epoch 未返回 0 哨兵\n");
        lv_arena_destroy(a);
        return 0;
    }
    if (r.guard_ok != 0) {
        (void)fprintf(stderr, "FAIL: 裸 owner guard 对非 owner 线程判 true\n");
        lv_arena_destroy(a);
        return 0;
    }
    if (!lv_owner_check(&g_guard)) {
        (void)fprintf(stderr, "FAIL: owner guard 在主线程上判 false\n");
        lv_arena_destroy(a);
        return 0;
    }

    /* 3) 表状态未被跨线程访问破坏 */
    if (lv_ht_get(ht, &h, NULL) != LV_OK || lv_ht_epoch(ht) != epoch) {
        (void)fprintf(stderr, "FAIL: 跨线程访问破坏了表状态\n");
        lv_arena_destroy(a);
        return 0;
    }
    lv_arena_destroy(a);
    return 1;
}

/* ---------- B 变异体：没有 owner 断言（也没有锁）的表 ---------- */
typedef struct {
    uint64_t epoch;
    uint32_t live;
} mut_tab;

static mut_tab g_mut_tab;
static int g_mut_accepted;

static void *unchecked_worker(void *p)
{
    (void)p;
    /* 变异实现里没有任何 lv_owner_check / 锁：跨线程写直接生效 */
    g_mut_tab.live += 1u;
    g_mut_tab.epoch += 1u;
    g_mut_accepted = 1;
    return NULL;
}

static int mutant_cross_thread_accepted(void)
{
    pthread_t t;

    memset(&g_mut_tab, 0, sizeof(g_mut_tab));
    g_mut_tab.epoch = 42u;
    g_mut_accepted = 0;
    if (pthread_create(&t, NULL, unchecked_worker, NULL) != 0) {
        (void)fprintf(stderr, "spawn failed\n");
        return 0;
    }
    (void)pthread_join(t, NULL);
    return (g_mut_accepted != 0 && g_mut_tab.live == 1u &&
            g_mut_tab.epoch == 43u)
               ? 1
               : 0;
}

int main(void)
{
    if (!control_owner_rejected()) {
        return 0; /* 对照组失败 = 库已被破坏 -> make 判红 */
    }
    if (!mutant_cross_thread_accepted()) {
        (void)fprintf(stderr,
                      "FAIL: 变异体（无 owner 断言）未接受跨线程访问，样例失去判别力\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 去掉 owner 断言后，非 owner 线程对表的 insert/get/"
                  "remove/bump_epoch 全部被接受并改写了非原子状态（本负例对照组中"
                  "库全部返回 E_OWNER_MISMATCH）；样例如期失败。\n");
    return 1;
}
