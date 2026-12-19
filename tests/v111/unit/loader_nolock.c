/* Loader callback locking unit tests: plugin init and fini must run without
 * the loader mutex held, so concurrent loader queries complete while a
 * callback is blocked. The fixtures wait for an explicit ACK file; if the
 * loader held its lock, the query would block until the callback's own 4s
 * timeout and the test would observe both a long delay and a failed callback. */
#include "boot_env_util.h"

#include <pthread.h>
#include <time.h>

static char g_tmp[512];
static char g_trace[600];
static char g_started[600];
static char g_ack[600];

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static int wait_for_path(const char *path, int timeout_ms)
{
    double start = now_ms();
    while (now_ms() - start < (double)timeout_ms) {
        struct timespec ts;
        if (access(path, F_OK) == 0) {
            return 1;
        }
        ts.tv_sec = 0;
        ts.tv_nsec = 5000000L;
        (void)nanosleep(&ts, NULL);
    }
    return access(path, F_OK) == 0;
}

typedef struct load_job {
    lv_plugin_loader *loader;
    const char *path;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
} load_job;

typedef struct unload_job {
    lv_plugin_loader *loader;
    uint64_t load_id;
    lv_diag diag;
    lv_err err;
} unload_job;

static void *load_thread(void *arg)
{
    load_job *job = (load_job *)arg;
    job->err = lvmps_plugin_loader_load(job->loader, job->path, &job->spec,
                                        &job->rec, &job->diag);
    return NULL;
}

static void *unload_thread(void *arg)
{
    unload_job *job = (unload_job *)arg;
    job->err = lvmps_plugin_loader_unload(job->loader, job->load_id,
                                          &job->diag);
    return NULL;
}

static void test_init_outside_lock(void)
{
    t_env e;
    load_job job;
    pthread_t th;
    lv_plugin_load_record got;
    lv_plugin_load_record after;
    lv_cell_info info;
    lv_diag diag;
    uint32_t count = 0u;
    double t0;
    double elapsed;
    int started;

    T_CHECK(t_env_init(&e, 4u, 4u * 1024u * 1024u, 1) == 0);
    unlink(g_trace);
    unlink(g_started);
    unlink(g_ack);
    setenv("LVMPS_TEST_TRACE", g_trace, 1);
    setenv("LVMPS_TEST_STARTED", g_started, 1);
    setenv("LVMPS_TEST_ACK", g_ack, 1);

    memset(&job, 0, sizeof(job));
    job.loader = e.loader;
    {
        char path[1024];
        T_CHECK(t_fixture_path(path, sizeof(path), "loader_block_init.so") == 0);
        job.path = strdup(path);
        T_CHECK(job.path != NULL);
    }
    t_spec_default(&job.spec);
    job.err = LV_E_INTERNAL;

    T_CHECK(pthread_create(&th, NULL, load_thread, &job) == 0);
    started = wait_for_path(g_started, 3000);
    T_CHECK(started == 1);

    t0 = now_ms();
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    elapsed = now_ms() - t0;
    T_CHECK_EQ_INT(count, 1u);
    T_CHECK(elapsed < 1000.0);
    /* The record and Cell are observable in LOADING while init runs. */
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, 1u, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_LOADING);
    T_CHECK(lvmps_cell_id_valid(got.cell));
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &got.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_LOADING);

    T_CHECK(t_write_file(g_ack, "ack", 3u) == 0);
    T_CHECK(pthread_join(th, NULL) == 0);
    T_CHECK_EQ_INT(job.err, LV_OK);
    T_CHECK_EQ_INT(job.rec.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(t_trace_count(g_trace, "init:block-ok"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, job.rec.load_id, &after),
                   LV_OK);
    T_CHECK_EQ_INT(after.state, LV_PLUGIN_ACTIVE);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &job.rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_READY);
    T_CHECK_EQ_INT(lvmps_plugin_loader_unload(e.loader, job.rec.load_id, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(t_trace_count(g_trace, "fini:block-init:magic"), 1);

    free((void *)job.path);
    unsetenv("LVMPS_TEST_STARTED");
    unsetenv("LVMPS_TEST_ACK");
    t_env_fini(&e);
}

static void test_fini_outside_lock(void)
{
    t_env e;
    lv_plugin_load_spec spec;
    lv_plugin_load_record rec;
    lv_plugin_load_record got;
    lv_cell_info info;
    lv_diag diag;
    unload_job job;
    pthread_t th;
    char path[1024];
    uint32_t count = 0u;
    double t0;
    double elapsed;
    int started;

    T_CHECK(t_env_init(&e, 4u, 4u * 1024u * 1024u, 1) == 0);
    unlink(g_trace);
    unlink(g_started);
    unlink(g_ack);
    setenv("LVMPS_TEST_TRACE", g_trace, 1);
    setenv("LVMPS_TEST_STARTED", g_started, 1);
    setenv("LVMPS_TEST_ACK", g_ack, 1);
    T_CHECK(t_fixture_path(path, sizeof(path), "loader_block_fini.so") == 0);
    t_spec_default(&spec);
    T_CHECK_EQ_INT(lvmps_plugin_loader_load(e.loader, path, &spec, &rec, &diag),
                   LV_OK);
    T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);

    memset(&job, 0, sizeof(job));
    job.loader = e.loader;
    job.load_id = rec.load_id;
    job.err = LV_E_INTERNAL;
    T_CHECK(pthread_create(&th, NULL, unload_thread, &job) == 0);
    started = wait_for_path(g_started, 3000);
    T_CHECK(started == 1);

    t0 = now_ms();
    T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &count), LV_OK);
    elapsed = now_ms() - t0;
    T_CHECK_EQ_INT(count, 1u);
    T_CHECK(elapsed < 1000.0);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADING);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DRAINED);

    T_CHECK(t_write_file(g_ack, "ack", 3u) == 0);
    T_CHECK(pthread_join(th, NULL) == 0);
    T_CHECK_EQ_INT(job.err, LV_OK);
    T_CHECK_EQ_INT(t_trace_count(g_trace, "fini:block-ok"), 1);
    T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, rec.load_id, &got), LV_OK);
    T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
    T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &rec.cell, &info), LV_OK);
    T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);

    unsetenv("LVMPS_TEST_STARTED");
    unsetenv("LVMPS_TEST_ACK");
    t_env_fini(&e);
}

int main(void)
{
    T_CHECK(t_mkdtemp(g_tmp, sizeof(g_tmp), "loader-nolock") == 0);
    if (snprintf(g_trace, sizeof(g_trace), "%s/trace.txt", g_tmp) >=
            (int)sizeof(g_trace) ||
        snprintf(g_started, sizeof(g_started), "%s/started", g_tmp) >=
            (int)sizeof(g_started) ||
        snprintf(g_ack, sizeof(g_ack), "%s/ack", g_tmp) >=
            (int)sizeof(g_ack)) {
        return 1;
    }
    T_CHECK(t_check_fixture_exists("loader_block_init.so"));
    T_CHECK(t_check_fixture_exists("loader_block_fini.so"));

    test_init_outside_lock();
    test_fini_outside_lock();

    unsetenv("LVMPS_TEST_TRACE");
    unsetenv("LVMPS_TEST_STARTED");
    unsetenv("LVMPS_TEST_ACK");
    (void)t_rm_rf(g_tmp);
    return t_finish("loader_nolock");
}
