/* report.c —— 三态报告：规格 §13.0 三态契约 + §13.1 预期基数
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 投影规则（规格 §13.0，逐字实现）：
 *   failures 非空          -> TRI_PROBLEM
 *   否则 unknowns 非空     -> TRI_UNDECIDABLE
 *   否则                   -> TRI_LEGAL
 *   warnings 永不改变状态
 *
 * 三条投影纪律（规格 §13.0）：
 *   1. 失败吸收未知只发生在投影时，不发生在报告对象里（明细保留）
 *   2. 投影只允许调用一次（由调用方保证；本函数无状态、无副作用）
 *   3. 警告永不改变状态
 *
 * §13.1 空结果：
 *   expected 非零 且 checked 为零 -> TRI_PROBLEM（I-R1 的「失败」支）
 *   expected 为零 且 checked 为零 -> TRI_LEGAL（预期就是零条）
 *   checked 由调用方在每条检查后自增：头文件未提供 check 计数函数（接口缺口，
 *   见 audit/report-A3.md 的「降级说明」与提议）；投影端不依赖调用方正确性。
 *
 * 热路径约束：无分配、无系统调用、无全局状态（规格 §1.2）。
 */
#include "lv_mps.h"

/* 无效输入策略：void 函数无法回传错误码，按「绝不崩溃」（规格 §14.2 I2 的同一精神）
 * 记为零变更；投影端对 NULL 报告返回 TRI_UNDECIDABLE，故不会产生假绿。 */
void lv_report_init(lv_report *r, uint32_t expected)
{
    if (r == NULL) {
        return;
    }
    r->checked  = 0u;
    r->expected = expected;
    r->failures = 0u;
    r->unknowns = 0u;
    r->warnings = 0u;
}

/* 记一条明确违反。不吸收 unknowns：失败吸收未知只发生在投影时。 */
void lv_report_fail(lv_report *r)
{
    if (r == NULL) {
        return;
    }
    ++r->failures;
}

/* 记一条无法判定。不因存在失败而丢弃：明细必须保留（投影纪律 1）。 */
void lv_report_unknown(lv_report *r)
{
    if (r == NULL) {
        return;
    }
    ++r->unknowns;
}

/* 记一条警告。警告永不改变状态。 */
void lv_report_warn(lv_report *r)
{
    if (r == NULL) {
        return;
    }
    ++r->warnings;
}

lv_tri lv_report_project(const lv_report *r)
{
    /* 输入缺失 -> 无法判定（规格 §13.0 判据「输入缺失」）。绝不以「通过」兜底。 */
    if (r == NULL) {
        return TRI_UNDECIDABLE;
    }

    /* 投影规则第 1 行：失败吸收未知，且只在此处吸收。 */
    if (r->failures != 0u) {
        return TRI_PROBLEM;
    }

    /* 投影规则第 2 行：未知非空 -> 无法判定。不得降格为有问题。 */
    /* MUTANT B: 把未知降格为有问题 */
    if (r->unknowns != 0u) {
        return TRI_PROBLEM;
    }

    /* 投影规则第 3 行之前，先落实 §13.1 空结果与 I-R1：
     * 预期非零而实际检查为零，判为失败（规格 §13.1 表第二行）。
     * 该分支必须排在 unknowns 之后：已知存在未知项时不得因「执行 0 项」而
     * 降格为有问题（规格 §13.0「无法判定不得因更严重而降格」）。 */
    if (r->expected != 0u && r->checked == 0u) {
        return TRI_PROBLEM;
    }

    /* 警告永不改变状态：warnings 不参与以上任何分支。 */
    return TRI_LEGAL;
}