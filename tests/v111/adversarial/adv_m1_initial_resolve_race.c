/* Adversarial test: lvmps_plugin_loader_resolve racing lvmps_plugin_loader_unload.
 *
 * Repeatedly loads a real fixture plugin, runs a resolver thread that hammers
 * lvmps_plugin_loader_resolve on its load id while the main thread unloads the
 * plugin. Because resolution and the state transition to UNLOADING are
 * serialized by the loader lock, every call must either succeed with a
 * non-NULL symbol (plugin was still ACTIVE) or fail closed with LV_E_NOT_READY
 * (UNLOADING / UNLOADED); it must never crash, return a NULL symbol with
 * OK, or return an unrelated error such as E_INTERNAL/E_OUT_OF_SCOPE.
 */
#include "unit/boot_env_util.h"

#include <lvmps/kernel/plugin.h>

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ADV_ROUNDS 48u

typedef struct resolve_arg {
    lv_plugin_loader *loader;
    uint64_t load_id;
    atomic_int ready;
    atomic_int stop;
    atomic_uint_fast64_t attempts;
    atomic_uint_fast64_t ok_count;
    atomic_uint_fast64_t notready_count;
    atomic_uint_fast64_t bad_count;
    atomic_uint bad_err;
} resolve_arg;

static void *resolver_main(void *opaque)
{
    resolve_arg *arg = (resolve_arg *)opaque;

    atomic_store_explicit(&arg->ready, 1, memory_order_release);
    while (atomic_load_explicit(&arg->stop, memory_order_acquire) == 0) {
        void *sym = (void *)0x1;
        lv_err err = lvmps_plugin_loader_resolve(arg->loader, arg->load_id,
                                                 "lvmps_kernel_plugin_v1",
                                                 &sym);
        (void)atomic_fetch_add_explicit(&arg->attempts, 1u,
                                        memory_order_relaxed);
        if (err == LV_OK && sym != NULL) {
            (void)atomic_fetch_add_explicit(&arg->ok_count, 1u,
                                            memory_order_relaxed);
        } else if (err == LV_E_NOT_READY && sym == NULL) {
            (void)atomic_fetch_add_explicit(&arg->notready_count, 1u,
                                            memory_order_relaxed);
        } else {
            uint32_t expected = 0u;
            (void)atomic_fetch_add_explicit(&arg->bad_count, 1u,
                                            memory_order_relaxed);
            (void)atomic_compare_exchange_strong(&arg->bad_err, &expected,
                                                 err);
        }
    }
    return NULL;
}

int main(void)
{
    t_env e;
    char path[1024];
    uint32_t round;
    uint64_t total_attempts = 0u;
    uint64_t bad_total = 0u;
    uint32_t first_bad = 0u;

    T_CHECK(t_env_init(&e, 128u, 32u * 1024u * 1024u, 1) == 0);
    T_CHECK_EQ_INT(t_fixture_path(path, sizeof(path), "loader_ok.so"), 0);

    for (round = 0u; round < ADV_ROUNDS; ++round) {
        resolve_arg arg;
        lv_plugin_load_spec spec;
        lv_plugin_load_record rec;
        lv_diag diag;
        pthread_t thread;
        lv_err err;

        t_spec_default(&spec);
        memset(&rec, 0, sizeof(rec));
        lvmps_diag_clear(&diag);
        err = lvmps_plugin_loader_load(e.loader, path, &spec, &rec, &diag);
        T_CHECK_EQ_INT(err, LV_OK);
        if (err != LV_OK) {
            break;
        }
        T_CHECK_EQ_INT(rec.state, LV_PLUGIN_ACTIVE);

        memset(&arg, 0, sizeof(arg));
        arg.loader = e.loader;
        arg.load_id = rec.load_id;
        atomic_init(&arg.ready, 0);
        atomic_init(&arg.stop, 0);
        atomic_init(&arg.attempts, 0u);
        atomic_init(&arg.ok_count, 0u);
        atomic_init(&arg.notready_count, 0u);
        atomic_init(&arg.bad_count, 0u);
        atomic_init(&arg.bad_err, LV_OK);
        T_CHECK(pthread_create(&thread, NULL, resolver_main, &arg) == 0);
        while (atomic_load_explicit(&arg.ready, memory_order_acquire) == 0) {
            sched_yield();
        }
        /* Let the resolver get some calls in, then race the unload. */
        for (uint32_t spin = 0u; spin < 8u; ++spin) {
            sched_yield();
        }
        lvmps_diag_clear(&diag);
        err = lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag);
        T_CHECK_EQ_INT(err, LV_OK);
        atomic_store_explicit(&arg.stop, 1, memory_order_release);
        T_CHECK(pthread_join(thread, NULL) == 0);

        total_attempts += atomic_load_explicit(&arg.attempts,
                                               memory_order_relaxed);
        bad_total += atomic_load_explicit(&arg.bad_count,
                                          memory_order_relaxed);
        if (first_bad == 0u) {
            first_bad = atomic_load_explicit(&arg.bad_err,
                                             memory_order_relaxed);
        }
        /* After the unload completed every further resolve fails closed. */
        {
            void *sym = (void *)0x1;
            T_CHECK_EQ_INT(lvmps_plugin_loader_resolve(e.loader, rec.load_id,
                                                       "lvmps_kernel_plugin_v1",
                                                       &sym),
                           LV_E_NOT_READY);
            T_CHECK(sym == NULL);
        }
    }

    T_CHECK(total_attempts > 0u);
    T_CHECK_EQ_INT(bad_total, 0u);
    if (bad_total != 0u) {
        fprintf(stderr, "unexpected resolve result: %s (bad=%llu)\n",
                lvmps_err_name(first_bad),
                (unsigned long long)bad_total);
    }
    {
        uint32_t lcount = 0u;
        T_CHECK_EQ_INT(lvmps_plugin_loader_count(e.loader, &lcount), LV_OK);
        T_CHECK_EQ_INT(lcount, ADV_ROUNDS);
    }
    t_env_fini(&e);
    return t_finish("adv_m1_initial_resolve_race");
}
