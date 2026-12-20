/* M2 adversarial test: snapshot import atomicity under tampering (rejected
 * imports leave registry, generation and views byte-identical) and concurrent
 * export while user types/checkers register (each export is a consistent,
 * canonical container; the final snapshot restores byte-identically). */
#include <sched.h>

#include "unit/m2_type_test_util.h"

#define ADV_TAG_NAME "advsnap"
#define ADV_TYPE_ID UINT64_C(0x4701)
#define ADV_TAG 0x4701u
#define ADV_CK_V1 UINT64_C(0x1212121212121212)
#define ADV_CK_V2 UINT64_C(0x3434343434343434)

#define CONC_N 10u
#define CONC_BASE_ID UINT64_C(0x4800)
#define CONC_BASE_TAG 0x4800u

typedef struct conc_arg {
    m1ty_env *e;
    int errors;
} conc_arg;

/* Export into a malloc'd buffer using the documented size-query protocol.
 * Under concurrent registrations the registry can legitimately grow between
 * the first size query and the copy call: export_snapshot then returns
 * LV_E_ARENA_FULL with out.len set to the new required size (type.h contract),
 * so the caller must grow and retry a bounded number of times. Each attempt
 * is a fresh, consistent snapshot; persistent errors and a missing/oversized
 * required length are returned unchanged (no assertion is retried/relaxed). */
static lv_err adv_export_retry(m1ty_env *e, uint8_t **out_buf,
                               size_t *out_len)
{
    lv_bytes_out out;
    uint32_t attempt;

    memset(&out, 0, sizeof(out));
    for (attempt = 0u; attempt < 32u; ++attempt) {
        lv_err err =
            e->ts->export_snapshot(e->ts->ctx, &out, NULL, &e->diag);
        if (err == LV_E_ARENA_FULL) {
            uint8_t *nb;
            if (out.len == 0u ||
                out.len > (size_t)LVMPS_TYPE_SNAPSHOT_MAX_BYTES) {
                free(out.buf);
                return err;
            }
            nb = (uint8_t *)malloc(out.len);
            if (nb == NULL) {
                free(out.buf);
                return LV_E_ARENA_FULL;
            }
            free(out.buf);
            out.buf = nb;
            out.cap = out.len;
            out.len = 0u;
            continue;
        }
        if (err != LV_OK) {
            free(out.buf);
            return err;
        }
        *out_buf = out.buf;
        *out_len = out.len;
        return LV_OK;
    }
    free(out.buf);
    return LV_E_ARENA_FULL;
}

static lv_err conc_check(void *ctx, const lv_checker_query *q, lv_verdict *out)
{
    (void)ctx;
    (void)q;
    return m1ty_make_verdict(out, LV_TRI_LEGAL, LV_REASON_NONE, LV_OK);
}

static void *conc_worker(void *p)
{
    conc_arg *a = (conc_arg *)p;
    uint32_t i;
    for (i = 0u; i < CONC_N; ++i) {
        uint8_t model[2048];
        size_t mlen = 0u;
        uint64_t mhash = 0u;
        lv_type_record rec;
        char name[32];
        lv_err err;
        (void)snprintf(name, sizeof(name), "c%u", i);
        err = m2ty_model(name, model, sizeof(model), &mlen, &mhash);
        if (err != LV_OK) {
            a->errors += 1;
            continue;
        }
        err = m2ty_add_versioned_pair(a->e, CONC_BASE_ID + (uint64_t)i,
                                      CONC_BASE_TAG + i, name, 1u,
                                      UINT64_C(0x1000) + (uint64_t)i, NULL,
                                      model, mlen, mhash, conc_check, NULL,
                                      &rec);
        if (err != LV_OK) {
            a->errors += 1;
        }
    }
    return NULL;
}

int main(void)
{
    m1ty_result tc;
    m1ty_env e1;
    m1ty_env e2;
    m1ty_env e3;
    m1ty_env e4;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record t1;
    lv_type_record t2;
    uint8_t *snap = NULL;
    size_t snap_len = 0u;
    uint8_t *base2 = NULL;
    size_t base2_len = 0u;
    uint8_t *mut = NULL;
    lv_err err;
    uint32_t i;

    memset(&tc, 0, sizeof(tc));
    memset(&e1, 0, sizeof(e1));
    memset(&e2, 0, sizeof(e2));
    memset(&e3, 0, sizeof(e3));
    memset(&e4, 0, sizeof(e4));
    memset(&t1, 0, sizeof(t1));
    memset(&t2, 0, sizeof(t2));

    /* ---------- A. tamper atomicity against a fresh target ---------- */
    err = m1ty_env_start(&e1, 1, 1);
    if (err == LV_OK) {
        err = m2ty_model(ADV_TAG_NAME, model, sizeof(model), &mlen, &mhash);
    }
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e1, ADV_TYPE_ID, ADV_TAG, ADV_TAG_NAME,
                                      1u, ADV_CK_V1, NULL, model, mlen, mhash,
                                      m1ty_check_legal, NULL, &t1);
    }
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e1, ADV_TYPE_ID, ADV_TAG, ADV_TAG_NAME,
                                      2u, ADV_CK_V2, NULL, model, mlen, mhash,
                                      m1ty_check_legal, NULL, &t2);
    }
    if (err == LV_OK) {
        err = m2ty_export(&e1, &snap, &snap_len, NULL);
    }
    m1ty_check(&tc, "source_ready", err == LV_OK && snap != NULL, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK || snap == NULL) {
        m1ty_env_stop(&e1);
        return m1ty_finish(&tc, "adv_m2_type_snapshot_atomicity");
    }
    err = m1ty_env_start(&e2, 1, 1);
    if (err == LV_OK) {
        lv_checker_record ck;
        char cid[96];
        (void)snprintf(cid, sizeof(cid), "user.m2ty.checker.%s.v1",
                       ADV_TAG_NAME);
        err = m2ty_register_checker(&e2, cid, 1u, ADV_TYPE_ID, 1u, ADV_CK_V1,
                                    m1ty_check_legal, NULL, &ck);
        if (err == LV_OK) {
            (void)snprintf(cid, sizeof(cid), "user.m2ty.checker.%s.v2",
                           ADV_TAG_NAME);
            err = m2ty_register_checker(&e2, cid, 2u, ADV_TYPE_ID, 2u,
                                        ADV_CK_V2, m1ty_check_legal, NULL, &ck);
        }
    }
    if (err == LV_OK) {
        err = m2ty_export(&e2, &base2, &base2_len, NULL);
    }
    m1ty_check(&tc, "target_ready", err == LV_OK && base2 != NULL, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK || base2 == NULL) {
        free(snap);
        m1ty_env_stop(&e2);
        m1ty_env_stop(&e1);
        return m1ty_finish(&tc, "adv_m2_type_snapshot_atomicity");
    }
    {
        lv_type_system_stats before;
        size_t pat_off;
        uint8_t pat[24];
        size_t name_off;
        size_t base_off;
        int all_ok = 1;

        memset(&before, 0, sizeof(before));
        before.struct_size = (uint32_t)sizeof(before);
        (void)e2.ts->stats(e2.ts->ctx, &before, &e2.diag);
        mut = (uint8_t *)malloc(snap_len + 8u);
        m2ty_put_u64le(pat, (uint64_t)LV_BASE_TYPE_MEMORY);
        m2ty_put_u64le(pat + 8, 1u);
        m2ty_put_u32le(pat + 16, (uint32_t)LV_TYPE_MEMBER_COMPONENT);
        m2ty_put_u32le(pat + 20, 0u);
        name_off = m2ty_find(snap, snap_len, "user.m2ty.type.", 15u, 64u);
        base_off = m2ty_find(snap, snap_len, "base.memory", 11u, 64u);
        pat_off = m2ty_find(snap, snap_len, pat, 24u, 64u);
        for (i = 0u; i < 7u; ++i) {
            lv_type_system_stats after;
            uint8_t *cur_b = NULL;
            size_t cur_len = 0u;
            lv_err ierr;
            int case_ok;
            memcpy(mut, snap, snap_len);
            switch (i) {
            case 0u: /* payload hash mismatch */
                mut[snap_len - 1u] ^= 0x04u;
                break;
            case 1u: /* record tamper with recomputed hashes */
                if (name_off == (size_t)-1) {
                    m1ty_check(&tc, "tamper_case_1", 0, "name offset missing");
                }
                mut[name_off + 16u] ^= 0x01u;
                m2ty_fix_snapshot_hashes(mut, snap_len);
                break;
            case 2u: /* base root tamper with recomputed hashes */
                if (base_off == (size_t)-1) {
                    m1ty_check(&tc, "tamper_case_2", 0, "base offset missing");
                }
                mut[base_off - 12u] ^= 0x01u;
                m2ty_fix_snapshot_hashes(mut, snap_len);
                break;
            case 3u: /* missing member -> closure */
                if (pat_off == (size_t)-1) {
                    m1ty_check(&tc, "tamper_case_3", 0, "member offset missing");
                }
                m2ty_put_u64le(mut + pat_off + 8u, 777u);
                m2ty_fix_snapshot_hashes(mut, snap_len);
                break;
            case 4u: /* self member -> root */
                if (pat_off == (size_t)-1) {
                    m1ty_check(&tc, "tamper_case_4", 0, "member offset missing");
                }
                m2ty_put_u64le(mut + pat_off, ADV_TYPE_ID);
                m2ty_fix_snapshot_hashes(mut, snap_len);
                break;
            case 5u: /* truncated */
                ierr = m2ty_import(&e2, mut, snap_len - 7u, 0u, NULL);
                case_ok = ierr != LV_OK;
                goto after_case;
            default: /* trailing byte */
                mut[snap_len] = 1u;
                ierr = m2ty_import(&e2, mut, snap_len + 1u, 0u, NULL);
                case_ok = ierr != LV_OK;
                goto after_case;
            }
            ierr = m2ty_import(&e2, mut, snap_len, 0u, NULL);
            case_ok = ierr != LV_OK;
after_case:
            memset(&after, 0, sizeof(after));
            after.struct_size = (uint32_t)sizeof(after);
            (void)e2.ts->stats(e2.ts->ctx, &after, &e2.diag);
            ierr = m2ty_export(&e2, &cur_b, &cur_len, NULL);
            case_ok = case_ok && ierr == LV_OK &&
                      after.type_count == before.type_count &&
                      after.checker_count == before.checker_count &&
                      cur_len == base2_len &&
                      memcmp(cur_b, base2, base2_len) == 0;
            if (!case_ok) {
                all_ok = 0;
                printf("FAIL tamper_case_%u: ierr=%s types=%u/%u len=%zu/%zu\n",
                       i, lvmps_err_name(ierr), after.type_count,
                       before.type_count, cur_len, base2_len);
            }
            free(cur_b);
        }
        /* Churn heap and verify the target is still pristine, then import
         * cleanly and compare the restored snapshot. */
        m2ty_churn(64, 8192u);
        err = m2ty_import(&e2, snap, snap_len, 0u, NULL);
        m1ty_check(&tc, "tamper_atomicity_all_rejected_then_clean_import",
                   all_ok && err == LV_OK, "all_ok=%d err=%s", all_ok,
                   lvmps_err_name(err));
        if (err == LV_OK) {
            uint8_t *b2 = NULL;
            size_t b2len = 0u;
            m2ty_churn(64, 8192u);
            err = m2ty_export(&e2, &b2, &b2len, NULL);
            m1ty_check(&tc, "clean_import_reexport_identical",
                       err == LV_OK && b2len == snap_len &&
                           memcmp(b2, snap, snap_len) == 0,
                       "err=%s len=%zu/%zu", lvmps_err_name(err), b2len,
                       snap_len);
            free(b2);
        }
        free(mut);
    }
    m1ty_env_stop(&e2);
    m1ty_env_stop(&e1);
    free(snap);
    free(base2);

    /* ---------- B. concurrent export during registration ---------- */
    err = m1ty_env_start(&e3, 1, 1);
    m1ty_check(&tc, "e3_start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        conc_arg arg;
        pthread_t th;
        int all_valid = 1;
        int seen_counts = 0;
        uint32_t max_views = 0u;
        uint8_t *last = NULL;
        size_t last_len = 0u;
        uint32_t exports = 0u;

        memset(&arg, 0, sizeof(arg));
        arg.e = &e3;
        if (pthread_create(&th, NULL, conc_worker, &arg) != 0) {
            m1ty_check(&tc, "conc_thread_started", 0, "pthread_create failed");
        } else {
            for (i = 0u; i < 60u; ++i) {
                uint8_t *b = NULL;
                size_t bl = 0u;
                lv_err ee = adv_export_retry(&e3, &b, &bl);
                if (ee != LV_OK || !m2ty_verify_container(b, bl)) {
                    all_valid = 0;
                } else {
                    uint32_t ck = m2ty_get_u32le(b + 32);
                    uint32_t ty = m2ty_get_u32le(b + 36);
                    if (ck < 11u || ty < 11u || ty > 11u + CONC_N ||
                        ck > 11u + CONC_N || ck < ty || ck > ty + 1u) {
                        all_valid = 0;
                    } else {
                        seen_counts = 1;
                    }
                }
                free(last);
                last = b;
                last_len = bl;
                exports += 1u;
                (void)sched_yield();
            }
            (void)pthread_join(th, NULL);
            (void)max_views;
            m1ty_check(&tc, "concurrent_exports_consistent_and_valid",
                       all_valid && seen_counts && arg.errors == 0 &&
                           exports == 60u && last != NULL,
                       "valid=%d seen=%d errors=%d exports=%u", all_valid,
                       seen_counts, arg.errors, exports);
            /* Final snapshot after all registrations; fresh env re-registers
             * checkers and restores byte-identically. */
            err = m2ty_export(&e3, &last, &last_len, NULL);
            free(last);
            last = NULL;
            err = m2ty_export(&e3, &last, &last_len, NULL);
            m1ty_check(&tc, "final_export_ready",
                       err == LV_OK && last != NULL &&
                           m2ty_verify_container(last, last_len),
                       "err=%s", lvmps_err_name(err));
            if (err == LV_OK && last != NULL) {
                lv_type_snapshot_import_result res;
                err = m1ty_env_start(&e4, 1, 1);
                if (err == LV_OK) {
                    for (i = 0u; i < CONC_N; ++i) {
                        char cid[96];
                        lv_checker_record ck;
                        char nm[32];
                        (void)snprintf(nm, sizeof(nm), "c%u", i);
                        (void)snprintf(cid, sizeof(cid),
                                       "user.m2ty.checker.%s.v1", nm);
                        err = m2ty_register_checker(
                            &e4, cid, 1u, CONC_BASE_ID + (uint64_t)i, 1u,
                            UINT64_C(0x1000) + (uint64_t)i, conc_check, NULL,
                            &ck);
                        if (err != LV_OK) {
                            break;
                        }
                    }
                }
                memset(&res, 0, sizeof(res));
                res.struct_size = (uint32_t)sizeof(res);
                if (err == LV_OK) {
                    err = m2ty_import(&e4, last, last_len, 0u, &res);
                }
                m1ty_check(&tc, "concurrent_final_snapshot_restores",
                           err == LV_OK && res.matched_types == 11u &&
                               res.appended_types == CONC_N &&
                               res.new_current_types == CONC_N &&
                               res.verified_checkers == 11u + CONC_N,
                           "err=%s matched=%u appended=%u new=%u", 
                           lvmps_err_name(err), res.matched_types,
                           res.appended_types, res.new_current_types);
                if (err == LV_OK) {
                    uint8_t *b4 = NULL;
                    size_t b4len = 0u;
                    m2ty_churn(64, 8192u);
                    err = m2ty_export(&e4, &b4, &b4len, NULL);
                    m1ty_check(&tc, "concurrent_snapshot_reexport_identical",
                               err == LV_OK && b4len == last_len &&
                                   memcmp(b4, last, last_len) == 0,
                               "err=%s len=%zu/%zu", lvmps_err_name(err),
                               b4len, last_len);
                    free(b4);
                }
                m1ty_env_stop(&e4);
            }
            free(last);
        }
    } else {
        m1ty_env_stop(&e3);
    }

    return m1ty_finish(&tc, "adv_m2_type_snapshot_atomicity");
}
