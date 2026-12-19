/* M0.A1 adversarial: judge fail-closed invariant search.
 *
 * Enumerates adversarial decider behaviours (every combination of verdict,
 * status and return code, including invalid verdicts and LEGAL-on-error,
 * plus a decider that never fills the envelope), checks the fail-closed
 * invariants for each, scans malformed requests, exercises reentrant
 * bind/unbind/decide and races concurrent decide against bind/unbind.
 * Exit 0 = no counterexample.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/judge.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static _Alignas(LVMPS_ARENA_ALIGNMENT) unsigned char g_storage[65536];
static unsigned failures = 0;
static const uint8_t g_ev[2] = {0x42, 0x43};

#define CHECK(cond, ...)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", __FILE__, __LINE__);   \
            fprintf(stderr, __VA_ARGS__);                                    \
            fputc('\n', stderr);                                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

typedef struct adv_ctx {
    uint32_t set_verdict;
    lv_err set_status;
    lv_reason set_reason;
    lv_err ret_rc;
    int touch;
    atomic_uint calls;
    lv_judge *judge;
    int reentrant;
    lv_err unbind_rc;
    lv_err bind_rc;
    lv_err recursive_rc;
    lv_tri recursive_verdict;
} adv_ctx;

static lv_err adv_cb(void *opaque, const lv_judge_request *request,
                     lv_verdict *out)
{
    adv_ctx *ctx = (adv_ctx *)opaque;

    atomic_fetch_add(&ctx->calls, 1);
    if (ctx->reentrant != 0) {
        lv_diag diag;
        lv_verdict inner;
        lv_judge_request inner_request = *request;
        lv_decider other;

        memset(&other, 0, sizeof(other));
        ctx->unbind_rc = lvmps_judge_unbind(ctx->judge, request->judge_kind,
                                            &diag);
        other.api_version = LVMPS_DECIDER_API_VERSION;
        other.judge_kind = (request->judge_kind == LV_JUDGE_TYPE)
                               ? LV_JUDGE_CONSTRAINT
                               : LV_JUDGE_TYPE;
        other.id = "adv.reentrant.other";
        other.id_hash = lvmps_fnv1a64(other.id, strlen(other.id));
        other.decide = adv_cb;
        other.ctx = ctx;
        ctx->bind_rc = lvmps_judge_bind(ctx->judge, &other, &diag);
        memset(&inner, 0xEE, sizeof(inner));
        ctx->recursive_rc = lvmps_judge_decide(ctx->judge, &inner_request,
                                               &inner, &diag);
        ctx->recursive_verdict = inner.verdict;
    }
    if (ctx->touch == 0) {
        return ctx->ret_rc;
    }
    out->verdict = (lv_tri)ctx->set_verdict;
    out->status = ctx->set_status;
    out->reason = ctx->set_reason;
    out->evidence.kind = LV_EVIDENCE_CIC;
    out->evidence.data = g_ev;
    out->evidence.len = sizeof(g_ev);
    out->evidence.digest = lvmps_fnv1a64(g_ev, sizeof(g_ev));
    out->diag.status = ctx->set_status;
    out->diag.reason = ctx->set_reason;
    out->diag.component = "adv.decider";
    out->diag.component_version = 5u;
    out->diag.detail = "adversarial";
    return ctx->ret_rc;
}

static lv_decider make_decider(const char *id, lv_err (*fn)(void *,
                                                            const lv_judge_request *,
                                                            lv_verdict *),
                               void *ctx)
{
    lv_decider d;
    memset(&d, 0, sizeof(d));
    d.api_version = LVMPS_DECIDER_API_VERSION;
    d.judge_kind = LV_JUDGE_TYPE;
    d.version = 1u;
    d.id = id;
    d.id_hash = lvmps_fnv1a64(id, strlen(id));
    d.decide = fn;
    d.ctx = ctx;
    return d;
}

static lv_judge_request make_request(void)
{
    lv_judge_request r;
    memset(&r, 0, sizeof(r));
    r.judge_kind = LV_JUDGE_TYPE;
    r.mode = LV_MODE_RESTRICTED;
    r.view_codec = 1u;
    r.facts_codec = 1u;
    r.view.ptr = (const uint8_t *)"v";
    r.view.len = 1u;
    r.facts.ptr = (const uint8_t *)"f";
    r.facts.len = 1u;
    r.budget.steps = 5u;
    r.budget.bytes = 32u;
    r.budget.depth = 1u;
    r.op.issuance_domain = 1u;
    r.op.boot_generation = 1u;
    r.op.sequence = 1u;
    r.subject.realm = 1u;
    r.subject.instance = 1u;
    r.subject.generation = 1u;
    return r;
}

static lv_judge *fresh_judge(void)
{
    lv_arena *arena = NULL;
    lv_judge *judge = NULL;

    memset(g_storage, 0, sizeof(g_storage));
    if (lvmps_arena_create(g_storage, sizeof(g_storage), &arena) != LV_OK) {
        return NULL;
    }
    if (lvmps_judge_create(arena, &judge) != LV_OK) {
        return NULL;
    }
    return judge;
}

static int verdict_valid(uint32_t v)
{
    return v == (uint32_t)LV_TRI_LEGAL || v == (uint32_t)LV_TRI_PROBLEM ||
           v == (uint32_t)LV_TRI_UNDECIDABLE;
}

static void test_decider_matrix(void)
{
    static const uint32_t verdicts[] = {
        (uint32_t)LV_TRI_LEGAL, (uint32_t)LV_TRI_PROBLEM,
        (uint32_t)LV_TRI_UNDECIDABLE, 3u, 7u, 255u};
    static const lv_err statuses[] = {LV_OK, LV_E_INTERNAL, LV_E_UNJUDGED,
                                      LV_E_OUT_OF_SCOPE};
    static const lv_err rcs[] = {LV_OK, LV_E_INTERNAL, LV_E_UNJUDGED};
    lv_judge *judge = fresh_judge();
    lv_judge_request request = make_request();
    adv_ctx ctx;
    unsigned v;
    unsigned s;
    unsigned r;

    CHECK(judge != NULL, "judge create");
    if (judge == NULL) {
        return;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.judge = judge;

    for (v = 0; v < sizeof(verdicts) / sizeof(verdicts[0]); ++v) {
        for (s = 0; s < sizeof(statuses) / sizeof(statuses[0]); ++s) {
            for (r = 0; r < sizeof(rcs) / sizeof(rcs[0]); ++r) {
                lv_decider d;
                lv_verdict out;
                lv_diag diag;
                lv_err rc;
                lv_err expect_ret;
                lv_tri expect_verdict;
                lv_reason expect_reason;
                lv_reason set_reason;
                const char *tag = "matrix";

                if (verdicts[v] == (uint32_t)LV_TRI_PROBLEM) {
                    set_reason = LV_REASON_OUT_OF_SCOPE;
                } else if (verdicts[v] == (uint32_t)LV_TRI_UNDECIDABLE) {
                    set_reason = LV_REASON_UNDECIDABLE;
                } else {
                    set_reason = LV_REASON_NONE;
                }
                memset(&ctx, 0, sizeof(ctx));
                atomic_init(&ctx.calls, 0);
                ctx.judge = judge;
                ctx.set_verdict = verdicts[v];
                ctx.set_status = statuses[s];
                ctx.set_reason = set_reason;
                ctx.ret_rc = rcs[r];
                ctx.touch = 1;

                d = make_decider("adv.matrix", adv_cb, &ctx);
                {
                    lv_diag bd;
                    lv_err brc = lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &bd);
                    if (brc != LV_OK && brc != LV_E_STALE_HANDLE) {
                        CHECK(0, "unexpected unbind rc=%u", brc);
                    }
                }
                rc = lvmps_judge_bind(judge, &d, &diag);
                CHECK(rc == LV_OK, "%s bind failed rc=%u", tag, rc);
                if (rc != LV_OK) {
                    continue;
                }

                /* Expected outcome by the fail-closed contract:
                 *   - decider return code error -> propagated;
                 *   - else out->status error -> propagated;
                 *   - else invalid verdict -> E_UNJUDGED;
                 *   - error paths force UNDECIDABLE and never LEGAL;
                 *   - reason: decider-provided non-NONE reason is preserved,
                 *     otherwise a judge fallback is filled per error class. */
                expect_ret = LV_OK;
                expect_verdict = (lv_tri)verdicts[v];
                expect_reason = set_reason;
                if (rcs[r] != LV_OK) {
                    expect_ret = rcs[r];
                } else if (statuses[s] != LV_OK) {
                    expect_ret = statuses[s];
                } else if (!verdict_valid(verdicts[v])) {
                    expect_ret = LV_E_UNJUDGED;
                }
                if (expect_ret != LV_OK) {
                    lv_reason fallback;
                    expect_verdict = LV_TRI_UNDECIDABLE;
                    if (rcs[r] != LV_OK) {
                        if (rcs[r] == LV_E_UNJUDGED) {
                            fallback = LV_REASON_UNDECIDABLE;
                        } else if (rcs[r] == LV_E_OUT_OF_SCOPE) {
                            fallback = LV_REASON_OUT_OF_SCOPE;
                        } else {
                            fallback = LV_REASON_CHECKER_FAILED;
                        }
                    } else if (statuses[s] != LV_OK) {
                        if (statuses[s] == LV_E_UNJUDGED) {
                            fallback = LV_REASON_UNDECIDABLE;
                        } else if (statuses[s] == LV_E_OUT_OF_SCOPE) {
                            fallback = LV_REASON_OUT_OF_SCOPE;
                        } else {
                            fallback = LV_REASON_CHECKER_FAILED;
                        }
                    } else {
                        fallback = LV_REASON_CHECKER_FAILED;
                    }
                    if (expect_reason == LV_REASON_NONE) {
                        expect_reason = fallback;
                    }
                }

                memset(&out, 0xEE, sizeof(out));
                memset(&diag, 0xEE, sizeof(diag));
                rc = lvmps_judge_decide(judge, &request, &out, &diag);
                CHECK(rc == expect_ret,
                      "v=%u s=%u r=%u rc=%u expect=%u", verdicts[v], statuses[s],
                      rcs[r], rc, expect_ret);
                CHECK(out.verdict == expect_verdict,
                      "v=%u s=%u r=%u out.verdict=%d expect=%d", verdicts[v],
                      statuses[s], rcs[r], (int)out.verdict,
                      (int)expect_verdict);
                CHECK(out.status == expect_ret,
                      "v=%u s=%u r=%u out.status=%u expect=%u", verdicts[v],
                      statuses[s], rcs[r], out.status, expect_ret);
                CHECK(out.reason == expect_reason,
                      "v=%u s=%u r=%u out.reason=%u expect=%u", verdicts[v],
                      statuses[s], rcs[r], out.reason, expect_reason);
                CHECK(diag.status == expect_ret,
                      "v=%u s=%u r=%u diag.status=%u expect=%u", verdicts[v],
                      statuses[s], rcs[r], diag.status, expect_ret);
                if (expect_ret != LV_OK) {
                    CHECK(diag.reason == expect_reason &&
                              diag.reason != LV_REASON_NONE,
                          "v=%u s=%u r=%u diag.reason=%u expect=%u", verdicts[v],
                          statuses[s], rcs[r], diag.reason, expect_reason);
                } else {
                    CHECK(diag.reason == set_reason,
                          "v=%u s=%u r=%u success diag.reason=%u expect=%u",
                          verdicts[v], statuses[s], rcs[r], diag.reason,
                          set_reason);
                }
                CHECK(diag.component != NULL,
                      "v=%u s=%u r=%u diag.component is NULL", verdicts[v],
                      statuses[s], rcs[r]);
                CHECK(out.diag.component != NULL &&
                          strcmp(out.diag.component, "adv.decider") == 0,
                      "v=%u s=%u r=%u decider component lost", verdicts[v],
                      statuses[s], rcs[r]);
                CHECK(atomic_load(&ctx.calls) == 1u,
                      "v=%u s=%u r=%u callback calls=%u", verdicts[v], statuses[s],
                      rcs[r], atomic_load(&ctx.calls));

                /* Never LEGAL on any error path. */
                if (rc != LV_OK) {
                    CHECK(out.verdict != LV_TRI_LEGAL,
                          "v=%u s=%u r=%u error returned LEGAL", verdicts[v],
                          statuses[s], rcs[r]);
                }
                if (rc == LV_OK) {
                    CHECK(verdict_valid((uint32_t)out.verdict),
                          "v=%u s=%u r=%u LV_OK with invalid verdict", verdicts[v],
                          statuses[s], rcs[r]);
                } else {
                    CHECK(out.verdict == LV_TRI_UNDECIDABLE,
                          "v=%u s=%u r=%u error not UNDECIDABLE", verdicts[v],
                          statuses[s], rcs[r]);
                }
                /* Evidence is preserved on valid pass-through. */
                if (rc == LV_OK &&
                    (verdicts[v] == (uint32_t)LV_TRI_LEGAL ||
                     verdicts[v] == (uint32_t)LV_TRI_PROBLEM ||
                     verdicts[v] == (uint32_t)LV_TRI_UNDECIDABLE)) {
                    CHECK(out.evidence.data == g_ev &&
                              out.evidence.len == sizeof(g_ev) &&
                              out.evidence.digest ==
                                  lvmps_fnv1a64(g_ev, sizeof(g_ev)),
                          "evidence not preserved on pass-through");
                }
            }
        }
    }

    /* No-touch decider: whatever it returns, the judge fails closed. */
    {
        static const lv_err no_touch_rcs[] = {LV_OK, LV_E_INTERNAL,
                                              LV_E_UNJUDGED, LV_E_OUT_OF_SCOPE};
        unsigned i;
        for (i = 0; i < sizeof(no_touch_rcs) / sizeof(no_touch_rcs[0]); ++i) {
            lv_decider d;
            lv_verdict out;
            lv_diag diag;
            lv_err rc;
            lv_diag bd;

            (void)lvmps_judge_unbind(judge, LV_JUDGE_TYPE, &bd);
            memset(&ctx, 0, sizeof(ctx));
            atomic_init(&ctx.calls, 0);
            ctx.judge = judge;
            ctx.ret_rc = no_touch_rcs[i];
            ctx.touch = 0;
            d = make_decider("adv.notouch", adv_cb, &ctx);
            CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind no-touch");
            rc = lvmps_judge_decide(judge, &request, &out, &diag);
            if (no_touch_rcs[i] == LV_OK) {
                CHECK(rc == LV_E_UNJUDGED, "no-touch OK rc=%u", rc);
                CHECK(out.verdict == LV_TRI_UNDECIDABLE &&
                          out.status == LV_E_UNJUDGED,
                      "no-touch OK not fail-closed");
            } else {
                CHECK(rc == no_touch_rcs[i], "no-touch rc=%u expect=%u", rc,
                      no_touch_rcs[i]);
                CHECK(out.verdict == LV_TRI_UNDECIDABLE &&
                          out.status == no_touch_rcs[i],
                      "no-touch error not fail-closed");
            }
            CHECK(diag.status == rc && diag.reason != LV_REASON_NONE &&
                      diag.component != NULL,
                  "no-touch diag incomplete");
            CHECK(out.verdict != LV_TRI_LEGAL, "no-touch produced LEGAL");
            CHECK(atomic_load(&ctx.calls) == 1u, "no-touch callback count");
        }
    }
}

static void test_malformed_requests(void)
{
    lv_judge *judge = fresh_judge();
    lv_judge_request base_r = make_request();
    adv_ctx ctx;
    lv_decider d;
    lv_diag diag;
    unsigned i;

    CHECK(judge != NULL, "judge create");
    if (judge == NULL) {
        return;
    }
    memset(&ctx, 0, sizeof(ctx));
    atomic_init(&ctx.calls, 0);
    ctx.judge = judge;
    ctx.set_verdict = (uint32_t)LV_TRI_LEGAL;
    ctx.set_status = LV_OK;
    ctx.set_reason = LV_REASON_NONE;
    ctx.ret_rc = LV_OK;
    ctx.touch = 1;
    d = make_decider("adv.malformed", adv_cb, &ctx);
    CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind malformed");

    for (i = 0; i < 200u; ++i) {
        lv_judge_request r = base_r;
        lv_verdict out;
        lv_diag odiag;
        lv_err rc;
        unsigned kind;

        kind = i % 10u;
        switch (kind) {
        case 0: r.judge_kind = 0u; break;
        case 1: r.judge_kind = 3u + (i % 17u); break;
        case 2: r.mode = 2u + (i % 5u); break;
        case 3: r.mode = LVMPS_MODE_ANY; break;
        case 4: r.reserved = 1u + (i % 7u); break;
        case 5: r.view.ptr = NULL; r.view.len = 1u + (i % 9u); break;
        case 6: r.facts.ptr = NULL; r.facts.len = 1u + (i % 9u); break;
        case 7: r.judge_kind = 99u; r.mode = 9u; break;
        case 8: r.view.len = 0u; r.view.ptr = NULL; r.judge_kind = 77u; break;
        default: r.reserved = 0xffffffffu; break;
        }
        memset(&out, 0xEE, sizeof(out));
        memset(&odiag, 0xEE, sizeof(odiag));
        rc = lvmps_judge_decide(judge, &r, &out, &odiag);
        CHECK(rc == LV_E_INTERNAL, "malformed kind=%u rc=%u", kind, rc);
        CHECK(out.verdict == LV_TRI_UNDECIDABLE &&
                  out.status == LV_E_INTERNAL,
              "malformed kind=%u not fail-closed", kind);
        CHECK(odiag.status == LV_E_INTERNAL &&
                  odiag.reason != LV_REASON_NONE && odiag.component != NULL,
              "malformed kind=%u diag incomplete", kind);
        CHECK(atomic_load(&ctx.calls) == 0u,
              "malformed kind=%u invoked decider", kind);
    }
}

static void test_reentrant_and_race(void)
{
    lv_judge *judge = fresh_judge();
    lv_judge_request request = make_request();
    adv_ctx ctx;
    lv_decider d;
    lv_verdict out;
    lv_diag diag;
    lv_err rc;

    CHECK(judge != NULL, "judge create");
    if (judge == NULL) {
        return;
    }
    memset(&ctx, 0, sizeof(ctx));
    atomic_init(&ctx.calls, 0);
    ctx.judge = judge;
    ctx.reentrant = 1;
    ctx.touch = 1;
    ctx.set_verdict = (uint32_t)LV_TRI_LEGAL;
    ctx.set_status = LV_OK;
    ctx.set_reason = LV_REASON_NONE;
    ctx.ret_rc = LV_OK;
    d = make_decider("adv.reentrant", adv_cb, &ctx);
    CHECK(lvmps_judge_bind(judge, &d, &diag) == LV_OK, "bind reentrant");
    rc = lvmps_judge_decide(judge, &request, &out, &diag);
    CHECK(rc == LV_OK && out.verdict == LV_TRI_LEGAL,
          "reentrant decide rc=%u", rc);
    CHECK(ctx.unbind_rc == LV_OK, "reentrant unbind rc=%u", ctx.unbind_rc);
    CHECK(ctx.bind_rc == LV_OK, "reentrant bind other kind rc=%u", ctx.bind_rc);
    CHECK(ctx.recursive_rc == LV_E_UNJUDGED &&
              ctx.recursive_verdict == LV_TRI_UNDECIDABLE,
          "reentrant recursive decide not fail-closed rc=%u verdict=%d",
          ctx.recursive_rc, (int)ctx.recursive_verdict);
}

typedef struct race_ctx {
    lv_judge *judge;
    atomic_int stop;
    atomic_uint bad;
    atomic_uint toggles;
} race_ctx;

static lv_err race_cb(void *opaque, const lv_judge_request *request,
                      lv_verdict *out)
{
    (void)opaque;
    (void)request;
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->diag.status = LV_OK;
    out->diag.reason = LV_REASON_NONE;
    out->diag.component = "adv.race";
    return LV_OK;
}

static void *race_toggler(void *opaque)
{
    race_ctx *ctx = (race_ctx *)opaque;
    lv_decider d;
    lv_diag diag;

    memset(&d, 0, sizeof(d));
    d.api_version = LVMPS_DECIDER_API_VERSION;
    d.judge_kind = LV_JUDGE_TYPE;
    d.version = 1u;
    d.id = "adv.race";
    d.id_hash = lvmps_fnv1a64(d.id, strlen(d.id));
    d.decide = race_cb;
    while (atomic_load_explicit(&ctx->stop, memory_order_acquire) == 0) {
        lv_err rc = lvmps_judge_unbind(ctx->judge, LV_JUDGE_TYPE, &diag);
        if (rc != LV_OK && rc != LV_E_STALE_HANDLE) {
            atomic_fetch_add(&ctx->bad, 1);
        }
        rc = lvmps_judge_bind(ctx->judge, &d, &diag);
        if (rc != LV_OK && rc != LV_E_TYPE_MISMATCH) {
            atomic_fetch_add(&ctx->bad, 1);
        }
        atomic_fetch_add(&ctx->toggles, 1);
    }
    return NULL;
}

typedef struct race_worker {
    lv_judge *judge;
    atomic_uint bad;
    unsigned iterations;
} race_worker;

static void *race_decider(void *opaque)
{
    race_worker *w = (race_worker *)opaque;
    lv_judge_request request = make_request();
    unsigned i;

    for (i = 0; i < w->iterations; ++i) {
        lv_verdict out;
        lv_diag diag;
        lv_err rc;
        memset(&out, 0xEE, sizeof(out));
        memset(&diag, 0xEE, sizeof(diag));
        rc = lvmps_judge_decide(w->judge, &request, &out, &diag);
        if (rc == LV_OK) {
            if (out.verdict != LV_TRI_LEGAL || out.status != LV_OK ||
                out.reason != LV_REASON_NONE || out.diag.component == NULL ||
                diag.component == NULL || diag.status != LV_OK) {
                atomic_fetch_add(&w->bad, 1);
            }
        } else if (rc == LV_E_UNJUDGED) {
            if (out.verdict != LV_TRI_UNDECIDABLE ||
                out.status != LV_E_UNJUDGED ||
                out.reason != LV_REASON_CHECKER_UNAVAILABLE ||
                diag.status != LV_E_UNJUDGED ||
                diag.reason != LV_REASON_CHECKER_UNAVAILABLE ||
                diag.component == NULL) {
                atomic_fetch_add(&w->bad, 1);
            }
        } else {
            atomic_fetch_add(&w->bad, 1);
        }
    }
    return NULL;
}

static void test_concurrent_race(void)
{
    enum { WORKERS = 6, ITERATIONS = 800 };
    lv_judge *judge = fresh_judge();
    race_ctx ctx;
    pthread_t toggler;
    pthread_t workers[WORKERS];
    race_worker w[WORKERS];
    unsigned i;
    unsigned bad = 0;

    CHECK(judge != NULL, "judge create");
    if (judge == NULL) {
        return;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.judge = judge;
    atomic_init(&ctx.stop, 0);
    atomic_init(&ctx.bad, 0);
    atomic_init(&ctx.toggles, 0);
    for (i = 0; i < WORKERS; ++i) {
        w[i].judge = judge;
        w[i].iterations = ITERATIONS;
        atomic_init(&w[i].bad, 0);
    }
    CHECK(pthread_create(&toggler, NULL, race_toggler, &ctx) == 0,
          "create toggler");
    for (i = 0; i < WORKERS; ++i) {
        CHECK(pthread_create(&workers[i], NULL, race_decider, &w[i]) == 0,
              "create worker %u", i);
    }
    for (i = 0; i < WORKERS; ++i) {
        (void)pthread_join(workers[i], NULL);
    }
    atomic_store_explicit(&ctx.stop, 1, memory_order_release);
    (void)pthread_join(toggler, NULL);
    for (i = 0; i < WORKERS; ++i) {
        bad += atomic_load(&w[i].bad);
    }
    CHECK(bad == 0, "raced decides violated fail-closed contract: %u", bad);
    CHECK(atomic_load(&ctx.bad) == 0, "toggler bind/unbind errors: %u",
          atomic_load(&ctx.bad));
    CHECK(atomic_load(&ctx.toggles) > 0, "toggler made no progress");
}

int main(void)
{
    test_decider_matrix();
    test_malformed_requests();
    test_reentrant_and_race();
    test_concurrent_race();

    if (failures != 0) {
        fprintf(stderr, "adv_fp_judge_failclosed: %u counterexample(s)\n",
                failures);
        return 1;
    }
    printf("adv_fp_judge_failclosed: PASS (matrix, malformed requests, "
           "reentrancy, concurrent bind/unbind race)\n");
    return 0;
}
