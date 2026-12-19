/* Adversarial: two threads run independent nine-stage assemblies against the
 * same kernel context (same protocol system/constraint/slots/assembly
 * instances). Both must complete; definitions/groups/impls stay idempotent;
 * each attempt publishes exactly its own instance; final allow-view binding
 * and gate version tuple stay consistent. */
#include "unit/m3_assembly_test_util.h"

#include <pthread.h>

typedef struct worker {
    m3a_env *e;
    int ok;
    uint64_t id;
    int begin_err;
} worker;

static void *run_worker(void *arg) {
    worker *w = (worker *)arg;
    m3a_bundle b;
    lv_assembly_info info;
    lv_err err;
    uint32_t stage;

    w->ok = 0;
    w->id = 0u;
    m3a_build(w->e, &b, w->e->prov0, w->e->prov0, w->e->prov0);
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    err = w->e->as->begin(w->e->as->ctx, &b.req, &info, NULL);
    w->begin_err = (int)err;
    if (err != LV_OK) {
        return NULL;
    }
    w->id = info.assembly_id;
    for (stage = 1u; stage <= 9u; ++stage) {
        lv_assembly_stage_record sr;
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        err = w->e->as->advance(w->e->as->ctx, info.assembly_id, &sr, NULL);
        if (err != LV_OK) {
            return NULL;
        }
    }
    w->ok = 1;
    return NULL;
}

int main(void) {
    m3a_env e;
    pthread_t th[2];
    worker w[2];
    int i;
    int fail = 0;

    if (!m3a_setup(&e)) {
        return 1;
    }
    for (i = 0; i < 2; ++i) {
        memset(&w[i], 0, sizeof(w[i]));
        w[i].e = &e;
        if (pthread_create(&th[i], NULL, run_worker, &w[i]) != 0) {
            return 1;
        }
    }
    for (i = 0; i < 2; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    for (i = 0; i < 2; ++i) {
        if (!w[i].ok) {
            (void)fprintf(stderr, "worker %d failed (begin=%d)\n", i,
                          w[i].begin_err);
            fail = 1;
        }
    }
    if (!fail) {
        lv_protocol_instance_record rows[8];
        size_t cnt = 0u;
        size_t k;
        size_t published = 0u;
        lv_protocol_system_stats ps;
        lv_allow_binding bd;
        lv_gate_versions gv;
        lv_assembly_stats as;
        memset(rows, 0, sizeof(rows));
        if (e.ps->list_instances(e.ps->ctx, M3A_REALM, rows, 8u, &cnt,
                                 NULL) != LV_OK ||
            cnt != 2u) {
            (void)fprintf(stderr, "instance count %zu != 2\n", cnt);
            fail = 1;
        }
        for (k = 0u; k < cnt && !fail; ++k) {
            if (rows[k].state == (uint32_t)LV_PROTOCOL_INSTANCE_PUBLISHED) {
                published += 1u;
            }
        }
        if (published != 2u) {
            (void)fprintf(stderr, "published count %zu != 2\n", published);
            fail = 1;
        }
        memset(&ps, 0, sizeof(ps));
        ps.struct_size = (uint32_t)sizeof(ps);
        if (e.ps->stats(e.ps->ctx, &ps, NULL) != LV_OK ||
            ps.definitions != 1u || ps.groups != 1u ||
            ps.implementations != 1u) {
            (void)fprintf(stderr, "registry not idempotent: d=%llu g=%llu i=%llu\n",
                          (unsigned long long)ps.definitions,
                          (unsigned long long)ps.groups,
                          (unsigned long long)ps.implementations);
            fail = 1;
        }
        memset(&bd, 0, sizeof(bd));
        memset(&gv, 0, sizeof(gv));
        bd.struct_size = (uint32_t)sizeof(bd);
        if (e.cops->get_binding(e.cops->ctx, &e.prov0, &bd, NULL) != LV_OK ||
            lvmps_gate_get_versions(e.gate, &e.prov0, &gv, NULL) != LV_OK ||
            gv.view_epoch != bd.view_epoch ||
            gv.constraint_version != bd.constraint_version) {
            (void)fprintf(stderr, "final binding/gate tuple inconsistent\n");
            fail = 1;
        }
        memset(&as, 0, sizeof(as));
        as.struct_size = (uint32_t)sizeof(as);
        if (e.as->stats(e.as->ctx, &as, NULL) != LV_OK ||
            as.completed != 2u || as.aborted != 0u) {
            (void)fprintf(stderr, "assembly stats: completed=%u aborted=%u\n",
                          as.completed, as.aborted);
            fail = 1;
        }
    }
    m3a_teardown(&e);
    if (fail) {
        return 1;
    }
    (void)printf("adv_m3_assembly_concurrent_begin: PASS\n");
    return 0;
}
