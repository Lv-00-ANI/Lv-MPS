/* neg_pybridge_release_zero_effect.c -- 必须失败的违规样例（B8v U-4：失败零效果）
 *
 * 违规主张：语言侧 release 返回失败时，语言侧引用计数已经被改变。
 *   正确行为（bridge.h:61-67 的 U-4 裁定）：先校验后修改；失败时计数逐项不变，
 *   后续可重试，detach 门仍以真实计数为准。
 *
 * 判据：
 *   - 注入「校验已过、尚未修改」的 release 失败 -> E_INTERNAL；
 *   - 失败后 refcount 必须仍为 2（不得被吞成 1 / 0）；
 *   - 语言侧 (handle -> count) 表项数不变、归零释放次数不变；
 *   - 归还一个本语言侧没有引用的句柄 -> E_STALE_HANDLE，不得影响别的句柄计数；
 *   - 清除注入后重试成功，最终计数归零。
 * 任一条件不成立 -> 打印 VIOLATION 并 exit 0（make negative 报 FAIL = 检出缺陷）。
 */
#include "bridge/python_internal.h"

#include <stdint.h>
#include <stdio.h>

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

int main(void)
{
    const lv_bridge_ops *ops = lv_bridge_python_ops();
    void *rt = NULL;
    lv_handle h = { 101u, 102u, 103u, 104u };
    lv_handle absent = { 201u, 202u, 203u, 204u };
    uint64_t released_before = 0u;
    uint64_t released_after = 0u;
    uint32_t live_before = 0u;
    uint32_t live_after = 0u;

    if (ops == NULL || ops->attach == NULL) {
        SETUP();
    }
    if (ops->attach(&rt) != LV_OK || rt == NULL) {
        SETUP();
    }

    /* 建立计数 2 */
    if (ops->retain(&h) != LV_OK || ops->retain(&h) != LV_OK) {
        (void)ops->detach(rt);
        SETUP();
    }
    if (ops->refcount(&h) != 2u) {
        BAD("setup: refcount != 2");
    }
    if (lv_pybridge__released_count(&released_before) != LV_OK ||
        lv_pybridge__live_refs(&live_before) != LV_OK) {
        (void)ops->detach(rt);
        SETUP();
    }

    /* 注入 release 失败：校验已过、修改尚未发生 */
    if (lv_pybridge__inject(LV_PY_INJ_RELEASE_FAIL) != LV_OK) {
        (void)ops->detach(rt);
        SETUP();
    }
    if (ops->release(&h) != E_INTERNAL) {
        BAD("injected release failure was not reported as E_INTERNAL");
    }
    if (ops->refcount(&h) != 2u) {
        BAD("failed release changed the language-side refcount (zero-effect violated)");
    }
    if (lv_pybridge__live_refs(&live_after) != LV_OK || live_after != live_before) {
        BAD("failed release changed the language-side ref table shape");
    }
    if (lv_pybridge__released_count(&released_after) != LV_OK ||
        released_after != released_before) {
        BAD("failed release emitted a release-to-zero event");
    }
    /* 失败是可重试的：同一注入下再失败一次，断言仍不变 */
    if (ops->release(&h) != E_INTERNAL || ops->refcount(&h) != 2u) {
        BAD("retry after failed release did not keep zero-effect");
    }

    /* 表外句柄：E_STALE_HANDLE，且不得影响 h 的计数（先校验后修改） */
    if (ops->release(&absent) != E_STALE_HANDLE) {
        BAD("release of an unreferenced handle did not return E_STALE_HANDLE");
    }
    if (ops->refcount(&h) != 2u || ops->refcount(&absent) != 0u) {
        BAD("failed release of another handle mutated counts");
    }

    /* 清除注入后可修复 */
    if (lv_pybridge__inject(LV_PY_INJ_NONE) != LV_OK) {
        (void)ops->detach(rt);
        SETUP();
    }
    if (ops->release(&h) != LV_OK || ops->release(&h) != LV_OK) {
        BAD("release retry after clearing injection failed");
    }
    if (ops->refcount(&h) != 0u) {
        BAD("refcount not zero after successful releases");
    }
    if (ops->detach(rt) != LV_OK) {
        BAD("detach failed after refs returned to zero");
    }
    GOOD("release failure is zero-effect: refcount/table/release-events unchanged, retry works");
}
