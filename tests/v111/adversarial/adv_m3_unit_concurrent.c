/* M3.2 MPS-21 adversarial: concurrent registration / idempotent re-register
 * / conflicting same-key registration / analysis and get must be consistent
 * under the per-instance lock; no torn records, no lost updates, no wrong
 * layers or reachable hashes, and deterministic duplicate arbitration.
 */
#include "unit/m3_unit_test_util.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ADV_REALM UINT64_C(0x100)
#define ADV_TARGETS 8u
#define ADV_WORKERS 4u
#define ADV_PER_WORKER 20u
#define ADV_IDEM_THREADS 2u
#define ADV_IDEM_ITERS 30u
#define ADV_RACE_THREADS 2u
#define ADV_ANALYZERS 2u
#define ADV_ANA_ITERS 25u
#define ADV_ROWS 128u

typedef struct adv_ctx {
    m3u_env *e;
    lv_unit_record targets[ADV_TARGETS];
    uint64_t target_reach[ADV_TARGETS];
} adv_ctx;

typedef struct adv_worker {
    adv_ctx *ctx;
    uint32_t worker;
    int ok;
    int errs;
    char first_err[160];
} adv_worker;

typedef struct adv_idem {
    adv_ctx *ctx;
    int ok;
    int errs;
    char first_err[160];
} adv_idem;

typedef struct adv_race {
    adv_ctx *ctx;
    int variant;
    uint64_t model_hash;
    int won;
    int dup;
    int other;
} adv_race;

typedef struct adv_analyzer {
    adv_ctx *ctx;
    int ok;
    int errs;
    int successes;
    uint64_t units_seen;
    char first_err[160];
} adv_analyzer;

static void adv_note(char *dst, size_t cap, const char *what, lv_err err,
                     const lv_diag *d)
{
    if (dst[0] != '\0') {
        return;
    }
    (void)snprintf(dst, cap, "%s: err=%s reason=%s detail=%s", what,
                   lvmps_err_name(err), lvmps_reason_name(d->reason),
                   d->detail != NULL ? d->detail : "?");
}

static void *adv_worker_main(void *argp)
{
    adv_worker *a = (adv_worker *)argp;
    adv_ctx *c = a->ctx;
    uint32_t j;
    char tgt_id[24];
    a->ok = 1;
    a->errs = 0;
    (void)snprintf(tgt_id, sizeof(tgt_id), "tgt%u", a->worker);
    for (j = 0u; j < ADV_PER_WORKER; ++j) {
        m3u_unit u;
        lv_unit_record rec;
        lv_unit_record got;
        lv_unit_key key;
        lv_diag d;
        lv_err err;
        char id[32];
        uint64_t model;
        m3u_reach rr[1];
        (void)snprintf(id, sizeof(id), "w%u.%02u", a->worker, j);
        m3u_atomic(&u, ADV_REALM, id, 1u, 1u, 0x2000u + a->worker * 100u + j, id);
        (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, tgt_id, 1u, 1u,
                       0u, 0u);
        m3u_done(&u);
        model = m3u_model_content_hash(&u.decl);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        memset(&d, 0, sizeof(d));
        err = c->e->ops->register_unit(c->e->ops->ctx, &u.decl, &rec, &d);
        if (err != LV_OK || rec.content_hash != model ||
            rec.layer_valid != 0u || rec.atomic != 1u ||
            rec.reachable_count != 0u) {
            a->ok = 0;
            a->errs++;
            adv_note(a->first_err, sizeof(a->first_err), "register", err, &d);
            continue;
        }
        memset(&key, 0, sizeof(key));
        key.struct_size = (uint32_t)sizeof(key);
        key.unit_id = id;
        key.unit_version = 1u;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        memset(&d, 0, sizeof(d));
        rr[0].id = tgt_id;
        rr[0].ver = 1u;
        rr[0].hash = c->targets[a->worker].content_hash;
        err = c->e->ops->get_unit(c->e->ops->ctx, &key, &got, &d);
        if (err != LV_OK || got.content_hash != model || got.layer != 1u ||
            got.layer_valid != 1u || got.atomic != 1u ||
            got.root_face_id != 0u || got.reachable_count != 1u ||
            got.reachable_hash != m3u_model_reachable_hash(rr, 1u) ||
            got.orchestrates_count != 0u || got.reference_count != 1u) {
            a->ok = 0;
            a->errs++;
            adv_note(a->first_err, sizeof(a->first_err), "get", err, &d);
        }
    }
    return NULL;
}

static void *adv_idem_main(void *argp)
{
    adv_idem *a = (adv_idem *)argp;
    adv_ctx *c = a->ctx;
    int k;
    a->ok = 1;
    a->errs = 0;
    for (k = 0; k < (int)ADV_IDEM_ITERS; ++k) {
        m3u_unit u;
        lv_unit_record rec;
        lv_diag d;
        lv_err err;
        uint64_t model;
        m3u_atomic(&u, ADV_REALM, "idem", 1u, 1u, 0x3001u, "idem.op");
        (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "tgt0", 1u, 1u,
                       0u, 0u);
        m3u_done(&u);
        model = m3u_model_content_hash(&u.decl);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        memset(&d, 0, sizeof(d));
        err = c->e->ops->register_unit(c->e->ops->ctx, &u.decl, &rec, &d);
        if (err != LV_OK || rec.content_hash != model ||
            strcmp(rec.unit_id, "idem") != 0 || rec.atomic != 1u) {
            a->ok = 0;
            a->errs++;
            adv_note(a->first_err, sizeof(a->first_err), "idem register", err,
                     &d);
        }
    }
    return NULL;
}

static void *adv_race_main(void *argp)
{
    adv_race *a = (adv_race *)argp;
    adv_ctx *c = a->ctx;
    m3u_unit u;
    lv_unit_record rec;
    lv_diag d;
    lv_err err;
    char name[24];
    (void)snprintf(name, sizeof(name), "race.%s", a->variant == 0 ? "zero" : "one");
    m3u_atomic(&u, ADV_REALM, "race", 1u, 1u, 0x3100u + (uint64_t)a->variant,
               name);
    (void)m3u_edge(&u, (uint32_t)LV_UNIT_EDGE_REFERENCES, "tgt0", 1u, 1u, 0u,
                   0u);
    m3u_done(&u);
    a->model_hash = m3u_model_content_hash(&u.decl);
    a->won = 0;
    a->dup = 0;
    a->other = 0;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    memset(&d, 0, sizeof(d));
    err = c->e->ops->register_unit(c->e->ops->ctx, &u.decl, &rec, &d);
    if (err == LV_OK) {
        if (rec.content_hash == a->model_hash) {
            a->won = 1;
        } else {
            a->other = 1;
        }
    } else if (err == LV_E_TYPE_MISMATCH &&
               d.reason == LV_REASON_VERSION_MISMATCH && d.detail != NULL &&
               strcmp(d.detail, LVMPS_DETAIL_UNIT_DUPLICATE) == 0) {
        a->dup = 1;
    } else {
        a->other = 1;
    }
    return NULL;
}

static void *adv_analyzer_main(void *argp)
{
    adv_analyzer *a = (adv_analyzer *)argp;
    adv_ctx *c = a->ctx;
    int k;
    a->ok = 1;
    a->errs = 0;
    a->successes = 0;
    a->units_seen = 0u;
    for (k = 0; k < (int)ADV_ANA_ITERS; ++k) {
        lv_unit_analysis_row rows[ADV_ROWS];
        lv_unit_analysis_report report;
        lv_diag d;
        lv_err err;
        size_t rn = 0u;
        size_t i;
        lv_unit_analysis_request req;
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.realm = ADV_REALM;
        memset(rows, 0, sizeof(rows));
        memset(&report, 0, sizeof(report));
        report.struct_size = (uint32_t)sizeof(report);
        memset(&d, 0, sizeof(d));
        err = c->e->ops->analyze_units(c->e->ops->ctx, &req, rows, ADV_ROWS,
                                       &rn, &report, &d);
        if (err != LV_OK || report.result != (uint32_t)LV_OK ||
            report.flags != LV_UNIT_ANALYSIS_FLAG_MASK ||
            report.cycle_count != 0u || rn != (size_t)report.unit_count ||
            rn < ADV_TARGETS || rn > ADV_ROWS ||
            report.unit_count != (uint64_t)rn) {
            a->ok = 0;
            a->errs++;
            adv_note(a->first_err, sizeof(a->first_err), "analyze", err, &d);
            continue;
        }
        for (i = 0u; i < rn; ++i) {
            const lv_unit_analysis_row *row = &rows[i];
            int bad = 0;
            if (row->layer_valid != 1u || row->unit_id == NULL ||
                row->content_hash == 0u || row->atomic != 1u ||
                row->root_face_id != 0u || row->orchestrates_count != 0u) {
                bad = 1;
            }
            if (i > 0u) {
                const lv_unit_analysis_row *prev = &rows[i - 1u];
                int cid = strcmp(prev->unit_id, row->unit_id);
                if (cid > 0 ||
                    (cid == 0 && prev->unit_version > row->unit_version)) {
                    bad = 1;
                }
            }
            if (row->unit_id != NULL && strncmp(row->unit_id, "tgt", 3u) == 0) {
                if (row->layer != 0u || row->reachable_count != 0u ||
                    row->reachable_hash != LVMPS_UNIT_REACHABLE_HASH_EMPTY) {
                    bad = 1;
                }
            } else if (row->unit_id != NULL) {
                uint64_t want_hash = 0u;
                int known = 1;
                if (strcmp(row->unit_id, "idem") == 0 ||
                    strcmp(row->unit_id, "race") == 0) {
                    want_hash = c->target_reach[0];
                } else if (row->unit_id[0] == 'w' && row->unit_id[1] >= '0' &&
                           row->unit_id[1] <= '3') {
                    want_hash =
                        c->target_reach[(uint32_t)(row->unit_id[1] - '0')];
                } else {
                    known = 0;
                }
                if (known == 0 || row->layer != 1u ||
                    row->reachable_count != 1u ||
                    row->reachable_hash != want_hash) {
                    bad = 1;
                }
            } else {
                bad = 1;
            }
            if (bad != 0) {
                a->ok = 0;
                a->errs++;
                if (a->first_err[0] == '\0') {
                    (void)snprintf(a->first_err, sizeof(a->first_err),
                                   "row %zu id=%s layer=%u atomic=%u reach=%llu",
                                   i, row->unit_id != NULL ? row->unit_id : "?",
                                   row->layer, row->atomic,
                                   (unsigned long long)row->reachable_count);
                }
            }
        }
        a->successes++;
        a->units_seen += (uint64_t)rn;
    }
    return NULL;
}

int main(void)
{
    m3u_test t;
    m3u_env e;
    adv_ctx c;
    adv_worker workers[ADV_WORKERS];
    adv_idem idems[ADV_IDEM_THREADS];
    adv_race races[ADV_RACE_THREADS];
    adv_analyzer anas[ADV_ANALYZERS];
    pthread_t th_workers[ADV_WORKERS];
    pthread_t th_idems[ADV_IDEM_THREADS];
    pthread_t th_races[ADV_RACE_THREADS];
    pthread_t th_anas[ADV_ANALYZERS];
    uint32_t i;
    int k;
    lv_err err;
    lv_unit_stats st;
    lv_unit_record list[128];
    size_t n = 0u;
    lv_unit_record got;
    lv_unit_analysis_row rows[ADV_ROWS];
    lv_unit_analysis_report report;
    size_t rn = 0u;
    uint64_t ana_ok = 0u;
    uint64_t ana_units = 0u;

    m3u_test_init(&t, "adv_m3_unit_concurrent");
    err = m3u_start_max(&e, 128u);
    m3u_check(&t, err == LV_OK, "start", "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3u_finish(&t);
    }
    memset(&c, 0, sizeof(c));
    c.e = &e;

    /* Pre-register 8 stable atomic targets. */
    for (i = 0u; i < ADV_TARGETS; ++i) {
        m3u_unit u;
        char id[24];
        (void)snprintf(id, sizeof(id), "tgt%u", i);
        m3u_atomic(&u, ADV_REALM, id, 1u, 1u, 0x100u + i, id);
        err = m3u_reg(&e, &u, &c.targets[i]);
        if (err != LV_OK) {
            break;
        }
    }
    m3u_check(&t, err == LV_OK, "targets_registered", "err=%s",
              lvmps_err_name(err));
    for (i = 0u; i < ADV_TARGETS; ++i) {
        m3u_reach one[1];
        char tid[24];
        (void)snprintf(tid, sizeof(tid), "tgt%u", i);
        one[0].id = tid;
        one[0].ver = 1u;
        one[0].hash = c.targets[i].content_hash;
        c.target_reach[i] = m3u_model_reachable_hash(one, 1u);
    }

    for (i = 0u; i < ADV_WORKERS; ++i) {
        memset(&workers[i], 0, sizeof(workers[i]));
        workers[i].ctx = &c;
        workers[i].worker = i;
        workers[i].ok = 1;
    }
    for (i = 0u; i < ADV_IDEM_THREADS; ++i) {
        memset(&idems[i], 0, sizeof(idems[i]));
        idems[i].ctx = &c;
        idems[i].ok = 1;
    }
    for (i = 0u; i < ADV_RACE_THREADS; ++i) {
        memset(&races[i], 0, sizeof(races[i]));
        races[i].ctx = &c;
        races[i].variant = (int)i;
    }
    for (i = 0u; i < ADV_ANALYZERS; ++i) {
        memset(&anas[i], 0, sizeof(anas[i]));
        anas[i].ctx = &c;
        anas[i].ok = 1;
    }
    for (i = 0u; i < ADV_WORKERS; ++i) {
        (void)pthread_create(&th_workers[i], NULL, adv_worker_main, &workers[i]);
    }
    for (k = 0; k < (int)ADV_IDEM_THREADS; ++k) {
        (void)pthread_create(&th_idems[k], NULL, adv_idem_main, &idems[k]);
    }
    for (k = 0; k < (int)ADV_RACE_THREADS; ++k) {
        (void)pthread_create(&th_races[k], NULL, adv_race_main, &races[k]);
    }
    for (k = 0; k < (int)ADV_ANALYZERS; ++k) {
        (void)pthread_create(&th_anas[k], NULL, adv_analyzer_main, &anas[k]);
    }
    for (i = 0u; i < ADV_WORKERS; ++i) {
        (void)pthread_join(th_workers[i], NULL);
    }
    for (k = 0; k < (int)ADV_IDEM_THREADS; ++k) {
        (void)pthread_join(th_idems[k], NULL);
    }
    for (k = 0; k < (int)ADV_RACE_THREADS; ++k) {
        (void)pthread_join(th_races[k], NULL);
    }
    for (k = 0; k < (int)ADV_ANALYZERS; ++k) {
        (void)pthread_join(th_anas[k], NULL);
    }

    for (i = 0u; i < ADV_WORKERS; ++i) {
        m3u_check(&t, workers[i].ok && workers[i].errs == 0,
                  "worker_thread_ok", "worker=%u errs=%d %s", i,
                  workers[i].errs, workers[i].first_err);
    }
    for (k = 0; k < (int)ADV_IDEM_THREADS; ++k) {
        m3u_check(&t, idems[k].ok && idems[k].errs == 0, "idem_thread_ok",
                  "thread=%d errs=%d %s", k, idems[k].errs,
                  idems[k].first_err);
    }
    m3u_check(&t, (races[0].won + races[1].won) == 1 &&
                    (races[0].dup + races[1].dup) == 1 &&
                    races[0].other == 0 && races[1].other == 0,
              "race_exactly_one_winner_one_duplicate",
              "won=%d/%d dup=%d/%d other=%d/%d", races[0].won, races[1].won,
              races[0].dup, races[1].dup, races[0].other, races[1].other);
    for (k = 0; k < (int)ADV_ANALYZERS; ++k) {
        m3u_check(&t, anas[k].ok && anas[k].errs == 0, "analyzer_thread_ok",
                  "thread=%d errs=%d %s", k, anas[k].errs, anas[k].first_err);
        ana_ok += (uint64_t)anas[k].successes;
        ana_units += anas[k].units_seen;
    }

    /* Final registry invariants. */
    err = m3u_stats(&e, &st);
    m3u_check(&t,
              err == LV_OK && st.units == 90u && st.realms == 1u &&
                  st.atomic_units == 90u && st.flow_units == 0u &&
                  st.registrations == 149u && st.duplicate_rejects == 1u &&
                  st.capacity_rejects == 0u && st.cycle_rejects == 0u &&
                  st.depth_rejects == 0u && st.root_rejects == 0u &&
                  st.atomic_entry_rejects == 0u && st.face_rejects == 0u &&
                  st.rule_rejects == 0u && st.reachable_rejects == 0u &&
                  st.target_rejects == 0u && st.analyses == ana_ok &&
                  st.analysis_units == ana_units && ana_ok == 50u &&
                  ana_units > 0u,
              "final_stats",
              "units=%u regs=%llu dup=%llu analyses=%llu/%llu aunits=%llu/%llu",
              st.units, (unsigned long long)st.registrations,
              (unsigned long long)st.duplicate_rejects,
              (unsigned long long)st.analyses, (unsigned long long)ana_ok,
              (unsigned long long)st.analysis_units,
              (unsigned long long)ana_units);

    /* All 90 units are enumerable, sorted, and consistent; targets unchanged.
     */
    err = m3u_list(&e, ADV_REALM, list, 128u, &n);
    m3u_check(&t, err == LV_OK && n == 90u, "final_list_90", "err=%s n=%zu",
              lvmps_err_name(err), n);
    if (n == 90u) {
        int sorted = 1;
        for (i = 1u; i < 90u; ++i) {
            int cid = strcmp(list[i - 1u].unit_id, list[i].unit_id);
            if (cid > 0 || (cid == 0 && list[i - 1u].unit_version > list[i].unit_version)) {
                sorted = 0;
            }
        }
        m3u_check(&t, sorted == 1, "final_list_sorted", "sorted=%d", sorted);
    }
    for (i = 0u; i < ADV_TARGETS; ++i) {
        char id[24];
        lv_unit_record r;
        (void)snprintf(id, sizeof(id), "tgt%u", i);
        err = m3u_get(&e, id, 1u, &r);
        if (err != LV_OK || r.content_hash != c.targets[i].content_hash ||
            r.layer != 0u || r.atomic != 1u) {
            m3u_check(&t, 0, "target_unchanged", "i=%u err=%s", i,
                      lvmps_err_name(err));
            break;
        }
    }
    m3u_check(&t, 1, "targets_unchanged", "ok");

    /* Race winner's content is the one stored under "race". */
    err = m3u_get(&e, "race", 1u, &got);
    m3u_check(&t, err == LV_OK &&
                    got.content_hash ==
                        (races[0].won ? races[0].model_hash
                                      : races[1].model_hash) &&
                    got.layer == 1u && got.reachable_count == 1u &&
                    got.reachable_hash == c.target_reach[0],
              "race_winner_content_stable",
              "err=%s hash=%llu win0=%d", lvmps_err_name(err),
              (unsigned long long)got.content_hash, races[0].won);

    /* Final full-realm analysis: 90 rows, 82 edges (80 workers + idem + race),
     * every non-target layer 1, max_layer 1. */
    err = m3u_analyze(&e, ADV_REALM, NULL, 0u, rows, ADV_ROWS, &rn, &report);
    m3u_check(&t, err == LV_OK && rn == 90u && report.unit_count == 90u &&
                    report.edge_count == 82u && report.max_layer == 1u &&
                    report.max_reachable == 1u && report.cycle_count == 0u &&
                    report.flags == LV_UNIT_ANALYSIS_FLAG_MASK &&
                    report.result == (uint32_t)LV_OK,
              "final_analyze",
              "err=%s rn=%zu uc=%llu ec=%llu ml=%llu mr=%llu",
              lvmps_err_name(err), rn,
              (unsigned long long)report.unit_count,
              (unsigned long long)report.edge_count,
              (unsigned long long)report.max_layer,
              (unsigned long long)report.max_reachable);

    m3u_stop(&e);
    return m3u_finish(&t);
}
