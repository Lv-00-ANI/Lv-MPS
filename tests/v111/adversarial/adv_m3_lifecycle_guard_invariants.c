/* M3.C retire-guard adversarial test: malformed holds, holder capacity,
 * hold capacity, stale/double release, residual holds after holder
 * destruction, PLUGIN queries matching provider holds, selector matching and
 * concurrent hold/release counts (no lost or double releases).
 */
#include "internal/lifecycle/lifecycle_internal.h"

#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define G_REALM UINT64_C(0x4D334741)
#define G_ARENA_BYTES (2u * 1024u * 1024u)
#define G_MAX_HOLDS 64u
#define G_MAX_HOLDERS 3u

typedef struct g_result {
    int passed;
    int failed;
} g_result;

static void g_check(g_result *r, const char *name, int cond,
                    const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void g_check(g_result *r, const char *name, int cond, const char *fmt,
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

typedef struct g_env {
    void *arena_mem;
    lv_arena *arena;
    lv_cell_core *cells;
    void *state;
    const lv_retire_guard_ops *g;
    lv_kernel_plugin_env env;
    lv_diag diag;
} g_env;

static lv_err g_make_cell(g_env *e, lv_cell_id *out)
{
    lv_cell_spec spec;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 4u;
    spec.quota_units = 32u;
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

static void g_type_target(lv_retire_target *t, uint64_t id, uint64_t ver,
                          uint64_t hash)
{
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    t->type_pin.struct_size = (uint32_t)sizeof(t->type_pin);
    t->type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    t->type_pin.type_id = id;
    t->type_pin.type_version = ver;
    t->type_pin.content_hash = hash;
}

static lv_op_id g_op(void)
{
    lv_op_id op;
    memset(&op, 0, sizeof(op));
    op.issuance_domain = G_REALM;
    op.boot_generation = lvmps_boot_generation();
    op.sequence = 1u;
    return op;
}

static lv_err g_hold(g_env *e, lv_cell_id holder, const lv_retire_target *tgt,
                     uint64_t count, uint64_t *out_id)
{
    lv_retire_hold h;
    lv_retire_hold o;
    lv_err err;

    memset(&h, 0, sizeof(h));
    h.struct_size = (uint32_t)sizeof(h);
    h.holder = holder;
    h.op = g_op();
    h.target = *tgt;
    h.count = count;
    h.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    h.evidence.version = 1u;
    memset(&o, 0, sizeof(o));
    err = e->g->hold(e->g->ctx, &h, &o, &e->diag);
    if (err == LV_OK && out_id != NULL) {
        *out_id = o.hold_id;
    }
    return err;
}

typedef struct g_stress {
    const lv_retire_guard_ops *g;
    lv_retire_target tgt;
    lv_cell_id holder;
    int iters;
    int errors;
} g_stress;

static void *g_stress_fn(void *arg)
{
    g_stress *s = (g_stress *)arg;
    int i;
    for (i = 0; i < s->iters; ++i) {
        lv_retire_hold h;
        lv_retire_hold o;
        memset(&h, 0, sizeof(h));
        h.struct_size = (uint32_t)sizeof(h);
        h.holder = s->holder;
        h.op = g_op();
        h.target = s->tgt;
        h.count = 2u;
        h.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
        h.evidence.version = 1u;
        memset(&o, 0, sizeof(o));
        if (s->g->hold(s->g->ctx, &h, &o, NULL) != LV_OK) {
            s->errors++;
            continue;
        }
        if (s->g->release(s->g->ctx, o.hold_id, NULL) != LV_OK) {
            s->errors++;
        }
    }
    return NULL;
}

int main(void)
{
    g_result r;
    g_env e;
    lv_cell_id c1;
    lv_cell_id c2;
    lv_cell_id c3;
    lv_cell_id c4;
    lv_retire_target t1;
    lv_retire_target tck;
    lv_retire_target tprov;
    lv_retire_target q;
    lv_retire_target empty;
    lv_retire_query qr;
    lv_retire_guard_stats st;
    lv_retire_hold bad;
    lv_retire_hold o;
    uint64_t h1 = 0u;
    uint64_t h2 = 0u;
    uint64_t h3 = 0u;
    uint64_t h4 = 0u;
    uint64_t hp = 0u;
    uint64_t hx = 0u;
    lv_err err;
    uint32_t i;
    int ok;

    memset(&r, 0, sizeof(r));
    memset(&e, 0, sizeof(e));
    memset(&c1, 0, sizeof(c1));
    memset(&c2, 0, sizeof(c2));
    memset(&c3, 0, sizeof(c3));
    memset(&c4, 0, sizeof(c4));
    e.arena_mem = aligned_alloc(64u, G_ARENA_BYTES);
    if (e.arena_mem == NULL ||
        lvmps_arena_create(e.arena_mem, G_ARENA_BYTES, &e.arena) != LV_OK) {
        return 2;
    }
    {
        lv_cell_core_config cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.arena = e.arena;
        cfg.realm = G_REALM;
        cfg.max_cells = 16u;
        if (lvmps_cell_core_create(&cfg, &e.cells) != LV_OK) {
            return 2;
        }
    }
    memset(&e.env, 0, sizeof(e.env));
    e.env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    e.env.struct_size = (uint32_t)sizeof(e.env);
    e.env.arena = e.arena;
    e.env.cells = e.cells;
    if (lvmps_retire_guard_service_create(&e.env, &e.state, &e.g) != LV_OK) {
        return 2;
    }
    {
        lv_retire_guard_config gc;
        memset(&gc, 0, sizeof(gc));
        gc.struct_size = (uint32_t)sizeof(gc);
        gc.arena = e.arena;
        gc.cells = e.cells;
        gc.max_holds = G_MAX_HOLDS;
        gc.max_holders = G_MAX_HOLDERS;
        if (e.g->configure(e.g->ctx, &gc, &e.diag) != LV_OK) {
            return 2;
        }
    }
    if (g_make_cell(&e, &c1) != LV_OK || g_make_cell(&e, &c2) != LV_OK ||
        g_make_cell(&e, &c3) != LV_OK || g_make_cell(&e, &c4) != LV_OK) {
        return 2;
    }
    g_type_target(&t1, 0x100u, 1u, 0xAAu);
    memset(&tck, 0, sizeof(tck));
    tck.struct_size = (uint32_t)sizeof(tck);
    tck.kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
    tck.checker_id = "user.adv.checker";
    tck.checker_id_hash =
        lvmps_fnv1a64("user.adv.checker", strlen("user.adv.checker"));
    tck.checker_version = 1u;
    memset(&tprov, 0, sizeof(tprov));
    tprov.struct_size = (uint32_t)sizeof(tprov);
    tprov.kind = (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER;
    tprov.provider_id = "plugin.auth.adv";
    tprov.provider_id_hash =
        lvmps_fnv1a64("plugin.auth.adv", strlen("plugin.auth.adv"));
    tprov.provider_version = 2u;
    tprov.load_id = UINT64_C(0x1234);
    tprov.cell = c2;

    /* empty query matches nothing */
    memset(&empty, 0, sizeof(empty));
    empty.struct_size = (uint32_t)sizeof(empty);
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    ok = e.g->query(e.g->ctx, &empty, &qr, NULL) == LV_OK &&
         qr.live_holds == 0u && qr.live_refs == 0u && qr.holders == 0u;
    g_check(&r, "empty_query", ok, "empty query not zero");

    /* malformed holds fail closed */
    memset(&bad, 0, sizeof(bad));
    bad.struct_size = (uint32_t)sizeof(bad);
    bad.holder = c1;
    bad.op = g_op();
    bad.target = t1;
    bad.count = 0u;
    err = e.g->hold(e.g->ctx, &bad, &o, &e.diag);
    ok = err == LV_E_INTERNAL && e.diag.reason == LV_REASON_INTERNAL &&
         e.diag.detail != NULL &&
         strcmp(e.diag.detail, LVMPS_DETAIL_RETIRE_ARGS) == 0;
    bad.count = 1u;
    bad.target.struct_size = 0u;
    err = e.g->hold(e.g->ctx, &bad, &o, &e.diag);
    ok = ok && err == LV_E_INTERNAL;
    bad.target = t1;
    bad.holder = (lv_cell_id){G_REALM, 999u, 1u};
    err = e.g->hold(e.g->ctx, &bad, &o, &e.diag);
    ok = ok && err == LV_E_STALE_HANDLE &&
         e.diag.reason == LV_REASON_HANDLE_STALE &&
         e.diag.detail != NULL &&
         strcmp(e.diag.detail, LVMPS_DETAIL_RETIRE_HOLD) == 0;
    g_check(&r, "malformed_holds_rejected", ok, "bad hold accepted");

    /* holds + selector queries */
    ok = g_hold(&e, c1, &t1, 2u, &h1) == LV_OK &&
         g_hold(&e, c2, &t1, 1u, &h2) == LV_OK &&
         g_hold(&e, c3, &tck, 4u, &h3) == LV_OK && h1 != 0u && h2 != 0u &&
         h3 != 0u;
    g_check(&r, "hold_three_holders", ok, "hold failed");
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &t1, &qr, NULL);
    ok = err == LV_OK && qr.live_holds == 2u && qr.live_refs == 3u &&
         qr.holders == 2u && qr.by_kind[LV_RETIRE_TARGET_TYPE] == 3u;
    g_check(&r, "query_exact_type", ok, "exact type query mismatch");
    /* partial TYPE selector (id only) matches; wrong content hash matches none */
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    q.type_pin.struct_size = (uint32_t)sizeof(q.type_pin);
    q.type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    q.type_pin.type_id = 0x100u;
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &q, &qr, NULL);
    ok = err == LV_OK && qr.live_holds == 2u && qr.live_refs == 3u;
    q.type_pin.content_hash = 0xDEADu;
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &q, &qr, NULL);
    ok = ok && err == LV_OK && qr.live_holds == 0u;
    g_check(&r, "query_partial_type_selector", ok, "partial type query mismatch");

    /* holder capacity: c4 is the fourth distinct holder -> capacity reject */
    err = g_hold(&e, c4, &tck, 1u, &h4);
    ok = err == LV_E_POOL_FULL && e.diag.reason == LV_REASON_CAPACITY &&
         e.diag.detail != NULL &&
         strcmp(e.diag.detail, LVMPS_DETAIL_RETIRE_CAPACITY) == 0 && h4 == 0u;
    g_check(&r, "holder_capacity", ok,
            "holder capacity not enforced: err=%s reason=%s detail=%s h4=%llu",
            lvmps_err_name(err), lvmps_reason_name(e.diag.reason),
            e.diag.detail ? e.diag.detail : "?",
            (unsigned long long)h4);

    /* release h3 (holder c3) frees a holder slot; provider hold on c2 is
     * matched by a PLUGIN query (load_id or cell) */
    err = e.g->release(e.g->ctx, h3, NULL);
    ok = err == LV_OK;
    err = g_hold(&e, c2, &tprov, 5u, &hp);
    ok = ok && err == LV_OK && hp != 0u;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.kind = (uint32_t)LV_RETIRE_TARGET_PLUGIN;
    q.load_id = UINT64_C(0x1234);
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &q, &qr, NULL);
    ok = ok && err == LV_OK && qr.live_holds == 1u && qr.live_refs == 5u &&
         qr.by_kind[LV_RETIRE_TARGET_AUTH_PROVIDER] == 5u;
    q.load_id = 0u;
    q.cell = c2;
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &q, &qr, NULL);
    /* PLUGIN query by target cell matches the provider hold whose target cell
     * is c2; the TYPE hold on c2 targets type 0x100 (cell zero) and is not
     * matched by a cell selector. */
    ok = ok && err == LV_OK && qr.live_holds == 1u &&
         qr.by_kind[LV_RETIRE_TARGET_AUTH_PROVIDER] == 5u &&
         qr.by_kind[LV_RETIRE_TARGET_TYPE] == 0u;
    g_check(&r, "plugin_query_matches_provider_hold", ok,
            "PLUGIN query did not match provider hold: hp=%llu err=%s "
            "holds=%llu refs=%llu auth_kind=%llu",
            (unsigned long long)hp, lvmps_err_name(err),
            (unsigned long long)qr.live_holds,
            (unsigned long long)qr.live_refs,
            (unsigned long long)qr.by_kind[LV_RETIRE_TARGET_AUTH_PROVIDER]);
    /* provider query by id and wrong kind */
    q = tprov;
    q.load_id = 0u;
    q.cell = (lv_cell_id){0u, 0u, 0u};
    q.provider_id_hash = 0u;
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &q, &qr, NULL);
    ok = err == LV_OK && qr.live_holds == 1u && qr.live_refs == 5u;
    q.kind = (uint32_t)LV_RETIRE_TARGET_DISPOSAL_PROVIDER;
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &q, &qr, NULL);
    ok = ok && err == LV_OK && qr.live_holds == 0u;
    g_check(&r, "provider_query_by_id", ok, "provider query mismatch");

    /* residual hold after holder is destroyed is never silently cleared */
    ok = lvmps_cell_core_transition(e.cells, &c1,
                                    (uint32_t)LV_CELL_DRAINING) == LV_OK &&
         lvmps_cell_core_transition(e.cells, &c1,
                                    (uint32_t)LV_CELL_DRAINED) == LV_OK &&
         lvmps_cell_core_transition(e.cells, &c1,
                                    (uint32_t)LV_CELL_DESTROYED) == LV_OK;
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &t1, &qr, NULL);
    ok = ok && err == LV_OK && qr.live_holds == 2u && qr.live_refs == 3u &&
         qr.holders == 2u;
    g_check(&r, "residual_hold_after_holder_destroyed", ok,
            "residual hold vanished after holder destruction");
    err = e.g->release(e.g->ctx, h1, NULL);
    err = e.g->release(e.g->ctx, h1, &e.diag);
    ok = err == LV_E_STALE_HANDLE && e.diag.reason == LV_REASON_HANDLE_STALE &&
         e.diag.detail != NULL &&
         strcmp(e.diag.detail, LVMPS_DETAIL_RETIRE_HOLD) == 0;
    err = e.g->release(e.g->ctx, UINT64_C(0xFFFFFF), &e.diag);
    ok = ok && err == LV_E_STALE_HANDLE;
    g_check(&r, "double_release_stale", ok, "double release not stale");

    /* fill the hold table (64) and verify capacity */
    {
        uint64_t ids[G_MAX_HOLDS];
        uint32_t n = 0u;
        uint32_t live_before = 0u;
        lv_err first_err = LV_OK;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        if (e.g->stats(e.g->ctx, &st, &e.diag) == LV_OK) {
            live_before = st.live_holds;
        }
        for (i = 0u; i < G_MAX_HOLDS + 4u; ++i) {
            err = g_hold(&e, c1, &t1, 1u, &hx);
            if (err == LV_OK && n < G_MAX_HOLDS) {
                ids[n++] = hx;
            } else if (err != LV_OK) {
                first_err = err;
                break;
            }
        }
        ok = first_err == LV_E_POOL_FULL &&
             n == G_MAX_HOLDS - live_before &&
             e.diag.reason == LV_REASON_CAPACITY &&
             e.diag.detail != NULL &&
             strcmp(e.diag.detail, LVMPS_DETAIL_RETIRE_CAPACITY) == 0;
        for (i = 0u; i < n; ++i) {
            if (e.g->release(e.g->ctx, ids[i], NULL) != LV_OK) {
                ok = 0;
            }
        }
        g_check(&r, "hold_capacity", ok,
                "hold capacity not enforced: n=%u first_err=%s reason=%s "
                "detail=%s", n, lvmps_err_name(first_err),
                lvmps_reason_name(e.diag.reason),
                e.diag.detail ? e.diag.detail : "?");
    }
    /* release remaining and verify clean */
    (void)e.g->release(e.g->ctx, h2, NULL);
    (void)e.g->release(e.g->ctx, hp, NULL);
    memset(&qr, 0, sizeof(qr));
    qr.struct_size = (uint32_t)sizeof(qr);
    err = e.g->query(e.g->ctx, &empty, &qr, NULL);
    ok = err == LV_OK && qr.live_holds == 0u && qr.live_refs == 0u;
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.g->stats(e.g->ctx, &st, &e.diag);
    ok = ok && err == LV_OK && st.live_holds == 0u &&
         st.live_holders == 0u && st.stale_rejects >= 2u &&
         st.capacity_rejects >= 2u && st.rejects >= 3u;
    g_check(&r, "guard_stats_after_cleanup", ok, "guard stats mismatch");

    /* concurrent hold/release on two holders: no lost or double release */
    {
        pthread_t th[2];
        g_stress s1;
        g_stress s2;
        uint64_t holds_before = st.holds;
        uint64_t rel_before = st.releases;
        memset(&s1, 0, sizeof(s1));
        memset(&s2, 0, sizeof(s2));
        s1.g = e.g;
        s1.tgt = t1;
        s1.holder = c1;
        s1.iters = 150;
        s2.g = e.g;
        s2.tgt = t1;
        s2.holder = c2;
        s2.iters = 150;
        if (pthread_create(&th[0], NULL, g_stress_fn, &s1) != 0 ||
            pthread_create(&th[1], NULL, g_stress_fn, &s2) != 0) {
            g_check(&r, "concurrent_hold_release", 0, "thread create failed");
        } else {
            (void)pthread_join(th[0], NULL);
            (void)pthread_join(th[1], NULL);
            memset(&st, 0, sizeof(st));
            st.struct_size = (uint32_t)sizeof(st);
            err = e.g->stats(e.g->ctx, &st, &e.diag);
            ok = err == LV_OK && s1.errors == 0 && s2.errors == 0 &&
                 st.live_holds == 0u && st.live_holders == 0u &&
                 st.holds == holds_before + 300u &&
                 st.releases == rel_before + 300u;
            g_check(&r, "concurrent_hold_release", ok,
                    "lost/double release under concurrency");
        }
    }

    (void)lvmps_retire_guard_service_destroy(e.state);
    free(e.arena_mem);
    printf("[adv_m3_lifecycle_guard_invariants] passed=%d failed=%d\n",
           r.passed, r.failed);
    return r.failed == 0 ? 0 : 1;
}
