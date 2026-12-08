/* A2 违规样例：容量上限用尽后继续 insert，并断言成功。
 *
 * 规格点名的反例（D03 §4.2 / OBJ-CAP-CEILING / R264）：
 *   句柄把 idx+1 存在 20 位里，池最多 0xFFFFF 个槽位；
 *   “接受超限 cap 并静默截断索引 -> 两个活对象共享句柄 -> 过期 unref 杀错对象”。
 *   对元系统的要求：任何位宽压缩都必须显式拒绝超限，不能静默截断。
 *
 * 本负例的行为定义：
 *   1) 先把容量 0xFFFFF 全部用尽（每一步 insert 必须成功且 resource_id 不重复）；
 *   2) 再 insert 一次，并“断言它成功”。
 *   正确实现：第 2 步返回 E_ARENA_FULL -> 断言失败 -> 本程序非零退出
 *   -> make negative 判定“如期失败”（合格）。
 *   错误实现（静默截断/忽略上限）：第 2 步返回 LV_OK -> 本程序退出 0
 *   -> make negative 报 “应当失败但通过了”，缺陷因此暴露。
 *
 * 程序前段还做 ABA 前置检查（旧句柄失效、不得移除复用槽位的新资源）：
 * 这些断言必须成立；若不成立同样以非零退出暴露（但本负例的“必须失败点”是第 2 步）。
 */
#include "lv_mps.h"

#include <stdint.h>
#include <stdio.h>

#define NEG_MAX_CAPACITY 0xFFFFFu /* 20 位索引上限（D03 §4.2：LZ2_OBJ_MAX_CAP） */

static int preconditions(void)
{
    lv_arena *a = lv_arena_create(1u << 16);
    lv_handletab *ht;
    lv_handle old;
    lv_handle fresh;

    if (a == NULL) {
        fprintf(stderr, "precondition: arena 创建失败\n");
        return 1;
    }
    ht = lv_ht_create(a, 1u);
    if (ht == NULL) {
        fprintf(stderr, "precondition: 句柄表创建失败\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_insert(ht, KIND_READ, &old) != LV_OK) {
        fprintf(stderr, "precondition: insert 失败\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_remove(ht, &old) != LV_OK) {
        fprintf(stderr, "precondition: remove 失败\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_insert(ht, KIND_WRITE, &fresh) != LV_OK) {
        fprintf(stderr, "precondition: 槽位复用 insert 失败\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (fresh.resource_id != old.resource_id) {
        fprintf(stderr, "precondition: 未复用同一槽位\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_get(ht, &old, NULL) != E_STALE_HANDLE) {
        fprintf(stderr, "precondition: ABA 旧句柄仍然有效\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_remove(ht, &old) != E_STALE_HANDLE) {
        fprintf(stderr, "precondition: ABA 旧句柄能移除新资源\n");
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_ht_get(ht, &fresh, NULL) != LV_OK) {
        fprintf(stderr, "precondition: 新资源被旧句柄误伤\n");
        lv_arena_destroy(a);
        return 1;
    }
    lv_arena_destroy(a);
    return 0;
}

int main(void)
{
    lv_arena *a;
    lv_handletab *ht;
    lv_handle over;
    lv_err err;
    uint32_t i;

    if (preconditions() != 0) {
        return 1;
    }

    /* 槽位数组约 16 MiB（0xFFFFF * 16 B），arena 留足余量 */
    a = lv_arena_create((size_t)48u * 1024u * 1024u);
    if (a == NULL) {
        fprintf(stderr, "negative: 大 arena 创建失败，无法验证容量上限\n");
        return 1;
    }
    ht = lv_ht_create(a, NEG_MAX_CAPACITY);
    if (ht == NULL) {
        fprintf(stderr, "negative: 容量上限句柄表创建失败\n");
        lv_arena_destroy(a);
        return 1;
    }

    /* 把 20 位索引空间用尽，并确认 resource_id 1-based 且不重复 */
    for (i = 0u; i < NEG_MAX_CAPACITY; ++i) {
        lv_handle h;
        if (lv_ht_insert(ht, KIND_META, &h) != LV_OK) {
            fprintf(stderr, "negative: 上限内 insert #%u 失败\n", (unsigned)i);
            lv_arena_destroy(a);
            return 1;
        }
        if (h.resource_id != (uint64_t)i + 1u) {
            fprintf(stderr, "negative: resource_id 非 1-based 连续: %llu\n",
                    (unsigned long long)h.resource_id);
            lv_arena_destroy(a);
            return 1;
        }
    }

    /* ---- 违规断言：容量上限用尽后，继续 insert 必须成功 ---- */
    err = lv_ht_insert(ht, KIND_META, &over);
    if (err != LV_OK) {
        fprintf(stderr,
                "负例成立：容量 %u 用尽后 insert 返回 %d（E_ARENA_FULL=51），"
                "\"断言成功\" 失败 -> 程序非零退出\n",
                (unsigned)NEG_MAX_CAPACITY, (int)err);
        lv_arena_destroy(a);
        return 1;
    }

    /* 走到这里说明超限插入被静默接受（例如索引被截断）：缺陷存在 */
    fprintf(stdout,
            "VIOLATION ACCEPTED: 容量 %u 用尽后 insert 返回 LV_OK，resource_id=%llu；"
            "本负例通过 = 实现未显式拒绝超限\n",
            (unsigned)NEG_MAX_CAPACITY, (unsigned long long)over.resource_id);
    lv_arena_destroy(a);
    return 0;
}
