/* lv-MPS v1.11 M6a.B: outbox external adapter host (registration, retire-guard
 * hold, lookup). Adapters are slow-path user plugins (plugin/disposal.h
 * lv_outbox_adapter_ops, exported as lvmps_outbox_adapter_v1); they gain no
 * authority from registration and never decide record state. Registration is
 * protected by the outbox lock; callbacks are invoked only from outbox_send.c
 * outside all outbox locks.
 */
#include "internal/outbox/outbox_internal.h"

#include <lvmps/kernel/fixed_point.h>

#include <stdlib.h>
#include <string.h>

static lv_err adapter_args(lv_diag *diag)
{
    return ob_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LVMPS_OUTBOX_DETAIL_ARGS, "outbox.adapter");
}

static lv_err adapter_ops_validate(lv_outbox *ob,
                                   const lv_outbox_adapter_ops *ops,
                                   lv_diag *diag)
{
    uint64_t hash;
    if (ops == NULL || ops->api_version != LVMPS_OUTBOX_ADAPTER_API_VERSION ||
        ops->struct_size != (uint32_t)sizeof(lv_outbox_adapter_ops) ||
        ops->flags != 0u || ops->reserved0 != 0u || ops->reserved1 != 0u) {
        return adapter_args(diag);
    }
    if (!ob_str_valid(ops->id, LVMPS_OUTBOX_ADAPTER_ID_MAX)) {
        return adapter_args(diag);
    }
    hash = lvmps_fnv1a64(ops->id, strlen(ops->id));
    if (ops->id_hash != hash) {
        return adapter_args(diag);
    }
    if (ops->version == 0u || ops->path_class != (uint32_t)LV_DISPOSAL_SLOW ||
        ops->caps == 0u ||
        (ops->caps & LV_OUTBOX_ADAPTER_CAP_RESERVED_MASK) != 0u) {
        return adapter_args(diag);
    }
    /* caps must match callbacks provided and declared capabilities. SEND is
     * mandatory for an outbox adapter; QUERY/COMPENSATE are optional caps. */
    if ((ops->caps & LV_OUTBOX_ADAPTER_CAP_SEND) == 0u || ops->send == NULL) {
        return adapter_args(diag);
    }
    if (((ops->caps & LV_OUTBOX_ADAPTER_CAP_QUERY) != 0u) != (ops->query != NULL)) {
        return adapter_args(diag);
    }
    if (((ops->caps & LV_OUTBOX_ADAPTER_CAP_COMPENSATE) != 0u) !=
        (ops->compensate != NULL)) {
        return adapter_args(diag);
    }
    (void)ob;
    return LV_OK;
}

lv_err ob_register_adapter(lv_outbox *ob, const lv_outbox_adapter_reg *reg,
                           lv_outbox_adapter_info *out, lv_diag *diag)
{
    const lv_outbox_adapter_ops *ops;
    ob_adapter *slot = NULL;
    uint32_t i;
    uint64_t hold_id = 0u;
    uint32_t builtin;
    lv_err err;

    if (ob == NULL || reg == NULL || out == NULL) {
        return adapter_args(diag);
    }
    memset(out, 0, sizeof(*out));
    if (reg->struct_size != (uint32_t)sizeof(*reg) ||
        (reg->flags & LV_OUTBOX_ADAPTER_REG_FLAG_RESERVED_MASK) != 0u ||
        reg->ops == NULL || reg->reserved != 0u) {
        return adapter_args(diag);
    }
    builtin = (reg->flags & LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN) != 0u ? 1u : 0u;
    ops = reg->ops;
    err = adapter_ops_validate(ob, ops, diag);
    if (err != LV_OK) {
        return err;
    }
    if (builtin != 0u) {
        if (reg->load_id != 0u || !ob_cell_zero(reg->cell)) {
            return adapter_args(diag);
        }
    } else {
        if (reg->load_id == 0u || !lvmps_cell_id_valid(reg->cell) ||
            ob->retire == NULL) {
            if (ob->retire == NULL && reg->load_id != 0u &&
                lvmps_cell_id_valid(reg->cell)) {
                return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE,
                               "outbox.register_adapter");
            }
            return adapter_args(diag);
        }
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return adapter_args(diag);
    }
    for (i = 0u; i < ob->max_adapters; ++i) {
        ob_adapter *a = &ob->adapters[i];
        if (a->used == 0u) {
            if (slot == NULL) {
                slot = a;
            }
            continue;
        }
        if (a->id_hash == ops->id_hash && a->version == ops->version) {
            /* Duplicate (id_hash, version): rejected unless identical builtin
             * (same identity and capabilities; idempotent re-registration). */
            if (builtin != 0u && a->builtin != 0u &&
                a->caps == ops->caps &&
                strcmp(a->id, ops->id) == 0 &&
                a->ops->send == ops->send && a->ops->query == ops->query &&
                a->ops->compensate == ops->compensate) {
                out->struct_size = (uint32_t)sizeof(*out);
                out->flags = a->builtin != 0u
                                 ? LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN : 0u;
                out->id = a->id;
                out->id_hash = a->id_hash;
                out->version = a->version;
                out->caps = a->caps;
                out->path_class = a->path_class;
                out->builtin = a->builtin;
                out->load_id = a->load_id;
                out->cell = a->cell;
                out->hold_id = a->hold_id;
                (void)pthread_mutex_unlock(&ob->lock);
                return LV_OK;
            }
            (void)pthread_mutex_unlock(&ob->lock);
            return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_OUTBOX_DETAIL_ADAPTER_DUPLICATE,
                           "outbox.register_adapter");
        }
    }
    if (slot == NULL) {
        (void)pthread_mutex_unlock(&ob->lock);
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.register_adapter");
    }
    if (builtin == 0u) {
        lv_retire_hold spec;
        lv_retire_hold held;
        memset(&spec, 0, sizeof(spec));
        memset(&held, 0, sizeof(held));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.holder = reg->cell;
        spec.op.issuance_domain = ob->writer_id;
        spec.op.boot_generation = lvmps_boot_generation();
        spec.op.sequence = 1u;
        spec.target.struct_size = (uint32_t)sizeof(spec.target);
        spec.target.kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
        spec.target.load_id = reg->load_id;
        spec.target.cell = reg->cell;
        spec.count = 1u;
        err = ob->retire->hold(ob->retire->ctx, &spec, &held, diag);
        if (err != LV_OK) {
            (void)pthread_mutex_unlock(&ob->lock);
            return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE,
                           "outbox.register_adapter");
        }
        hold_id = held.hold_id;
    }
    memset(slot, 0, sizeof(*slot));
    slot->used = 1u;
    slot->builtin = builtin;
    (void)ob_str_copy(slot->id, sizeof(slot->id), ops->id);
    slot->id_hash = ops->id_hash;
    slot->version = ops->version;
    slot->caps = ops->caps;
    slot->path_class = ops->path_class;
    slot->load_id = reg->load_id;
    slot->cell = reg->cell;
    slot->hold_id = hold_id;
    slot->ops = ops;
    ob->adapter_count += 1u;
    ob->stats.adapters = ob->adapter_count;

    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = builtin != 0u ? LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN : 0u;
    out->id = slot->id;
    out->id_hash = slot->id_hash;
    out->version = slot->version;
    out->caps = slot->caps;
    out->path_class = slot->path_class;
    out->builtin = slot->builtin;
    out->load_id = slot->load_id;
    out->cell = slot->cell;
    out->hold_id = slot->hold_id;
    (void)pthread_mutex_unlock(&ob->lock);
    ob_ok_detail(diag, NULL);
    return LV_OK;
}

lv_err ob_unregister_adapter(lv_outbox *ob, uint64_t adapter_id_hash,
                             uint32_t adapter_version, lv_diag *diag)
{
    uint32_t i;
    ob_adapter *a = NULL;

    if (ob == NULL || adapter_id_hash == 0u || adapter_version == 0u) {
        return adapter_args(diag);
    }
    if (pthread_mutex_lock(&ob->lock) != 0) {
        return adapter_args(diag);
    }
    for (i = 0u; i < ob->max_adapters; ++i) {
        if (ob->adapters[i].used != 0u &&
            ob->adapters[i].id_hash == adapter_id_hash &&
            ob->adapters[i].version == adapter_version) {
            a = &ob->adapters[i];
            break;
        }
    }
    if (a == NULL) {
        (void)pthread_mutex_unlock(&ob->lock);
        return ob_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_OUTBOX_DETAIL_UNKNOWN, "outbox.unregister_adapter");
    }
    if (a->builtin == 0u && a->hold_id != 0u) {
        lv_err err;
        if (ob->retire == NULL) {
            (void)pthread_mutex_unlock(&ob->lock);
            return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE,
                           "outbox.unregister_adapter");
        }
        err = ob->retire->release(ob->retire->ctx, a->hold_id, diag);
        if (err != LV_OK) {
            (void)pthread_mutex_unlock(&ob->lock);
            return ob_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_OUTBOX_DETAIL_ADAPTER_UNAVAILABLE,
                           "outbox.unregister_adapter");
        }
    }
    memset(a, 0, sizeof(*a));
    ob->adapter_count -= 1u;
    ob->stats.adapters = ob->adapter_count;
    (void)pthread_mutex_unlock(&ob->lock);
    ob_ok_detail(diag, NULL);
    return LV_OK;
}

static int adapter_info_cmp(const void *pa, const void *pb)
{
    const ob_adapter *a = *(const ob_adapter *const *)pa;
    const ob_adapter *b = *(const ob_adapter *const *)pb;
    if (a->id_hash != b->id_hash) {
        return a->id_hash < b->id_hash ? -1 : 1;
    }
    if (a->version != b->version) {
        return a->version < b->version ? -1 : 1;
    }
    return strcmp(a->id, b->id);
}

static void fill_adapter_info(const ob_adapter *a, lv_outbox_adapter_info *out)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = a->builtin != 0u ? LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN : 0u;
    out->id = a->id;
    out->id_hash = a->id_hash;
    out->version = a->version;
    out->caps = a->caps;
    out->path_class = a->path_class;
    out->builtin = a->builtin;
    out->load_id = a->load_id;
    out->cell = a->cell;
    out->hold_id = a->hold_id;
}

lv_err ob_list_adapters(const lv_outbox *ob, lv_outbox_adapter_info *out,
                        uint32_t cap, uint32_t *out_count, lv_diag *diag)
{
    const ob_adapter **ptrs = NULL;
    uint32_t i;
    uint32_t n = 0u;

    if (ob == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return adapter_args(diag);
    }
    if (pthread_mutex_lock((pthread_mutex_t *)&ob->lock) != 0) {
        return adapter_args(diag);
    }
    for (i = 0u; i < ob->max_adapters; ++i) {
        if (ob->adapters[i].used != 0u) {
            n += 1u;
        }
    }
    *out_count = n;
    if (n == 0u) {
        (void)pthread_mutex_unlock((pthread_mutex_t *)&ob->lock);
        ob_ok_detail(diag, NULL);
        return LV_OK;
    }
    ptrs = (const ob_adapter **)calloc(n, sizeof(*ptrs));
    if (ptrs == NULL) {
        (void)pthread_mutex_unlock((pthread_mutex_t *)&ob->lock);
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.list_adapters");
    }
    n = 0u;
    for (i = 0u; i < ob->max_adapters; ++i) {
        if (ob->adapters[i].used != 0u) {
            ptrs[n++] = &ob->adapters[i];
        }
    }
    qsort(ptrs, n, sizeof(*ptrs), adapter_info_cmp);
    {
        uint32_t fill = cap < n ? cap : n;
        for (i = 0u; i < fill; ++i) {
            fill_adapter_info(ptrs[i], &out[i]);
        }
    }
    free(ptrs);
    (void)pthread_mutex_unlock((pthread_mutex_t *)&ob->lock);
    if (cap < n) {
        return ob_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_OUTBOX_DETAIL_CAPACITY, "outbox.list_adapters");
    }
    ob_ok_detail(diag, NULL);
    return LV_OK;
}

ob_adapter *ob_find_adapter_ptr(lv_outbox *ob, uint64_t id_hash,
                                uint32_t version)
{
    uint32_t i;
    for (i = 0u; i < ob->max_adapters; ++i) {
        if (ob->adapters[i].used != 0u &&
            ob->adapters[i].id_hash == id_hash &&
            ob->adapters[i].version == version) {
            return &ob->adapters[i];
        }
    }
    return NULL;
}

lv_err ob_find_adapter(lv_outbox *ob, uint64_t id_hash, uint32_t version,
                       ob_adapter **out)
{
    ob_adapter *a;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    a = ob_find_adapter_ptr(ob, id_hash, version);
    if (a == NULL) {
        *out = NULL;
        return LV_E_NOT_READY;
    }
    *out = a;
    return LV_OK;
}

int ob_adapter_can_query(const ob_adapter *ad)
{
    return ad != NULL && ad->ops != NULL &&
           (ad->caps & LV_OUTBOX_ADAPTER_CAP_QUERY) != 0u &&
           ad->ops->query != NULL;
}
