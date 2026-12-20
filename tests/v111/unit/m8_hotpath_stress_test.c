/* M10.3 unit test: lock-free gate/cell/handle stress and lifecycle edges.
 *
 *  - concurrent admits with two outstanding tickets per thread + finishes:
 *    all succeed, ticket ids are unique and contiguous, counters reconcile;
 *  - Cell slot reuse: a DESTROYED slot is not reused while a reader holds a
 *    reservation ref; old ids stay stale; child count survives reuse;
 *  - lock-free handle require vs retire/reuse: old tokens never become valid
 *    again (ABA guard), and retired descendants are stale;
 *  - ticket id mapping: out-of-range/forged ids are rejected as stale and
 *    do not disturb the tombstone of the real ticket.
 */
#include "gate_test_common.h"

#include "internal/cell/cell_internal.h"

#include <stdatomic.h>

#define HP_THREADS 8
#define HP_ROUNDS 32
#define HP_MAX_TICKETS 1024u

static _Atomic uint32_t g_seen[HP_MAX_TICKETS + 1u];
static _Atomic int g_admit_ok;
static _Atomic int g_admit_full;
static _Atomic int g_bad;

static void *hp_gate_worker(void *arg) {
    test_env *e = (test_env *)arg;
    int r;
    for (r = 0; r < HP_ROUNDS; ++r) {
        lv_ticket t1;
        lv_ticket t2;
        lv_gate_request q1;
        lv_gate_request q2;
        lv_finish_report rep;
        lv_err e1;
        lv_err e2;
        if (test_env_req(e, &e->child, &q1) != LV_OK ||
            test_env_req(e, &e->child, &q2) != LV_OK) {
            atomic_fetch_add(&g_bad, 1);
            continue;
        }
        q1.reserved_units = 1u;
        q2.reserved_units = 1u;
        memset(&t1, 0, sizeof(t1));
        memset(&t2, 0, sizeof(t2));
        e1 = lvmps_gate_admit(e->gate, &q1, &t1, NULL);
        e2 = lvmps_gate_admit(e->gate, &q2, &t2, NULL);
        if (e1 == LV_OK) {
            if (t1.ticket_id == 0u || t1.ticket_id > HP_MAX_TICKETS) {
                atomic_fetch_add(&g_bad, 2);
            } else {
                atomic_fetch_add(&g_seen[t1.ticket_id], 1u);
            }
            atomic_fetch_add(&g_admit_ok, 1);
        } else if (e1 == LV_E_POOL_FULL) {
            atomic_fetch_add(&g_admit_full, 1);
        } else {
            atomic_fetch_add(&g_bad, 3);
        }
        if (e2 == LV_OK) {
            if (t2.ticket_id == 0u || t2.ticket_id > HP_MAX_TICKETS) {
                atomic_fetch_add(&g_bad, 4);
            } else {
                atomic_fetch_add(&g_seen[t2.ticket_id], 1u);
            }
            atomic_fetch_add(&g_admit_ok, 1);
        } else if (e2 == LV_E_POOL_FULL) {
            atomic_fetch_add(&g_admit_full, 1);
        } else {
            atomic_fetch_add(&g_bad, 5);
        }
        memset(&rep, 0, sizeof(rep));
        rep.outcome = (uint32_t)LV_FINISH_PERFORMED;
        rep.target_status = LV_OK;
        if (e1 == LV_OK &&
            lvmps_gate_finish(e->gate, &t1, &rep, NULL) != LV_OK) {
            atomic_fetch_add(&g_bad, 6);
        }
        if (e2 == LV_OK &&
            lvmps_gate_finish(e->gate, &t2, &rep, NULL) != LV_OK) {
            atomic_fetch_add(&g_bad, 7);
        }
    }
    return NULL;
}

static void test_concurrent_admit_finish(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    pthread_t th[HP_THREADS];
    lv_gate_stats s;
    lv_cell_info ci;
    int i;
    int ok_total;
    int full_total;
    int unique = 1;
    int contiguous = 1;

    memset(g_seen, 0, sizeof(g_seen));
    atomic_store(&g_admit_ok, 0);
    atomic_store(&g_admit_full, 0);
    atomic_store(&g_bad, 0);
    o.child_quota = 64u;
    o.child_max_inflight = 16u;
    o.max_tickets = HP_MAX_TICKETS;
    o.fault_cap = 16u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    for (i = 0; i < HP_THREADS; ++i) {
        T_CHECK(pthread_create(&th[i], NULL, hp_gate_worker, &e) == 0,
                "spawn worker %d", i);
    }
    for (i = 0; i < HP_THREADS; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    ok_total = atomic_load(&g_admit_ok);
    full_total = atomic_load(&g_admit_full);
    T_CHECK(ok_total == HP_THREADS * HP_ROUNDS * 2,
            "all %d admits succeeded (got %d)",
            HP_THREADS * HP_ROUNDS * 2, ok_total);
    T_CHECK(full_total == 0, "no unexpected POOL_FULL (%d)", full_total);
    T_CHECK(atomic_load(&g_bad) == 0, "no bad outcomes (%d)",
            atomic_load(&g_bad));
    for (i = 1; i <= ok_total && i <= (int)HP_MAX_TICKETS; ++i) {
        if (atomic_load(&g_seen[i]) != 1u) {
            unique = 0;
        }
    }
    for (i = ok_total + 1; i <= (int)HP_MAX_TICKETS; ++i) {
        if (atomic_load(&g_seen[i]) != 0u) {
            contiguous = 0;
        }
    }
    T_CHECK(unique && contiguous, "ticket ids unique and 1..N (N=%d)", ok_total);
    memset(&s, 0, sizeof(s));
    T_ERR(lvmps_gate_stats(e.gate, &s), LV_OK, "stats");
    T_CHECK(s.admitted == (uint64_t)ok_total &&
                s.finished == (uint64_t)ok_total && s.rejected == 0u &&
                s.in_flight == 0u && s.reserved_units == 0u,
            "gate stats reconcile (%llu/%llu/%llu)",
            (unsigned long long)s.admitted, (unsigned long long)s.finished,
            (unsigned long long)s.in_flight);
    memset(&ci, 0, sizeof(ci));
    T_ERR(lvmps_cell_core_get(e.cells, &e.child, &ci), LV_OK, "cell info");
    T_CHECK(ci.in_flight == 0u && ci.reserved_units == 0u,
            "cell counters reconcile (%u/%llu)", (unsigned)ci.in_flight,
            (unsigned long long)ci.reserved_units);
}

static lv_err to_running2(lv_cell_core *c, const lv_cell_id *id) {
    lv_err e = lvmps_cell_core_transition(c, id, LV_CELL_LOADING);
    if (e == LV_OK) e = lvmps_cell_core_transition(c, id, LV_CELL_READY);
    if (e == LV_OK) e = lvmps_cell_core_transition(c, id, LV_CELL_RUNNING);
    return e;
}

static void test_cell_reuse_and_refs(void) {
    lv_arena *arena = test_arena_new(2u * 1024u * 1024u);
    lv_cell_core *core = NULL;
    lv_cell_core_config cfg;
    lv_cell_spec spec;
    lv_cell_id root;
    lv_cell_id child;
    lv_cell_id child2;
    lv_cell_info info;
    uint32_t mode = 0u;

    T_CHECK(arena != NULL, "arena");
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = arena;
    cfg.realm = 77u;
    cfg.max_cells = 3u;
    T_ERR(lvmps_cell_core_create(&cfg, &core), LV_OK, "core create");
    memset(&spec, 0, sizeof(spec));
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    T_ERR(lvmps_cell_core_add(core, &spec, &root), LV_OK, "add root");
    T_ERR(to_running2(core, &root), LV_OK, "root running");
    memset(&spec, 0, sizeof(spec));
    spec.parent = root;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    T_ERR(lvmps_cell_core_add(core, &spec, &child), LV_OK, "add child");
    T_ERR(to_running2(core, &child), LV_OK, "child running");
    T_ERR(lvmps_cell_internal_reserve(core, &child, 2u, &mode), LV_OK,
          "reserve child");
    T_CHECK(mode == (uint32_t)LV_MODE_RESTRICTED, "reserve mode");
    memset(&info, 0, sizeof(info));
    T_ERR(lvmps_cell_core_get(core, &child, &info), LV_OK, "child get");
    T_CHECK(info.in_flight == 1u && info.reserved_units == 2u,
            "reserved counters visible (%u/%llu)", (unsigned)info.in_flight,
            (unsigned long long)info.reserved_units);
    T_ERR(lvmps_cell_core_transition(core, &child, LV_CELL_DRAINING), LV_OK,
          "child draining");
    T_ERR(lvmps_cell_core_transition(core, &child, LV_CELL_DRAINED), LV_OK,
          "child drained");
    T_ERR(lvmps_cell_core_transition(core, &child, LV_CELL_DESTROYED),
          LV_E_DRAINING, "destroy blocked by in-flight reservation");
    T_ERR(lvmps_cell_internal_release(core, &child, 2u), LV_OK,
          "release reservation");
    T_ERR(lvmps_cell_core_transition(core, &child, LV_CELL_DESTROYED), LV_OK,
          "destroy child after release");
    memset(&info, 0, sizeof(info));
    T_ERR(lvmps_cell_core_get(core, &root, &info), LV_OK, "root get");
    T_CHECK(info.children == 1u, "root child count 1 before reuse (%u)",
            (unsigned)info.children);
    memset(&spec, 0, sizeof(spec));
    spec.parent = root;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    T_ERR(lvmps_cell_core_add(core, &spec, &child2), LV_OK, "reuse child");
    T_CHECK(child2.instance != child.instance &&
                child2.generation == child.generation + 1u,
            "reused slot has new instance/generation (%llu/%llu)",
            (unsigned long long)child2.instance,
            (unsigned long long)child2.generation);
    T_ERR(to_running2(core, &child2), LV_OK, "reused child running");
    memset(&info, 0, sizeof(info));
    T_ERR(lvmps_cell_core_get(core, &root, &info), LV_OK, "root get 2");
    T_CHECK(info.children == 1u, "root child count unchanged after reuse (%u)",
            (unsigned)info.children);
    T_ERR(lvmps_cell_core_get(core, &child, &info), LV_E_STALE_HANDLE,
          "old child id stale after reuse");
    T_ERR(lvmps_cell_internal_reserve(core, &child, 1u, &mode),
          LV_E_STALE_HANDLE, "reserve on old id stale");
    T_ERR(lvmps_cell_internal_reserve(core, &child2, 1u, &mode), LV_OK,
          "reserve on reused child");
    T_ERR(lvmps_cell_internal_release(core, &child2, 1u), LV_OK,
          "release reused child");
    T_CHECK(mode == (uint32_t)LV_MODE_RESTRICTED, "final mode");
}

#define HP_HD_READERS 4
#define HP_HD_ITERS 3000

typedef struct hp_hd_ctx {
    lv_handle_table *table;
    lv_handle parent;
    lv_handle child;
    lv_handle forged;
    _Atomic uint32_t retired;
    _Atomic int bad;
} hp_hd_ctx;

static void *hp_hd_reader(void *arg) {
    hp_hd_ctx *c = (hp_hd_ctx *)arg;
    int i;
    for (i = 0; i < HP_HD_ITERS; ++i) {
        lv_obj_info info;
        lv_err e;
        e = lvmps_handle_require(c->table, &c->parent, 0x33u,
                                  (uint32_t)LV_MODE_RESTRICTED, NULL, &info,
                                  NULL);
        if (e == LV_OK) {
            if (atomic_load_explicit(&c->retired, memory_order_acquire) != 0u ||
                info.type != 0x33u ||
                info.mode != (uint32_t)LV_MODE_RESTRICTED ||
                info.resource_id != c->parent.resource_id ||
                info.generation != c->parent.generation) {
                atomic_store(&c->bad, 1);
            }
        } else if (e != LV_E_STALE_HANDLE) {
            atomic_store(&c->bad, 2);
        }
        e = lvmps_handle_require(c->table, &c->child, 0x33u, LVMPS_MODE_ANY, NULL,
                                  &info, NULL);
        if (e == LV_OK) {
            if (atomic_load_explicit(&c->retired, memory_order_acquire) != 0u ||
                info.has_parent != 1u || info.parent.resource_id !=
                    c->parent.resource_id) {
                atomic_store(&c->bad, 3);
            }
        } else if (e != LV_E_STALE_HANDLE) {
            atomic_store(&c->bad, 4);
        }
        e = lvmps_handle_require(c->table, &c->forged, 0x33u, LVMPS_MODE_ANY, NULL,
                                  &info, NULL);
        if (e != LV_E_STALE_HANDLE) {
            atomic_store(&c->bad, 5);
        }
    }
    return NULL;
}

static void *hp_hd_writer(void *arg) {
    hp_hd_ctx *c = (hp_hd_ctx *)arg;
    lv_handle_spec spec;
    int i;
    lv_err e;
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = 1000000L;
    (void)nanosleep(&ts, NULL);
    e = lvmps_handle_retire(c->table, &c->parent);
    if (e != LV_OK) {
        atomic_store(&c->bad, 6);
    }
    atomic_store_explicit(&c->retired, 1u, memory_order_release);
    memset(&spec, 0, sizeof(spec));
    spec.owner = (lv_cell_id){5u, 6u, 7u};
    spec.type = 0x33u;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.flags = 0u;
    for (i = 0; i < 200; ++i) {
        lv_handle h;
        e = lvmps_handle_issue(c->table, &spec, &h);
        if (e != LV_OK) {
            atomic_store(&c->bad, 7);
            break;
        }
        if (lvmps_handle_retire(c->table, &h) != LV_OK) {
            atomic_store(&c->bad, 8);
        }
    }
    return NULL;
}

static void test_handle_require_retire(void) {
    lv_arena *arena = test_arena_new(1u * 1024u * 1024u);
    lv_handle_table *table = NULL;
    lv_handle_config cfg;
    lv_handle_spec spec;
    lv_handle parent;
    lv_handle child;
    hp_hd_ctx c;
    pthread_t readers[HP_HD_READERS];
    pthread_t writer;
    lv_obj_info info;
    int i;

    T_CHECK(arena != NULL, "handle arena");
    memset(&cfg, 0, sizeof(cfg));
    cfg.issuance_domain = 0x4d313048u;
    cfg.boot_generation = lvmps_boot_generation();
    cfg.pool_epoch = 1u;
    cfg.capacity = 16u;
    T_ERR(lvmps_handle_table_create(arena, &cfg, &table), LV_OK, "ht create");
    memset(&spec, 0, sizeof(spec));
    spec.owner = (lv_cell_id){5u, 6u, 7u};
    spec.type = 0x33u;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.flags = 0u;
    T_ERR(lvmps_handle_issue(table, &spec, &parent), LV_OK, "issue parent");
    T_ERR(lvmps_handle_derive(table, &parent, &spec, &child), LV_OK,
          "derive child");
    memset(&info, 0, sizeof(info));
    T_ERR(lvmps_handle_require(table, &parent, 0x33u,
                                 (uint32_t)LV_MODE_RESTRICTED, NULL, &info,
                                 NULL),
          LV_OK, "require parent");
    T_CHECK(info.owner.instance == 6u && info.has_parent == 0u &&
                info.resource_id == parent.resource_id,
            "parent info fields");
    T_ERR(lvmps_handle_require(table, &parent, 0x34u, LVMPS_MODE_ANY, NULL, &info,
                                 NULL),
          LV_E_TYPE_MISMATCH, "wrong type");
    T_ERR(lvmps_handle_require(table, &parent, 0u,
                                 (uint32_t)LV_MODE_UNRESTRICTED, NULL, &info,
                                 NULL),
          LV_E_OUT_OF_SCOPE, "wrong mode");
    {
        lv_cell_id other = {5u, 6u, 8u};
        T_ERR(lvmps_handle_require(table, &parent, 0u, LVMPS_MODE_ANY, &other,
                                     &info, NULL),
              LV_E_OWNER_MISMATCH, "wrong owner");
    }
    T_ERR(lvmps_handle_require(table, &child, 0x33u, LV_MODE_RESTRICTED, NULL,
                                 &info, NULL),
          LV_OK, "require child");
    T_CHECK(info.has_parent == 1u &&
                info.parent.resource_id == parent.resource_id &&
                info.depth == 1u,
            "child parent info");
    memset(&c, 0, sizeof(c));
    c.table = table;
    c.parent = parent;
    c.child = child;
    c.forged = parent;
    c.forged.generation = parent.generation + 1u;
    for (i = 0; i < HP_HD_READERS; ++i) {
        T_CHECK(pthread_create(&readers[i], NULL, hp_hd_reader, &c) == 0,
                "spawn reader %d", i);
    }
    T_CHECK(pthread_create(&writer, NULL, hp_hd_writer, &c) == 0,
            "spawn writer");
    for (i = 0; i < HP_HD_READERS; ++i) {
        (void)pthread_join(readers[i], NULL);
    }
    (void)pthread_join(writer, NULL);
    T_CHECK(atomic_load(&c.bad) == 0, "handle reader/writer bad=%d",
            atomic_load(&c.bad));
    T_ERR(lvmps_handle_require(table, &parent, 0u, LVMPS_MODE_ANY, NULL, &info,
                                 NULL),
          LV_E_STALE_HANDLE, "parent retired");
    T_ERR(lvmps_handle_require(table, &child, 0u, LVMPS_MODE_ANY, NULL, &info,
                                 NULL),
          LV_E_STALE_HANDLE, "child cascaded stale");
}

static void test_ticket_id_edges(void) {
    test_env e;
    test_env_opts o = test_env_default_opts();
    lv_gate_request req;
    lv_ticket t;
    lv_ticket bad;
    lv_finish_report rep;
    lv_finish_report alt;
    lv_gate_stats s;

    o.max_tickets = 4u;
    o.child_quota = 8u;
    T_ERR(test_env_init(&e, &o), LV_OK, "env init");
    T_ERR(test_env_req(&e, &e.child, &req), LV_OK, "req");
    T_ERR(lvmps_gate_admit(e.gate, &req, &t, NULL), LV_OK, "admit");
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    bad = t;
    bad.ticket_id = 0u;
    T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, NULL), LV_E_STALE_HANDLE,
          "zero ticket id stale");
    bad = t;
    bad.ticket_id = 5u;
    T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, NULL), LV_E_STALE_HANDLE,
          "id above max_tickets stale");
    bad = t;
    bad.ticket_id = 2u; /* slot 2 is still free: not a ticket */
    T_ERR(lvmps_gate_finish(e.gate, &bad, &rep, NULL), LV_E_STALE_HANDLE,
          "unallocated slot stale");
    memset(&rep, 0, sizeof(rep));
    rep.outcome = (uint32_t)LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK, "finish");
    T_ERR(lvmps_gate_finish(e.gate, &t, &rep, NULL), LV_OK,
          "idempotent finish");
    alt = rep;
    alt.outcome = (uint32_t)LV_FINISH_PARTIAL;
    T_ERR(lvmps_gate_finish(e.gate, &t, &alt, NULL), LV_E_TYPE_MISMATCH,
          "conflicting finish");
    memset(&s, 0, sizeof(s));
    T_ERR(lvmps_gate_stats(e.gate, &s), LV_OK, "stats");
    T_CHECK(s.admitted == 1u && s.finished == 1u && s.in_flight == 0u &&
                s.rejected == 0u,
            "forged finishes did not disturb stats");
}

int main(void) {
    test_concurrent_admit_finish();
    test_cell_reuse_and_refs();
    test_handle_require_retire();
    test_ticket_id_edges();
    return test_summary("m8_hotpath_stress_test");
}