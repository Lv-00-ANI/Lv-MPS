/* neg_pool_not_poolable.c —— 必须失败的违规样例（规格 §4.5 / pool.h 契约）
 *
 * 违规主张：已声明但缺一个 Poolable 谓词的类型仍可入池（未返回 E_NOT_POOLABLE）。
 * Poolable T = queryable 且 releasable 且 serializable，三个谓词缺一不可。
 *
 * 判读方式（与 Makefile 的 negative 目标一致）：
 *   退出码 0  = 违规主张成立（实现发生违反） -> make negative 判定「应当失败但通过了」
 *   退出码非 0 = 违规主张如期失败（实现正确） -> make negative 判定「OK: failed as expected」
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/pool.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_pool *p;
    lv_handle h;
    lv_err e;

    if (a == NULL) {
        SETUP();
    }
    p = lv_pool_create(a, 4u, 1u);
    if (p == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    /* 容量留足（4），排除「满池」这一竞争解释：类型层必须先拒绝 */
    if (lv_pool_declare_type(p, 10u, true, false, true) != LV_OK ||   /* 缺 releasable */
        lv_pool_declare_type(p, 11u, false, true, true) != LV_OK ||   /* 缺 queryable */
        lv_pool_declare_type(p, 12u, true, true, false) != LV_OK) {   /* 缺 serializable */
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (lv_pool_in_use(p) != 0u) {
        BAD("声明阶段产生了在池资源");
    }

    e = lv_pool_acquire(p, 10u, &h);
    if (e == LV_OK) {
        BAD("缺 releasable 谓词的类型被准入（未返回 E_NOT_POOLABLE）");
    }
    if (e != E_NOT_POOLABLE) {
        BAD("类型层拒绝没有发射 E_NOT_POOLABLE（与 E_POOL_FULL/E_POOL_GONE 混用）");
    }

    e = lv_pool_acquire(p, 11u, &h);
    if (e == LV_OK) {
        BAD("缺 queryable 谓词的类型被准入（未返回 E_NOT_POOLABLE）");
    }
    if (e != E_NOT_POOLABLE) {
        BAD("类型层拒绝没有发射 E_NOT_POOLABLE");
    }

    e = lv_pool_acquire(p, 12u, &h);
    if (e == LV_OK) {
        BAD("缺 serializable 谓词的类型被准入（未返回 E_NOT_POOLABLE）");
    }
    if (e != E_NOT_POOLABLE) {
        BAD("类型层拒绝没有发射 E_NOT_POOLABLE");
    }

    /* 失败请求不得占用容量：池仍空着 */
    if (lv_pool_in_use(p) != 0u) {
        BAD("被拒的类型请求占用了池槽位（失败不是原子的）");
    }
    lv_arena_destroy(a);
    GOOD("non-poolable types rejected with E_NOT_POOLABLE");
}
