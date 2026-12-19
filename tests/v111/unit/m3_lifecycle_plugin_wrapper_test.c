/* M3.C kplug.lifecycle wrapper unit test: real kplug_lifecycle.so loaded via
 * the kernel plugin loader; descriptor/ops/symbol validation, configure-gated
 * operations, a full task stop/drain/destroy flow through the .so, guard hold/
 * query/release, reload giving a fresh service lifetime, and init failing
 * closed when the gate is missing.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR "build/linux/v111/kplug"
#endif

#define W_REALM UINT64_C(0x4D334C57)
#define W_DOMAIN UINT64_C(0x4D334C57)
#define W_ARENA_BYTES (2u * 1024u * 1024u)
#define W_PATH_MAX 512u
#define W_PLUGIN_ID "kplug.lifecycle"
#define W_PLUGIN_VERSION 1u

typedef struct w_result {
    int passed;
    int failed;
} w_result;

typedef struct w_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_plugin_load_record rec;
    const lv_lifecycle_ops *ops;
    const lv_retire_guard_ops *guard;
    lv_diag diag;
} w_env;

static void w_check(w_result *r, const char *name, int cond,
                    const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void w_check(w_result *r, const char *name, int cond, const char *fmt,
                    ...)
{
    va_list ap;
    if (cond) {
        r->passed++;
        printf("PASS %s\n", name);
        return;
    }
    r->failed++;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static const char *w_plugin_dir(void)
{
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    return (d != NULL && d[0] != '\0') ? d : LVMPS_V111_KPLUG_DIR;
}

static int w_copy_plugin(const char *src_name, char *dst, size_t cap)
{
    char src[W_PATH_MAX];
    unsigned char buf[8192];
    FILE *in;
    FILE *out;
    size_t n;
    (void)snprintf(src, sizeof(src), "%s/%s", w_plugin_dir(), src_name);
    (void)snprintf(dst, cap, "/var/tmp/m3-lifecycle-%ld-%s", (long)getpid(),
                   src_name);
    in = fopen(src, "rb");
    if (in == NULL) {
        return -1;
    }
    out = fopen(dst, "wb");
    if (out == NULL) {
        (void)fclose(in);
        return -1;
    }
    while ((n = fread(buf, 1u, sizeof(buf), in)) > 0u) {
        if (fwrite(buf, 1u, n, out) != n) {
            (void)fclose(in);
            (void)fclose(out);
            return -1;
        }
    }
    (void)fclose(in);
    return fclose(out) == 0 ? 0 : -1;
}

static lv_err w_load(w_env *e, const char *path, int with_gate, int max_cells)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;
    lv_plugin_load_spec spec;
    lv_err err;

    memset(e, 0, sizeof(*e));
    e->arena_mem = aligned_alloc(64u, W_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, W_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = W_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 64u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = W_REALM;
    ccfg.max_cells = (uint32_t)(max_cells > 0 ? max_cells : 32);
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 32u;
    fcfg.reserved = 4u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    if (with_gate != 0) {
        memset(&gcfg, 0, sizeof(gcfg));
        gcfg.arena = e->arena;
        gcfg.handles = e->handles;
        gcfg.cells = e->cells;
        gcfg.faults = e->faults;
        gcfg.issuance_domain = W_DOMAIN;
        gcfg.max_hooks = 4u;
        gcfg.max_tickets = 32u;
        gcfg.required_hook_kinds = 0u;
        err = lvmps_gate_create(&gcfg, &e->gate);
        if (err != LV_OK) {
            return err;
        }
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->arena;
    lcfg.cells = e->cells;
    lcfg.handles = e->handles;
    lcfg.gate = e->gate;
    lcfg.faults = e->faults;
    lcfg.mechanisms = &e->mech;
    lcfg.issuance_domain = W_DOMAIN;
    lcfg.max_plugins = 4u;
    err = lvmps_plugin_loader_create(&lcfg, &e->loader);
    if (err != LV_OK) {
        return err;
    }
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = W_PLUGIN_ID;
    spec.expected_id_hash = lvmps_fnv1a64(W_PLUGIN_ID, strlen(W_PLUGIN_ID));
    spec.expected_version = W_PLUGIN_VERSION;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 4u;
    spec.cell_quota_units = 64u;
    memset(&e->rec, 0, sizeof(e->rec));
    memset(&e->diag, 0, sizeof(e->diag));
    return lvmps_plugin_loader_load(e->loader, path, &spec, &e->rec,
                                    &e->diag);
}

/* Ops symbols are zero-argument entry functions (M1 convention): the loader
 * returns the function address, the caller calls it to obtain the ops table. */
static lv_err w_resolve(w_env *e)
{
    void *sym = NULL;
    lv_err err;

    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      LVMPS_LIFECYCLE_OPS_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    {
        const lv_lifecycle_ops *(*entry)(void) = NULL;
        _Static_assert(sizeof(entry) == sizeof(sym),
                       "function/data pointer size mismatch");
        memcpy(&entry, &sym, sizeof(entry));
        e->ops = entry();
    }
    sym = NULL;
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      LVMPS_RETIRE_GUARD_OPS_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    {
        const lv_retire_guard_ops *(*entry)(void) = NULL;
        _Static_assert(sizeof(entry) == sizeof(sym),
                       "function/data pointer size mismatch");
        memcpy(&entry, &sym, sizeof(entry));
        e->guard = entry();
    }
    return LV_OK;
}

static void w_free(w_env *e)
{
    if (e->arena_mem != NULL) {
        free(e->arena_mem);
        e->arena_mem = NULL;
    }
}

static lv_err w_probe_zero(void *ctx, const lv_cell_id *cell,
                           lv_lifecycle_pending *out)
{
    (void)ctx;
    (void)cell;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return LV_OK;
}

static lv_err w_make_cell(w_env *e, lv_cell_id *out)
{
    lv_cell_spec spec;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 4u;
    spec.quota_units = 64u;
    err = lvmps_cell_core_add(e->cells, &spec, out);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, out,
                                         (uint32_t)LV_CELL_LOADING);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, out,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, out,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    return err;
}

int main(void)
{
    w_result r;
    w_env e;
    lv_err err;
    char path[W_PATH_MAX];
    lv_cell_id root;
    lv_cell_id task;
    lv_cell_id zero;
    lv_task_spec spec;
    lv_task_info ti;
    lv_lifecycle_info li;
    lv_lifecycle_config lcfg;
    lv_retire_guard_config gcfg;
    lv_op_id op;
    lv_retire_hold hold;
    lv_retire_hold hout;
    lv_retire_query q;
    lv_retire_target tgt;

    memset(&r, 0, sizeof(r));
    memset(&zero, 0, sizeof(zero));
    memset(&root, 0, sizeof(root));
    (void)snprintf(path, sizeof(path), "%s/kplug_lifecycle.so",
                   w_plugin_dir());
    err = w_load(&e, path, 1, 32);
    w_check(&r, "load_plugin", err == LV_OK && e.rec.state ==
              (uint32_t)LV_PLUGIN_ACTIVE,
              "err=%s state=%u", lvmps_err_name(err), e.rec.state);
    if (err != LV_OK || e.rec.state != (uint32_t)LV_PLUGIN_ACTIVE) {
        free(e.arena_mem);
        return r.failed == 0 ? 0 : 1;
    }
    err = w_resolve(&e);
    w_check(&r, "resolve_symbols",
            err == LV_OK && e.ops != NULL && e.guard != NULL &&
                e.ops->api_version == LVMPS_LIFECYCLE_API_VERSION &&
                e.ops->struct_size == (uint32_t)sizeof(lv_lifecycle_ops) &&
                e.ops->ctx != NULL &&
                e.guard->api_version == LVMPS_RETIRE_API_VERSION &&
                e.guard->struct_size ==
                    (uint32_t)sizeof(lv_retire_guard_ops) &&
                e.guard->ctx != NULL,
            "err=%s ops=%p guard=%p oapi=%u osz=%u octx=%p gapi=%u gsz=%u gctx=%p", lvmps_err_name(err), (void *)e.ops,
            (void *)e.guard, e.ops ? e.ops->api_version : 0u,
            e.ops ? e.ops->struct_size : 0u, e.ops ? e.ops->ctx : NULL,
            e.guard ? e.guard->api_version : 0u,
            e.guard ? e.guard->struct_size : 0u,
            e.guard ? e.guard->ctx : NULL);
    if (err != LV_OK) {
        free(e.arena_mem);
        return r.failed == 0 ? 0 : 1;
    }
    w_check(&r, "descriptor_identity",
            e.rec.plugin_id != NULL &&
                strcmp(e.rec.plugin_id, W_PLUGIN_ID) == 0 &&
                e.rec.plugin_id_hash ==
                    lvmps_fnv1a64(W_PLUGIN_ID, strlen(W_PLUGIN_ID)) &&
                e.rec.plugin_version == W_PLUGIN_VERSION,
            "id=%s", e.rec.plugin_id ? e.rec.plugin_id : "?");

    /* ops before configure fail closed */
    err = w_make_cell(&e, &root);
    w_check(&r, "make_root", err == LV_OK, "err=%s", lvmps_err_name(err));
    memset(&li, 0, sizeof(li));
    li.struct_size = (uint32_t)sizeof(li);
    err = e.ops->get_info(e.ops->ctx, root, &li, &e.diag);
    w_check(&r, "ops_before_configure_fail_closed",
            err == LV_E_NOT_READY &&
                e.diag.reason == LV_REASON_NOT_READY &&
                e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_LIFECYCLE_ARGS) == 0,
            "err=%s detail=%s", lvmps_err_name(err),
            e.diag.detail ? e.diag.detail : "?");
    memset(&hold, 0, sizeof(hold));
    err = e.guard->hold(e.guard->ctx, &hold, &hout, &e.diag);
    w_check(&r, "guard_before_configure_fail_closed",
            err == LV_E_NOT_READY && e.diag.reason == LV_REASON_NOT_READY,
            "err=%s reason=%s", lvmps_err_name(err),
            lvmps_reason_name(e.diag.reason));

    /* configure both services */
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.struct_size = (uint32_t)sizeof(lcfg);
    lcfg.arena = e.arena;
    lcfg.cells = e.cells;
    lcfg.gate = e.gate;
    lcfg.faults = e.faults;
    lcfg.probe = w_probe_zero;
    lcfg.max_tasks = 8u;
    lcfg.max_transfers = 4u;
    lcfg.max_ends = 4u;
    err = e.ops->configure(e.ops->ctx, &lcfg, &e.diag);
    w_check(&r, "configure_lifecycle", err == LV_OK, "err=%s detail=%s",
            lvmps_err_name(err), e.diag.detail ? e.diag.detail : "?");
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.struct_size = (uint32_t)sizeof(gcfg);
    gcfg.arena = e.arena;
    gcfg.cells = e.cells;
    gcfg.max_holds = 8u;
    gcfg.max_holders = 8u;
    err = e.guard->configure(e.guard->ctx, &gcfg, &e.diag);
    w_check(&r, "configure_guard", err == LV_OK, "err=%s",
            lvmps_err_name(err));
    err = e.ops->configure(e.ops->ctx, &lcfg, &e.diag);
    w_check(&r, "configure_twice_rejected",
            err == LV_E_NOT_READY && e.diag.reason == LV_REASON_NOT_READY,
            "err=%s", lvmps_err_name(err));

    /* full task flow through the loaded .so */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.flags = (uint32_t)LV_TASK_FLAG_DYNAMIC_EXPANSION;
    spec.parent = root;
    spec.plan_version = 1u;
    spec.task_set_id = 1u;
    spec.quota_source = 1u;
    spec.quota_units = 8u;
    spec.max_inflight = 2u;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.allowed_effects = (uint32_t)LV_TASK_EFFECT_STATE;
    spec.subject = "s";
    spec.output_contract = "o";
    spec.goal = "g";
    memset(&task, 0, sizeof(task));
    memset(&ti, 0, sizeof(ti));
    ti.struct_size = (uint32_t)sizeof(ti);
    err = e.ops->create_task(e.ops->ctx, &spec, &task, &ti, &e.diag);
    w_check(&r, "create_task_via_so",
            err == LV_OK && ti.state == (uint32_t)LV_CELL_READY,
            "err=%s state=%u", lvmps_err_name(err), ti.state);
    {
        lv_lifecycle_activate act;
        lv_stop_request st;
        lv_drain_request dr;
        lv_destroy_request de;
        lv_drain_state ds;
        lv_stop_report sr;
        memset(&act, 0, sizeof(act));
        memset(&st, 0, sizeof(st));
        memset(&dr, 0, sizeof(dr));
        memset(&de, 0, sizeof(de));
        (void)lvmps_gate_op_id(e.gate, &op);
        act.struct_size = (uint32_t)sizeof(act);
        act.cell = task;
        act.op = op;
        act.actor = root;
        err = e.ops->activate(e.ops->ctx, &act, &li, &e.diag);
        w_check(&r, "activate_via_so",
                err == LV_OK && li.state == (uint32_t)LV_CELL_RUNNING,
                "err=%s state=%u", lvmps_err_name(err), li.state);
        (void)lvmps_gate_op_id(e.gate, &op);
        st.struct_size = (uint32_t)sizeof(st);
        st.flags = (uint32_t)LV_STOP_FLAG_CANCEL;
        st.cell = task;
        st.op = op;
        st.actor = root;
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        err = e.ops->request_stop(e.ops->ctx, &st, &sr, &e.diag);
        w_check(&r, "stop_via_so",
                err == LV_OK && sr.state == (uint32_t)LV_CELL_DRAINING &&
                    sr.cancel_requested == 1u && sr.work_stopped == 0u,
                "err=%s state=%u", lvmps_err_name(err), sr.state);
        (void)lvmps_gate_op_id(e.gate, &op);
        dr.struct_size = (uint32_t)sizeof(dr);
        dr.cell = task;
        dr.op = op;
        dr.actor = root;
        memset(&ds, 0, sizeof(ds));
        ds.struct_size = (uint32_t)sizeof(ds);
        err = e.ops->drain(e.ops->ctx, &dr, &ds, &e.diag);
        w_check(&r, "drain_via_so",
                err == LV_OK && ds.state == (uint32_t)LV_CELL_DRAINED &&
                    ds.ready_to_destroy == 1u,
                "err=%s state=%u", lvmps_err_name(err), ds.state);
        (void)lvmps_gate_op_id(e.gate, &op);
        de.struct_size = (uint32_t)sizeof(de);
        de.cell = task;
        de.op = op;
        de.actor = root;
        err = e.ops->destroy(e.ops->ctx, &de, &li, &e.diag);
        w_check(&r, "destroy_via_so",
                err == LV_OK && li.state == (uint32_t)LV_CELL_DESTROYED,
                "err=%s state=%u", lvmps_err_name(err), li.state);
    }
    /* guard hold/query/release through the .so */
    memset(&tgt, 0, sizeof(tgt));
    tgt.struct_size = (uint32_t)sizeof(tgt);
    tgt.kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    tgt.type_pin.struct_size = (uint32_t)sizeof(tgt.type_pin);
    tgt.type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    tgt.type_pin.type_id = 7u;
    tgt.type_pin.type_version = 1u;
    tgt.type_pin.content_hash = 0x77u;
    memset(&hold, 0, sizeof(hold));
    hold.struct_size = (uint32_t)sizeof(hold);
    hold.holder = root;
    (void)lvmps_gate_op_id(e.gate, &op);
    hold.op = op;
    hold.target = tgt;
    hold.count = 2u;
    memset(&hout, 0, sizeof(hout));
    err = e.guard->hold(e.guard->ctx, &hold, &hout, &e.diag);
    w_check(&r, "guard_hold_via_so", err == LV_OK && hout.hold_id != 0u,
            "err=%s", lvmps_err_name(err));
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    err = e.guard->query(e.guard->ctx, &tgt, &q, &e.diag);
    w_check(&r, "guard_query_via_so",
            err == LV_OK && q.live_holds == 1u && q.live_refs == 2u,
            "err=%s holds=%llu", lvmps_err_name(err),
            (unsigned long long)q.live_holds);
    err = e.guard->release(e.guard->ctx, hout.hold_id, &e.diag);
    w_check(&r, "guard_release_via_so", err == LV_OK, "err=%s",
            lvmps_err_name(err));

    /* unload -> unloaded */
    err = lvmps_plugin_loader_unload(e.loader, e.rec.load_id, &e.diag);
    w_check(&r, "unload_plugin", err == LV_OK, "err=%s detail=%s",
            lvmps_err_name(err), e.diag.detail ? e.diag.detail : "?");
    w_free(&e);

    /* reload from a copied mapping: fresh service lifetime (configure again) */
    {
        char copy[W_PATH_MAX];
        if (w_copy_plugin("kplug_lifecycle.so", copy, sizeof(copy)) == 0) {
            w_env e2;
            lv_err e2err = w_load(&e2, copy, 1, 8);
            if (e2err == LV_OK) {
                e2err = w_resolve(&e2);
            }
            w_check(&r, "reload_fresh_mapping", e2err == LV_OK &&
                    e2.ops != NULL, "err=%s", lvmps_err_name(e2err));
            if (e2err == LV_OK) {
                lv_lifecycle_config c2;
                memset(&c2, 0, sizeof(c2));
                c2.struct_size = (uint32_t)sizeof(c2);
                c2.arena = e2.arena;
                c2.cells = e2.cells;
                c2.gate = e2.gate;
                c2.probe = w_probe_zero;
                c2.max_tasks = 4u;
                c2.max_transfers = 2u;
                c2.max_ends = 2u;
                e2err = e2.ops->configure(e2.ops->ctx, &c2, &e2.diag);
                w_check(&r, "reload_configure_fresh",
                        e2err == LV_OK, "err=%s", lvmps_err_name(e2err));
                if (e2err == LV_OK) {
                    lv_cell_id c;
                    lv_lifecycle_stats st;
                    lv_err ce = w_make_cell(&e2, &c);
                    memset(&st, 0, sizeof(st));
                    st.struct_size = (uint32_t)sizeof(st);
                    if (ce == LV_OK) {
                        ce = e2.ops->stats(e2.ops->ctx, &st, &e2.diag);
                    }
                    w_check(&r, "reload_fresh_state",
                            ce == LV_OK && st.tasks == 0u &&
                                st.task_creates == 0u &&
                                st.destroys == 0u,
                            "err=%s tasks=%u creates=%llu", lvmps_err_name(ce),
                            st.tasks, (unsigned long long)st.task_creates);
                }
            }
            w_free(&e2);
            (void)unlink(copy);
        } else {
            w_check(&r, "reload_fresh_mapping", 0, "copy failed");
        }
    }

    /* missing gate: init fails closed, no ACTIVE record */
    {
        char copy[W_PATH_MAX];
        if (w_copy_plugin("kplug_lifecycle.so", copy, sizeof(copy)) == 0) {
            w_env e3;
            lv_err e3err = w_load(&e3, copy, 0, 8);
            w_check(&r, "missing_gate_init_fails_closed",
                    e3err == LV_E_NOT_READY &&
                        e3.rec.state == (uint32_t)LV_PLUGIN_FAILED &&
                        e3.rec.last_error == LV_E_NOT_READY,
                    "err=%s state=%u last=%s", lvmps_err_name(e3err),
                    e3.rec.state, lvmps_err_name(e3.rec.last_error));
            w_free(&e3);
            (void)unlink(copy);
        } else {
            w_check(&r, "missing_gate_init_fails_closed", 0, "copy failed");
        }
    }

    printf("[m3_lifecycle_plugin_wrapper_test] passed=%d failed=%d\n",
           r.passed, r.failed);
    return r.failed == 0 ? 0 : 1;
}
