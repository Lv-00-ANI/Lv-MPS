/* adv_effect_fuzz.c -- B7v 证伪用例：效果层随机差分（独立 oracle）
 *
 * 被证伪主张（B7-a 全包，src/kernel/effect.c）：
 *   「validate 的 R1-R3 判定 = 处置槽按 boundary 分区的纯函数，且不改写入参；
 *     policy 的四格判定 = 只依赖 (queryable,idempotent) 的纯函数；
 *     四栏 verdict = 三栏（skipped/refused/residual）皆零才 LEGAL 的纯函数。」
 * 主张者：j-effect（B7-a）；规格 §9.4 / §9.5 / §9.8。
 *
 * 攻击方向：确定性 PRNG 随机差分 —— 随机效果声明（含闭集外枚举、任意处置槽、边界 impact）
 *   与独立 oracle 逐条比对 validate / policy；随机四栏操作序列与独立计数比对 verdict。
 *   这是「换一套工具找反例」：oracle 按规格逐字重写，不复用实现分支。
 * 独立工具：自建 xorshift64 PRNG + 独立三函数 oracle（本文件内实现）。 */

#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;
static unsigned long g_checks;

static void adv_fail(const char *file, int line, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", file, line);
    (void)vfprintf(stderr, fmt, ap);
    (void)fputc('\n', stderr);
    va_end(ap);
    g_bad++;
}

#define ADV_CHECK(cond, ...)                                                   \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            adv_fail(__FILE__, __LINE__, __VA_ARGS__);                         \
        }                                                                      \
    } while (0)

/* 确定性 PRNG（xorshift64*），种子固定，可复现。 */
static uint64_t g_rng;

static void rng_seed(uint64_t s)
{
    g_rng = (s == 0u) ? 0x9E3779B97F4A7C15u : s;
}

static uint64_t rng_next(void)
{
    uint64_t x = g_rng;

    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng = x;
    return x * 0x2545F4914F6CDD1Du;
}

static unsigned rng_below(unsigned n)
{
    return (unsigned)(rng_next() % (uint64_t)n);
}

static bool rng_bool(void)
{
    return (rng_next() >> 63) != 0u;
}

/* ---------- 独立 oracle：validate（§9.4 R1-R3） ---------- */
static bool oracle_kind_ok(int kind)
{
    return kind >= 0 && kind <= 4 && kind != (int)EFF__COUNT;
}

static lv_err oracle_validate(const lv_effect *e)
{
    if (e == NULL) {
        return E_INTERNAL;
    }
    if (!oracle_kind_ok((int)e->kind)) {
        return E_INTERNAL;
    }
    if ((int)e->boundary != 0 && (int)e->boundary != 1) {
        return E_INTERNAL;
    }
    if (e->boundary == BOUNDARY_IN) {
        return (e->has_undo_proof && !e->has_compensation) ? LV_OK : E_OUT_OF_SCOPE;
    }
    return (!e->has_undo_proof && e->has_compensation) ? LV_OK : E_OUT_OF_SCOPE;
}

/* ---------- 独立 oracle：policy（§9.5 四格） ---------- */
static lv_recovery_policy oracle_policy(bool q, bool idem)
{
    if (q) {
        return idem ? REC_ANY : REC_QUERY_FIX;
    }
    return idem ? REC_REPLAY : REC_PENDING;
}

/* ---------- 独立 oracle：四栏 verdict（§9.8） ---------- */
static lv_tri oracle_verdict(uint32_t skipped, uint32_t refused, uint32_t residual)
{
    return (skipped == 0u && refused == 0u && residual == 0u) ? TRI_LEGAL : TRI_PROBLEM;
}

int main(void)
{
    unsigned iter;

    /* ---------- 1. 效果声明随机差分（validate + policy + 不改写入参） ---------- */
    rng_seed(0xB7EFFEC7u);
    for (iter = 0u; iter < 20000u; ++iter) {
        lv_effect e;
        lv_effect snap;
        int kraw = (int)(rng_below(13u)) - 2; /* -2..10，覆盖 0..4 与闭集外 */
        int braw;
        lv_err got;
        lv_err want;

        (void)memset(&e, 0, sizeof e); /* 零化填充位，使 memcmp 可判 */
        if (rng_below(4u) == 0u) {
            kraw = (int)rng_next(); /* 任意 32 位造型 */
        }
        braw = (rng_below(5u) == 0u) ? (int)(rng_next() >> 40) - 1
                                     : (int)(rng_below(2u));
        e.kind             = (lv_eff_kind)kraw;
        e.queryable        = rng_bool();
        e.idempotent       = rng_bool();
        e.boundary         = (lv_boundary)braw;
        e.impact           = (uint32_t)rng_next();
        e.has_undo_proof   = rng_bool();
        e.has_compensation = rng_bool();
        snap = e;

        got = lv_effect_validate(&e);
        want = oracle_validate(&snap);
        ADV_CHECK(got == want,
                  "iter %u: validate(kind=%d,boundary=%d,undo=%d,comp=%d) -> %s，期望 %s",
                  iter, (int)e.kind, (int)e.boundary, (int)e.has_undo_proof,
                  (int)e.has_compensation, lv_err_name(got), lv_err_name(want));
        ADV_CHECK(memcmp(&e, &snap, sizeof e) == 0, "iter %u: validate 改写了入参", iter);

        ADV_CHECK(lv_effect_policy(&e) == oracle_policy(e.queryable, e.idempotent),
                  "iter %u: policy 与 (q,idem) 独立 oracle 不符（q=%d,idem=%d）",
                  iter, (int)e.queryable, (int)e.idempotent);
    }

    /* ---------- 2. 四栏随机操作序列随机差分 ---------- */
    rng_seed(0xB7C0FFEEu);
    for (iter = 0u; iter < 5000u; ++iter) {
        lv_rollback_report r;
        uint32_t skipped = 0u;
        uint32_t refused = 0u;
        uint32_t residual = 0u;
        uint32_t undone = 0u;
        unsigned ops = rng_below(40u);
        unsigned i;

        lv_rollback_report_init(&r);
        for (i = 0u; i < ops; ++i) {
            switch (rng_below(5u)) {
            case 0u:
                lv_rollback_undone(&r);
                ++undone;
                break;
            case 1u:
                lv_rollback_skipped(&r);
                ++skipped;
                break;
            case 2u:
                lv_rollback_refused(&r);
                ++refused;
                break;
            case 3u:
                lv_rollback_residual(&r);
                ++residual;
                break;
            default:
                /* NULL 增量必须是空操作（不崩溃、不改对象） */
                lv_rollback_undone(NULL);
                lv_rollback_skipped(NULL);
                lv_rollback_refused(NULL);
                lv_rollback_residual(NULL);
                break;
            }
        }
        ADV_CHECK(r.undone == undone && r.skipped == skipped && r.refused == refused
                  && r.residual == residual,
                  "iter %u: 四栏计数漂移（%u/%u/%u/%u vs %u/%u/%u/%u）",
                  iter, r.undone, r.skipped, r.refused, r.residual,
                  undone, skipped, refused, residual);
        ADV_CHECK(lv_rollback_verdict(&r) == oracle_verdict(skipped, refused, residual),
                  "iter %u: verdict 与 §9.8 oracle 不符（skipped=%u refused=%u residual=%u）",
                  iter, skipped, refused, residual);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 效果层随机差分找到 %d 处反例（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 效果层随机差分与独立 oracle 一致（20000 x validate/policy + 5000 x verdict；"
                 "%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}
