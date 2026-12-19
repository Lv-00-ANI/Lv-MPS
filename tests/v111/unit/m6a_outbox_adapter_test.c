/* M6a outbox unit: adapter host registration validation, duplicate/capacity
 * rules, list ordering/cap semantics, unregister, and a real user adapter
 * held with a retire-guard PLUGIN hold (released on unregister). Uses a real
 * lv_retire_guard service + CellCore and real outbox ops. */
#include "unit/m6a_outbox_test_util.h"

static lv_err reg_raw(m6ao_env *e, const lv_outbox_adapter_reg *reg,
                      lv_outbox_adapter_info *info, lv_diag *diag)
{
    memset(info, 0, sizeof(*info));
    memset(diag, 0, sizeof(*diag));
    return lvmps_outbox_ops_v1()->register_adapter(e->ob, reg, info, diag);
}

static void reg_init(m6ao_env *e, const lv_outbox_adapter_ops *ops,
                     uint32_t flags, uint64_t load_id, lv_cell_id cell,
                     lv_outbox_adapter_reg *reg)
{
    memset(reg, 0, sizeof(*reg));
    reg->struct_size = (uint32_t)sizeof(*reg);
    reg->flags = flags;
    reg->load_id = load_id;
    reg->cell = cell;
    reg->ops = ops;
}

int main(void)
{
    m6ao_env e;
    m6ao_result *R;
    m6ao_adapter a;
    m6ao_adapter b;
    m6ao_adapter u;
    m6ao_adapter bad;
    lv_outbox_adapter_reg reg;
    lv_outbox_adapter_info info;
    lv_outbox_adapter_info list[10];
    lv_outbox_adapter_ops badops;
    lv_diag d;
    lv_err err;
    uint32_t count = 0u;

    if (!m6ao_start(&e, "adapter")) {
        printf("env start failed\n");
        return 2;
    }
    R = &e.res;
    m6ao_adapter_init(&a, &e.clk, "test.adapter.alpha", 1u);
    m6ao_adapter_init(&b, &e.clk, "test.adapter.beta", 2u);

    /* builtin registration + idempotent duplicate */
    reg_init(&e, &a.ops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
             (lv_cell_id){0, 0, 0}, &reg);
    err = reg_raw(&e, &reg, &info, &d);
    m6ao_check(R, "register builtin adapter",
               err == LV_OK && info.id_hash == a.ops.id_hash &&
               info.version == 1u && info.caps == a.ops.caps &&
               info.path_class == (uint32_t)LV_DISPOSAL_SLOW &&
               info.builtin == 1u && info.hold_id == 0u &&
               info.load_id == 0u && info.id != NULL &&
               strcmp(info.id, a.ops.id) == 0,
               "err=%u builtin=%u hold=%llu detail=%s", (unsigned)err,
               info.builtin, (unsigned long long)info.hold_id,
               d.detail == NULL ? "" : d.detail);
    err = reg_raw(&e, &reg, &info, &d);
    m6ao_check(R, "identical builtin duplicate is idempotent",
               err == LV_OK && info.builtin == 1u &&
               info.id_hash == a.ops.id_hash,
               "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
    /* duplicate identity with different caps is rejected */
    m6ao_adapter_init(&bad, &e.clk, "test.adapter.alpha", 1u);
    bad.ops.caps &= ~(uint32_t)LV_OUTBOX_ADAPTER_CAP_EXTERNAL_REF;
    reg_init(&e, &bad.ops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
             (lv_cell_id){0, 0, 0}, &reg);
    err = reg_raw(&e, &reg, &info, &d);
    m6ao_check(R, "duplicate id/version with different content rejected",
               err == LV_E_NOT_READY && d.reason == LV_REASON_NOT_READY &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_DUPLICATE) == 0,
               "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);

    /* register second, list ordering and cap semantics */
    reg_init(&e, &b.ops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
             (lv_cell_id){0, 0, 0}, &reg);
    err = reg_raw(&e, &reg, &info, &d);
    m6ao_check(R, "register second builtin", err == LV_OK, "err=%u",
               (unsigned)err);
    memset(list, 0, sizeof(list));
    err = lvmps_outbox_ops_v1()->list_adapters(e.ob, list, 10u, &count, &d);
    m6ao_check(R, "list_adapters sorted by (id_hash, version)",
               err == LV_OK && count == 2u &&
               list[0].id_hash < list[1].id_hash &&
               ((list[0].id_hash == a.ops.id_hash &&
                 list[0].version == a.ops.version) ||
                (list[0].id_hash == b.ops.id_hash &&
                 list[0].version == b.ops.version)),
               "err=%u count=%u", (unsigned)err, count);
    memset(list, 0, sizeof(list));
    err = lvmps_outbox_ops_v1()->list_adapters(e.ob, list, 1u, &count, &d);
    m6ao_check(R, "list_adapters insufficient cap fills cap and reports E_ARENA_FULL",
               err == LV_E_ARENA_FULL && count == 2u && list[0].id_hash != 0u,
               "err=%u count=%u", (unsigned)err, count);

    /* validation of ops fields */
    {
        lv_outbox_adapter_ops o;
        reg_init(&e, &a.ops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
                 (lv_cell_id){0, 0, 0}, &reg);
        reg.struct_size = (uint32_t)sizeof(reg) + 4u;
        err = reg_raw(&e, &reg, &info, &d);
        m6ao_check(R, "bad reg struct_size -> outbox.args",
                   err == LV_E_INTERNAL && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_ARGS) == 0,
                   "err=%u detail=%s", (unsigned)err,
                   d.detail == NULL ? "" : d.detail);
        badops = a.ops;
        badops.api_version = 99u;
        badops.id = "test.adapter.bad.api";
        badops.id_hash = lvmps_fnv1a64(badops.id, strlen(badops.id));
        reg_init(&e, &badops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
                 (lv_cell_id){0, 0, 0}, &reg);
        err = reg_raw(&e, &reg, &info, &d);
        m6ao_check(R, "bad adapter api_version rejected",
                   err == LV_E_INTERNAL && d.detail != NULL &&
                   strcmp(d.detail, LVMPS_OUTBOX_DETAIL_ARGS) == 0,
                   "err=%u", (unsigned)err);
        badops = a.ops;
        badops.id = "test.adapter.bad.hash";
        badops.id_hash ^= 1u;
        reg_init(&e, &badops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
                 (lv_cell_id){0, 0, 0}, &reg);
        err = reg_raw(&e, &reg, &info, &d);
        m6ao_check(R, "bad adapter id_hash rejected", err == LV_E_INTERNAL,
                   "err=%u", (unsigned)err);
        badops = a.ops;
        badops.id = "test.adapter.bad.path";
        badops.id_hash = lvmps_fnv1a64(badops.id, strlen(badops.id));
        badops.path_class = (uint32_t)LV_DISPOSAL_FAST;
        reg_init(&e, &badops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
                 (lv_cell_id){0, 0, 0}, &reg);
        err = reg_raw(&e, &reg, &info, &d);
        m6ao_check(R, "fast-path adapter rejected (slow path only)",
                   err == LV_E_INTERNAL, "err=%u", (unsigned)err);
        badops = a.ops;
        badops.id = "test.adapter.bad.caps";
        badops.id_hash = lvmps_fnv1a64(badops.id, strlen(badops.id));
        badops.caps = (uint32_t)LV_OUTBOX_ADAPTER_CAP_SEND; /* query cb non-NULL */
        reg_init(&e, &badops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
                 (lv_cell_id){0, 0, 0}, &reg);
        err = reg_raw(&e, &reg, &info, &d);
        m6ao_check(R, "caps/callback mismatch rejected", err == LV_E_INTERNAL,
                   "err=%u", (unsigned)err);
        badops.caps = (uint32_t)LV_OUTBOX_ADAPTER_CAP_QUERY;
        reg_init(&e, &badops, (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
                 (lv_cell_id){0, 0, 0}, &reg);
        err = reg_raw(&e, &reg, &info, &d);
        m6ao_check(R, "adapter without SEND cap rejected", err == LV_E_INTERNAL,
                   "err=%u", (unsigned)err);
        (void)o;
    }
    /* unregister missing / builtin */
    memset(&d, 0, sizeof(d));
    err = lvmps_outbox_ops_v1()->unregister_adapter(
        e.ob, a.ops.id_hash, 999u, &d);
    m6ao_check(R, "unregister missing adapter -> outbox.unknown",
               err == LV_E_STALE_HANDLE && d.reason == LV_REASON_HANDLE_STALE &&
               d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_UNKNOWN) == 0,
               "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
    memset(&d, 0, sizeof(d));
    err = lvmps_outbox_ops_v1()->unregister_adapter(
        e.ob, a.ops.id_hash, a.ops.version, &d);
    m6ao_check(R, "unregister builtin adapter", err == LV_OK, "err=%u",
               (unsigned)err);
    memset(list, 0, sizeof(list));
    err = lvmps_outbox_ops_v1()->list_adapters(e.ob, list, 10u, &count, &d);
    m6ao_check(R, "adapter removed from list",
               err == LV_OK && count == 1u && list[0].id_hash == b.ops.id_hash,
               "err=%u count=%u", (unsigned)err, count);

    /* real user adapter with retire-guard PLUGIN hold */
    m6ao_adapter_init(&u, &e.clk, "test.adapter.user", 3u);
    reg_init(&e, &u.ops, 0u, u.ops.id_hash ^ UINT64_C(0x55AA55AA), e.adapter_cell,
             &reg);
    err = reg_raw(&e, &reg, &info, &d);
    m6ao_check(R, "register user adapter with retire-guard hold",
               err == LV_OK && info.builtin == 0u && info.hold_id != 0u &&
               info.load_id == reg.load_id &&
               info.cell.instance == e.adapter_cell.instance,
               "err=%u builtin=%u hold=%llu detail=%s", (unsigned)err,
               info.builtin, (unsigned long long)info.hold_id,
               d.detail == NULL ? "" : d.detail);
    {
        lv_retire_target tgt;
        lv_retire_query q;
        lv_diag qd;
        memset(&tgt, 0, sizeof(tgt));
        memset(&q, 0, sizeof(q));
        memset(&qd, 0, sizeof(qd));
        tgt.struct_size = (uint32_t)sizeof(tgt);
        tgt.kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
        tgt.load_id = reg.load_id;
        tgt.cell = e.adapter_cell;
        q.struct_size = (uint32_t)sizeof(q);
        err = e.guard->query(e.guard->ctx, &tgt, &q, &qd);
        m6ao_check(R, "retire guard shows live PLUGIN hold for adapter",
                   err == LV_OK && q.live_holds == 1u && q.live_refs >= 1u,
                   "err=%u holds=%llu refs=%llu", (unsigned)err,
                   (unsigned long long)q.live_holds,
                   (unsigned long long)q.live_refs);
    }
    /* duplicate user adapter rejected */
    err = reg_raw(&e, &reg, &info, &d);
    m6ao_check(R, "duplicate user adapter rejected",
               err == LV_E_NOT_READY && d.detail != NULL &&
               strcmp(d.detail, LVMPS_OUTBOX_DETAIL_ADAPTER_DUPLICATE) == 0,
               "err=%u detail=%s", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
    /* non-builtin with missing load_id/cell rejected */
    {
        lv_outbox_adapter_reg badreg;
        reg_init(&e, &u.ops, 0u, 0u, e.adapter_cell, &badreg);
        err = reg_raw(&e, &badreg, &info, &d);
        m6ao_check(R, "user adapter without load_id rejected",
                   err == LV_E_INTERNAL, "err=%u", (unsigned)err);
        reg_init(&e, &u.ops, 0u, reg.load_id, (lv_cell_id){0, 0, 0}, &badreg);
        err = reg_raw(&e, &badreg, &info, &d);
        m6ao_check(R, "user adapter without cell rejected",
                   err == LV_E_INTERNAL, "err=%u", (unsigned)err);
    }
    memset(&d, 0, sizeof(d));
    err = lvmps_outbox_ops_v1()->unregister_adapter(
        e.ob, u.ops.id_hash, u.ops.version, &d);
    m6ao_check(R, "unregister user adapter releases hold",
               err == LV_OK, "err=%u", (unsigned)err);
    {
        lv_retire_target tgt;
        lv_retire_query q;
        lv_diag qd;
        memset(&tgt, 0, sizeof(tgt));
        memset(&q, 0, sizeof(q));
        memset(&qd, 0, sizeof(qd));
        tgt.struct_size = (uint32_t)sizeof(tgt);
        tgt.kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
        tgt.load_id = reg.load_id;
        tgt.cell = e.adapter_cell;
        q.struct_size = (uint32_t)sizeof(q);
        err = e.guard->query(e.guard->ctx, &tgt, &q, &qd);
        m6ao_check(R, "retire guard hold released after unregister",
                   err == LV_OK && q.live_holds == 0u && q.live_refs == 0u,
                   "err=%u holds=%llu", (unsigned)err,
                   (unsigned long long)q.live_holds);
    }

    /* capacity: with one builtin registered, registering max_adapters-1 more
     * succeeds and the next is rejected with outbox.capacity. */
    {
        static const char *ids[M6AO_MAX_ADAPTERS] = {
            "test.adapter.cap.0", "test.adapter.cap.1", "test.adapter.cap.2",
            "test.adapter.cap.3", "test.adapter.cap.4", "test.adapter.cap.5",
            "test.adapter.cap.6", "test.adapter.cap.7"
        };
        m6ao_adapter caps_ads[M6AO_MAX_ADAPTERS];
        uint32_t i;
        int ok = 1;
        for (i = 0u; i < M6AO_MAX_ADAPTERS; ++i) {
            m6ao_adapter_init(&caps_ads[i], &e.clk, ids[i], i + 1u);
            reg_init(&e, &caps_ads[i].ops,
                     (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN, 0u,
                     (lv_cell_id){0, 0, 0}, &reg);
            err = reg_raw(&e, &reg, &info, &d);
            if (i < (uint32_t)M6AO_MAX_ADAPTERS - 1u) {
                if (err != LV_OK) {
                    ok = 0;
                    printf("capacity fill i=%u err=%u\n", i, (unsigned)err);
                }
            } else if (err != LV_E_ARENA_FULL ||
                       d.reason != LV_REASON_CAPACITY || d.detail == NULL ||
                       strcmp(d.detail, LVMPS_OUTBOX_DETAIL_CAPACITY) != 0) {
                ok = 0;
                printf("capacity overflow err=%u\n", (unsigned)err);
            }
        }
        m6ao_check(R, "adapter capacity: fill to max, next rejected (outbox.capacity)",
                   ok, "capacity semantics failed");
    }

    m6ao_stop(&e);
    return m6ao_finish(R, "m6a-outbox-adapter");
}
