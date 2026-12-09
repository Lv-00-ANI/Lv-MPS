/* neg_pybridge_detach_with_refs.c -- 必须失败的违规样例（B8-py：detach 时有引用）
 *
 * 违规主张：语言侧仍有引用时 detach 成功 —— 解释器被 finalize，语言侧持有的句柄
 *   被静默丢弃（bridge.h「detach 前必须所有引用归零 → 不静默丢弃」）。
 *
 * 本样例直接调语言侧 ops.detach（绕过协议层记账）：要钉住的是**真桥自己的门**——
 * 桥协议层看不到语言侧自持引用（G72），真桥必须自己拒绝。
 *
 * 判据：
 *   - ops.retain 后 ops.detach -> E_NOT_READY；
 *   - 被拒的 detach 不得改变解释器状态（Py_IsInitialized 仍为 1）与引用计数；
 *   - Python 侧 bind 的自持引用同样挡住 detach；
 *   - 全部归零后 detach 成功，且 Py_IsInitialized 为 0。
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
    lv_handle h = { 301u, 302u, 303u, 304u };
    int initialized = -1;
    int gil_held = -1;
    char errbuf[256];

    if (ops == NULL || ops->attach == NULL) {
        SETUP();
    }
    if (ops->attach(&rt) != LV_OK || rt == NULL) {
        SETUP();
    }
    if (lv_pybridge__py_state(&initialized, &gil_held) != LV_OK || initialized != 1) {
        (void)ops->detach(rt);
        SETUP();
    }

    /* 语言侧 ops 引用未归零：detach 必须被拒 */
    if (ops->retain(&h) != LV_OK) {
        (void)ops->detach(rt);
        SETUP();
    }
    if (ops->detach(rt) == LV_OK) {
        BAD("detach succeeded while a language-side reference was outstanding");
    }
    if (ops->detach(rt) != E_NOT_READY) {
        BAD("detach with outstanding refs did not report E_NOT_READY");
    }
    if (lv_pybridge__py_state(&initialized, &gil_held) != LV_OK || initialized != 1) {
        BAD("rejected detach finalized the interpreter (silent discard)");
    }
    if (ops->refcount(&h) != 1u) {
        BAD("rejected detach changed the language-side refcount");
    }
    if (ops->release(&h) != LV_OK) {
        BAD("release after rejected detach failed");
    }

    /* Python 侧自持引用（bind）：桥协议层看不到，真桥必须拒绝 */
    if (lv_pybridge__exec("self_ref = lv_mps.bind(301, 302, 303, 304)", errbuf, sizeof errbuf) !=
        LV_OK) {
        (void)ops->detach(rt);
        SETUP();
    }
    if (ops->detach(rt) == LV_OK) {
        BAD("detach succeeded while a Python-owned reference was outstanding");
    }
    if (ops->detach(rt) != E_NOT_READY) {
        BAD("detach with Python-owned refs did not report E_NOT_READY");
    }
    if (lv_pybridge__py_state(&initialized, &gil_held) != LV_OK || initialized != 1) {
        BAD("rejected detach (Python-owned ref) finalized the interpreter");
    }
    if (lv_pybridge__exec("del self_ref", errbuf, sizeof errbuf) != LV_OK) {
        BAD("Python-side del of the self reference failed");
    }

    /* 全部归零后才允许 detach，且 detach 是 attach 的逆 */
    if (ops->detach(rt) != LV_OK) {
        BAD("detach failed after all references returned to zero");
    }
    if (lv_pybridge__py_state(&initialized, &gil_held) != LV_OK || initialized != 0) {
        BAD("detach did not finalize the interpreter (Py_IsInitialized still true)");
    }
    GOOD("detach with outstanding refs rejected with E_NOT_READY; interpreter stays alive");
}
