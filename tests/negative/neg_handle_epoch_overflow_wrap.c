/* neg_handle_epoch_overflow_wrap.c -- T1-b 变异 M3 的负例：
 * epoch 计数器到 UINT64_MAX 时**回绕**而不是显式拒绝
 *
 * 被禁止的实现（变异 M3）：
 *   cur = counter;  counter = cur + 1;   （不判耗尽：MAX + 1 回绕成 0）
 *   return cur;                          （于是发号序列 ... MAX-1, MAX, 0, 1 ...）
 * 回绕会让"新表复用早已发放过的 epoch"，旧表句柄因此复活，直接破坏 I2 的
 * 跨池隔离载体。更具体：0 是"未初始化/伪造"句柄的哨兵值，且 create_epoch 允许
 * 调用方显式指定 0；自动发号回绕到 0 后，一张自动表会与一个显式 0 号池互相
 * 接受对方句柄 —— 两个独立池被别名化，过期 unref 会杀错对象。
 *
 * 本负例做两件事：
 *   A 对照组（库）：
 *     1) lv_ht_next_epoch_from(UINT64_MAX) 必须返回 TRI_PROBLEM 且不写 *out；
 *     2) MAX-1 仍可发放；
 *     3) 用公共路径把计数器推到顶：create_epoch(UINT64_MAX-1) 成功后，
 *        lv_ht_create 必须返回 NULL（显式拒绝，绝不回绕）。
 *     若对照组失败，说明库的"到顶拒绝"被破坏 -> exit 0（套件红）。
 *   B 变异体：本地模拟"回绕发号"，演示发号序列过顶后回到 0，并用真实库的
 *     create_epoch(0) 构造"显式 0 号池"，证明回绕出的 0 号自动 epoch 会与它
 *     互相接受句柄（跨池别名）。若回绕没有发生 / 别名没有出现，说明样例
 *     失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定：exit 1 = 样例如期失败；exit 0 = 任一组不如期（make 判红）。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/internal.h"

#include <stdint.h>
#include <stdio.h>

/* ---------- A 对照组 ---------- */
static int control_overflow_refused(void)
{
    uint64_t out = 0x123456789ABCDEFull;
    lv_arena *a;
    lv_handletab *pin;

    /* 1) 纯函数边界：MAX 必须拒绝，且不写 *out（无副作用） */
    if (lv_ht_next_epoch_from(UINT64_MAX, &out) != TRI_PROBLEM) {
        (void)fprintf(stderr, "FAIL: lv_ht_next_epoch_from(UINT64_MAX) 未拒绝\n");
        return 0;
    }
    if (out != 0x123456789ABCDEFull) {
        (void)fprintf(stderr, "FAIL: 耗尽路径写坏了 *out（有副作用）\n");
        return 0;
    }
    /* 2) MAX-1 仍可发放 */
    out = 0u;
    if (lv_ht_next_epoch_from(UINT64_MAX - 1u, &out) != TRI_LEGAL ||
        out != UINT64_MAX - 1u) {
        (void)fprintf(stderr, "FAIL: lv_ht_next_epoch_from(MAX-1) 边界错误\n");
        return 0;
    }

    /* 3) 用公共路径把进程级计数器推到 UINT64_MAX：
     *    create_epoch(MAX-1) 成功后计数器 = MAX（"显式值也推进计数器"）。 */
    a = lv_arena_create(64u * 1024u);
    if (a == NULL) {
        (void)fprintf(stderr, "FAIL: arena 创建失败，无法判定\n");
        return 0;
    }
    pin = lv_ht_create_epoch(a, 1u, UINT64_MAX - 1u);
    if (pin == NULL) {
        (void)fprintf(stderr, "FAIL: create_epoch(MAX-1) 失败\n");
        lv_arena_destroy(a);
        return 0;
    }
    if (lv_ht_create(a, 1u) != NULL) {
        (void)fprintf(stderr,
                      "FAIL: 计数器到顶后 lv_ht_create 仍成功 —— "
                      "显式拒绝（不回绕）已被破坏\n");
        lv_arena_destroy(a);
        return 0;
    }
    /* 注意：到这里进程级自动配额已被永久耗尽（这是该判据的自然推论）。
     * 后续只用显式 epoch 接口，不需要自动配额。 */
    lv_arena_destroy(a);
    return 1;
}

/* ---------- B 变异体：回绕发号 ---------- */
static uint64_t g_mut_counter = UINT64_MAX - 1u;

static lv_tri mutant_next(uint64_t *out)
{
    uint64_t cur = g_mut_counter;

    if (out != NULL) {
        *out = cur;
    }
    g_mut_counter = cur + 1u; /* 变异：MAX + 1 无符号回绕成 0 */
    return TRI_LEGAL;
}

static int mutant_wrap_demonstrated(void)
{
    uint64_t e0 = 0u;
    uint64_t e1 = 0u;
    uint64_t e2 = 0u;
    lv_arena *a;
    lv_handletab *pool0;
    lv_handletab *wrapped;
    lv_handle h0;
    lv_handle hw;
    int alias;

    if (mutant_next(&e0) != TRI_LEGAL || mutant_next(&e1) != TRI_LEGAL ||
        mutant_next(&e2) != TRI_LEGAL) {
        (void)fprintf(stderr, "FAIL: 变异体发号失败\n");
        return 0;
    }
    /* 回绕序列：MAX-1, MAX, 0 */
    if (e0 != UINT64_MAX - 1u || e1 != UINT64_MAX || e2 != 0u) {
        (void)fprintf(stderr,
                      "FAIL: 变异体未按预期回绕（%llu,%llu,%llu）\n",
                      (unsigned long long)e0, (unsigned long long)e1,
                      (unsigned long long)e2);
        return 0;
    }

    /* 用真实库演示危害：显式 0 号池与"回绕出的自动 0 号表"互相接受句柄。 */
    a = lv_arena_create(64u * 1024u);
    if (a == NULL) {
        (void)fprintf(stderr, "FAIL: arena 创建失败，无法判定\n");
        return 0;
    }
    pool0 = lv_ht_create_epoch(a, 4u, 0u); /* 显式 epoch 0：契约允许 */
    wrapped = lv_ht_create_epoch(a, 4u, e2); /* e2 == 0：回绕后的"自动"值 */
    if (pool0 == NULL || wrapped == NULL) {
        (void)fprintf(stderr, "FAIL: 构造演示表失败\n");
        lv_arena_destroy(a);
        return 0;
    }
    if (lv_ht_insert(pool0, KIND_READ, &h0) != LV_OK ||
        lv_ht_insert(wrapped, KIND_WRITE, &hw) != LV_OK) {
        (void)fprintf(stderr, "FAIL: 插入演示句柄失败\n");
        lv_arena_destroy(a);
        return 0;
    }
    /* 两个独立池、rid/gen 布局相同、epoch 都是 0：句柄结构无表身份 ->
     * 互相接受 = 跨池别名（正是回绕会造成的后果）。 */
    alias = (lv_ht_get(pool0, &hw, NULL) == LV_OK &&
             lv_ht_get(wrapped, &h0, NULL) == LV_OK);
    lv_arena_destroy(a);

    if (!alias) {
        (void)fprintf(stderr,
                      "FAIL: 回绕到 0 未造成跨池别名（样例失去判别力）\n");
        return 0;
    }
    return 1;
}

int main(void)
{
    if (!control_overflow_refused()) {
        return 0; /* 对照组失败 = 库已被破坏 -> make 判红 */
    }
    if (!mutant_wrap_demonstrated()) {
        return 0;
    }
    (void)fprintf(stderr,
                  "VIOLATION: 计数器到 UINT64_MAX 后回绕到 0（发号序列 MAX-1,MAX,0），"
                  "自动 0 号表与显式 0 号池互相接受句柄 -> 跨池别名；样例如期失败。\n");
    return 1;
}
