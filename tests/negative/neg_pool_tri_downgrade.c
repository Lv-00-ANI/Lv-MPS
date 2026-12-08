/* neg_pool_tri_downgrade.c —— 必须失败的违规样例（规格 §13.0 三态契约）
 *
 * 违规主张：Poolable 三态映射被降格或顶替：
 *   合法      = 三谓词全真
 *   有问题    = 已声明但缺谓词（有明确违反）
 *   无法判定  = 未声明 / 池不可达（没有判据，不是「有问题」）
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

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        return 2;
    }
    p = lv_pool_create(a, 4u, 3u);
    if (p == NULL) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }
    if (lv_pool_declare_type(p, 1u, true, true, true) != LV_OK ||
        lv_pool_declare_type(p, 2u, true, true, false) != LV_OK) {
        (void)fprintf(stderr, "SETUP FAILED\n");
        lv_arena_destroy(a);
        return 2;
    }

    if (lv_pool_is_poolable(p, 1u) != TRI_LEGAL) {
        BAD("三谓词全真未判 LEGAL");
    }
    if (lv_pool_is_poolable(p, 2u) != TRI_PROBLEM) {
        BAD("已声明但缺谓词未判 PROBLEM（明确违反被当成无法判定/合法）");
    }
    if (lv_pool_is_poolable(p, 3u) != TRI_UNDECIDABLE) {
        BAD("未声明类型未判 UNDECIDABLE：无法判定被降格成 PROBLEM 或误判成 LEGAL");
    }
    if (lv_pool_is_poolable(NULL, 1u) != TRI_UNDECIDABLE) {
        BAD("池不可达时三态未判 UNDECIDABLE（外部状态不可得却给出结论）");
    }

    lv_pool_destroy(p);
    if (lv_pool_is_poolable(p, 1u) != TRI_UNDECIDABLE) {
        BAD("池销毁后三态未判 UNDECIDABLE（池不可达不得给出合法/有问题）");
    }
    lv_arena_destroy(a);
    GOOD("tri-state mapping preserved (LEGAL/PROBLEM/UNDECIDABLE)");
}
