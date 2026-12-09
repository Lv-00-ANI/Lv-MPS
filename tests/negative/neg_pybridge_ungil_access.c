/* neg_pybridge_ungil_access.c -- 必须失败的违规样例（B8-py：GIL 纪律）
 *
 * 违规主张：不持 GIL 也可以执行 PyObject 操作（GIL 纪律只是约定，不是硬约束）。
 *
 * 构造：attach 真解释器后，attach 线程已交还 GIL（PyEval_SaveThread）；本样例
 * 起一个**从未调用过 PyGILState_Ensure 的裸 pthread**，在其中直接调用
 * lv_pybridge__probe_ungil_access() —— 该探针故意不做 GIL 获取，直接 PyDict_New()。
 *
 * 判据（与本仓负例惯例一致：违规成立 -> exit 0；纪律成立 -> exit 非 0）：
 *   - CPython 3.14（GIL 构建）让无 GIL 的 PyObject 操作直接崩溃（访问空线程状态）
 *     -> 进程非零退出 -> make negative 判「如期失败」= GIL 纪律被强制；
 *   - 若某构建/实现让该调用**静默成功** -> 探针返回 1 -> 本程序打印 VIOLATION 并
 *     exit 0 -> make negative 判「unexpectedly passed」= 检出违规。
 *
 * 即「若可构造」：可构造，且构造出来的唯一安全结果是进程无法完成该调用。
 */
#include "bridge/python_internal.h"

#include <pthread.h>
#include <stdio.h>

static void *ungil_worker(void *arg)
{
    int *result = (int *)arg;
    *result = lv_pybridge__probe_ungil_access();
    return NULL;
}

int main(void)
{
    const lv_bridge_ops *ops = lv_bridge_python_ops();
    void *rt = NULL;
    pthread_t thread;
    int result = -1;

    if (ops == NULL || ops->attach == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: no python ops\n");
        return 2;
    }
    if (ops->attach(&rt) != LV_OK || rt == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: attach\n");
        return 2;
    }
    (void)printf("neg_pybridge_ungil_access: attempting PyObject op from a non-GIL thread...\n");
    (void)fflush(stdout);
    if (pthread_create(&thread, NULL, ungil_worker, &result) != 0) {
        (void)ops->detach(rt);
        (void)fprintf(stderr, "SETUP FAILED: pthread_create\n");
        return 2;
    }
    (void)pthread_join(thread, NULL);

    /* 只有「无 GIL 的 PyObject 操作被静默接受」才是违规。 */
    if (result == 1) {
        (void)printf("VIOLATION: PyObject operation ran without the GIL and returned an object\n");
        (void)ops->detach(rt);
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: un-GIL PyObject access was not silently accepted (probe=%d); "
                  "GIL discipline holds\n",
                  result);
    (void)ops->detach(rt);
    return 1;
}
