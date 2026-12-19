/* Adversarial/concurrency: loader record table, duplicate-id arbitration,
 * capacity under concurrent loads, single-claim unload and fini-once
 * semantics. Each case uses a fresh real environment and real .so fixtures;
 * a barrier releases all threads together. Finding a counterexample exits
 * non-zero. */
#include "unit/boot_env_util.h"

#include <pthread.h>

static char g_tmp[512];
static char g_trace[600];

static void reset_trace(void)
{
    unlink(g_trace);
}

static int trace_count(const char *line)
{
    return t_trace_count(g_trace, line);
}

typedef struct load_arg {
    t_env *e;
    char path[1024];
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    pthread_barrier_t *bar;
} load_arg;

typedef struct unload_arg {
    t_env *e;
    uint64_t load_id;
    lv_diag diag;
    lv_err err;
    pthread_barrier_t *bar;
} unload_arg;

static void *load_job(void *p)
{
    load_arg *a = (load_arg *)p;
    (void)pthread_barrier_wait(a->bar);
    a->err = lvmps_plugin_loader_load(a->e->loader, a->path, &a->spec,
                                      &a->rec, &a->diag);
    return NULL;
}

static void *unload_job(void *p)
{
    unload_arg *a = (unload_arg *)p;
    (void)pthread_barrier_wait(a->bar);
    a->err = lvmps_plugin_loader_unload(a->e->loader, a->load_id, &a->diag);
    return NULL;
}

static uint32_t root_cells(t_env *e, uint32_t *out_ready)
{
    lv_cell_id ids[16];
    size_t total = 0u;
    size_t got = 0u;
    size_t i;
    lv_cell_id zero;
    uint32_t ready = 0u;

    memset(&zero, 0, sizeof(zero));
    (void)lvmps_cell_core_children(e->cells, &zero, ids, 16u, &total);
    if (total <= 16u) {
        (void)lvmps_cell_core_children(e->cells, &zero, ids, 16u, &got);
        for (i = 0u; i < got; ++i) {
            lv_cell_info info;
            if (lvmps_cell_core_get(e->cells, &ids[i], &info) == LV_OK &&
                info.state == (uint32_t)LV_CELL_READY) {
                ready += 1u;
            }
        }
    }
    if (out_ready != NULL) {
        *out_ready = ready;
    }
    return (uint32_t)total;
}

static void test_concurrent_duplicate_load(void)
{
    t_env e;
    pthread_barrier_t bar;
    pthread_t t1;
    pthread_t t2;
    load_arg a1;
    load_arg a2;
    uint32_t count = 0u;
    uint32_t roots;
    uint32_t ready = 0u;
    uint32_t active = 0u;
    uint32_t failed = 0u;
    int ok = 0;
    int dup = 0;

    T_CHECK_EQ_INT(t_env_init(&e, 8u, 8u * 1024u * 1024u, 1), 0);
    reset_trace();
    memset(&a1, 0, sizeof(a1));
    memset(&a2, 0, sizeof(a2));
    a1.e = &e;
    a2.e = &e;
    T_CHECK(t_fixture_path(a1.path, sizeof(a1.path), "loader_ok.so") == 0);
    T_CHECK(t_fixture_path(a2.path, sizeof(a2.path), "loader_ok_dup.so") == 0);
    t_spec_default(&a1.spec);
    t_spec_default(&a2.spec);
    a1.bar = &bar;
    a2.bar = &bar;
    T_CHECK(pthread_barrier_init(&bar, NULL, 3u) == 0);
    T_CHECK(pthread_create(&t1, NULL, load_job, &a1) == 0);
    T_CHECK(pthread_create(&t2, NULL, load_job, &a2) == 0);
    (void)pthread_barrier_wait(&bar);
    T_CHECK(pthread_join(t1, NULL) == 0);
    T_CHECK(pthread_join(t2, NULL) == 0);
    pthread_barrier_destroy(&bar);

    /* Both fixtures share plugin_id kplug.test.ok: exactly one may win. */
    if (a1.err == LV_OK) {
        ok += 1;
    } else if (a1.err == LV_E_TYPE_MISMATCH) {
        dup += 1;
    }
    if (a2.err == LV_OK) {
        ok += 1;
    } else if (a2.err == LV_E_TYPE_MISMATCH) {
        dup += 1;
    }
    T_CHECK_EQ_INT(ok, 1);
    T_CHECK_EQ_INT(dup, 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 2u);

    {
        uint64_t id;
        for (id = 1u; id <= (uint64_t)count; ++id) {
            lv_plugin_load_record rec;
            if (lvmps_plugin_loader_get(e.loader, id, &rec) != LV_OK) {
                continue;
            }
            if (rec.state == (uint32_t)LV_PLUGIN_ACTIVE) {
                active += 1u;
            } else if (rec.state == (uint32_t)LV_PLUGIN_FAILED) {
                failed += 1u;
                T_CHECK(rec.cell.realm == 0u && rec.cell.instance == 0u &&
                        rec.cell.generation == 0u);
                T_CHECK_EQ_INT(rec.last_error, LV_E_TYPE_MISMATCH);
            } else {
                T_CHECK(0);
            }
        }
    }
    T_CHECK_EQ_INT(active, 1u);
    T_CHECK_EQ_INT(failed, 1u);
    roots = root_cells(&e, &ready);
    T_CHECK_EQ_INT(roots, 1u);
    T_CHECK_EQ_INT(ready, 1u);
    /* Exactly one init ran: the loser was rejected before any plugin code. */
    T_CHECK_EQ_INT(trace_count("init:ok") + trace_count("init:dup"), 1);
    T_CHECK_EQ_INT(trace_count("fini:ok:magic") + trace_count("fini:ok:magic"), 0);
    t_env_fini(&e);
}

static void test_concurrent_capacity(void)
{
    static const char *const fixtures[5] = {
        "loader_ok.so", "loader_ok_alt.so", "loader_ok_reuse.so",
        "loader_unload_fini_fail.so", "loader_mech.so"};
    t_env e;
    pthread_barrier_t bar;
    pthread_t threads[5];
    load_arg args[5];
    size_t i;
    uint32_t count = 0u;
    uint32_t active = 0u;
    uint32_t failed = 0u;
    uint32_t ok = 0u;
    uint32_t full = 0u;
    uint32_t roots;
    uint32_t ready = 0u;

    T_CHECK_EQ_INT(t_env_init(&e, 2u, 8u * 1024u * 1024u, 1), 0);
    reset_trace();
    T_CHECK(pthread_barrier_init(&bar, NULL, 6u) == 0);
    for (i = 0u; i < 5u; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].e = &e;
        T_CHECK(t_fixture_path(args[i].path, sizeof(args[i].path),
                               fixtures[i]) == 0);
        t_spec_default(&args[i].spec);
        args[i].bar = &bar;
        T_CHECK(pthread_create(&threads[i], NULL, load_job, &args[i]) == 0);
    }
    (void)pthread_barrier_wait(&bar);
    for (i = 0u; i < 5u; ++i) {
        T_CHECK(pthread_join(threads[i], NULL) == 0);
    }
    pthread_barrier_destroy(&bar);

    for (i = 0u; i < 5u; ++i) {
        if (args[i].err == LV_OK) {
            ok += 1u;
        } else if (args[i].err == LV_E_POOL_FULL) {
            full += 1u;
        } else {
            fprintf(stderr, "unexpected load err %s for %s\n",
                    lvmps_err_name(args[i].err), fixtures[i]);
            T_CHECK(0);
        }
    }
    T_CHECK_EQ_INT(ok, 2u);
    T_CHECK_EQ_INT(full, 3u);
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    T_CHECK_EQ_INT(count, 2u);
    {
        uint64_t id;
        for (id = 1u; id <= (uint64_t)count; ++id) {
            lv_plugin_load_record rec;
            if (lvmps_plugin_loader_get(e.loader, id, &rec) != LV_OK) {
                continue;
            }
            if (rec.state == (uint32_t)LV_PLUGIN_ACTIVE) {
                active += 1u;
            } else if (rec.state == (uint32_t)LV_PLUGIN_FAILED) {
                failed += 1u;
                T_CHECK(rec.cell.realm == 0u && rec.cell.instance == 0u &&
                        rec.cell.generation == 0u);
                T_CHECK_EQ_INT(rec.last_error, LV_E_POOL_FULL);
            } else {
                T_CHECK(0);
            }
        }
    }
    T_CHECK_EQ_INT(active, 2u);
    T_CHECK_EQ_INT(failed, 0u);
    roots = root_cells(&e, &ready);
    T_CHECK_EQ_INT(roots, 2u);
    T_CHECK_EQ_INT(ready, 2u);
    {
        uint32_t inits = trace_count("init:ok") + trace_count("init:alt") +
                         trace_count("init:reuse") +
                         trace_count("init:unload-fini-fail") +
                         trace_count("init:mech-ok");
        T_CHECK_EQ_INT(inits, 2u);
    }
    /* Clean up the two winners. */
    {
        uint64_t id;
        for (id = 1u; id <= 2u; ++id) {
            lv_diag diag;
            T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, id, &diag), LV_OK);
        }
    }
    t_env_fini(&e);
}

static void test_concurrent_unload_same_id(void)
{
    t_env e;
    pthread_barrier_t bar;
    pthread_t t1;
    pthread_t t2;
    unload_arg a1;
    unload_arg a2;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_plugin_load_record got;
    lv_diag diag;
    lv_cell_info info;
    char path[1024];

    /* Case A: unload whose fini fails on the first call. Exactly one thread
     * may claim the record and run fini; the other is refused; a later retry
     * completes cleanup. */
    T_CHECK_EQ_INT(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1), 0);
    reset_trace();
    T_CHECK(t_fixture_path(path, sizeof(path), "loader_unload_fini_fail.so") ==
            0);
    t_spec_default(&spec);
    T_CHECK_EQ_INT(lvmps_plugin_loader_load(e.loader, path, &spec, &rec, &diag),
                   LV_OK);
    memset(&a1, 0, sizeof(a1));
    memset(&a2, 0, sizeof(a2));
    a1.e = &e;
    a2.e = &e;
    a1.load_id = rec.load_id;
    a2.load_id = rec.load_id;
    a1.bar = &bar;
    a2.bar = &bar;
    T_CHECK(pthread_barrier_init(&bar, NULL, 3u) == 0);
    T_CHECK(pthread_create(&t1, NULL, unload_job, &a1) == 0);
    T_CHECK(pthread_create(&t2, NULL, unload_job, &a2) == 0);
    (void)pthread_barrier_wait(&bar);
    T_CHECK(pthread_join(t1, NULL) == 0);
    T_CHECK(pthread_join(t2, NULL) == 0);
    pthread_barrier_destroy(&bar);

    {
        int ok_count = (a1.err == LV_OK ? 1 : 0) + (a2.err == LV_OK ? 1 : 0);
        /* The failing fini gives two legal interleavings: the loser sees
         * UNLOADING and returns NOT_READY (both fail, cleanup pending), or it
         * starts after UNLOAD_FAILED and legitimately retries fini to
         * completion (exactly one OK). In neither case may two threads both
         * succeed, and fini's first (failing) call must happen exactly once. */
        T_CHECK(ok_count <= 1);
        T_CHECK(a1.err == LV_OK || a1.err == LV_E_NOT_READY);
        T_CHECK(a2.err == LV_OK || a2.err == LV_E_NOT_READY);
        T_CHECK_EQ_INT(trace_count("fini:fail-first:magic"), 1);
        T_CHECK_EQ_INT(trace_count("fini:ok-retry:magic"), ok_count);
        T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
        T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
        if (ok_count == 1) {
            T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
            T_CHECK_EQ_INT(got.flags, LV_PLUGIN_RECORD_NONE);
            T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
        } else {
            T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOAD_FAILED);
            T_CHECK_EQ_INT(got.flags, LV_PLUGIN_RECORD_FINI_FAILED);
            T_CHECK_EQ_INT(info.state, LV_CELL_DRAINED);
        }
    }
    /* Whatever the interleaving, cleanup is retryable to completion. */
    if (got.state != (uint32_t)LV_PLUGIN_UNLOADED) {
        T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                       LV_OK);
    } else {
        T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag),
                       LV_E_NOT_READY);
    }
    T_CHECK_EQ_INT(trace_count("fini:ok-retry:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    t_env_fini(&e);

    /* Case B: unload that succeeds. Exactly one thread returns OK and fini
     * runs exactly once. */
    T_CHECK_EQ_INT(t_env_init(&e, 8u, 4u * 1024u * 1024u, 1), 0);
    reset_trace();
    T_CHECK(t_fixture_path(path, sizeof(path), "loader_ok.so") == 0);
    t_spec_default(&spec);
    T_CHECK_EQ_INT(lvmps_plugin_loader_load(e.loader, path, &spec, &rec, &diag),
                   LV_OK);
    memset(&a1, 0, sizeof(a1));
    memset(&a2, 0, sizeof(a2));
    a1.e = &e;
    a2.e = &e;
    a1.load_id = rec.load_id;
    a2.load_id = rec.load_id;
    a1.bar = &bar;
    a2.bar = &bar;
    T_CHECK(pthread_barrier_init(&bar, NULL, 3u) == 0);
    T_CHECK(pthread_create(&t1, NULL, unload_job, &a1) == 0);
    T_CHECK(pthread_create(&t2, NULL, unload_job, &a2) == 0);
    (void)pthread_barrier_wait(&bar);
    T_CHECK(pthread_join(t1, NULL) == 0);
    T_CHECK(pthread_join(t2, NULL) == 0);
    pthread_barrier_destroy(&bar);

    T_CHECK((a1.err == LV_OK) != (a2.err == LV_OK));
    T_CHECK_EQ_INT(trace_count("fini:ok:magic"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    t_env_fini(&e);
}

int main(void)
{
    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "adv-loader-concurrency") == 0);
    if (snprintf(g_trace, sizeof(g_trace), "%s/trace.txt", g_tmp) >=
        (int)sizeof(g_trace)) {
        return 1;
    }
    setenv("LVMPS_TEST_TRACE", g_trace, 1);
    T_CHECK(t_check_fixture_exists("loader_ok.so"));
    T_CHECK(t_check_fixture_exists("loader_ok_dup.so"));
    T_CHECK(t_check_fixture_exists("loader_mech.so"));
    T_CHECK(t_check_fixture_exists("loader_unload_fini_fail.so"));

    test_concurrent_duplicate_load();
    test_concurrent_capacity();
    test_concurrent_unload_same_id();

    unsetenv("LVMPS_TEST_TRACE");
    (void)t_rm_rf(g_tmp);
    return t_finish("adv_loader_concurrency");
}