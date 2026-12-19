/* lv-MPS v1.11 adversarial test: fault log overflow under concurrency.
 *
 * Counterexample search (exit 0 = none found): many threads race appends
 * against a bounded log while readers call count/get/find. Invariants checked
 * every round:
 *   - successes == capacity and failures == attempts - capacity, all failures
 *     are LV_E_ARENA_FULL;
 *   - ids are exactly 1..capacity, unique, in append order, and every recorded
 *     fact keeps the emitter's subject and evidence bytes (no overwrite);
 *   - readers never observe a malformed or torn record;
 *   - nothing is ever removed or truncated after the log is full.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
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

#define A_POOL_BYTES (4u * 1024u * 1024u)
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

#define A_THREADS 8u
#define A_PER_THREAD 16u
#define A_CAPACITY 37u
#define A_ATTEMPTS (A_THREADS * A_PER_THREAD)

typedef struct emit_arg {
    lv_fault_log *log;
    uint32_t tid;
    uint32_t ok;
    uint32_t full;
    uint32_t other;
    uint64_t ids[A_PER_THREAD];
} emit_arg;

static void *emit_thread(void *p) {
    emit_arg *a = (emit_arg *)p;
    uint32_t i;
    for (i = 0u; i < A_PER_THREAD; ++i) {
        lv_fault_record rec;
        char ev[32];
        lv_err err;
        memset(&rec, 0, sizeof(rec));
        rec.subject = (lv_cell_id){4u, (uint64_t)a->tid + 1u, 1u};
        rec.mode = LV_MODE_RESTRICTED;
        rec.phase = LV_FAULT_PHASE_BLOCKED;
        rec.reason = LV_REASON_OUT_OF_SCOPE;
        rec.default_disposition = LV_FAULT_DISPOSITION_BLOCK;
        rec.actual_disposition = LV_FAULT_DISPOSITION_BLOCK;
        rec.commit_ref = ((uint64_t)a->tid << 32) | i;
        snprintf(ev, sizeof(ev), "r-t%u-i%u", (unsigned)a->tid, (unsigned)i);
        rec.evidence.kind = LV_EVIDENCE_VERDICT;
        rec.evidence.data = (const uint8_t *)ev;
        rec.evidence.len = strlen(ev);
        err = lvmps_fault_emit(a->log, &rec, NULL);
        if (err == LV_OK) {
            a->ids[a->ok] = rec.fault_id;
            a->ok += 1u;
        } else if (err == LV_E_ARENA_FULL) {
            a->full += 1u;
        } else {
            a->other += 1u;
        }
    }
    return NULL;
}

typedef struct reader_arg {
    lv_fault_log *log;
    int *stop;
    uint32_t reads;
    uint32_t bad;
} reader_arg;

static void *reader_thread(void *p) {
    reader_arg *a = (reader_arg *)p;
    uint32_t spin = 0u;
    /* Keep observing for a bounded number of reads after stop so a late
       reader still exercises the full log; this is not a pass condition. */
    while (__atomic_load_n(a->stop, __ATOMIC_ACQUIRE) == 0 || a->reads < 100u) {
        lv_fault_record rec;
        uint32_t count = 0u;
        lv_err err;
        memset(&rec, 0, sizeof(rec));
        spin += 1u;
        if (lvmps_fault_count(a->log, &count) != LV_OK) {
            a->bad += 1u;
            continue;
        }
        if (count == 0u) {
            continue;
        }
        err = lvmps_fault_get(a->log, spin % count, &rec);
        a->reads += 1u;
        if (err != LV_OK || rec.fault_id == 0u ||
            rec.phase != (uint32_t)LV_FAULT_PHASE_BLOCKED ||
            !lvmps_cell_id_valid(rec.subject) ||
            rec.evidence.len == 0u || rec.evidence.data == NULL) {
            a->bad += 1u;
        }
    }
    return NULL;
}

int main(void) {
    int round;
    for (round = 0; round < 3; ++round) {
        lv_arena *arena = arena_new(256u * 1024u);
        lv_fault_log *log = NULL;
        lv_fault_log_config cfg;
        pthread_t emitters[A_THREADS];
        emit_arg eargs[A_THREADS];
        pthread_t readers[2];
        reader_arg rargs[2];
        int stop = 0;
        uint32_t i;
        uint32_t total_ok = 0u;
        uint32_t total_full = 0u;
        uint32_t total_other = 0u;
        uint32_t count = 0u;
        uint8_t seen[A_CAPACITY + 1u];

        A_CHECK(arena != NULL, "round %d: arena", round);
        if (arena == NULL) {
            return 1;
        }
        memset(&cfg, 0, sizeof(cfg));
        cfg.capacity = A_CAPACITY;
        cfg.reserved = 0u;
        A_CHECK(lvmps_fault_log_create(arena, &cfg, &log) == LV_OK,
                "round %d: log create", round);
        memset(seen, 0, sizeof(seen));
        for (i = 0u; i < 2u; ++i) {
            memset(&rargs[i], 0, sizeof(rargs[i]));
            rargs[i].log = log;
            rargs[i].stop = &stop;
            A_CHECK(pthread_create(&readers[i], NULL, reader_thread,
                                   &rargs[i]) == 0,
                    "round %d: spawn reader", round);
        }
        for (i = 0u; i < A_THREADS; ++i) {
            memset(&eargs[i], 0, sizeof(eargs[i]));
            eargs[i].log = log;
            eargs[i].tid = i;
            A_CHECK(pthread_create(&emitters[i], NULL, emit_thread,
                                   &eargs[i]) == 0,
                    "round %d: spawn emitter", round);
        }
        for (i = 0u; i < A_THREADS; ++i) {
            (void)pthread_join(emitters[i], NULL);
            total_ok += eargs[i].ok;
            total_full += eargs[i].full;
            total_other += eargs[i].other;
        }
        __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
        for (i = 0u; i < 2u; ++i) {
            (void)pthread_join(readers[i], NULL);
            A_CHECK(rargs[i].bad == 0u, "round %d: reader %u saw %u bad",
                    round, (unsigned)i, (unsigned)rargs[i].bad);
            A_CHECK(rargs[i].reads > 0u, "round %d: reader %u progress",
                    round, (unsigned)i);
        }
        A_CHECK(total_ok == A_CAPACITY, "round %d: successes %u want %u",
                round, (unsigned)total_ok, (unsigned)A_CAPACITY);
        A_CHECK(total_full == A_ATTEMPTS - A_CAPACITY,
                "round %d: full rejects %u want %u", round,
                (unsigned)total_full, (unsigned)(A_ATTEMPTS - A_CAPACITY));
        A_CHECK(total_other == 0u, "round %d: no other errors (%u)", round,
                (unsigned)total_other);
        A_CHECK(lvmps_fault_count(log, &count) == LV_OK &&
                    count == A_CAPACITY,
                "round %d: count %u", round, (unsigned)count);
        /* Append order: ids 1..C in index order, unique; no overwrite. */
        for (i = 0u; i < A_CAPACITY; ++i) {
            lv_fault_record rec;
            A_CHECK(lvmps_fault_get(log, i, &rec) == LV_OK,
                    "round %d: get %u", round, (unsigned)i);
            A_CHECK(rec.fault_id == (uint64_t)i + 1u,
                    "round %d: id at %u is %llu", round, (unsigned)i,
                    (unsigned long long)rec.fault_id);
            if (rec.fault_id >= 1u && rec.fault_id <= A_CAPACITY) {
                seen[rec.fault_id] = 1u;
            }
            A_CHECK(rec.evidence.data != NULL && rec.evidence.len > 0u,
                    "round %d: fact %u evidence present", round, (unsigned)i);
            if (rec.evidence.data != NULL && rec.evidence.len > 0u) {
                char ev[32];
                uint32_t tid = (uint32_t)(rec.subject.instance - 1u);
                uint64_t idx = rec.commit_ref & 0xFFFFFFFFULL;
                snprintf(ev, sizeof(ev), "r-t%u-i%u", (unsigned)tid,
                         (unsigned)idx);
                A_CHECK(rec.evidence.len == strlen(ev) &&
                            memcmp(rec.evidence.data, ev, strlen(ev)) == 0,
                        "round %d: fact %u evidence matches emitter",
                        round, (unsigned)i);
                A_CHECK(tid < A_THREADS, "round %d: subject tid", round);
            }
        }
        for (i = 1u; i <= A_CAPACITY; ++i) {
            A_CHECK(seen[i] == 1u, "round %d: id %u present once", round,
                    (unsigned)i);
        }
        /* Every id reported by an emitter is findable and matches. */
        {
            uint32_t found = 0u;
            uint32_t t;
            for (t = 0u; t < A_THREADS; ++t) {
                uint32_t k;
                for (k = 0u; k < eargs[t].ok; ++k) {
                    lv_fault_record f;
                    char ev[32];
                    A_CHECK(lvmps_fault_find(log, eargs[t].ids[k], &f) ==
                                LV_OK,
                            "round %d: find emitter id", round);
                    snprintf(ev, sizeof(ev), "r-t%u-i%u", (unsigned)t,
                             (unsigned)k);
                    A_CHECK(f.subject.instance == (uint64_t)t + 1u &&
                                f.evidence.len == strlen(ev) &&
                                f.evidence.data != NULL &&
                                memcmp(f.evidence.data, ev, strlen(ev)) == 0,
                            "round %d: found fact matches emitter", round);
                    found += 1u;
                }
            }
            A_CHECK(found == A_CAPACITY, "round %d: all successes findable",
                    round);
        }
        /* A full log stays full: no shrink, no overwrite, no new append. */
        {
            lv_fault_record again;
            lv_fault_record before;
            lv_fault_record after;
            lv_diag diag;
            memset(&before, 0, sizeof(before));
            memset(&after, 0, sizeof(after));
            A_CHECK(lvmps_fault_get(log, 0u, &before) == LV_OK,
                    "round %d: snapshot first fact", round);
            memset(&again, 0, sizeof(again));
            again.subject = (lv_cell_id){4u, 1u, 1u};
            again.mode = LV_MODE_RESTRICTED;
            again.phase = LV_FAULT_PHASE_BLOCKED;
            again.reason = LV_REASON_OUT_OF_SCOPE;
            again.default_disposition = LV_FAULT_DISPOSITION_BLOCK;
            again.actual_disposition = LV_FAULT_DISPOSITION_BLOCK;
            lvmps_diag_clear(&diag);
            A_CHECK(lvmps_fault_emit(log, &again, &diag) == LV_E_ARENA_FULL,
                    "round %d: full log rejects", round);
            A_CHECK(diag.reason == LV_REASON_FAULT_LOG_FULL,
                    "round %d: full reason", round);
            A_CHECK(lvmps_fault_get(log, 0u, &after) == LV_OK &&
                        memcmp(&before, &after, sizeof(before)) == 0,
                    "round %d: first fact intact after full reject", round);
            A_CHECK(lvmps_fault_count(log, &count) == LV_OK &&
                        count == A_CAPACITY,
                    "round %d: count unchanged after reject", round);
        }
    }
    if (g_fails == 0) {
        printf("PASS adv_fault_concurrent_overflow: %d checks\n", g_checks);
        return 0;
    }
    printf("FAIL adv_fault_concurrent_overflow: %d checks, %d counterexamples\n",
           g_checks, g_fails);
    return 1;
}
