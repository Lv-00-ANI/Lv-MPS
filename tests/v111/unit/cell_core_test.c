/* lv-MPS v1.11 unit test: CellCore (cell.h).
 *
 * Covers: creation validation, eight-state guard (all legal edges and illegal
 * edges), parent/child relation and ancestor-stop semantics, M0 restricted
 * mode, capacity and slot reuse (generation/ABA), read-only snapshots, child
 * listing, and concurrent linearization of add/transition.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <stdio.h>
#include <string.h>

static int g_checks = 0;
static int g_fails = 0;

#define T_CHECK(cond, ...)                                                    \
    do {                                                                      \
        if (cond) {                                                           \
            g_checks += 1;                                                    \
        } else {                                                              \
            g_fails += 1;                                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                       \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
        }                                                                     \
    } while (0)

#define T_ERR(actual, expected, ...)                                         \
    do {                                                                      \
        lv_err t_a = (actual);                                                \
        lv_err t_e = (expected);                                              \
        if (t_a == t_e) {                                                     \
            g_checks += 1;                                                    \
        } else {                                                              \
            g_fails += 1;                                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                       \
            printf(__VA_ARGS__);                                              \
            printf(": got %s (%u) want %s (%u)\n", lvmps_err_name(t_a),      \
                   (unsigned)t_a, lvmps_err_name(t_e), (unsigned)t_e);        \
        }                                                                     \
    } while (0)

#define POOL_BYTES (4u * 1024u * 1024u)
static _Alignas(64) uint8_t g_pool[POOL_BYTES];
static size_t g_pool_off = 0u;

static lv_arena *arena_new(size_t bytes) {
    size_t off = (g_pool_off + 63u) & ~(size_t)63u;
    lv_arena *a = NULL;
    if (off >= (size_t)POOL_BYTES || bytes > (size_t)POOL_BYTES - off) {
        return NULL;
    }
    g_pool_off = off + bytes;
    if (lvmps_arena_create(g_pool + off, bytes, &a) != LV_OK) {
        return NULL;
    }
    return a;
}

static lv_err make_core(uint32_t max_cells, lv_cell_core **out) {
    lv_arena *a = arena_new(256u * 1024u);
    lv_cell_core_config cfg;
    if (a == NULL) {
        return LV_E_ARENA_FULL;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = a;
    cfg.realm = 7u;
    cfg.max_cells = max_cells;
    cfg.flags = 0u;
    return lvmps_cell_core_create(&cfg, out);
}

static lv_err add_cell(lv_cell_core *core, const lv_cell_id *parent,
                       uint32_t max_inflight, uint64_t quota,
                       lv_cell_id *out) {
    lv_cell_spec spec;
    memset(&spec, 0, sizeof(spec));
    if (parent != NULL) {
        spec.parent = *parent;
    }
    spec.mode = LV_MODE_RESTRICTED;
    spec.roles = 0x5u;
    spec.image_ref = 0xABCDu;
    spec.max_inflight = max_inflight;
    spec.quota_units = quota;
    return lvmps_cell_core_add(core, &spec, out);
}

static lv_err to_running(lv_cell_core *core, const lv_cell_id *id) {
    lv_err err = lvmps_cell_core_transition(core, id, LV_CELL_LOADING);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(core, id, LV_CELL_READY);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_cell_core_transition(core, id, LV_CELL_RUNNING);
}

static void test_create_validation(void) {
    lv_arena *a = arena_new(64u * 1024u);
    lv_cell_core *core = NULL;
    lv_cell_core_config cfg;
    lv_cell_core_config bad;

    T_CHECK(a != NULL, "arena_new failed");
    if (a == NULL) {
        return;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = a;
    cfg.realm = 1u;
    cfg.max_cells = 2u;
    T_ERR(lvmps_cell_core_create(NULL, &core), LV_E_INTERNAL, "null cfg");
    T_ERR(lvmps_cell_core_create(&cfg, NULL), LV_E_INTERNAL, "null out");
    bad = cfg;
    bad.arena = NULL;
    T_ERR(lvmps_cell_core_create(&bad, &core), LV_E_INTERNAL, "null arena");
    bad = cfg;
    bad.realm = 0u;
    T_ERR(lvmps_cell_core_create(&bad, &core), LV_E_INTERNAL, "realm 0");
    bad = cfg;
    bad.max_cells = 0u;
    T_ERR(lvmps_cell_core_create(&bad, &core), LV_E_INTERNAL, "max_cells 0");
    bad = cfg;
    bad.flags = 1u;
    T_ERR(lvmps_cell_core_create(&bad, &core), LV_E_INTERNAL, "flags 1");
    T_ERR(lvmps_cell_core_create(&cfg, &core), LV_OK, "valid create");
    T_CHECK(core != NULL, "core non-null");
}

static void test_add_and_snapshot(void) {
    lv_cell_core *core = NULL;
    lv_cell_id id;
    lv_cell_info info;
    lv_cell_spec spec;
    lv_cell_id bogus;

    T_ERR(make_core(8u, &core), LV_OK, "make_core");
    if (core == NULL) {
        return;
    }
    T_ERR(lvmps_cell_core_add(NULL, &spec, &id), LV_E_INTERNAL, "add null core");
    memset(&spec, 0, sizeof(spec));
    T_ERR(lvmps_cell_core_add(core, NULL, &id), LV_E_INTERNAL, "add null spec");
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = 2u;
    spec.quota_units = 5u;
    T_ERR(lvmps_cell_core_add(core, &spec, NULL), LV_E_INTERNAL, "add null out");
    spec.reserved = 1u;
    T_ERR(lvmps_cell_core_add(core, &spec, &id), LV_E_INTERNAL, "reserved != 0");
    spec.reserved = 0u;
    spec.max_inflight = 0u;
    T_ERR(lvmps_cell_core_add(core, &spec, &id), LV_E_INTERNAL,
          "max_inflight 0");
    spec.max_inflight = 2u;
    spec.mode = LV_MODE_UNRESTRICTED;
    T_ERR(lvmps_cell_core_add(core, &spec, &id), LV_E_OUT_OF_SCOPE,
          "unrestricted root");
    spec.mode = 7u;
    T_ERR(lvmps_cell_core_add(core, &spec, &id), LV_E_INTERNAL, "bad mode");
    spec.mode = LV_MODE_RESTRICTED;
    spec.roles = 0x5u;
    spec.image_ref = 0x99u;
    spec.quota_units = 5u;
    T_ERR(lvmps_cell_core_add(core, &spec, &id), LV_OK, "add root");
    T_CHECK(lvmps_cell_id_valid(id), "root id valid");
    T_CHECK(id.realm == 7u, "root realm 7");
    T_CHECK(id.generation == 1u, "fresh slot generation 1");
    T_ERR(lvmps_cell_core_get(core, &id, &info), LV_OK, "get root");
    T_CHECK(info.state == LV_CELL_CREATED, "state CREATED");
    T_CHECK(info.mode == LV_MODE_RESTRICTED, "mode restricted");
    T_CHECK(info.roles == 0x5u, "roles carried");
    T_CHECK(info.image_ref == 0x99u, "image_ref carried");
    T_CHECK(info.children == 0u, "no children");
    T_CHECK(info.in_flight == 0u, "in_flight 0");
    T_CHECK(info.reserved_units == 0u, "reserved 0");
    T_CHECK(info.max_inflight == 2u, "max_inflight 2");
    T_CHECK(info.quota_units == 5u, "quota 5");
    T_CHECK(info.control_gen != 0u, "control_gen non-zero");
    T_CHECK(info.created_at.boot_generation == lvmps_boot_generation(),
            "created_at boot gen");
    T_CHECK(info.id.realm == id.realm && info.id.instance == id.instance &&
                info.id.generation == id.generation,
            "info id matches");
    T_CHECK(info.parent.realm == 0u && info.parent.instance == 0u &&
                info.parent.generation == 0u,
            "root parent zero");

    /* Snapshot is a copy: later state change does not rewrite it. */
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_LOADING), LV_OK,
          "to LOADING");
    T_CHECK(info.state == LV_CELL_CREATED, "snapshot immutable");
    T_ERR(lvmps_cell_core_get(core, &id, &info), LV_OK, "get again");
    T_CHECK(info.state == LV_CELL_LOADING, "live state LOADING");

    /* Unknown / invalid lookups. */
    bogus.realm = 7u;
    bogus.instance = 999u;
    bogus.generation = 1u;
    T_ERR(lvmps_cell_core_get(core, &bogus, &info), LV_E_STALE_HANDLE,
          "get unknown");
    memset(&bogus, 0, sizeof(bogus));
    T_ERR(lvmps_cell_core_get(core, &bogus, &info), LV_E_STALE_HANDLE,
          "get zero id");
    T_ERR(lvmps_cell_core_get(core, &id, NULL), LV_E_INTERNAL, "get null out");
    T_ERR(lvmps_cell_core_get(NULL, &id, &info), LV_E_INTERNAL,
          "get null core");
}

static void test_state_guard(void) {
    lv_cell_core *core = NULL;
    lv_cell_id id;
    lv_cell_id dead;
    uint32_t bad_targets[] = {LV_CELL_READY, LV_CELL_RUNNING, LV_CELL_DRAINING,
                              LV_CELL_DRAINED, LV_CELL_DESTROYED};
    size_t i;

    T_ERR(make_core(16u, &core), LV_OK, "make_core");
    if (core == NULL) {
        return;
    }
    T_ERR(add_cell(core, NULL, 2u, 5u, &id), LV_OK, "add");

    /* Illegal edges out of CREATED. */
    for (i = 0u; i < sizeof(bad_targets) / sizeof(bad_targets[0]); ++i) {
        T_ERR(lvmps_cell_core_transition(core, &id, bad_targets[i]),
              LV_E_NOT_READY, "CREATED illegal edges");
    }
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_CREATED),
          LV_E_NOT_READY, "CREATED->CREATED");
    T_ERR(lvmps_cell_core_transition(core, &id, 8u), LV_E_INTERNAL,
          "invalid target state");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_LOADING), LV_OK,
          "CREATED->LOADING");

    /* Illegal edges out of LOADING. */
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_CREATED),
          LV_E_NOT_READY, "LOADING->CREATED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_RUNNING),
          LV_E_NOT_READY, "LOADING->RUNNING");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DRAINING),
          LV_E_NOT_READY, "LOADING->DRAINING");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DRAINED),
          LV_E_NOT_READY, "LOADING->DRAINED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DESTROYED),
          LV_E_NOT_READY, "LOADING->DESTROYED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_LOADING),
          LV_E_NOT_READY, "LOADING->LOADING");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_READY), LV_OK,
          "LOADING->READY");

    /* Illegal edges out of READY. */
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_LOADING),
          LV_E_NOT_READY, "READY->LOADING");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DRAINED),
          LV_E_NOT_READY, "READY->DRAINED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DESTROYED),
          LV_E_NOT_READY, "READY->DESTROYED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_READY),
          LV_E_NOT_READY, "READY->READY");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_RUNNING), LV_OK,
          "READY->RUNNING");

    /* Illegal edges out of RUNNING. */
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_READY),
          LV_E_NOT_READY, "RUNNING->READY");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DRAINED),
          LV_E_NOT_READY, "RUNNING->DRAINED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DESTROYED),
          LV_E_NOT_READY, "RUNNING->DESTROYED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DRAINING), LV_OK,
          "RUNNING->DRAINING");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DESTROYED),
          LV_E_NOT_READY, "DRAINING->DESTROYED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_RUNNING),
          LV_E_NOT_READY, "DRAINING->RUNNING");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DRAINED), LV_OK,
          "DRAINING->DRAINED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_RUNNING),
          LV_E_NOT_READY, "DRAINED->RUNNING");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DRAINING),
          LV_E_NOT_READY, "DRAINED->DRAINING");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DESTROYED), LV_OK,
          "DRAINED->DESTROYED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_FAILED),
          LV_E_DESTROYED, "DESTROYED->FAILED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_DESTROYED),
          LV_E_DESTROYED, "DESTROYED->DESTROYED");
    T_ERR(lvmps_cell_core_transition(core, &id, LV_CELL_RUNNING),
          LV_E_DESTROYED, "DESTROYED->RUNNING");

    /* FAILED edges from every non-terminal state. */
    {
        static const uint32_t pre[] = {LV_CELL_CREATED, LV_CELL_LOADING,
                                       LV_CELL_READY, LV_CELL_RUNNING,
                                       LV_CELL_DRAINING, LV_CELL_DRAINED};
        static const uint32_t steps[][3] = {
            {0u, 0u, 0u},                       /* CREATED */
            {LV_CELL_LOADING, 0u, 0u},          /* LOADING */
            {LV_CELL_LOADING, LV_CELL_READY, 0u},
            {LV_CELL_LOADING, LV_CELL_READY, LV_CELL_RUNNING},
            {LV_CELL_LOADING, LV_CELL_READY, LV_CELL_DRAINING},
            {LV_CELL_LOADING, LV_CELL_READY, LV_CELL_DRAINING},
        };
        for (i = 0u; i < sizeof(pre) / sizeof(pre[0]); ++i) {
            lv_cell_id cid;
            size_t k;
            T_ERR(add_cell(core, NULL, 2u, 5u, &cid), LV_OK, "add fail-path");
            for (k = 0u; k < 3u; ++k) {
                if (steps[i][k] != 0u) {
                    T_ERR(lvmps_cell_core_transition(core, &cid, steps[i][k]),
                          LV_OK, "fail-path step");
                }
            }
            if (pre[i] == LV_CELL_DRAINED) {
                T_ERR(lvmps_cell_core_transition(core, &cid,
                                                 LV_CELL_DRAINED),
                      LV_OK, "fail-path DRAINED");
            }
            T_ERR(lvmps_cell_core_transition(core, &cid, LV_CELL_FAILED),
                  LV_OK, "to FAILED");
            T_ERR(lvmps_cell_core_transition(core, &cid, LV_CELL_FAILED),
                  LV_E_NOT_READY, "FAILED->FAILED");
            T_ERR(lvmps_cell_core_transition(core, &cid, LV_CELL_READY),
                  LV_E_NOT_READY, "FAILED->READY");
            T_ERR(lvmps_cell_core_transition(core, &cid, LV_CELL_DESTROYED),
                  LV_OK, "FAILED->DESTROYED");
            T_ERR(lvmps_cell_core_transition(core, &cid, LV_CELL_DESTROYED),
                  LV_E_DESTROYED, "post-destroy");
        }
    }

    /* Unknown and invalid ids. */
    memset(&dead, 0, sizeof(dead));
    dead.realm = 7u;
    dead.instance = 12345u;
    dead.generation = 1u;
    T_ERR(lvmps_cell_core_transition(core, &dead, LV_CELL_LOADING),
          LV_E_STALE_HANDLE, "unknown transition");
    T_ERR(lvmps_cell_core_transition(NULL, &dead, LV_CELL_LOADING),
          LV_E_INTERNAL, "null core transition");
    T_ERR(lvmps_cell_core_transition(core, NULL, LV_CELL_LOADING),
          LV_E_INTERNAL, "null id transition");
}

static void test_parent_child(void) {
    lv_cell_core *core = NULL;
    lv_cell_id root;
    lv_cell_id child;
    lv_cell_info info;
    lv_cell_id bogus;
    lv_cell_spec spec;

    T_ERR(make_core(16u, &core), LV_OK, "make_core");
    if (core == NULL) {
        return;
    }
    T_ERR(add_cell(core, NULL, 2u, 5u, &root), LV_OK, "add root");

    /* Parent must be READY or RUNNING. */
    T_ERR(add_cell(core, &root, 2u, 5u, &child), LV_E_NOT_READY,
          "child of CREATED");
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_LOADING), LV_OK,
          "root loading");
    T_ERR(add_cell(core, &root, 2u, 5u, &child), LV_E_NOT_READY,
          "child of LOADING");
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_READY), LV_OK,
          "root ready");
    T_ERR(add_cell(core, &root, 2u, 5u, &child), LV_OK, "child of READY");
    T_CHECK(child.realm == root.realm, "child realm");
    T_CHECK(child.instance != root.instance, "child instance distinct");
    T_ERR(lvmps_cell_core_get(core, &child, &info), LV_OK, "get child");
    T_CHECK(info.state == LV_CELL_CREATED, "child starts CREATED");
    T_CHECK(info.parent.realm == root.realm &&
                info.parent.instance == root.instance &&
                info.parent.generation == root.generation,
            "child parent link");
    T_ERR(lvmps_cell_core_get(core, &root, &info), LV_OK, "get root");
    T_CHECK(info.children == 1u, "root has 1 child");

    /* Mode escalation is rejected even with a valid parent. */
    memset(&spec, 0, sizeof(spec));
    spec.parent = root;
    spec.mode = LV_MODE_UNRESTRICTED;
    spec.max_inflight = 1u;
    T_ERR(lvmps_cell_core_add(core, &spec, &child), LV_E_OUT_OF_SCOPE,
          "unrestricted child of restricted parent");

    /* Unknown / malformed parents. */
    memset(&bogus, 0, sizeof(bogus));
    bogus.realm = 7u;
    bogus.instance = 999u;
    bogus.generation = 1u;
    T_ERR(add_cell(core, &bogus, 2u, 5u, &child), LV_E_STALE_HANDLE,
          "unknown parent");
    bogus.realm = 7u;
    bogus.instance = 0u;
    bogus.generation = 1u;
    T_ERR(add_cell(core, &bogus, 2u, 5u, &child), LV_E_INTERNAL,
          "partial parent id");

    /* Root RUNNING; child of RUNNING; then ancestor stop rejects new children. */
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_RUNNING), LV_OK,
          "root running");
    {
        lv_cell_id c2;
        T_ERR(add_cell(core, &root, 2u, 5u, &c2), LV_OK, "child of RUNNING");
        T_ERR(lvmps_cell_core_get(core, &root, &info), LV_OK, "root info");
        T_CHECK(info.children == 2u, "root has 2 children");
    }
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_DRAINING), LV_OK,
          "root draining");
    T_ERR(add_cell(core, &root, 2u, 5u, &child), LV_E_DRAINING,
          "child of DRAINING");
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_DRAINED), LV_OK,
          "root drained");
    T_ERR(add_cell(core, &root, 2u, 5u, &child), LV_E_DRAINING,
          "child of DRAINED");

    /* FAILED parent rejects children with E_DESTROYED. */
    {
        lv_cell_id root2;
        T_ERR(add_cell(core, NULL, 2u, 5u, &root2), LV_OK, "root2");
        T_ERR(lvmps_cell_core_transition(core, &root2, LV_CELL_FAILED), LV_OK,
              "root2 failed");
        T_ERR(add_cell(core, &root2, 2u, 5u, &child), LV_E_DESTROYED,
              "child of FAILED");
        T_ERR(lvmps_cell_core_transition(core, &root2, LV_CELL_DESTROYED),
              LV_OK, "root2 destroyed");
        T_ERR(add_cell(core, &root2, 2u, 5u, &child), LV_E_DESTROYED,
              "child of DESTROYED");
    }
}

static void test_destroy_guard(void) {
    lv_cell_core *core = NULL;
    lv_cell_id root;
    lv_cell_id child;
    lv_cell_id child2;
    lv_cell_info info;

    T_ERR(make_core(8u, &core), LV_OK, "make_core");
    if (core == NULL) {
        return;
    }
    T_ERR(add_cell(core, NULL, 2u, 5u, &root), LV_OK, "root");
    T_ERR(to_running(core, &root), LV_OK, "root running");
    T_ERR(add_cell(core, &root, 2u, 5u, &child), LV_OK, "child");
    T_ERR(to_running(core, &child), LV_OK, "child running");
    T_ERR(add_cell(core, &root, 2u, 5u, &child2), LV_OK, "child2");

    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_DRAINING), LV_OK,
          "root draining");
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_DRAINED), LV_OK,
          "root drained");
    /* Non-terminal children block destruction. */
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_DESTROYED),
          LV_E_DRAINING, "destroy with RUNNING child");
    T_ERR(lvmps_cell_core_transition(core, &child, LV_CELL_DRAINING), LV_OK,
          "child draining");
    T_ERR(lvmps_cell_core_transition(core, &child, LV_CELL_DRAINED), LV_OK,
          "child drained");
    T_ERR(lvmps_cell_core_transition(core, &child, LV_CELL_DESTROYED), LV_OK,
          "child destroyed");
    T_ERR(lvmps_cell_core_get(core, &root, &info), LV_OK, "root info");
    T_CHECK(info.children == 2u, "children count includes destroyed child");
    /* A FAILED child is still non-terminal. */
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_DESTROYED),
          LV_E_DRAINING, "destroy with CREATED child");
    T_ERR(lvmps_cell_core_transition(core, &child2, LV_CELL_FAILED), LV_OK,
          "child2 failed");
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_DESTROYED),
          LV_E_DRAINING, "destroy with FAILED child");
    T_ERR(lvmps_cell_core_transition(core, &child2, LV_CELL_DESTROYED), LV_OK,
          "child2 destroyed");
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_DESTROYED), LV_OK,
          "destroy after children terminal");
    T_ERR(lvmps_cell_core_get(core, &root, &info), LV_OK, "root info final");
    T_CHECK(info.state == LV_CELL_DESTROYED, "root DESTROYED");
    T_CHECK(info.children == 2u, "children history retained");
    T_ERR(lvmps_cell_core_transition(core, &root, LV_CELL_FAILED),
          LV_E_DESTROYED, "absorbing DESTROYED");
}

static void test_children_list(void) {
    lv_cell_core *core = NULL;
    lv_cell_id root;
    lv_cell_id kids[3];
    lv_cell_id out[3];
    size_t count = 99u;
    lv_cell_id bogus;
    uint32_t i;

    T_ERR(make_core(8u, &core), LV_OK, "make_core");
    if (core == NULL) {
        return;
    }
    T_ERR(add_cell(core, NULL, 2u, 5u, &root), LV_OK, "root");
    T_ERR(to_running(core, &root), LV_OK, "root running");
    for (i = 0u; i < 3u; ++i) {
        T_ERR(add_cell(core, &root, 2u, 5u, &kids[i]), LV_OK, "kid");
    }
    T_ERR(lvmps_cell_core_children(core, &root, out, 3u, &count), LV_OK,
          "children cap 3");
    T_CHECK(count == 3u, "count 3");
    for (i = 0u; i < 3u; ++i) {
        T_CHECK(out[i].instance == kids[i].instance &&
                    out[i].generation == kids[i].generation,
                "child %u matches creation order", (unsigned)i);
    }
    T_ERR(lvmps_cell_core_children(core, &root, out, 2u, &count),
          LV_E_ARENA_FULL, "children cap 2");
    T_CHECK(count == 3u, "count 3 even on short buffer");
    T_CHECK(out[0].instance == kids[0].instance &&
                out[1].instance == kids[1].instance,
            "first two filled");
    T_ERR(lvmps_cell_core_children(core, &root, NULL, 0u, &count),
          LV_E_ARENA_FULL, "children cap 0 with 3 matches is too small");
    T_CHECK(count == 3u, "count 3 cap 0");
    T_ERR(lvmps_cell_core_children(core, &kids[0], NULL, 0u, &count), LV_OK,
          "leaf children cap 0");
    T_CHECK(count == 0u, "leaf count 0 cap 0");
    T_ERR(lvmps_cell_core_children(core, &root, NULL, 1u, &count),
          LV_E_INTERNAL, "null out with cap > 0");
    T_ERR(lvmps_cell_core_children(core, &root, out, 3u, NULL), LV_E_INTERNAL,
          "null count");
    T_ERR(lvmps_cell_core_children(NULL, &root, out, 3u, &count),
          LV_E_INTERNAL, "null core");
    T_ERR(lvmps_cell_core_children(core, NULL, out, 3u, &count), LV_E_INTERNAL,
          "null parent");
    memset(&bogus, 0, sizeof(bogus));
    bogus.realm = 7u;
    bogus.instance = 777u;
    bogus.generation = 1u;
    T_ERR(lvmps_cell_core_children(core, &bogus, out, 3u, &count),
          LV_E_STALE_HANDLE, "unknown parent");
    bogus.realm = 7u;
    bogus.instance = 0u;
    bogus.generation = 0u;
    T_ERR(lvmps_cell_core_children(core, &bogus, out, 3u, &count),
          LV_E_INTERNAL, "partial parent");

    /* Root listing (parent all-zero). */
    {
        lv_cell_id roots[4];
        size_t rcount = 0u;
        T_ERR(lvmps_cell_core_children(core, &bogus, roots, 0u, &rcount),
              LV_E_INTERNAL, "partial parent root listing");
        memset(&bogus, 0, sizeof(bogus));
        T_ERR(lvmps_cell_core_children(core, &bogus, roots, 4u, &rcount),
              LV_OK, "roots");
        T_CHECK(rcount == 1u, "one root recorded, got %u", (unsigned)rcount);
        T_CHECK(roots[0].realm == 7u && roots[0].generation == 1u,
                "root id listed");
    }
}

static void test_capacity_and_reuse(void) {
    lv_cell_core *core = NULL;
    lv_cell_id a;
    lv_cell_id b;
    lv_cell_id c;
    lv_cell_id d;
    lv_cell_info info;
    lv_cell_id child;

    T_ERR(make_core(2u, &core), LV_OK, "make_core max 2");
    if (core == NULL) {
        return;
    }
    T_ERR(add_cell(core, NULL, 2u, 5u, &a), LV_OK, "add a");
    T_ERR(add_cell(core, NULL, 2u, 5u, &b), LV_OK, "add b");
    T_ERR(add_cell(core, NULL, 2u, 5u, &c), LV_E_ARENA_FULL, "third full");
    T_CHECK(a.instance != b.instance &&
                a.generation == 1u && b.generation == 1u,
            "fresh slots");

    /* Destroy a (CREATED->FAILED->DESTROYED) frees its slot. */
    T_ERR(lvmps_cell_core_transition(core, &a, LV_CELL_FAILED), LV_OK, "a failed");
    T_ERR(lvmps_cell_core_transition(core, &a, LV_CELL_DESTROYED), LV_OK,
          "a destroyed");
    T_ERR(add_cell(core, NULL, 2u, 5u, &d), LV_OK, "reuse slot");
    T_CHECK(d.instance != a.instance, "new instance");
    T_CHECK(d.generation == a.generation + 1u, "generation advanced");
    T_ERR(lvmps_cell_core_get(core, &a, &info), LV_E_STALE_HANDLE,
          "old id stale after reuse");
    T_ERR(lvmps_cell_core_transition(core, &a, LV_CELL_LOADING),
          LV_E_STALE_HANDLE, "old id transition stale");
    T_ERR(add_cell(core, &a, 2u, 5u, &child), LV_E_STALE_HANDLE,
          "old parent id stale");
    T_ERR(lvmps_cell_core_get(core, &d, &info), LV_OK, "new id live");
    T_CHECK(info.state == LV_CELL_CREATED, "reused slot CREATED");
    T_ERR(lvmps_cell_core_children(core, &d, NULL, 0u, NULL),
          LV_E_INTERNAL, "sanity direct children null count");
}

/* ------------------------------------------------------------- concurrency */

typedef struct add_arg {
    lv_cell_core *core;
    pthread_barrier_t *bar;
    lv_err rc;
    lv_cell_id id;
} add_arg;

static void *add_thread(void *p) {
    add_arg *a = (add_arg *)p;
    (void)pthread_barrier_wait(a->bar);
    a->rc = add_cell(a->core, NULL, 2u, 5u, &a->id);
    return NULL;
}

typedef struct add_child_arg {
    lv_cell_core *core;
    lv_cell_id parent;
    pthread_barrier_t *bar;
    lv_err rc;
    lv_cell_id id;
} add_child_arg;

static void *add_child_thread(void *p) {
    add_child_arg *a = (add_child_arg *)p;
    (void)pthread_barrier_wait(a->bar);
    a->rc = add_cell(a->core, &a->parent, 2u, 5u, &a->id);
    return NULL;
}

typedef struct trans_arg {
    lv_cell_core *core;
    pthread_barrier_t *bar;
    lv_cell_id id;
    uint32_t to_state;
    lv_err rc;
} trans_arg;

static void *trans_thread(void *p) {
    trans_arg *a = (trans_arg *)p;
    (void)pthread_barrier_wait(a->bar);
    a->rc = lvmps_cell_core_transition(a->core, &a->id, a->to_state);
    return NULL;
}

static void test_concurrency(void) {
    /* Eight threads race to add into a 4-slot core: exactly four succeed. */
    {
        lv_cell_core *core = NULL;
        pthread_t th[8];
        add_arg args[8];
        pthread_barrier_t bar;
        int i;
        int ok = 0;
        int full = 0;
        lv_cell_id roots[8];
        size_t count = 0u;

        T_ERR(make_core(4u, &core), LV_OK, "make_core race");
        if (core == NULL) {
            return;
        }
        T_CHECK(pthread_barrier_init(&bar, NULL, 8u) == 0, "barrier init");
        for (i = 0; i < 8; ++i) {
            memset(&args[i], 0, sizeof(args[i]));
            args[i].core = core;
            args[i].bar = &bar;
            args[i].rc = LV_E_INTERNAL;
            T_CHECK(pthread_create(&th[i], NULL, add_thread, &args[i]) == 0,
                    "spawn add %d", i);
        }
        for (i = 0; i < 8; ++i) {
            (void)pthread_join(th[i], NULL);
            if (args[i].rc == LV_OK) {
                ok += 1;
            } else if (args[i].rc == LV_E_ARENA_FULL) {
                full += 1;
            }
        }
        T_CHECK(ok == 4, "exactly 4 adds succeed, got %d", ok);
        T_CHECK(full == 4, "exactly 4 full rejects, got %d", full);
        T_ERR(lvmps_cell_core_children(core, &(lv_cell_id){0u, 0u, 0u}, roots,
                                       8u, &count),
              LV_OK, "list roots after race");
        T_CHECK(count == 4u, "4 roots recorded, got %u", (unsigned)count);
        {
            int j;
            for (j = 0; j < 4; ++j) {
                int k;
                for (k = j + 1; k < 4; ++k) {
                    T_CHECK(roots[j].instance != roots[k].instance,
                            "root ids unique");
                }
            }
        }
        (void)pthread_barrier_destroy(&bar);
    }

    /* Eight threads race one legal transition: exactly one wins. */
    {
        lv_cell_core *core = NULL;
        lv_cell_id id;
        lv_cell_info info;
        pthread_t th[8];
        trans_arg args[8];
        pthread_barrier_t bar;
        int i;
        int ok = 0;

        T_ERR(make_core(4u, &core), LV_OK, "make_core trans race");
        if (core == NULL) {
            return;
        }
        T_ERR(add_cell(core, NULL, 2u, 5u, &id), LV_OK, "add");
        T_ERR(to_running(core, &id), LV_OK, "running");
        T_CHECK(pthread_barrier_init(&bar, NULL, 8u) == 0, "barrier init");
        for (i = 0; i < 8; ++i) {
            args[i].core = core;
            args[i].bar = &bar;
            args[i].id = id;
            args[i].to_state = LV_CELL_DRAINING;
            args[i].rc = LV_E_INTERNAL;
            T_CHECK(pthread_create(&th[i], NULL, trans_thread, &args[i]) == 0,
                    "spawn trans %d", i);
        }
        for (i = 0; i < 8; ++i) {
            (void)pthread_join(th[i], NULL);
            if (args[i].rc == LV_OK) {
                ok += 1;
            } else {
                T_CHECK(args[i].rc == LV_E_NOT_READY,
                        "loser gets NOT_READY, got %s",
                        lvmps_err_name(args[i].rc));
            }
        }
        T_CHECK(ok == 1, "exactly 1 transition wins, got %d", ok);
        T_ERR(lvmps_cell_core_get(core, &id, &info), LV_OK, "info after race");
        T_CHECK(info.state == LV_CELL_DRAINING, "state DRAINING");
        (void)pthread_barrier_destroy(&bar);
    }

    /* Eight threads race to add children into a 5-slot core (root + 4). */
    {
        lv_cell_core *core = NULL;
        lv_cell_id root;
        pthread_t th[8];
        add_child_arg args[8];
        pthread_barrier_t bar;
        int i;
        int ok = 0;
        int full = 0;
        lv_cell_info info;

        T_ERR(make_core(5u, &core), LV_OK, "make_core child race");
        if (core == NULL) {
            return;
        }
        T_ERR(add_cell(core, NULL, 2u, 5u, &root), LV_OK, "root");
        T_ERR(to_running(core, &root), LV_OK, "root running");
        T_CHECK(pthread_barrier_init(&bar, NULL, 8u) == 0, "barrier init");
        for (i = 0; i < 8; ++i) {
            memset(&args[i], 0, sizeof(args[i]));
            args[i].core = core;
            args[i].parent = root;
            args[i].bar = &bar;
            args[i].rc = LV_E_INTERNAL;
            T_CHECK(pthread_create(&th[i], NULL, add_child_thread, &args[i]) ==
                        0,
                    "spawn child add %d", i);
        }
        for (i = 0; i < 8; ++i) {
            (void)pthread_join(th[i], NULL);
            if (args[i].rc == LV_OK) {
                ok += 1;
            } else if (args[i].rc == LV_E_ARENA_FULL) {
                full += 1;
            }
        }
        T_CHECK(ok == 4, "exactly 4 child adds succeed, got %d", ok);
        T_CHECK(full == 4, "exactly 4 full rejects, got %d", full);
        T_ERR(lvmps_cell_core_get(core, &root, &info), LV_OK, "root info");
        T_CHECK(info.children == 4u, "root children 4, got %u",
                (unsigned)info.children);
        (void)pthread_barrier_destroy(&bar);
    }
}

int main(void) {
    test_create_validation();
    test_add_and_snapshot();
    test_state_guard();
    test_parent_child();
    test_destroy_guard();
    test_children_list();
    test_capacity_and_reuse();
    test_concurrency();
    if (g_fails == 0) {
        printf("PASS cell_core_test: %d checks\n", g_checks);
        return 0;
    }
    printf("FAIL cell_core_test: %d checks, %d failures\n", g_checks, g_fails);
    return 1;
}
