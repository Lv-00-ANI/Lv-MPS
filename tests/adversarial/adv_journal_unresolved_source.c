/* adv_journal_unresolved_source.c -- B7v 证伪用例：待定清单唯一来源与消费条件（§9.5 / §9.6 / §9.7）
 *
 * 被证伪主张（src/kernel/recovery.h L132-160 + src/kernel/journal.c L398-579）：
 *   「待定清单的唯一来源是 REC_PENDING（2x2 右下角）；lv_unresolved_seed 只注入
 *     policy==REC_PENDING 的条目、按 effect.impact 透传；impact==0（未声明）一律
 *     E_OUT_OF_SCOPE 且不静默跳过；resolution 只允许三值；回填未知 op_id -> E_STALE_HANDLE；
 *     查询未知 op_id -> RES__COUNT 哨兵（不冒充 RES_UNKNOWN）。」
 * 主张者：j-journal（B7-b）；规格 §9.5 / §9.6 / §9.7 + 裁定 D-015 / D-017 / G55。
 *
 * 攻击方向（派单「非 REC_PENDING 的条目是否能被注入；impact==0 是否被静默跳过」）：
 *   1) 2x2 四格各一条 -> seed 只注入右下角，impact 原样透传；
 *   2) add 路径能否注入非 REC_PENDING 条目（接口限制，NOTE）；
 *   3) impact==0：seed/add 必须 E_OUT_OF_SCOPE，不得静默跳过；fail-fast 前缀语义；
 *   4) 容量不足 -> E_ARENA_FULL，已注入前缀保留；
 *   5) 日志里重复 op_id -> seed E_INTERNAL（规格未定义重复语义，NOTE）；
 *   6) END 日志：recover 说工作集为空（D-016），seed 却注入 -> 同一日志两个口径（NOTE，U 项）；
 *   7) resolve/result 三值闭集、未知回填/查询的哨兵语义。
 * 独立工具：独立期望表 + 前缀/容量/失败码断言；不复用单测辅助。 */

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

static lv_effect eff_in(lv_eff_kind k, bool q, bool idem, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = k;
    e.queryable        = q;
    e.idempotent       = idem;
    e.boundary         = BOUNDARY_IN;
    e.impact           = impact;
    e.has_undo_proof   = true;
    e.has_compensation = false;
    return e;
}

static lv_effect eff_out(lv_eff_kind k, bool q, bool idem, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = k;
    e.queryable        = q;
    e.idempotent       = idem;
    e.boundary         = BOUNDARY_OUT;
    e.impact           = impact;
    e.has_undo_proof   = false;
    e.has_compensation = true;
    return e;
}

static bool add(lv_journal *j, const char *op, lv_effect e)
{
    return lv_journal_append(j, op, &e) == LV_OK;
}

static lv_op_state probe_unknown(const char *op, void *user)
{
    (void)op;
    (void)user;
    return OP_UNKNOWN;
}

int main(void)
{
    lv_arena *a = lv_arena_create(1u << 20);
    lv_effect any  = eff_in(EFF_ATOMIC_REPLACE, true, true, 21u);   /* REC_ANY */
    lv_effect qfix = eff_in(EFF_FILE_WRITE, true, false, 22u);      /* REC_QUERY_FIX */
    lv_effect repl = eff_out(EFF_NET, false, true, 23u);            /* REC_REPLAY */
    lv_effect pend = eff_out(EFF_NET, false, false, 24u);           /* REC_PENDING */

    ADV_CHECK(a != NULL, "arena 创建失败");

    /* ---------- 1. 唯一来源：2x2 四格里只有右下角进待定清单 ---------- */
    {
        lv_journal *j = lv_journal_open(a, "task.seed.four");
        lv_unresolved *u = lv_unresolved_create(a, 8u);

        ADV_CHECK(j != NULL && u != NULL, "构造失败");
        ADV_CHECK(add(j, "op.any", any) && add(j, "op.qfix", qfix)
                  && add(j, "op.repl", repl) && add(j, "op.pend", pend), "日志构造失败");
        ADV_CHECK(lv_unresolved_seed(u, j) == LV_OK, "seed 应 LV_OK");
        ADV_CHECK(lv_unresolved_count(u) == 1u, "四格里应只注入 1 条（REC_PENDING），实际 %u",
                  lv_unresolved_count(u));
        ADV_CHECK(strcmp(lv_unresolved_op_at(u, 0u), "op.pend") == 0,
                  "注入的应是 op.pend（右下角），实际 %s", lv_unresolved_op_at(u, 0u));
        ADV_CHECK(lv_unresolved_impact_at(u, 0u) == 24u,
                  "impact 应按 effect 透传 24，实际 %u", lv_unresolved_impact_at(u, 0u));
        ADV_CHECK(lv_unresolved_result(u, "op.pend") == RES_UNKNOWN,
                  "新注入条目 resolution 初值应为 RES_UNKNOWN");
        ADV_CHECK(lv_unresolved_result(u, "op.any") == RES__COUNT,
                  "非 REC_PENDING 条目不得进清单（查询应为哨兵）");
        ADV_CHECK(lv_unresolved_result(u, "op.qfix") == RES__COUNT,
                  "非 REC_PENDING 条目不得进清单（QUERY_FIX）");
        ADV_CHECK(lv_unresolved_result(u, "op.repl") == RES__COUNT,
                  "非 REC_PENDING 条目不得进清单（REPLAY）");

        /* 重复播种：op_id 是键 -> E_INTERNAL，不重复计数 */
        ADV_CHECK(lv_unresolved_seed(u, j) == E_INTERNAL, "重复 seed 应 E_INTERNAL（重复键）");
        ADV_CHECK(lv_unresolved_count(u) == 1u, "重复 seed 不得重复计数");
    }

    /* ---------- 2. add 路径：接口限制 —— 非 REC_PENDING 也能被直接注入（NOTE） ---------- */
    {
        lv_unresolved *u = lv_unresolved_create(a, 4u);

        ADV_CHECK(u != NULL, "u 创建失败");
        ADV_CHECK(lv_unresolved_add(u, "op.any", 5u) == LV_OK,
                  "add 接口收不到 effect/journal，无法判来源：任何 op_id 都接受"
                  "（这是接口限制，不是 seed 路径的唯一来源违背）");
        ADV_CHECK(lv_unresolved_count(u) == 1u, "add 后清单应有 1 条");
        (void)printf("NOTE: lv_unresolved_add 无 effect 参数 -> 「唯一来源=REC_PENDING」只对 "
                     "lv_unresolved_seed 结构性成立；绕过 seed 直接 add 可注入任意条目"
                     "（接口级限制，过度上报方向，不产生假绿；recovery.h 已写明）\n");
    }

    /* ---------- 3. impact==0（未声明）：E_OUT_OF_SCOPE，不静默跳过，fail-fast ---------- */
    {
        lv_journal *bad_first = lv_journal_open(a, "task.seed.badfirst");
        lv_journal *good_first = lv_journal_open(a, "task.seed.goodfirst");
        lv_unresolved *u1 = lv_unresolved_create(a, 4u);
        lv_unresolved *u2 = lv_unresolved_create(a, 4u);

        ADV_CHECK(bad_first != NULL && good_first != NULL && u1 != NULL && u2 != NULL,
                  "构造失败");

        /* 坏条目在前：遇错立即返回，后面的好条目也不得被注入 */
        ADV_CHECK(add(bad_first, "op.bad", eff_out(EFF_NET, false, false, 0u)), "追加失败");
        ADV_CHECK(add(bad_first, "op.good", eff_out(EFF_NET, false, false, 31u)), "追加失败");
        ADV_CHECK(lv_unresolved_seed(u1, bad_first) == E_OUT_OF_SCOPE,
                  "impact==0 必须 E_OUT_OF_SCOPE（不得静默跳过），实际 %s",
                  lv_err_name(lv_unresolved_seed(u1, bad_first)));
        ADV_CHECK(lv_unresolved_count(u1) == 0u, "坏条目在前时不应注入任何条目");

        /* 好条目在前：先注入的保留（arena 不可回滚），坏条目处立即返回 */
        ADV_CHECK(add(good_first, "op.good1", eff_out(EFF_NET, false, false, 32u)), "追加失败");
        ADV_CHECK(add(good_first, "op.bad", eff_out(EFF_NET, false, false, 0u)), "追加失败");
        ADV_CHECK(add(good_first, "op.good2", eff_out(EFF_NET, false, false, 33u)), "追加失败");
        ADV_CHECK(lv_unresolved_seed(u2, good_first) == E_OUT_OF_SCOPE,
                  "good->bad 的 seed 应 fail-fast 于 bad（E_OUT_OF_SCOPE）");
        ADV_CHECK(lv_unresolved_count(u2) == 1u, "坏条目之前的注入必须保留（前缀语义）");
        ADV_CHECK(strcmp(lv_unresolved_op_at(u2, 0u), "op.good1") == 0,
                  "前缀条目应为 op.good1");
        ADV_CHECK(lv_unresolved_result(u2, "op.good2") == RES__COUNT,
                  "坏条目之后的条目不得被注入（不得静默跳过继续）");

        /* add 直接给 impact==0 同样拒绝 */
        ADV_CHECK(lv_unresolved_add(u2, "op.direct", 0u) == E_OUT_OF_SCOPE,
                  "add(impact=0) 必须 E_OUT_OF_SCOPE");
        ADV_CHECK(lv_unresolved_count(u2) == 1u, "拒绝的 add 不得入清单");
    }

    /* ---------- 4. 容量不足：E_ARENA_FULL，已注入前缀保留 ---------- */
    {
        lv_journal *j = lv_journal_open(a, "task.seed.cap");
        lv_unresolved *u = lv_unresolved_create(a, 2u);

        ADV_CHECK(j != NULL && u != NULL, "构造失败");
        ADV_CHECK(add(j, "op.p1", eff_out(EFF_NET, false, false, 1u))
                  && add(j, "op.p2", eff_out(EFF_NET, false, false, 2u))
                  && add(j, "op.p3", eff_out(EFF_NET, false, false, 3u)), "日志构造失败");
        ADV_CHECK(lv_unresolved_seed(u, j) == E_ARENA_FULL,
                  "3 条待定对容量 2 必须 E_ARENA_FULL，实际 %s",
                  lv_err_name(lv_unresolved_seed(u, j)));
        ADV_CHECK(lv_unresolved_count(u) == 2u, "容量满前的 2 条应保留，实际 %u",
                  lv_unresolved_count(u));
        ADV_CHECK(strcmp(lv_unresolved_op_at(u, 0u), "op.p1") == 0
                  && strcmp(lv_unresolved_op_at(u, 1u), "op.p2") == 0,
                  "前缀内容应为 op.p1/op.p2");
    }

    /* ---------- 5. 日志里重复 op_id：seed 重复键 -> E_INTERNAL（规格未定义，NOTE） ---------- */
    {
        lv_journal *j = lv_journal_open(a, "task.seed.dup");
        lv_unresolved *u = lv_unresolved_create(a, 4u);

        ADV_CHECK(j != NULL && u != NULL, "构造失败");
        ADV_CHECK(add(j, "op.same", eff_out(EFF_NET, false, false, 7u)), "追加失败");
        ADV_CHECK(add(j, "op.same", eff_out(EFF_NET, false, false, 7u)), "追加失败");
        ADV_CHECK(lv_unresolved_seed(u, j) == E_INTERNAL,
                  "同一 op_id 两条 REC_PENDING -> seed 遇重复键 E_INTERNAL");
        ADV_CHECK(lv_unresolved_count(u) == 1u, "重复键：首条已注入、第二条拒绝");
        (void)printf("NOTE: lv_journal_append 不去重（同一 op_id 可追加多次），而待定清单以 op_id "
                     "为键 -> 含重复 op_id 的日志无法被 seed 机械重建（E_INTERNAL）。"
                     "规格未定义重复条目语义（U 项，非假绿：显式报错不静默跳过）\n");
    }

    /* ---------- 6. END 日志：recover 判工作集为空（D-016），seed 却注入（口径不一致，NOTE） ---------- */
    {
        lv_journal *j = lv_journal_open(a, "task.seed.end");
        lv_unresolved *u = lv_unresolved_create(a, 4u);
        lv_report r;
        int probe_calls = 0;

        ADV_CHECK(j != NULL && u != NULL, "构造失败");
        ADV_CHECK(add(j, "op.pend", eff_out(EFF_NET, false, false, 9u)), "追加失败");
        ADV_CHECK(lv_journal_end(j) == LV_OK, "END 失败");
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_recover(a, j, probe_unknown, &probe_calls, &r) == LV_OK,
                  "END 日志 recover 应 LV_OK（D-016）");
        ADV_CHECK(r.expected == 0u && r.checked == 0u,
                  "END 日志 recover expected=checked=0（工作集为空）");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL, "END 日志 recover 投影 LEGAL");
        ADV_CHECK(lv_unresolved_seed(u, j) == LV_OK,
                  "seed 对 END 日志当前仍返回 LV_OK（接口未规定 END 语义）");
        ADV_CHECK(lv_unresolved_count(u) == 1u,
                  "seed 对 END 日志注入了 1 条（与 recover 的空工作集口径不同）");
        (void)printf("NOTE: 同一份 END 日志：recover 判「工作集为空、expected=0、LEGAL」；"
                     "seed 却注入 1 条待定。END 是否应阻止重建待定清单，规格未定义（U 项，"
                     "过度上报方向，不是假绿）\n");
    }

    /* ---------- 7. resolve/result：三值闭集、未知回填/查询的哨兵语义 ---------- */
    {
        lv_unresolved *u = lv_unresolved_create(a, 4u);

        ADV_CHECK(u != NULL, "u 创建失败");
        ADV_CHECK(lv_unresolved_add(u, "op.a", 7u) == LV_OK, "add 失败");
        ADV_CHECK(lv_unresolved_add(u, "op.b", 8u) == LV_OK, "add 失败");

        ADV_CHECK(lv_unresolved_resolve(u, "op.nope", RES_COMMITTED) == E_STALE_HANDLE,
                  "回填不存在的 op_id 必须 E_STALE_HANDLE");
        ADV_CHECK(lv_unresolved_count(u) == 2u, "回填失败不得创建条目");
        ADV_CHECK(lv_unresolved_result(u, "op.nope") == RES__COUNT,
                  "查询未知 op_id 必须 RES__COUNT 哨兵（不得冒充 RES_UNKNOWN）");
        ADV_CHECK(lv_unresolved_resolve(u, "op.a", (lv_resolution)RES__COUNT) == E_INTERNAL,
                  "resolution=RES__COUNT 是闭集外造型，必须 E_INTERNAL");
        ADV_CHECK(lv_unresolved_resolve(u, "op.a", (lv_resolution)9) == E_INTERNAL,
                  "resolution=9 必须 E_INTERNAL");
        ADV_CHECK(lv_unresolved_resolve(u, "op.a", (lv_resolution)-1) == E_INTERNAL,
                  "resolution=-1 必须 E_INTERNAL");
        ADV_CHECK(lv_unresolved_result(u, "op.a") == RES_UNKNOWN,
                  "非法回填不得改变原值（仍 RES_UNKNOWN）");

        ADV_CHECK(lv_unresolved_resolve(u, "op.a", RES_ROLLED_BACK) == LV_OK, "合法回填失败");
        ADV_CHECK(lv_unresolved_result(u, "op.a") == RES_ROLLED_BACK, "回填值未生效");
        ADV_CHECK(lv_unresolved_resolve(u, "op.a", RES_COMMITTED) == LV_OK, "重填失败");
        ADV_CHECK(lv_unresolved_result(u, "op.a") == RES_COMMITTED, "后写为准未生效");
        ADV_CHECK(lv_unresolved_result(u, "op.b") == RES_UNKNOWN, "条目间 result 串扰");

        /* 越界观测面：不崩溃、按哨兵返回 */
        ADV_CHECK(lv_unresolved_op_at(u, 2u) == NULL, "op_at 越界应 NULL");
        ADV_CHECK(lv_unresolved_impact_at(u, 2u) == 0u, "impact_at 越界应 0（与未声明哨兵同值）");
        ADV_CHECK(lv_unresolved_count(NULL) == 0u && lv_unresolved_op_at(NULL, 0u) == NULL,
                  "NULL 观测面应安全");
        ADV_CHECK(lv_unresolved_result(NULL, "op.a") == RES__COUNT,
                  "result(NULL) 应返回 RES__COUNT 哨兵");
        ADV_CHECK(lv_unresolved_seed(NULL, NULL) == E_INTERNAL, "seed(NULL,NULL) 应 E_INTERNAL");
        ADV_CHECK(lv_unresolved_add(NULL, "op.x", 1u) == E_INTERNAL, "add(NULL) 应 E_INTERNAL");
    }

    /* ---------- 8. 创建容量边界 ---------- */
    {
        lv_arena *tiny = lv_arena_create(0u);

        ADV_CHECK(lv_unresolved_create(NULL, 4u) == NULL, "create(NULL) 应 NULL");
        ADV_CHECK(lv_unresolved_create(a, 0u) == NULL, "容量 0 应 NULL（无法记录任何条目）");
        ADV_CHECK(lv_unresolved_create(a, 0xFFFFFu + 1u) == NULL, "超上限应 NULL");
        ADV_CHECK(tiny != NULL, "零容量 arena 创建失败");
        ADV_CHECK(lv_unresolved_create(tiny, 4u) == NULL, "arena 不足应 NULL");
        lv_arena_destroy(tiny);
    }

    lv_arena_destroy(a);

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 待定清单来源/消费条件找到 %d 处反例（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 待定清单唯一来源（seed 只收 REC_PENDING）、impact==0 不静默跳过、"
                 "失败码/前缀/容量正确（%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}
