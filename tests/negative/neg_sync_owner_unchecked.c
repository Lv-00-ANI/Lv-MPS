/* neg_sync_owner_unchecked.c -- 变异体 M6 的负例：单写者断言不看线程身份
 *
 * 被禁止的实现（变异 M6）：lv_owner_check 恒返回 true（或只比较一个从不更新的
 * 标志），于是"非 owner 线程访问对象"永远不会被发现。单写者纪律就从
 * 「可执行检查」退化成「注释」——正是 sync.h 想避免的那种退步。
 *
 * 本负例做两件事：
 *   A 对照组（库）：主线程 bind 后，工作线程 check 必须 false；
 *     工作线程 bind（交接）后，工作线程 check 必须 true、主线程必须 false；
 *     零值（未绑定）guard 必须 false（fail-closed）。
 *   B 变异体：本地实现一个"恒 true"的 check，工作线程用它检查主线程的 guard
 *     必须得到 true —— 即禁止的"漏报"确实会出现。
 *
 * EXIT-CODE 约定（与本项目 tests/negative 一致）：
 *   exit 1 = 库实现满足性质 且 变异体展示出被禁止的行为 ==> 样例如期失败，make 判 OK
 *   exit 0 = 任一组不如期 ==> make 判 "FAIL: unexpectedly passed"，要求修样例或实现
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "kernel/sync.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    lv_owner_guard *g;
    bool            before_bind;
    bool            after_bind;
    bool            bad_check_result;
} probe_ctx;

/* 变异体：忽略线程身份、恒报"我就是 owner" */
static bool bad_check(const lv_owner_guard *g)
{
    (void)g;
    return true;
}

static void *probe_worker(void *arg)
{
    probe_ctx *c = (probe_ctx *)arg;

    c->before_bind = lv_owner_check(c->g); /* 主线程是 owner：必须 false */
    c->bad_check_result = bad_check(c->g); /* 变异体：恒 true */
    lv_owner_bind(c->g);                   /* 所有权交接 */
    c->after_bind = lv_owner_check(c->g);  /* 新 owner 是当前线程：必须 true */
    return NULL;
}

int main(void)
{
    lv_owner_guard g;
    lv_owner_guard zero;
    probe_ctx c;
    pthread_t t;
    bool main_after_join;

    /* ---------- A 对照组 ---------- */
    zero.owner = 0u;
    if (lv_owner_check(&zero)) {
        (void)fprintf(stderr, "FAIL: 对照组失败（未绑定 guard 竟判通过）\n");
        return 0;
    }
    g.owner = 0u;
    lv_owner_bind(&g); /* 主线程成为 owner */
    if (!lv_owner_check(&g)) {
        (void)fprintf(stderr, "FAIL: 对照组失败（绑定线程自己 check 为 false）\n");
        return 0;
    }

    c.g = &g;
    c.before_bind = true;
    c.after_bind = false;
    c.bad_check_result = false;
    if (pthread_create(&t, NULL, probe_worker, &c) != 0) {
        return 0;
    }
    (void)pthread_join(t, NULL);

    main_after_join = lv_owner_check(&g);
    if (c.before_bind) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（非 owner 线程的 check 没返回 false）\n");
        return 0;
    }
    if (!c.after_bind) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（交接后的新 owner check 为 false）\n");
        return 0;
    }
    if (main_after_join) {
        (void)fprintf(stderr,
                      "FAIL: 对照组失败（交接后主线程仍被判为 owner）\n");
        return 0;
    }

    /* ---------- B 变异体 ---------- */
    if (!c.bad_check_result) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未被检出（恒 true 的 check 竟返回 false）\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 不看线程身份的 owner check 对非 owner 线程返回 true"
                  "（漏报外部访问）；对照组的真 check 全部如期；样例如期失败。\n");
    return 1;
}
