/* adv_boot_illegal_step.c -- B5-v 证伪攻击：六步的「非法步形」与游标完整性
 *
 * 被攻击主张（boot.h / report-B5b「降级说明 8」）：
 *   「步与步之间不得跳跃（返回 E_NOT_READY）。」
 *   「非法步形（>= BOOT__COUNT 或负值）-> E_INTERNAL：非法入参，与状态机违规
 *     E_NOT_READY 分开（跳步/重复/回退/提交后推进才是 E_NOT_READY）。」
 *   「committed 之后没有下一步。」
 *
 * 主张者：h-boot（B5-b 实现包）。
 *
 * 攻击方向（实现者的负例只用了合法枚举值）：把 BOOT__COUNT 哨兵、闭集外的
 *   （含负值/INT32_MIN）当作目标步传入；观察是否被当成一次合法推进、是否
 *   悄悄改动游标；提交后再传非法步形；以及每次拒绝后游标必须原样。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；实现正确 -> exit 0，有 bug -> exit 1。
 */
#include "lv_mps.h"
#include "meta/boot.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;

#define ADV_CHECK(cond, ...)                                                  \
    do {                                                                      \
        if (!(cond)) {                                                        \
            (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", __FILE__,         \
                          __LINE__);                                          \
            (void)fprintf(stderr, __VA_ARGS__);                               \
            (void)fputc('\n', stderr);                                        \
            g_bad++;                                                          \
        }                                                                     \
    } while (0)

static const char *step_desc(lv_boot_step s)
{
    switch ((int)s) {
    case 5:  return "BOOT__COUNT(哨兵)";
    case 6:  return "6";
    case 42: return "42";
    case -1: return "-1";
    default: return "其他非法值";
    }
}

int main(void)
{
    lv_arena *a = lv_arena_create(1u << 16);
    lv_boot  *b;
    lv_boot_step bad[] = {
        BOOT__COUNT,
        (lv_boot_step)6,
        (lv_boot_step)42,
        (lv_boot_step)-1,
        (lv_boot_step)(int32_t)INT32_MIN
    };
    size_t i;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: arena\n");
        return EXIT_FAILURE;
    }
    b = lv_boot_begin(a, "0.9.0", "1.0.0");
    if (b == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: begin\n");
        lv_arena_destroy(a);
        return EXIT_FAILURE;
    }

    /* ---------- 1. A 起点：非法步形不得推进，也不得把哨兵当成「已完成」 ---------- */
    for (i = 0u; i < sizeof bad / sizeof bad[0]; ++i) {
        lv_err e = lv_boot_advance(b, bad[i]);

        ADV_CHECK(e != LV_OK,
                  "A 起点：advance(%s) 被接受（非法步形被当成合法推进）",
                  step_desc(bad[i]));
        ADV_CHECK(lv_boot_step_of(b) == BOOT__COUNT,
                  "A 起点：advance(%s) 之后游标被改动（%d）",
                  step_desc(bad[i]), (int)lv_boot_step_of(b));
    }

    /* 对照：A 起点只接受 LOAD；其它合法步必须 E_NOT_READY 且不改游标 */
    {
        static const lv_boot_step wrong[] = {
            BOOT_STEP_SERIALIZE, BOOT_STEP_TAKEOVER, BOOT_STEP_SERVE,
            BOOT_STEP_COMMIT
        };
        size_t k;

        for (k = 0u; k < sizeof wrong / sizeof wrong[0]; ++k) {
            ADV_CHECK(lv_boot_advance(b, wrong[k]) == E_NOT_READY,
                      "A 起点：advance(%s) 不是 E_NOT_READY（跳步被接受）",
                      lv_boot_step_name(wrong[k]));
            ADV_CHECK(lv_boot_step_of(b) == BOOT__COUNT,
                      "A 起点：跳步被拒后游标被改动");
        }
        ADV_CHECK(lv_boot_advance(b, BOOT_STEP_LOAD) == LV_OK,
                  "A 起点：合法 LOAD 推进被拒（对照失败）");
        ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_LOAD, "LOAD 推进后游标不是 LOAD");
    }

    /* ---------- 2. 每一步：非法步形一律不得改变游标 ---------- */
    for (i = 0u; i < sizeof bad / sizeof bad[0]; ++i) {
        lv_boot_step cur = lv_boot_step_of(b);

        ADV_CHECK(lv_boot_advance(b, bad[i]) != LV_OK,
                  "步 %s：advance(%s) 被接受",
                  lv_boot_step_name(cur), step_desc(bad[i]));
        ADV_CHECK(lv_boot_step_of(b) == cur,
                  "步 %s：advance(%s) 之后游标被改动",
                  lv_boot_step_name(cur), step_desc(bad[i]));
    }

    /* ---------- 3. 回退/重复/跳步：游标必须原样 ---------- */
    ADV_CHECK(lv_boot_advance(b, BOOT_STEP_LOAD) == E_NOT_READY,
              "重复 LOAD 未被拒");
    ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_LOAD, "重复 LOAD 后游标被改动");
    ADV_CHECK(lv_boot_advance(b, BOOT_STEP_COMMIT) == E_NOT_READY,
              "从 LOAD 跳到 COMMIT 未被拒");
    ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_LOAD, "跳步后游标被改动");
    if (lv_boot_advance(b, BOOT_STEP_SERIALIZE) != LV_OK) {
        ADV_CHECK(0, "合法 SERIALIZE 推进被拒（对照失败）");
    } else {
        ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_SERIALIZE,
                  "SERIALIZE 后游标不对");
        ADV_CHECK(lv_boot_advance(b, BOOT_STEP_LOAD) == E_NOT_READY,
                  "回退 SERIALIZE->LOAD 未被拒");
        ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_SERIALIZE, "回退被拒后游标被改动");
    }

    /* ---------- 4. 提交后：没有下一步；非法步形也不得改变「已提交」事实 ---------- */
    if (lv_boot_advance(b, BOOT_STEP_TAKEOVER) == LV_OK
        && lv_boot_advance(b, BOOT_STEP_SERVE) == LV_OK
        && lv_boot_advance(b, BOOT_STEP_COMMIT) == LV_OK) {
        size_t k;

        ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_COMMIT, "走到 COMMIT 后游标不对");
        for (k = 0u; k < sizeof bad / sizeof bad[0]; ++k) {
            ADV_CHECK(lv_boot_advance(b, bad[k]) != LV_OK,
                      "COMMIT 后 advance(%s) 被接受", step_desc(bad[k]));
            ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_COMMIT,
                      "COMMIT 后 advance(%s) 改动了游标", step_desc(bad[k]));
        }
        ADV_CHECK(lv_boot_advance(b, BOOT_STEP_LOAD) == E_NOT_READY,
                  "COMMIT 后仍能推进到 LOAD（回退被接受）");
        ADV_CHECK(lv_boot_advance(b, BOOT_STEP_COMMIT) == E_NOT_READY,
                  "COMMIT 后重复提交被接受");
        ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_COMMIT, "提交后游标被改动");
        ADV_CHECK(lv_boot_abort(b) == E_NOT_READY,
                  "COMMIT 后 abort 未被拒（假装可逆）");
        ADV_CHECK(lv_boot_step_of(b) == BOOT_STEP_COMMIT, "被拒 abort 改动了游标");
    } else {
        ADV_CHECK(0, "SETUP：无法走到 COMMIT（对照失败）");
    }

    /* ---------- 5. 名称表：闭集外不得冒名五步之一，也不得返回 NULL ---------- */
    ADV_CHECK(strcmp(lv_boot_step_name(BOOT_STEP_LOAD), "LOAD") == 0, "LOAD 名称错");
    ADV_CHECK(strcmp(lv_boot_step_name(BOOT_STEP_SERIALIZE), "SERIALIZE") == 0,
              "SERIALIZE 名称错");
    ADV_CHECK(strcmp(lv_boot_step_name(BOOT_STEP_TAKEOVER), "TAKEOVER") == 0,
              "TAKEOVER 名称错");
    ADV_CHECK(strcmp(lv_boot_step_name(BOOT_STEP_SERVE), "SERVE") == 0, "SERVE 名称错");
    ADV_CHECK(strcmp(lv_boot_step_name(BOOT_STEP_COMMIT), "COMMIT") == 0, "COMMIT 名称错");
    ADV_CHECK(lv_boot_step_name(BOOT__COUNT) != NULL
              && strcmp(lv_boot_step_name(BOOT__COUNT), "A_START") == 0,
              "BOOT__COUNT 应命名为 A_START（A 起点哨兵）");
    ADV_CHECK(lv_boot_step_name((lv_boot_step)6) != NULL,
              "非法步形 6 的名称返回 NULL");
    ADV_CHECK(lv_boot_step_name((lv_boot_step)-1) != NULL,
              "非法步形 -1 的名称返回 NULL");
    ADV_CHECK(strcmp(lv_boot_step_name((lv_boot_step)6),
                     lv_boot_step_name(BOOT_STEP_LOAD)) != 0,
              "非法步形冒用了 LOAD 的名称");

    /* ---------- 6. NULL / 空串入参：错误码而非崩溃 ---------- */
    ADV_CHECK(lv_boot_begin(NULL, "0.9.0", "1.0.0") == NULL, "begin(NULL arena) 非 NULL");
    ADV_CHECK(lv_boot_begin(a, NULL, "1.0.0") == NULL, "begin(NULL old_ver) 非 NULL");
    ADV_CHECK(lv_boot_begin(a, "0.9.0", NULL) == NULL, "begin(NULL new_ver) 非 NULL");
    ADV_CHECK(lv_boot_begin(a, "", "1.0.0") == NULL, "begin(空 old_ver) 非 NULL");
    ADV_CHECK(lv_boot_begin(a, "0.9.0", "") == NULL, "begin(空 new_ver) 非 NULL");
    ADV_CHECK(lv_boot_step_of(NULL) == BOOT__COUNT, "step_of(NULL) 不是 A 起点哨兵");
    ADV_CHECK(lv_boot_advance(NULL, BOOT_STEP_LOAD) == E_INTERNAL,
              "advance(NULL) 不是 E_INTERNAL");
    ADV_CHECK(lv_boot_abort(NULL) == E_INTERNAL, "abort(NULL) 不是 E_INTERNAL");
    ADV_CHECK(lv_boot_note_state(NULL, "state.S") == E_INTERNAL,
              "note_state(NULL) 不是 E_INTERNAL");
    ADV_CHECK(lv_boot_note_selfcheck_ok(NULL, true) == E_INTERNAL,
              "note_selfcheck_ok(NULL) 不是 E_INTERNAL");
    ADV_CHECK(lv_boot_check_a0(NULL) != TRI_LEGAL, "A0(NULL) 判了 LEGAL");
    ADV_CHECK(lv_boot_check_a1(NULL) != TRI_LEGAL, "A1(NULL) 判了 LEGAL");
    ADV_CHECK(lv_boot_check_a2(NULL) != TRI_LEGAL, "A2(NULL) 判了 LEGAL");
    ADV_CHECK(lv_boot_check_a3(NULL) != TRI_LEGAL, "A3(NULL) 判了 LEGAL");

    lv_arena_destroy(a);

    if (g_bad != 0) {
        (void)fprintf(stderr,
                      "ADV FAIL: 六步非法步形/游标完整性找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 非法步形一律不推进、游标不被污染，未找到反例\n");
    return EXIT_SUCCESS;
}
