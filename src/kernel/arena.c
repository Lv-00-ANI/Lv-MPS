/* lv-MPS per-call arena —— 规格 §7.7 [融合-6]
 *
 * 规格判据（§7.7）：
 *   - 单次调用缓冲区归入 per-call arena，调用返回时整个 arena 释放，常数时间；
 *   - 桥不得对单次调用缓冲区执行独立的 free（I1）；
 *   - 桥不得分配交还给内核的内存，只能填充内核给的缓冲区（I3）。
 *
 * 本包（A1）验收判据：
 *   1. create 只调用一次 malloc（控制块与数据区同一整块）；alloc 只做指针加法；
 *   2. alloc 无法满足时返回 NULL —— 不崩溃、不静默截断、不消耗容量；
 *   3. 对齐支持 1/2/4/8/16（闭集），其余对齐返回 NULL；
 *   4. reset 为 O(1)：只回绕 bump 指针，不逐块释放；
 *   5. lv_arena_used 返回已消耗字节数（含对齐填充）。
 *
 * 语义边界（规格未定义，本实现的选择，登记于 audit/report-A1.md）：
 *   - n == 0：零长度请求不推进已用字节；但由于对齐填充的需要，
 *     零长度请求仍可能失败（返回 NULL）。
 *   - capacity == 0：create 成功；任何 n > 0 的请求返回 NULL。
 *   - 空指针入参：alloc 返回 NULL；reset/destroy 为空操作；used 返回 0。
 *
 * 内存布局（单次 malloc，整块）：
 *
 *   raw ──> [ struct lv_arena (补齐到 16 字节) ][ 15 字节余量 ][ capacity 字节数据区 ]
 *                 ^                                          ^
 *                 a = (lv_arena *)raw                         base = 16 字节对齐起点
 *
 * base 由 lv_align_up 从 raw + 头部长度算出，因此即使 malloc 只保证
 * max_align_t 对齐，数据区起点也一定是 16 字节对齐的。
 * destroy 只需 free(a) —— 因为 a == raw，即整块的起点。
 */
#include "lv_mps.h"

#include <stdint.h>
#include <stdlib.h>

/* 支持的最大对齐（闭集 1/2/4/8/16 的上界） */
#define LV_ARENA_MAX_ALIGN 16u

/* 控制块占用字节数，向上补齐到 LV_ARENA_MAX_ALIGN */
#define LV_ARENA_HDR_BYTES \
    (((sizeof(struct lv_arena) + (LV_ARENA_MAX_ALIGN - 1u)) / LV_ARENA_MAX_ALIGN) * LV_ARENA_MAX_ALIGN)

/* 数据区起点最多需要的对齐余量 */
#define LV_ARENA_SLACK (LV_ARENA_MAX_ALIGN - 1u)

struct lv_arena {
    unsigned char *base; /* 数据区起点（LV_ARENA_MAX_ALIGN 对齐） */
    size_t capacity;     /* 数据区总字节数 */
    size_t used;         /* bump 偏移：已消耗字节数（含对齐填充） */
};

/* 对齐值是否属于闭集 {1,2,4,8,16} */
static bool lv_align_ok(size_t align)
{
    return align == 1u || align == 2u || align == 4u || align == 8u || align == 16u;
}

/* 把地址 p 向上对齐到 align（align 必须是 2 的幂） */
static unsigned char *lv_align_up(unsigned char *p, size_t align)
{
    uintptr_t value = (uintptr_t)p;
    uintptr_t mask = (uintptr_t)align - 1u;
    return (unsigned char *)((value + mask) & ~mask);
}

lv_arena *lv_arena_create(size_t capacity)
{
    /* 容量加上头部与对齐余量若会溢出 size_t，直接拒绝（规格判据 2：不静默截断） */
    if (capacity > SIZE_MAX - LV_ARENA_HDR_BYTES - LV_ARENA_SLACK) {
        return NULL;
    }

    size_t total = LV_ARENA_HDR_BYTES + LV_ARENA_SLACK + capacity;
    unsigned char *raw = (unsigned char *)malloc(total);
    if (raw == NULL) {
        return NULL;
    }

    struct lv_arena *a = (struct lv_arena *)raw;
    a->base = lv_align_up(raw + LV_ARENA_HDR_BYTES, LV_ARENA_MAX_ALIGN);
    a->capacity = capacity;
    a->used = 0;
    return a;
}

void lv_arena_destroy(lv_arena *a)
{
    /* a 即整块起点；free(NULL) 是合法的空操作 */
    free(a);
}

void *lv_arena_alloc(lv_arena *a, size_t n, size_t align)
{
    if (a == NULL || !lv_align_ok(align)) {
        return NULL;
    }

    size_t mask = align - 1u;
    /* used <= capacity <= SIZE_MAX - 47，故 used + mask 不会溢出 */
    size_t aligned = (a->used + mask) & ~mask;

    /* 对齐填充本身放不下：无法满足，且不消耗任何容量 */
    if (aligned > a->capacity) {
        return NULL;
    }

    /* 零长度请求不推进 bump 指针；但上面的对齐填充检查仍可能让它失败（返回 NULL） */
    if (n == 0u) {
        return a->base + aligned;
    }

    /* 载荷放不下：无法满足，且不消耗任何容量（不静默截断） */
    if (n > a->capacity - aligned) {
        return NULL;
    }

    a->used = aligned + n;
    return a->base + aligned;
}

void lv_arena_reset(lv_arena *a)
{
    if (a != NULL) {
        a->used = 0; /* O(1)：只回绕 bump 指针，不做逐块释放 */
    }
}

size_t lv_arena_used(const lv_arena *a)
{
    return a == NULL ? 0u : a->used;
}
