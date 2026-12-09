/* neg_pybridge_nonhandle.c -- 必须失败的违规样例（B8-py：跨语言只传 lv_handle）
 *
 * 违规主张：非 lv_handle 的结构也能跨语言进入语言侧（桥会解释/承载语言对象）。
 *
 * 这是「类型上不可能」的断言用例，三层见证：
 *   1. 编译期：lv_bridge_ops 只有 6 个指针成员（没有语言对象槽位）；三个搬运入口的
 *      函数指针类型只收 const lv_handle*。任何一处被改成 void* / 语言对象类型，
 *      本文件在 -Werror 下编译失败 —— 违规在构建期就红。
 *   2. 运行期（C 侧）：伪造一个 24 字节、形状类似但不是 lv_handle 的结构，把地址
 *      当句柄传给 attach 后的 ops：语法门（gen == 0）必须拒绝（E_STALE_HANDLE），
 *      语言侧引用表一个字节都不变；桥不得把它当普通句柄交给 Python。
 *   3. 运行期（Python 侧）：lv_mps.Handle 类型不可直接实例化（tp_new 拒绝），
 *      Python 造不出「非 lv_handle 的 Handle」；真实 Handle.fields() 只回四元组。
 *
 * 任一条件不成立 -> VIOLATION -> exit 0（检出缺陷）。
 */
#include "bridge/python_internal.h"
#include "lv_mps.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

/* 编译期见证 1：句柄是 24 字节；ops 表没有语言对象槽位。 */
_Static_assert(sizeof(lv_handle) == 24u, "lv_handle is a 24-byte value");
_Static_assert(sizeof(lv_bridge_ops) == 6u * sizeof(void *),
               "lv_bridge_ops must not contain a language-object slot");

/* 编译期见证 2：搬运入口只接受 const lv_handle*（签名不符则赋值告警/编译失败）。 */
typedef lv_err (*neg_retain_fn)(const lv_handle *h);
typedef lv_err (*neg_release_fn)(const lv_handle *h);

/* 伪造的「非 lv_handle 结构」：24 字节、带一个语言对象指针字段。
 * gen 字段（字节 16..19）刻意置 0 -> 句柄表永远不会发出这种形状。 */
typedef struct {
    const void *language_object; /* 语言侧对象指针（非法跨语言载荷） */
    uint64_t    fake_tag;
    uint32_t    fake_zero; /* 对应 lv_handle.gen 的位置 = 0 */
    uint32_t    fake_tail;
} neg_not_a_handle;

_Static_assert(sizeof(neg_not_a_handle) == 24u, "fake struct must be 24 bytes to be castable");

int main(void)
{
    const lv_bridge_ops *ops = lv_bridge_python_ops();
    void *rt = NULL;
    neg_retain_fn retain_witness = NULL;
    neg_release_fn release_witness = NULL;
    neg_not_a_handle fake;
    const lv_handle *fake_h = (const lv_handle *)(const void *)&fake;
    lv_handle real = { 401u, 402u, 403u, 404u };
    uint32_t live_before = 0u;
    uint32_t live_after = 0u;
    char text[256];
    char errbuf[256];

    if (ops == NULL || ops->attach == NULL) {
        SETUP();
    }

    /* 编译期见证 2 的运行期引用：确保签名见证真正参与编译。 */
    retain_witness = ops->retain;
    release_witness = ops->release;
    if (retain_witness != ops->retain || release_witness != ops->release) {
        BAD("ops function pointers changed identity");
    }

    if (ops->attach(&rt) != LV_OK || rt == NULL) {
        SETUP();
    }
    if (lv_pybridge__live_refs(&live_before) != LV_OK) {
        (void)ops->detach(rt);
        SETUP();
    }

    memset(&fake, 0, sizeof fake);
    fake.language_object = (const void *)(uintptr_t)0xA5A5A5A5u;
    fake.fake_tag = 0x1122334455667788ull;
    fake.fake_zero = 0u; /* gen == 0：语法门必须拒绝 */
    fake.fake_tail = 0x99u;

    /* 运行期见证：非法结构不得进入语言侧逻辑（拒绝且零效果）。 */
    if (ops->retain(fake_h) != E_STALE_HANDLE) {
        BAD("non-lv_handle structure was accepted by ops.retain");
    }
    if (ops->release(fake_h) != E_STALE_HANDLE) {
        BAD("non-lv_handle structure was accepted by ops.release");
    }
    if (ops->refcount(fake_h) != 0u) {
        BAD("non-lv_handle structure produced a non-zero refcount");
    }
    if (lv_pybridge__live_refs(&live_after) != LV_OK || live_after != live_before) {
        BAD("non-lv_handle structure mutated the language-side ref table");
    }

    /* Python 侧：Handle 不可直接实例化，非 lv_handle 结构在类型层进不来。 */
    if (lv_pybridge__exec("X = lv_mps.Handle()", errbuf, sizeof errbuf) != E_INTERNAL) {
        BAD("Python could instantiate lv_mps.Handle directly (non-handle can enter)");
    }
    if (lv_pybridge__exec("Y = lv_mps.Handle(1, 2, 3, 4)", errbuf, sizeof errbuf) != E_INTERNAL) {
        BAD("Python could instantiate lv_mps.Handle with arbitrary fields");
    }

    /* 正面锚点：真实的 lv_handle 走同一张表可以往返，且四元组恰好 4 项。 */
    if (ops->retain(&real) != LV_OK) {
        (void)ops->detach(rt);
        SETUP();
    }
    text[0] = '\0';
    if (lv_pybridge__eval_handle(&real, "len(handle.fields())", text, sizeof text) != LV_OK ||
        strcmp(text, "4") != 0) {
        BAD("real lv_handle did not round-trip as exactly four fields");
    }
    if (strstr(text, "5") != NULL) {
        BAD("fields() exposed a fifth field (non-handle payload)");
    }
    if (ops->release(&real) != LV_OK) {
        BAD("release of real handle failed");
    }
    if (lv_pybridge__live_refs(&live_after) != LV_OK || live_after != live_before) {
        BAD("language-side ref table not restored after round-trip");
    }

    (void)ops->detach(rt);
    GOOD("non-lv_handle structures rejected at type level and at the syntactic gate");
}
