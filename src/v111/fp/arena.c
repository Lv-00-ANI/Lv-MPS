/* lv-MPS v1.11 fixed point: bounded arena (M0.A1).
 *
 * Implements kernel/fixed_point.h arena contract:
 *   - the lv_arena control block lives at the start of caller-provided storage;
 *     allocation starts after a LVMPS_ARENA_ALIGNMENT-aligned control block;
 *   - lvmps_arena_capacity() reports the bytes available for allocations
 *     (storage size minus control block/alignment overhead), so that a
 *     successful exact fill reaches used == capacity;
 *   - no heap fallback exists anywhere in this translation unit; allocation
 *     failure leaves both *out and the arena state unchanged (strong
 *     guarantee);
 *   - instances are single-owner and not internally synchronized.
 *
 * Error mapping (fixed_point.h):
 *   NULL pointers, misaligned storage, bad align, bad/failed marks -> E_INTERNAL
 *   caller storage too small / capacity exhausted                    -> E_ARENA_FULL
 */
#include "internal/fp/fp_internal.h"

#include <lvmps/kernel/fixed_point.h>

#include <stddef.h>
#include <stdint.h>

#define FP_ARENA_MAGIC UINT64_C(0x4c564152454e4131) /* "LVARENA1" */

struct lv_arena {
    uint64_t magic;
    uint8_t *base;
    size_t capacity;
    size_t used;
    size_t storage_size;
    uint64_t reserved;
};

_Static_assert(sizeof(struct lv_arena) <= LVMPS_ARENA_ALIGNMENT,
               "arena control block must fit the leading aligned block");

static size_t fp_align_up(size_t value, size_t align)
{
    return (value + (align - 1u)) & ~(align - 1u);
}

static bool fp_arena_valid(const lv_arena *arena)
{
    return arena != NULL && arena->magic == FP_ARENA_MAGIC &&
           arena->base != NULL && arena->used <= arena->capacity;
}

lv_err lvmps_arena_create(void *memory, size_t size, lv_arena **out)
{
    lv_arena *arena;
    size_t base_offset;

    if (out == NULL || memory == NULL) {
        return LV_E_INTERNAL;
    }
    if (((uintptr_t)memory % LVMPS_ARENA_ALIGNMENT) != 0) {
        return LV_E_INTERNAL;
    }
    if (size < LVMPS_ARENA_MIN_SIZE) {
        return LV_E_ARENA_FULL;
    }
    base_offset = fp_align_up(sizeof(struct lv_arena), LVMPS_ARENA_ALIGNMENT);
    if (size <= base_offset) {
        return LV_E_ARENA_FULL;
    }

    arena = (lv_arena *)memory;
    memset(arena, 0, sizeof(*arena));
    arena->magic = FP_ARENA_MAGIC;
    arena->base = (uint8_t *)memory + base_offset;
    arena->capacity = size - base_offset;
    arena->used = 0;
    arena->storage_size = size;

    *out = arena;
    return LV_OK;
}

lv_err lvmps_arena_alloc(lv_arena *arena, size_t size, size_t align, void **out)
{
    size_t offset;

    if (!fp_arena_valid(arena) || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (align == 0 || align > LVMPS_ARENA_ALIGNMENT ||
        (align & (align - 1u)) != 0) {
        return LV_E_INTERNAL;
    }

    /* used <= capacity and align <= LVMPS_ARENA_ALIGNMENT, so the rounded
     * offset cannot wrap. */
    offset = fp_align_up(arena->used, align);

    if (size == 0) {
        /* Valid aligned pointer without consuming space. If the cursor cannot
         * be aligned inside the region (cursor at the end and rounding past
         * capacity), fall back to the region base, which is aligned to every
         * supported alignment and always inside caller storage. */
        void *ptr = (offset < arena->capacity) ? (void *)(arena->base + offset)
                                               : (void *)arena->base;
        *out = ptr;
        return LV_OK;
    }

    if (offset > arena->capacity || size > arena->capacity - offset) {
        return LV_E_ARENA_FULL;
    }

    *out = arena->base + offset;
    arena->used = offset + size;
    return LV_OK;
}

size_t lvmps_arena_mark(const lv_arena *arena)
{
    if (!fp_arena_valid(arena)) {
        /* SIZE_MAX can never be a valid mark (used <= capacity < SIZE_MAX),
         * so an accidental rewind with this value fails closed instead of
         * resetting the arena to zero. */
        return SIZE_MAX;
    }
    return arena->used;
}

lv_err lvmps_arena_rewind(lv_arena *arena, size_t mark)
{
    if (!fp_arena_valid(arena)) {
        return LV_E_INTERNAL;
    }
    if (mark > arena->used) {
        return LV_E_INTERNAL;
    }
    arena->used = mark;
    return LV_OK;
}

size_t lvmps_arena_used(const lv_arena *arena)
{
    if (!fp_arena_valid(arena)) {
        return 0;
    }
    return arena->used;
}

size_t lvmps_arena_capacity(const lv_arena *arena)
{
    if (!fp_arena_valid(arena)) {
        return 0;
    }
    return arena->capacity;
}
