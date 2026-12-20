/* M10 WP-09 adversarial test: first-difference helper exhaustiveness,
 * hash-valid anchor mutation sweeps, tamper rejection atomicity and
 * concurrent compare_snapshot during governed derived registrations.
 * Exit 0 = no counterexample found. */
#include "unit/m10_type_test_util.h"

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <time.h>

#define ADV_MAX_LEN 64u
#define ADV_THREADS 4
#define ADV_READER_LOOPS 2000
#define ADV_WRITES 8

static uint64_t ref_fnv1a64(const uint8_t *p, size_t n)
{
    uint64_t h = UINT64_C(14695981039346656037);
    size_t i;
    for (i = 0u; i < n; ++i) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static size_t ref_first_diff(const uint8_t *a, size_t alen,
                             const uint8_t *b, size_t blen, uint32_t *kind)
{
    size_t n = alen < blen ? alen : blen;
    size_t i = 0u;
    while (i < n && a[i] == b[i]) {
        i += 1u;
    }
    if (i == alen && i == blen) {
        *kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL;
        return 0u;
    }
    if (i < n) {
        *kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT;
        return i;
    }
    *kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_LENGTH;
    return n;
}

static uint64_t rng_next(uint64_t *s)
{
    uint64_t x = *s;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *s = x;
    return x;
}

static int adv_pure_helper(void)
{
    uint64_t seed = UINT64_C(0x9E3779B97F4A7C15);
    uint32_t la;
    uint32_t lb;
    for (la = 0u; la <= 40u; ++la) {
        for (lb = 0u; lb <= 40u; ++lb) {
            uint8_t a[ADV_MAX_LEN];
            uint8_t b[ADV_MAX_LEN];
            uint64_t pre = UINT64_C(0x1122334455667788);
            uint64_t post = UINT64_C(0x8877665544332211);
            struct {
                uint64_t pre;
                lv_type_snapshot_diff d;
                uint64_t post;
            } guard;
            uint32_t want_kind = 0u;
            size_t want_off = ref_first_diff(a, la, b, lb, &want_kind);
            uint64_t want_prefix;
            uint32_t i;
            lv_err err;
            for (i = 0u; i < la; ++i) {
                a[i] = (uint8_t)(rng_next(&seed) & 0xFFu);
            }
            for (i = 0u; i < lb; ++i) {
                b[i] = a[i < la ? i : 0u];
            }
            if (lb > la) {
                b[la] = (uint8_t)(rng_next(&seed) & 0xFFu);
            }
            /* Force occasional exact equality and early/late differences. */
            if ((la % 7u) == 0u && la == lb) {
                memcpy(b, a, la);
            } else if (la > 2u && lb > la) {
                b[la - 1u] ^= 0x80u;
            }
            want_off = ref_first_diff(a, la, b, lb, &want_kind);
            want_prefix = want_kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL
                              ? (uint64_t)la
                              : (uint64_t)want_off;
            memset(&guard, 0, sizeof(guard));
            guard.pre = pre;
            guard.post = post;
            guard.d.struct_size = (uint32_t)sizeof(guard.d);
            guard.d.flags = 0u;
            err = lvmps_type_snapshot_first_diff(a, la, b, lb, &guard.d);
            if (err != LV_OK || guard.pre != pre || guard.post != post ||
                guard.d.struct_size != (uint32_t)sizeof(guard.d) ||
                guard.d.flags != 0u ||
                guard.d.kind != want_kind ||
                guard.d.first_diff_offset != (uint64_t)want_off ||
                guard.d.common_prefix != want_prefix ||
                guard.d.anchor_len != la || guard.d.current_len != lb ||
                guard.d.anchor_hash != ref_fnv1a64(a, la) ||
                guard.d.current_hash != ref_fnv1a64(b, lb) ||
                guard.d.equal != (want_kind ==
                                      (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL
                                  ? 1u : 0u) ||
                guard.d.anchor_snapshot_hash != 0u ||
                guard.d.current_snapshot_hash != 0u ||
                guard.d.reserved != 0u) {
                printf("FAIL pure la=%u lb=%u err=%s kind=%u off=%llu\n",
                       la, lb, lvmps_err_name(err), guard.d.kind,
                       (unsigned long long)guard.d.first_diff_offset);
                return 0;
            }
        }
    }
    return 1;
}

typedef struct adv_reader {
    m1ty_env *e;
    const uint8_t *anchor;
    size_t alen;
    uint64_t anchor_hash;
    atomic_int *ready;
    atomic_int errors;
    atomic_int equal_seen;
    atomic_int diff_seen;
} adv_reader;

static void *adv_reader_main(void *p)
{
    adv_reader *r = (adv_reader *)p;
    uint32_t i;
    atomic_fetch_add(r->ready, 1);
    for (i = 0u; i < (uint32_t)ADV_READER_LOOPS; ++i) {
        lv_type_snapshot_diff d;
        lv_diag diag;
        lv_err err;
        memset(&d, 0, sizeof(d));
        d.struct_size = (uint32_t)sizeof(d);
        lvmps_diag_clear(&diag);
        err = r->e->ts->compare_snapshot(r->e->ts->ctx,
                                         (lv_bytes_in){r->anchor, r->alen},
                                         &d, &diag);
        if (err != LV_OK || d.struct_size != (uint32_t)sizeof(d) ||
            d.anchor_len != r->alen || d.anchor_hash != r->anchor_hash ||
            d.current_hash == 0u || (d.equal != 0u && d.equal != 1u) ||
            (d.equal != 0u ? (d.first_diff_offset != 0u ||
                              d.common_prefix != d.anchor_len)
                           : d.first_diff_offset != d.common_prefix)) {
            atomic_fetch_add(&r->errors, 1);
            break;
        }
        if (d.equal != 0u) {
            if (d.kind != (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL ||
                d.first_diff_offset != 0u || d.current_len != r->alen ||
                d.current_hash != r->anchor_hash ||
                d.current_snapshot_hash != d.anchor_snapshot_hash) {
                atomic_fetch_add(&r->errors, 1);
                break;
            }
            atomic_fetch_add(&r->equal_seen, 1);
        } else {
            size_t minlen = r->alen < d.current_len ? r->alen
                                                    : (size_t)d.current_len;
            if ((d.kind != (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                 d.kind != (uint32_t)LV_TYPE_SNAPSHOT_DIFF_LENGTH) ||
                d.first_diff_offset > (uint64_t)minlen ||
                (d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                 d.first_diff_offset >= (uint64_t)minlen) ||
                (d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_LENGTH &&
                 (d.first_diff_offset != (uint64_t)minlen ||
                  d.current_len == r->alen))) {
                atomic_fetch_add(&r->errors, 1);
                break;
            }
            atomic_fetch_add(&r->diff_seen, 1);
        }
    }
    return NULL;
}

int main(void)
{
    m1ty_env e;
    m1ty_result tc;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record parent;
    uint8_t *a = NULL;
    size_t alen = 0u;
    lv_type_snapshot_info ainfo;
    lv_type_system_stats before;
    lv_type_system_stats after;
    lv_err err;

    memset(&tc, 0, sizeof(tc));
    memset(&e, 0, sizeof(e));
    memset(&parent, 0, sizeof(parent));
    memset(&ainfo, 0, sizeof(ainfo));
    err = m1ty_env_start(&e, 1, 1);
    m1ty_check(&tc, "adv_fixture_start", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "adv_m10_type_snapshot_diff");
    }
    err = m2ty_model("advdiff", model, sizeof(model), &mlen, &mhash);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e, UINT64_C(0x5401), 0x5401u,
                                      "advdiff", 1u, UINT64_C(0x6666), NULL,
                                      model, mlen, mhash, m1ty_check_legal,
                                      NULL, &parent);
    }
    if (err == LV_OK) {
        err = m2ty_export(&e, &a, &alen, &ainfo);
    }
    m1ty_check(&tc, "adv_anchor_ready",
               err == LV_OK && a != NULL && alen > 128u &&
                   m2ty_verify_container(a, alen) == 1,
               "err=%s len=%zu", lvmps_err_name(err), alen);
    if (err != LV_OK || a == NULL) {
        free(a);
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "adv_m10_type_snapshot_diff");
    }

    m1ty_check(&tc, "pure_helper_exhaustive", adv_pure_helper() == 1,
               "counterexample in pure helper");

    /* Hash-valid mutations: first difference is the earliest mutated byte. */
    {
        uint8_t *mut = (uint8_t *)malloc(alen);
        uint32_t i;
        int ok = mut != NULL;
        for (i = 24u; ok && i < 32u; ++i) {
            lv_type_snapshot_diff d;
            memcpy(mut, a, alen);
            mut[i] ^= 0x5Au;
            m2ty_fix_snapshot_hashes(mut, alen);
            memset(&d, 0, sizeof(d));
            d.struct_size = (uint32_t)sizeof(d);
            err = e.ts->compare_snapshot(e.ts->ctx,
                                         (lv_bytes_in){mut, alen}, &d,
                                         &e.diag);
            if (err != LV_OK || d.equal != 0u ||
                d.kind != (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT ||
                d.first_diff_offset != i || d.common_prefix != i ||
                d.anchor_snapshot_hash != m2ty_get_u64le(mut + 56)) {
                printf("FAIL generation byte %u: err=%s off=%llu\n", i,
                       lvmps_err_name(err),
                       (unsigned long long)d.first_diff_offset);
                ok = 0;
            }
        }
        for (i = 0u; ok && i < 4u; ++i) {
            size_t offs[4];
            lv_type_snapshot_diff d;
            offs[0] = 64u;
            offs[1] = 65u;
            offs[2] = alen / 2u;
            offs[3] = alen - 1u;
            memcpy(mut, a, alen);
            mut[offs[i]] ^= 0x01u;
            m2ty_fix_snapshot_hashes(mut, alen);
            memset(&d, 0, sizeof(d));
            d.struct_size = (uint32_t)sizeof(d);
            err = e.ts->compare_snapshot(e.ts->ctx,
                                         (lv_bytes_in){mut, alen}, &d,
                                         &e.diag);
            /* Re-fixing hashes changes the header hash fields at 48..63,
             * which are the earliest differing bytes vs the current A. */
            if (err != LV_OK || d.equal != 0u || d.first_diff_offset != 48u ||
                d.common_prefix != 48u ||
                d.anchor_hash != ref_fnv1a64(mut, alen) ||
                d.current_hash != ref_fnv1a64(a, alen)) {
                printf("FAIL payload mutation %u: err=%s off=%llu\n", i,
                       lvmps_err_name(err),
                       (unsigned long long)d.first_diff_offset);
                ok = 0;
            }
            m10ty_stats(&e, &before);
            if (m10ty_export_equal(&e, a, alen) != 1) {
                printf("FAIL compare mutated registry\n");
                ok = 0;
            }
            (void)before;
        }
        /* Multi-byte mutation: earliest changed byte wins. */
        if (ok) {
            lv_type_snapshot_diff d;
            memcpy(mut, a, alen);
            mut[26] ^= 0x11u;
            mut[alen - 1u] ^= 0x22u;
            m2ty_fix_snapshot_hashes(mut, alen);
            memset(&d, 0, sizeof(d));
            d.struct_size = (uint32_t)sizeof(d);
            err = e.ts->compare_snapshot(e.ts->ctx,
                                         (lv_bytes_in){mut, alen}, &d,
                                         &e.diag);
            if (err != LV_OK || d.first_diff_offset != 26u) {
                printf("FAIL multi mutation off=%llu\n",
                       (unsigned long long)d.first_diff_offset);
                ok = 0;
            }
        }
        m1ty_check(&tc, "hash_valid_mutation_sweep", ok == 1,
                   "mutation sweep counterexample");
        free(mut);
    }

    /* Tampered anchors without hash repair are rejected, zero state change. */
    {
        uint8_t *mut = (uint8_t *)malloc(alen);
        size_t offs[5];
        uint32_t i;
        int ok = mut != NULL;
        offs[0] = 0u;
        offs[1] = 20u;
        offs[2] = 36u;
        offs[3] = 48u;
        offs[4] = alen - 1u;
        for (i = 0u; ok && i < 5u; ++i) {
            lv_type_snapshot_diff d;
            memcpy(mut, a, alen);
            mut[offs[i]] ^= 0x01u;
            memset(&d, 0, sizeof(d));
            d.struct_size = (uint32_t)sizeof(d);
            m10ty_stats(&e, &before);
            err = e.ts->compare_snapshot(e.ts->ctx,
                                         (lv_bytes_in){mut, alen}, &d,
                                         &e.diag);
            m10ty_stats(&e, &after);
            if (err != LV_E_TYPE_MISMATCH ||
                memcmp(&before, &after, sizeof(before)) != 0 ||
                m10ty_export_equal(&e, a, alen) != 1) {
                printf("FAIL tamper offset %zu err=%s\n", offs[i],
                       lvmps_err_name(err));
                ok = 0;
            }
        }
        m1ty_check(&tc, "tampered_anchor_rejected_readonly", ok == 1,
                   "tamper probe counterexample");
        free(mut);
    }

    /* Concurrent compare_snapshot while governed derived types register. */
    {
        pthread_t th[ADV_THREADS];
        adv_reader rd[ADV_THREADS];
        atomic_int ready;
        uint32_t i;
        uint32_t j;
        int ok = 1;
        uint8_t *final = NULL;
        size_t final_len = 0u;
        lv_type_snapshot_info finfo;
        atomic_init(&ready, 0);
        memset(rd, 0, sizeof(rd));
        memset(&finfo, 0, sizeof(finfo));
        for (i = 0u; i < (uint32_t)ADV_THREADS; ++i) {
            rd[i].e = &e;
            rd[i].anchor = a;
            rd[i].alen = alen;
            rd[i].anchor_hash = ref_fnv1a64(a, alen);
            rd[i].ready = &ready;
            atomic_init(&rd[i].errors, 0);
            atomic_init(&rd[i].equal_seen, 0);
            atomic_init(&rd[i].diff_seen, 0);
            if (pthread_create(&th[i], NULL, adv_reader_main, &rd[i]) != 0) {
                ok = 0;
            }
        }
        while (atomic_load(&ready) < ADV_THREADS) {
            sched_yield();
        }
        {
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 30000000L;
            nanosleep(&ts, NULL);
        }
        for (i = 0u; ok && i < (uint32_t)ADV_WRITES; ++i) {
            m10ty_derived_args da;
            lv_type_derived_registration dr;
            lv_type_record rec;
            char name[64];
            char summary[64];
            memset(&rec, 0, sizeof(rec));
            memset(&da, 0, sizeof(da));
            (void)snprintf(name, sizeof(name),
                           "user.m10.type.adv.derived%u", i);
            (void)snprintf(summary, sizeof(summary),
                           "adv concurrent derived %u", i);
            da.parent_id = UINT64_C(0x5401);
            da.parent_version = 1u;
            da.type_id = UINT64_C(0x5410) + (uint64_t)i;
            da.type_version = 1u;
            da.tag = 0x5410u + i;
            da.inherit = 1u;
            da.name = name;
            da.summary = summary;
            da.member_id = (uint64_t)LV_BASE_TYPE_MEMORY;
            da.member_version = 1u;
            m10ty_fill_derived(&dr, &da);
            err = e.ts->register_derived_type(e.ts->ctx, &dr, &rec, &e.diag);
            if (err != LV_OK || rec.content_hash == 0u) {
                printf("FAIL concurrent derived %u err=%s\n", i,
                       lvmps_err_name(err));
                ok = 0;
            }
        }
        for (i = 0u; i < (uint32_t)ADV_THREADS; ++i) {
            if (pthread_join(th[i], NULL) == 0) {
                if (atomic_load(&rd[i].errors) != 0u) {
                    printf("FAIL reader %u errors=%d\n", i,
                           atomic_load(&rd[i].errors));
                    ok = 0;
                }
                if (atomic_load(&rd[i].diff_seen) == 0) {
                    printf("FAIL reader %u saw no changed state\n", i);
                    ok = 0;
                }
                if (i == 0u && atomic_load(&rd[i].equal_seen) == 0) {
                    printf("FAIL reader %u saw no pre-change equal state\n", i);
                    ok = 0;
                }
            } else {
                ok = 0;
            }
        }
        /* Final state is canonical and still differs first at generation. */
        for (j = 0u; ok && j < 1u; ++j) {
            err = m2ty_export(&e, &final, &final_len, &finfo);
            if (err != LV_OK || final == NULL ||
                m2ty_verify_container(final, final_len) != 1 ||
                finfo.generation != ainfo.generation + ADV_WRITES) {
                printf("FAIL final export err=%s gen=%llu\n",
                       lvmps_err_name(err),
                       (unsigned long long)finfo.generation);
                ok = 0;
                break;
            }
            {
                lv_type_snapshot_diff d;
                memset(&d, 0, sizeof(d));
                d.struct_size = (uint32_t)sizeof(d);
                err = e.ts->compare_snapshot(e.ts->ctx,
                                             (lv_bytes_in){a, alen}, &d,
                                             &e.diag);
                if (err != LV_OK || d.equal != 0u ||
                    d.first_diff_offset != 24u ||
                    d.current_snapshot_hash != finfo.snapshot_hash) {
                    printf("FAIL final compare err=%s off=%llu\n",
                           lvmps_err_name(err),
                           (unsigned long long)d.first_diff_offset);
                    ok = 0;
                }
            }
        }
        free(final);
        m1ty_check(&tc, "concurrent_compare_during_derived_registration",
                   ok == 1, "concurrency counterexample");
    }

    free(a);
    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "adv_m10_type_snapshot_diff");
}
