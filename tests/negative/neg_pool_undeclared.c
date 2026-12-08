/* neg_pool_undeclared.c —— 必须失败的违规样例（规格 §4.5 / pool.h 契约）
 *
 * 违规主张：未声明的类型被默认视为可入池（「未声明」被当成「默认 Poolable」）。
 * 纪律：未声明的类型一律视为非 Poolable；三态查询保留 UNDECIDABLE（不是 PROBLEM/LEGAL）。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/pool.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_pool *p;
    lv_handle h;
    lv_err e;
    lv_tri t;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p = lv_pool_create(a, 4u, 7u);
    if (p == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }

    /* 一个类型都没有声明：42 号类型不存在 */
    e = lv_pool_acquire(p, 42u, &h);
    if (e == LV_OK) {
        BAD("未声明类型被默认可入池（不是默认可入池）");
    }
    if (e != E_NOT_POOLABLE) {
        BAD("未声明类型的准入拒绝码不是 E_NOT_POOLABLE");
    }

    t = lv_pool_is_poolable(p, 42u);
    if (t != TRI_UNDECIDABLE) {
        BAD("未声明类型的三态查询不是 UNDECIDABLE（降格成 PROBLEM/LEGAL）");
    }

    /* 声明了别的类型后，未声明类型仍不得默认入池 */
    if (lv_pool_declare_type(p, 7u, true, true, true) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    e = lv_pool_acquire(p, 42u, &h);
    if (e == LV_OK) {
        BAD("声明其它类型后，未声明类型仍被默认准入");
    }
    if (e != E_NOT_POOLABLE) {
        BAD("未声明类型的准入拒绝码不是 E_NOT_POOLABLE");
    }
    if (lv_pool_in_use(p) != 0u) {
        BAD("未声明类型的失败请求占用了容量");
    }
    lv_arena_destroy(a);
    GOOD("undeclared types are not poolable by default");
}
