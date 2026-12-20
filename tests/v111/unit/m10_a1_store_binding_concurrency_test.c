/* M10.FLAKE-3B regression: shared lv_store handle binding operations must be
 * thread-safe and the returned borrowed record storage must stay valid across
 * concurrent get_binding/list_bindings/put_binding calls on the same handle.
 *
 * Repro shape of the original defect: multiple threads concurrently call
 * get_binding on one shared store handle; the old implementation cleared and
 * freed store->binding_bufs on every get_binding without a lock, corrupting the
 * heap (Segfault / malloc unaligned tcache chunk) and invalidating records
 * returned to other callers. This test runs WRITERS + READERS for ROUNDS
 * barrier-synchronised rounds; every reader validates the decoded record and
 * its borrowed authority_proof bytes AFTER yielding, and list_bindings is
 * called concurrently too. Run under TSan (setarch -R) for race detection.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/store.h>

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const lv_store_ops *lvmps_store_ops_v1(void);

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

#define READERS 4
#define ROUNDS 30
#define READS_PER_ROUND 1
#define WRITES_PER_ROUND 1
/* binding puts commit real git objects + fsync the repository; one put every
 * fourth round per writer is enough to interleave writers with readers while
 * keeping the test well inside the 60s runner timeout (including under TSan). */
#define WRITE_EVERY_ROUNDS 6

typedef struct test_barrier {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    unsigned count;
    unsigned generation;
    unsigned parties;
} test_barrier;

static test_barrier g_barrier;
static const lv_store_ops *g_ops;
static lv_store *g_store;
static atomic_int g_failed = 0;
static atomic_uint g_gets = 0;
static atomic_uint g_lists = 0;
static atomic_uint g_puts = 0;

static void barrier_init(test_barrier *b, unsigned parties)
{
    CHECK(pthread_mutex_init(&b->mu, NULL) == 0);
    CHECK(pthread_cond_init(&b->cv, NULL) == 0);
    b->count = 0u;
    b->generation = 0u;
    b->parties = parties;
}

static void barrier_wait(test_barrier *b)
{
    unsigned gen;
    (void)pthread_mutex_lock(&b->mu);
    gen = b->generation;
    b->count += 1u;
    if (b->count == b->parties) {
        b->count = 0u;
        b->generation += 1u;
        (void)pthread_cond_broadcast(&b->cv);
    } else {
        while (b->generation == gen) {
            (void)pthread_cond_wait(&b->cv, &b->mu);
        }
    }
    (void)pthread_mutex_unlock(&b->mu);
}

static lv_binding_record make_disposal(uint64_t realm, uint64_t domain,
                                       uint64_t gen, const char *proof)
{
    lv_binding_record r;
    memset(&r, 0, sizeof(r));
    r.struct_size = sizeof(r);
    r.kind = LV_BINDING_KIND_DISPOSAL_BINDING;
    r.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r.key.scope = LV_BINDING_SCOPE_DOMAIN;
    r.key.realm = realm;
    r.key.domain = domain;
    r.record_generation = gen;
    r.u.disposal.disposal_kind = LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r.u.disposal.authority = LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r.u.disposal.issuer_id_hash = 0x1000u + realm;
    r.u.disposal.authority_proof.data = (const uint8_t *)proof;
    r.u.disposal.authority_proof.len = strlen(proof);
    return r;
}

typedef struct reader_arg {
    uint64_t realm;
    uint64_t domain;
    const char *proof;
} reader_arg;

typedef struct writer_arg {
    uint64_t realm;
    uint64_t domain;
    const char *proof;
} writer_arg;

static int record_matches(const lv_binding_record *r, const reader_arg *a)
{
    if (r->kind != LV_BINDING_KIND_DISPOSAL_BINDING ||
        r->record_generation == 0u || r->key.realm != a->realm ||
        r->key.domain != a->domain || r->u.disposal.disposal_kind !=
            LV_BINDING_DISPOSAL_KERNEL_DEFAULT ||
        r->u.disposal.authority != LV_BINDING_AUTHORITY_DOMAIN_OWNER ||
        r->u.disposal.issuer_id_hash != 0x1000u + a->realm) {
        return 0;
    }
    if (r->u.disposal.authority_proof.len != strlen(a->proof) ||
        r->u.disposal.authority_proof.data == NULL) {
        return 0;
    }
    return memcmp(r->u.disposal.authority_proof.data, a->proof,
                  strlen(a->proof)) == 0;
}

static void *reader_main(void *arg)
{
    const reader_arg *a = (const reader_arg *)arg;
    lv_binding_key key;
    unsigned round;
    unsigned it;

    memset(&key, 0, sizeof(key));
    key.scope = LV_BINDING_SCOPE_DOMAIN;
    key.realm = a->realm;
    key.domain = a->domain;
    for (round = 0u; round < ROUNDS; ++round) {
        barrier_wait(&g_barrier);
        for (it = 0u; it < READS_PER_ROUND; ++it) {
            lv_binding_record out;
            lv_binding_state state;
            lv_diag diag;
            lv_err err;
            memset(&out, 0, sizeof(out));
            state = LV_BINDING_STATE_CORRUPT;
            err = g_ops->get_binding(g_store,
                                     (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                     &key, NULL, NULL, &state, &out, &diag);
            if (err != LV_OK || state != LV_BINDING_STATE_ACTIVE ||
                !record_matches(&out, a)) {
                atomic_store(&g_failed, 1);
                fprintf(stderr, "reader get failed: err=%d state=%u gen=%llu\n",
                        (int)err, (unsigned)state,
                        (unsigned long long)out.record_generation);
                return NULL;
            }
            atomic_fetch_add(&g_gets, 1u);
            /* Let other threads run (and possibly call get/list/put) before
             * dereferencing the borrowed record storage again. */
            (void)sched_yield();
            if (memcmp(out.u.disposal.authority_proof.data, a->proof,
                       strlen(a->proof)) != 0) {
                atomic_store(&g_failed, 1);
                fprintf(stderr, "reader borrowed proof corrupted\n");
                return NULL;
            }
            if ((it & 1u) == 0u) {
                lv_binding_record list[8];
                uint32_t total = 0u;
                uint32_t i;
                lv_diag ldiag;
                lv_err lerr;
                memset(list, 0, sizeof(list));
                lerr = g_ops->list_bindings(g_store,
                                            (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                            NULL, list, 8u, &total, &ldiag);
                if (lerr != LV_OK || total != 2u) {
                    atomic_store(&g_failed, 1);
                    fprintf(stderr, "reader list failed: err=%d total=%u\n",
                            (int)lerr, (unsigned)total);
                    return NULL;
                }
                atomic_fetch_add(&g_lists, 1u);
                (void)sched_yield();
                for (i = 0u; i < total; ++i) {
                    const char *expect = NULL;
                    if (list[i].key.realm == 10000u) {
                        expect = "proof-A";
                    } else if (list[i].key.realm == 20000u) {
                        expect = "proof-B";
                    }
                    if (expect == NULL ||
                        list[i].u.disposal.authority_proof.len != strlen(expect) ||
                        list[i].u.disposal.authority_proof.data == NULL ||
                        memcmp(list[i].u.disposal.authority_proof.data, expect,
                               strlen(expect)) != 0) {
                        atomic_store(&g_failed, 1);
                        fprintf(stderr, "reader list borrowed proof corrupted\n");
                        return NULL;
                    }
                }
            }
        }
    }
    return NULL;
}

static void *writer_main(void *arg)
{
    const writer_arg *a = (const writer_arg *)arg;
    unsigned round;
    unsigned w;
    uint64_t next_gen = 2u;

    for (round = 0u; round < ROUNDS; ++round) {
        barrier_wait(&g_barrier);
        if ((round % WRITE_EVERY_ROUNDS) != 0u) {
            continue;
        }
        for (w = 0u; w < WRITES_PER_ROUND; ++w) {
            lv_binding_record rec =
                make_disposal(a->realm, a->domain, next_gen, a->proof);
            lv_store_write_result wres;
            lv_diag diag;
            lv_err err;
            memset(&wres, 0, sizeof(wres));
            err = g_ops->put_binding(g_store, &rec,
                                     (uint32_t)LV_AT3_REPO_COMMIT, &wres, &diag);
            if (err != LV_OK || wres.outcome != LV_STORE_OUTCOME_COMPLETED ||
                wres.revision != next_gen || wres.persisted != 1u) {
                atomic_store(&g_failed, 1);
                fprintf(stderr, "writer put failed: err=%d outcome=%u rev=%llu "
                                "want=%llu\n",
                        (int)err, wres.outcome,
                        (unsigned long long)wres.revision,
                        (unsigned long long)next_gen);
                return NULL;
            }
            atomic_fetch_add(&g_puts, 1u);
            next_gen += 1u;
        }
    }
    return NULL;
}

int main(void)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_open_config cfg;
    lv_diag diag;
    lv_store *st = NULL;
    lv_store_write_result wres;
    pthread_t readers[READERS];
    pthread_t writers[2];
    reader_arg rargs[READERS];
    writer_arg wargs[2];
    unsigned i;

    CHECK(ops != NULL);
    g_ops = ops;
    {
        static char root[512];
        snprintf(root, sizeof(root), "/var/tmp/lvmps-m10-bindrace-XXXXXX");
        CHECK(mkdtemp(root) != NULL);
        memset(&cfg, 0, sizeof(cfg));
        cfg.struct_size = sizeof(cfg);
        cfg.root_path = root;
        cfg.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
        CHECK(ops->open(&cfg, &st, &diag) == LV_OK);
        g_store = st;
        /* seed gen 1 for both keys; exactly two logical keys exist */
        {
            lv_binding_record a = make_disposal(10000u, 1u, 1u, "proof-A");
            lv_binding_record b = make_disposal(20000u, 2u, 1u, "proof-B");
            CHECK(ops->put_binding(st, &a, (uint32_t)LV_AT3_REPO_COMMIT, &wres,
                                   &diag) == LV_OK);
            CHECK(ops->put_binding(st, &b, (uint32_t)LV_AT3_REPO_COMMIT, &wres,
                                   &diag) == LV_OK);
        }
        barrier_init(&g_barrier, READERS + 2u);
        for (i = 0u; i < READERS; ++i) {
            if ((i & 1u) == 0u) {
                rargs[i].realm = 10000u;
                rargs[i].domain = 1u;
                rargs[i].proof = "proof-A";
            } else {
                rargs[i].realm = 20000u;
                rargs[i].domain = 2u;
                rargs[i].proof = "proof-B";
            }
            CHECK(pthread_create(&readers[i], NULL, reader_main, &rargs[i]) == 0);
        }
        wargs[0].realm = 10000u;
        wargs[0].domain = 1u;
        wargs[0].proof = "proof-A";
        wargs[1].realm = 20000u;
        wargs[1].domain = 2u;
        wargs[1].proof = "proof-B";
        CHECK(pthread_create(&writers[0], NULL, writer_main, &wargs[0]) == 0);
        CHECK(pthread_create(&writers[1], NULL, writer_main, &wargs[1]) == 0);
        for (i = 0u; i < READERS; ++i) {
            CHECK(pthread_join(readers[i], NULL) == 0);
        }
        CHECK(pthread_join(writers[0], NULL) == 0);
        CHECK(pthread_join(writers[1], NULL) == 0);
        CHECK(atomic_load(&g_failed) == 0);
        CHECK(atomic_load(&g_gets) == (unsigned)(READERS * ROUNDS * READS_PER_ROUND));
        CHECK(atomic_load(&g_puts) ==
              (unsigned)(2u * (ROUNDS / WRITE_EVERY_ROUNDS) * WRITES_PER_ROUND));
        CHECK(atomic_load(&g_lists) > 0u);
        /* final generations: 1 + ROUNDS*WRITES_PER_ROUND on both keys */
        {
            lv_binding_key key;
            lv_binding_record final;
            lv_binding_state state;
            uint64_t want = 1u + (uint64_t)(ROUNDS / WRITE_EVERY_ROUNDS) * WRITES_PER_ROUND;
            memset(&key, 0, sizeof(key));
            key.scope = LV_BINDING_SCOPE_DOMAIN;
            key.realm = 10000u;
            key.domain = 1u;
            CHECK(ops->get_binding(st, (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                   &key, NULL, NULL, &state, &final, &diag) == LV_OK);
            CHECK(state == LV_BINDING_STATE_ACTIVE && final.record_generation == want);
            key.realm = 20000u;
            key.domain = 2u;
            CHECK(ops->get_binding(st, (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                   &key, NULL, NULL, &state, &final, &diag) == LV_OK);
            CHECK(state == LV_BINDING_STATE_ACTIVE && final.record_generation == want);
        }
        /* Stronger lifetime: a record returned earlier stays valid across many
         * later binding calls (append-only retention until close). */
        {
            lv_binding_key key;
            lv_binding_record held;
            lv_binding_state state;
            memset(&key, 0, sizeof(key));
            key.scope = LV_BINDING_SCOPE_DOMAIN;
            key.realm = 10000u;
            key.domain = 1u;
            CHECK(ops->get_binding(st, (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                   &key, NULL, NULL, &state, &held, &diag) == LV_OK);
            for (i = 0u; i < 30u; ++i) {
                lv_binding_record tmp;
                CHECK(ops->get_binding(st, (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                       &key, NULL, NULL, &state, &tmp, &diag) == LV_OK);
                key.realm = 20000u;
                key.domain = 2u;
                CHECK(ops->get_binding(st, (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING,
                                       &key, NULL, NULL, &state, &tmp, &diag) == LV_OK);
                key.realm = 10000u;
                key.domain = 1u;
            }
            CHECK(held.u.disposal.authority_proof.len == 7u &&
                  held.u.disposal.authority_proof.data != NULL &&
                  memcmp(held.u.disposal.authority_proof.data, "proof-A", 7u) == 0);
        }
        CHECK(ops->close(st, &diag) == LV_OK);
        {
            char cmd[600];
            snprintf(cmd, sizeof(cmd), "rm -rf %s", root);
            if (system(cmd) != 0) {
                fprintf(stderr, "warning: cleanup failed\n");
            }
        }
    }
    printf("M10 A1 STORE BINDING CONCURRENCY: PASS (rounds=%d readers=%d writers=2 "
           "gets=%u lists=%u puts=%u)\n",
           ROUNDS, READERS, (unsigned)atomic_load(&g_gets),
           (unsigned)atomic_load(&g_lists), (unsigned)atomic_load(&g_puts));
    return 0;
}
