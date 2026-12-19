/* lv-MPS v1.11 adversarial test: CellCore destroy/ancestor-stop race.
 *
 * Counterexample search (exit 0 = none found): while one thread destroys the
 * child and another destroys the parent, the parent must never become
 * DESTROYED while a child is non-terminal, and the child's stop must not
 * prevent the parent from eventually being destroyed once the child is gone.
 * Also re-checks the sequential guard: a DRAINED parent with a RUNNING or
 * FAILED child rejects DESTROYED with LV_E_DRAINING.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>

static int g_checks = 0;
static int g_fails = 0;

#define A_CHECK(cond, ...)                                                    \
    do {                                                                      \
        if (cond) {                                                           \
            g_checks += 1;                                                    \
        } else {                                                              \
            g_fails += 1;                                                     \
            printf("COUNTEREXAMPLE %s:%d: ", __FILE__, __LINE__);             \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
        }                                                                     \
    } while (0)

#define A_POOL_BYTES (2u * 1024u * 1024u)
static _Alignas(64) uint8_t g_pool[A_POOL_BYTES];
static size_t g_pool_off = 0u;

static lv_arena *arena_new(size_t bytes) {
    size_t off = (g_pool_off + 63u) & ~(size_t)63u;
    lv_arena *a = NULL;
    if (off >= (size_t)A_POOL_BYTES || bytes > (size_t)A_POOL_BYTES - off) {
        return NULL;
    }
    g_pool_off = off + bytes;
    if (lvmps_arena_create(g_pool + off, bytes, &a) != LV_OK) {
        return NULL;
    }
    return a;
}

static lv_err to_running(lv_cell_core *c, const lv_cell_id *id) {
    lv_err err = lvmps_cell_core_transition(c, id, LV_CELL_LOADING);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(c, id, LV_CELL_READY);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_cell_core_transition(c, id, LV_CELL_RUNNING);
}

typedef struct race_ctx {
    lv_cell_core *core;
    lv_cell_id root;
    lv_cell_id child;
    pthread_barrier_t *bar;
    lv_err rc[4];
    int steps;
    int destroyed_seen;
    uint32_t child_state_at_root_destroy;
    int unexpected;
} race_ctx;

static void *destroy_child_thread(void *p) {
    race_ctx *r = (race_ctx *)p;
    (void)pthread_barrier_wait(r->bar);
    r->rc[0] = lvmps_cell_core_transition(r->core, &r->child, LV_CELL_DRAINING);
    r->rc[1] = lvmps_cell_core_transition(r->core, &r->child, LV_CELL_DRAINED);
    r->rc[2] = lvmps_cell_core_transition(r->core, &r->child, LV_CELL_DESTROYED);
    r->steps = 3;
    return NULL;
}

static void *destroy_root_thread(void *p) {
    race_ctx *r = (race_ctx *)p;
    int spin;
    (void)pthread_barrier_wait(r->bar);
    r->rc[0] = lvmps_cell_core_transition(r->core, &r->root, LV_CELL_DRAINING);
    r->rc[1] = lvmps_cell_core_transition(r->core, &r->root, LV_CELL_DRAINED);
    r->steps = 2;
    for (spin = 0; spin < 500000; ++spin) {
        lv_err err =
            lvmps_cell_core_transition(r->core, &r->root, LV_CELL_DESTROYED);
        if (err == LV_OK) {
            lv_cell_info ci;
            r->rc[2] = LV_OK;
            r->destroyed_seen = 1;
            memset(&ci, 0, sizeof(ci));
            if (lvmps_cell_core_get(r->core, &r->child, &ci) == LV_OK) {
                r->child_state_at_root_destroy = ci.state;
            } else {
                r->child_state_at_root_destroy = 0xFFFFFFFFu;
            }
            return NULL;
        }
        if (err != LV_E_DRAINING) {
            r->rc[2] = err;
            r->unexpected = 1;
            return NULL;
        }
        sched_yield();
    }
    r->rc[2] = LV_E_DRAINING;
    return NULL;
}

static void test_destroy_race(void) {
    lv_arena *arena = arena_new(512u * 1024u);
    lv_cell_core *core = NULL;
    lv_cell_core_config cfg;
    int round;

    A_CHECK(arena != NULL, "arena");
    if (arena == NULL) {
        return;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = arena;
    cfg.realm = 5u;
    cfg.max_cells = 160u;
    A_CHECK(lvmps_cell_core_create(&cfg, &core) == LV_OK, "core create");
    if (core == NULL) {
        return;
    }
    for (round = 0; round < 40; ++round) {
        race_ctx r;
        pthread_barrier_t bar;
        pthread_t tb;
        pthread_t ta;
        lv_cell_spec spec;
        lv_cell_info ri;
        lv_cell_info ci;

        memset(&r, 0, sizeof(r));
        memset(&spec, 0, sizeof(spec));
        spec.mode = LV_MODE_RESTRICTED;
        spec.max_inflight = 2u;
        spec.quota_units = 4u;
        A_CHECK(lvmps_cell_core_add(core, &spec, &r.root) == LV_OK,
                "round %d: add root", round);
        A_CHECK(to_running(core, &r.root) == LV_OK, "round %d: root run", round);
        memset(&spec, 0, sizeof(spec));
        spec.parent = r.root;
        spec.mode = LV_MODE_RESTRICTED;
        spec.max_inflight = 2u;
        spec.quota_units = 4u;
        A_CHECK(lvmps_cell_core_add(core, &spec, &r.child) == LV_OK,
                "round %d: add child", round);
        A_CHECK(to_running(core, &r.child) == LV_OK, "round %d: child run",
                round);
        r.core = core;
        A_CHECK(pthread_barrier_init(&bar, NULL, 2u) == 0,
                "round %d: barrier", round);
        r.bar = &bar;
        A_CHECK(pthread_create(&ta, NULL, destroy_child_thread, &r) == 0,
                "round %d: spawn child", round);
        A_CHECK(pthread_create(&tb, NULL, destroy_root_thread, &r) == 0,
                "round %d: spawn root", round);
        (void)pthread_join(ta, NULL);
        (void)pthread_join(tb, NULL);
        A_CHECK(r.rc[0] == LV_OK, "round %d: child DRAINING rc=%s", round,
                lvmps_err_name(r.rc[0]));
        A_CHECK(r.rc[1] == LV_OK, "round %d: child DRAINED rc=%s", round,
                lvmps_err_name(r.rc[1]));
        A_CHECK(r.rc[2] == LV_OK, "round %d: child DESTROYED rc=%s", round,
                lvmps_err_name(r.rc[2]));
        A_CHECK(r.destroyed_seen == 1, "round %d: root eventually destroyed",
                round);
        A_CHECK(r.unexpected == 0, "round %d: no unexpected root rc=%s", round,
                lvmps_err_name(r.rc[2]));
        A_CHECK(r.child_state_at_root_destroy ==
                    (uint32_t)LV_CELL_DESTROYED,
                "round %d: child DESTROYED when root destroyed (got %u)",
                round, (unsigned)r.child_state_at_root_destroy);
        A_CHECK(lvmps_cell_core_get(core, &r.root, &ri) == LV_OK &&
                    ri.state == (uint32_t)LV_CELL_DESTROYED,
                "round %d: root final state", round);
        A_CHECK(lvmps_cell_core_get(core, &r.child, &ci) == LV_OK &&
                    ci.state == (uint32_t)LV_CELL_DESTROYED,
                "round %d: child final state", round);
        A_CHECK(ri.children == 1u, "round %d: root history child count", round);
        pthread_barrier_destroy(&bar);
    }
}

static void test_sequential_guard(void) {
    lv_arena *arena = arena_new(256u * 1024u);
    lv_cell_core *core = NULL;
    lv_cell_core_config cfg;
    lv_cell_spec spec;
    lv_cell_id root;
    lv_cell_id child;
    lv_err err;

    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = arena;
    cfg.realm = 6u;
    cfg.max_cells = 8u;
    A_CHECK(lvmps_cell_core_create(&cfg, &core) == LV_OK, "seq core");
    memset(&spec, 0, sizeof(spec));
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = 2u;
    spec.quota_units = 4u;
    A_CHECK(lvmps_cell_core_add(core, &spec, &root) == LV_OK, "seq root");
    A_CHECK(to_running(core, &root) == LV_OK, "seq root run");
    memset(&spec, 0, sizeof(spec));
    spec.parent = root;
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = 2u;
    spec.quota_units = 4u;
    A_CHECK(lvmps_cell_core_add(core, &spec, &child) == LV_OK, "seq child");
    A_CHECK(to_running(core, &child) == LV_OK, "seq child run");
    A_CHECK(lvmps_cell_core_transition(core, &root, LV_CELL_DRAINING) == LV_OK,
            "seq root draining");
    A_CHECK(lvmps_cell_core_transition(core, &root, LV_CELL_DRAINED) == LV_OK,
            "seq root drained");
    err = lvmps_cell_core_transition(core, &root, LV_CELL_DESTROYED);
    A_CHECK(err == LV_E_DRAINING, "seq: RUNNING child blocks destroy, got %s",
            lvmps_err_name(err));
    A_CHECK(lvmps_cell_core_transition(core, &child, LV_CELL_FAILED) == LV_OK,
            "seq child failed");
    err = lvmps_cell_core_transition(core, &root, LV_CELL_DESTROYED);
    A_CHECK(err == LV_E_DRAINING, "seq: FAILED child blocks destroy, got %s",
            lvmps_err_name(err));
    {
        lv_cell_info ri;
        A_CHECK(lvmps_cell_core_get(core, &root, &ri) == LV_OK &&
                    ri.state == (uint32_t)LV_CELL_DRAINED,
                "seq: root still DRAINED after rejected destroy");
    }
    A_CHECK(lvmps_cell_core_transition(core, &child, LV_CELL_DESTROYED) ==
                LV_OK,
            "seq child destroyed");
    A_CHECK(lvmps_cell_core_transition(core, &root, LV_CELL_DESTROYED) ==
                LV_OK,
            "seq root destroyed after child");
}

int main(void) {
    test_destroy_race();
    test_sequential_guard();
    if (g_fails == 0) {
        printf("PASS adv_cell_destroy_race: %d checks\n", g_checks);
        return 0;
    }
    printf("FAIL adv_cell_destroy_race: %d checks, %d counterexamples\n",
           g_checks, g_fails);
    return 1;
}
