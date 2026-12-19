/* lv-MPS v1.11: bounded CIC workspace (arena/pool/theta/kernel) life cycle.
 *
 * All CIC control blocks and buffers are carved from caller-provided storage;
 * this unit does not allocate and never lets a CIC pointer or handle escape
 * the adapter. Each reset starts a fresh CIC instance (arena generation is
 * bumped by CIC, pool identity is recreated, kernel/theta/delta are reset), so
 * no handle can be carried across decisions.
 */
#include "internal/cic/cic_internal.h"

#include <lvmps/common.h>

#include <stdint.h>
#include <string.h>

static size_t align16(size_t n)
{
    return LVCIC_WS_ALIGN_UP(n);
}

void lvcic_limits_default(lv_cic_limits *out)
{
    if (out == NULL) {
        return;
    }
    out->term_cap = 1536u;
    out->pool_cap = 16u;
    out->theta_cap = 64u;
    out->reserved = 0u;
}

lv_err lvcic_limits_validate(const lv_cic_limits *limits)
{
    if (limits == NULL || limits->reserved != 0u) {
        return LV_E_INTERNAL;
    }
    if (limits->term_cap < 64u || limits->term_cap > 16384u) {
        return LV_E_TYPE_MISMATCH;
    }
    if (limits->pool_cap < 2u || limits->pool_cap > 256u) {
        return LV_E_TYPE_MISMATCH;
    }
    if (limits->theta_cap < 4u || limits->theta_cap > 128u) {
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}

/* Compute the workspace layout. Every block is 16-byte aligned so the 8-byte
 * CIC alignment preconditions hold trivially. */
static size_t layout_total(const lv_cic_limits *limits)
{
    size_t total = align16(sizeof(struct lv_cic_ws_impl));

    total += align16((size_t)LZ2_ARENA_MIN(limits->term_cap));
    total += align16(lz2_obj_pool_sizeof());
    total += align16(lz2_obj_pool_bytes(limits->pool_cap));
    total += align16((size_t)LZ2_THETA_MAX_BYTES);
    total += align16((size_t)limits->theta_cap * sizeof(lz2_term));
    total += align16((size_t)limits->theta_cap * sizeof(uint32_t));
    total += align16(lz2_kernel_sizeof());
    total += align16((size_t)NE_MAX_DELTA * sizeof(uint32_t));
    return total;
}

size_t lvcic_workspace_bytes(const lv_cic_limits *limits, lv_err *out_err)
{
    if (out_err != NULL) {
        *out_err = LV_OK;
    }
    if (limits == NULL || lvcic_limits_validate(limits) != LV_OK) {
        if (out_err != NULL) {
            *out_err = LV_E_TYPE_MISMATCH;
        }
        return 0u;
    }
    return layout_total(limits);
}

struct lv_cic_ws_impl *lvcic_ws_impl(lv_cic_workspace *ws)
{
    struct lv_cic_ws_impl *impl;

    if (ws == NULL || ws->initialized == 0u || ws->storage == NULL) {
        return NULL;
    }
    impl = (struct lv_cic_ws_impl *)ws->storage;
    if (impl->magic != LVCIC_WS_MAGIC || impl->initialized == 0u) {
        return NULL;
    }
    return impl;
}

static lv_err ws_reset_impl(lv_cic_workspace *ws, struct lv_cic_ws_impl *impl)
{
    lz2_err e;
    lz2_obj_pool *pool;

    e = lz2_arena_init(&impl->arena, impl->arena_buf, impl->arena_bytes,
                       impl->limits.term_cap);
    if (e != LZ_OK) {
        return e == LZ_E_ARENA_ALIGN ? LV_E_INTERNAL
                                     : (e == LZ_E_ARENA_FULL ? LV_E_ARENA_FULL
                                                             : LV_E_INTERNAL);
    }
    impl->arena_gen = lz2_arena_gen(&impl->arena);

    pool = lz2_obj_pool_placement_new(impl->pool_ctrl);
    if (pool == NULL) {
        return LV_E_INTERNAL;
    }
    e = lz2_obj_pool_init(pool, impl->pool_slots, impl->pool_slots_bytes,
                          impl->limits.pool_cap);
    if (e != LZ_OK) {
        return e == LZ_E_ARENA_ALIGN ? LV_E_INTERNAL
                                     : (e == LZ_E_ARENA_FULL ? LV_E_ARENA_FULL
                                                             : LV_E_INTERNAL);
    }
    impl->pool = pool;

    impl->kernel = lz2_kernel_placement_new(impl->kernel_buf);
    if (impl->kernel == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&impl->obj_kernel, 0, sizeof(impl->obj_kernel));
    lz2_delta_init(&impl->delta, impl->delta_buf, (uint32_t)NE_MAX_DELTA);

    memset(impl->term_map, 0, sizeof(impl->term_map));
    memset(impl->decl_cid, 0, sizeof(impl->decl_cid));
    memset(impl->decl_handle, 0, sizeof(impl->decl_handle));
    impl->translated_terms = 0u;
    impl->declared_consts = 0u;
    impl->term_count = 0u;
    impl->decl_count = 0u;
    impl->effective_depth = LVCIC_EFFECTIVE_MAX_DEPTH;

    ws->generation += 1u;
    impl->generation = ws->generation;
    ws->resets += 1u;
    return LV_OK;
}

lv_err lvcic_ws_reset(lv_cic_workspace *ws, lv_diag *out_diag)
{
    struct lv_cic_ws_impl *impl;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    impl = lvcic_ws_impl(ws);
    if (impl == NULL) {
        return LV_E_INTERNAL;
    }
    return ws_reset_impl(ws, impl);
}

lv_err lvcic_workspace_init(lv_cic_workspace *ws, const lv_cic_limits *limits,
                            void *storage, size_t storage_bytes)
{
    lv_err rc;
    struct lv_cic_ws_impl *impl;
    size_t need;
    size_t off;
    unsigned char *base;

    if (ws == NULL || limits == NULL || storage == NULL) {
        return LV_E_INTERNAL;
    }
    rc = lvcic_limits_validate(limits);
    if (rc != LV_OK) {
        return rc;
    }
    if (((uintptr_t)storage & (uintptr_t)(LVCIC_WS_ALIGN - 1u)) != 0u) {
        return LV_E_INTERNAL;
    }
    need = layout_total(limits);
    if (storage_bytes < need) {
        return LV_E_ARENA_FULL;
    }

    memset(ws, 0, sizeof(*ws));
    ws->storage = storage;
    ws->storage_bytes = storage_bytes;
    ws->limits = *limits;

    memset(storage, 0, need);
    base = (unsigned char *)storage;
    impl = (struct lv_cic_ws_impl *)base;
    off = align16(sizeof(*impl));

    impl->magic = LVCIC_WS_MAGIC;
    impl->limits = *limits;
    impl->initialized = 1u;
    impl->generation = 0u;
    impl->arena_gen = 0u;
    impl->translated_terms = 0u;
    impl->declared_consts = 0u;
    impl->term_count = 0u;
    impl->decl_count = 0u;
    impl->effective_depth = LVCIC_EFFECTIVE_MAX_DEPTH;

    impl->arena_buf = base + off;
    impl->arena_bytes = (size_t)LZ2_ARENA_MIN(limits->term_cap);
    off += align16(impl->arena_bytes);
    impl->pool_ctrl = base + off;
    impl->pool_ctrl_bytes = lz2_obj_pool_sizeof();
    off += align16(impl->pool_ctrl_bytes);
    impl->pool_slots = base + off;
    impl->pool_slots_bytes = lz2_obj_pool_bytes(limits->pool_cap);
    off += align16(impl->pool_slots_bytes);
    impl->theta_buf = base + off;
    impl->theta_buf_bytes = (size_t)LZ2_THETA_MAX_BYTES;
    off += align16(impl->theta_buf_bytes);
    impl->theta_types = (lz2_term *)(void *)(base + off);
    off += align16((size_t)limits->theta_cap * sizeof(lz2_term));
    impl->theta_names = (uint32_t *)(void *)(base + off);
    off += align16((size_t)limits->theta_cap * sizeof(uint32_t));
    impl->kernel_buf = base + off;
    impl->kernel_bytes = lz2_kernel_sizeof();
    off += align16(impl->kernel_bytes);
    impl->delta_buf = (uint32_t *)(void *)(base + off);
    impl->delta_bytes = (size_t)NE_MAX_DELTA * sizeof(uint32_t);
    off += align16(impl->delta_bytes);
    if (off != need) {
        memset(storage, 0, need);
        return LV_E_INTERNAL;
    }

    ws->initialized = 1u;
    rc = ws_reset_impl(ws, impl);
    if (rc != LV_OK) {
        memset(storage, 0, need);
        memset(ws, 0, sizeof(*ws));
        return rc;
    }
    return LV_OK;
}

void lvcic_workspace_fini(lv_cic_workspace *ws)
{
    struct lv_cic_ws_impl *impl;

    if (ws == NULL) {
        return;
    }
    impl = lvcic_ws_impl(ws);
    if (impl != NULL) {
        impl->magic = 0u;
        impl->initialized = 0u;
    }
    ws->initialized = 0u;
    ws->storage = NULL;
    ws->storage_bytes = 0u;
}

lv_err lvcic_workspace_info_get(const lv_cic_workspace *ws,
                                lv_cic_workspace_info *out)
{
    const struct lv_cic_ws_impl *impl;

    if (ws == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    if (ws->initialized == 0u || ws->storage == NULL) {
        return LV_E_INTERNAL;
    }
    impl = (const struct lv_cic_ws_impl *)ws->storage;
    if (impl->magic != LVCIC_WS_MAGIC || impl->initialized == 0u) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->initialized = impl->initialized;
    out->generation = impl->generation;
    out->resets = ws->resets;
    out->arena_generation = impl->arena_gen;
    out->translated_terms = impl->translated_terms;
    out->declared_consts = impl->declared_consts;
    out->term_cap = impl->limits.term_cap;
    out->pool_cap = impl->limits.pool_cap;
    out->theta_cap = impl->limits.theta_cap;
    return LV_OK;
}
