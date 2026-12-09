/* neg_pool_concurrent_type_shard.c -- T2 负例⑤：
 * 按 handle.type 选分片（而不是按 resource_id）—— 让 type 变成了有效性谓词
 *
 * 被禁止的实现：release/validate 用 handle->type 哈希选分片（"池按 type 分片"误读）。
 * 后果：规格 §7.3 的校验只有「句柄存在 + epoch 匹配 + gen 匹配」三条，type 是
 * **不透明标签、不是有效性谓词**（tests/unit/test_pool.c 已钉死：把 handle.type
 * 改成任意值后 validate/release 仍必须成功；台账 B1 裁决 2 同一条）。
 * 按 type 选片时，一个被改成别的值的 type 会把查找导向错误分片 -> 合法句柄被误报
 * E_STALE_HANDLE，违反 §7.3。
 *
 * 本负例做两件事：
 *   A 对照组（库）：acquire type=6，把句柄 type 伪造为 0xFFFFFFFF：
 *     validate 必须 LV_OK、release 必须 LV_OK、之后旧句柄 E_STALE_HANDLE、
 *     in_use == 0。不成立 -> exit 0（套件红）。
 *   B 变异体：本地两片模型，片号 = handle.type & 1；槽位登记在 type=6 的片 0。
 *     伪造 type=0xFFFFFFFF（片 1）后查找返回 E_STALE_HANDLE —— 合法句柄被误杀。
 *     若变异体竟然不误杀，说明样例失去判别力 -> exit 0。
 *
 * EXIT-CODE 约定：exit 1 = 对照组成立且变异体展示违规；exit 0 = 任一组不如期。
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "lv_mps.h"
#include "kernel/pool.h"
#include "kernel/sync.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---------- A 对照组：type 不参与校验（库） ---------- */

static int control_holds(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_pool *p;
    lv_handle h;
    lv_handle forged;
    int ok = 1;

    if (a == NULL) {
        return 0;
    }
    p = lv_pool_create(a, 4u, 0x544F4E35ull);
    if (p == NULL) {
        lv_arena_destroy(a);
        return 0;
    }
    if (lv_pool_declare_type(p, 6u, true, true, true) != LV_OK) {
        ok = 0;
    }
    if (ok && lv_pool_acquire(p, 6u, &h) != LV_OK) {
        ok = 0;
    }
    forged = h;
    forged.type = 0xFFFFFFFFu; /* 不透明标签被改成任意值 */
    if (ok && lv_pool_validate(p, &forged) != LV_OK) {
        (void)fprintf(stderr,
                      "FAIL: 对照组不成立 —— 伪造 type 的合法句柄 validate 不是 LV_OK；"
                      "§7.3 的 type 不参与校验已被破坏\n");
        ok = 0;
    }
    if (ok && lv_pool_release(p, &forged) != LV_OK) {
        (void)fprintf(stderr,
                      "FAIL: 对照组不成立 —— 伪造 type 的合法句柄 release 不是 LV_OK\n");
        ok = 0;
    }
    if (ok && lv_pool_in_use(p) != 0u) {
        (void)fprintf(stderr, "FAIL: 对照组不成立 —— 归还后 in_use 不是 0\n");
        ok = 0;
    }
    if (ok && lv_pool_validate(p, &h) != E_STALE_HANDLE) {
        (void)fprintf(stderr,
                      "FAIL: 对照组不成立 —— 已归还句柄 validate 不是 E_STALE_HANDLE\n");
        ok = 0;
    }
    lv_pool_destroy(p);
    lv_arena_destroy(a);
    return ok;
}

/* ---------- B 变异体：按 handle.type 选分片 ---------- */

static int mutant_shard_of_type(uint32_t type)
{
    return (int)(type & 1u); /* 两片：type 低位选片（被禁止的做法） */
}

static int mutant_shard_of_rid(uint64_t rid)
{
    return (int)((rid - 1u) & 1u); /* 正解：rid 是句柄的查找键，分片随槽位固定 */
}

static int mutant_shows_violation(void)
{
    lv_handle h;
    lv_handle forged;
    int slot_shard;

    (void)memset(&h, 0, sizeof h);
    h.pool_epoch = 1u;
    h.resource_id = 1u; /* rid=1 -> 槽位索引 0 -> 片 0 */
    h.gen = 1u;
    h.type = 6u;
    slot_shard = mutant_shard_of_type(h.type);
    if (slot_shard != 0) {
        (void)fprintf(stderr, "FAIL: 变异体前提不成立（type=6 不在片 0）\n");
        return 0;
    }
    forged = h;
    forged.type = 0xFFFFFFFFu;
    {
        /* 变异体语义：validate 用 handle.type 选片；选错片 = 查不到 = E_STALE_HANDLE */
        lv_err mutant_err = (mutant_shard_of_type(forged.type) != slot_shard)
                                ? E_STALE_HANDLE
                                : LV_OK;

        if (mutant_err == LV_OK) {
            (void)fprintf(stderr,
                          "FAIL: 变异体未被检出（按 type 选片竟然没有误杀伪造 type 的句柄）\n");
            return 0;
        }
        (void)fprintf(stderr,
                      "VIOLATION: 按 handle.type 选分片时，伪造 type(0x%08X) 的**合法**句柄"
                      " 被误报 E_STALE_HANDLE=%d；而按 rid 选分片（(rid-1)&1=%d）与槽位所在分片"
                      " 一致。§7.3「校验只有存在/epoch/gen」被破坏。样例如期失败。\n",
                      (unsigned)forged.type, (int)mutant_err,
                      mutant_shard_of_rid(forged.resource_id));
        (void)fprintf(stderr,
                      "（对照组的真库实现：同一句柄 validate/release 都是 LV_OK）\n");
    }
    return 1;
}

int main(void)
{
    if (!control_holds()) {
        return 0;
    }
    if (!mutant_shows_violation()) {
        return 0;
    }
    return 1;
}
