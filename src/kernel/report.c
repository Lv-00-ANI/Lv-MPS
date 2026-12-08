/* report.c —— 三态报告：规格 §13.0 三态契约 + §13.1 预期基数 + lv_mps.h 不变量 I-R3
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
 *
 * I-R3（lv_mps.h）：checked == passes + failures + unknowns，且
 * 每个被检查项恰好调用 pass / fail / unknown 三者之一。
 * checked 是导出量：只由本文件的三个记录函数自增，调用方不得直接写。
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
    r->passes   = 0u;
    r->failures = 0u;
    r->unknowns = 0u;
    r->warnings = 0u;
}

/* 记一项通过。checked 是导出量，随三个记录函数同步自增（I-R3）。 */
void lv_report_pass(lv_report *r)
{
    if (r == NULL) {
        return;
    }
    ++r->passes;
    ++r->checked;
}

/* 记一条明确违反。不吸收 unknowns：失败吸收未知只发生在投影时。 */
void lv_report_fail(lv_report *r)
{
    if (r == NULL) {
        return;
    }
    ++r->failures;
    ++r->checked;
}

/* 记一条无法判定。不因存在失败而丢弃：明细必须保留（投影纪律 1）。 */
void lv_report_unknown(lv_report *r)
{
    if (r == NULL) {
        return;
    }
    ++r->unknowns;
    ++r->checked;
}

/* 记一条警告。警告永不改变状态，也不计入 checked（I-R3）。 */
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
    if (r->unknowns != 0u) {
        return TRI_UNDECIDABLE;
    }

    /* I-R3 记账一致性：checked 与三个分量对不上，说明调用方绕过 API 直接写了字段，
     * 报告不可信。这是可判定的「明确违反」，判为有问题，绝不因读数矛盾而返回通过。
     * 用 uint32_t 模 2^32 加法比较（显式截断，不依赖 int 位宽），
     * 与三个记录函数的自增方式一致（含回绕情形）。 */
    if (r->checked != (uint32_t)(r->passes + r->failures + r->unknowns)) {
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
