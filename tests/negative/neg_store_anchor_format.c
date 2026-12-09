/* neg_store_anchor_format.c -- 必须失败的违规样例（规格 §10.3 / I-S3）
 *
 * 被禁止的行为：**接受格式非法的锚点**。
 * §10.3 原文锚点形态：  段 2 的首提交带尾注
 *                        Continues-From: <旧段名>#<提交标识>
 * 本层落地判据：前缀逐字、段名合法（小写字母/数字/连字符，1..31）、'#' 位置、
 * 恰 16 位小写十六进制提交标识、无尾随字符。
 *
 * 违规主张：下列任一非法锚点被 validate/parse 接受 -> 违规。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/store_internal.h"

#include <stdio.h>
#include <string.h>

static int g_violation;

static void note(const char *what, const char *got)
{
    ++g_violation;
    (void)printf("VIOLATION: %s [%s]\n", what, (got == NULL) ? "(null)" : got);
}

int main(void)
{
    static const char *bad[] = {
        NULL,
        "",
        "Continues-From",
        "Continues-From ",
        "Continues-From: ",
        "Continues-From: repo",
        "Continues-From: repo#",
        "Continues-From: repo#0",
        "Continues-From: repo#0123456789abcde",     /* 15 位 */
        "Continues-From: repo#0123456789abcdef0",   /* 17 位 */
        "Continues-From: repo#0123456789ABCDEF",    /* 大写 hex */
        "Continues-From: repo#0123456789abcdeG",    /* 非 hex */
        "Continues-From: Repo#0123456789abcdef",    /* 大写段名 */
        "Continues-From: re.po#0123456789abcdef",   /* 非法段名字符 */
        "Continues-From: re po#0123456789abcdef",   /* 空格 */
        "Continues-From: #0123456789abcdef",        /* 缺段名 */
        "Continues-From:  repo#0123456789abcdef",   /* 双空格 */
        "continues-from: repo#0123456789abcdef",    /* 前缀大小写 */
        "Continues-From: repo##0123456789abcdef",   /* 双 # */
        "Continues-From: repo#0123456789abcdefX",   /* 尾随垃圾 */
        "Continues-From: repo# 123456789abcdef",    /* # 后空格 */
        "Continues-From: repo#0123456789abcdef\n",  /* 尾随控制字符 */
        "XContinues-From: repo#0123456789abcdef"    /* 前置垃圾 */
    };
    static const char *good[] = {
        "Continues-From: repo#0123456789abcdef",
        "Continues-From: s1#0000000000000000",
        "Continues-From: a-b-9#ffffffffffffffff",
        "Continues-From: abcdefghijabcdefghijabcdefghija#0123456789abcdef"
    };
    char     seg[LV_STORE_SEG_NAME_CAP];
    uint64_t id = 0u;
    uint32_t i;

    /* 对照组：合法锚点必须被接受且可解析 */
    for (i = 0u; i < (uint32_t)(sizeof good / sizeof good[0]); ++i) {
        if (lv_store_anchor_validate(good[i]) != LV_OK) {
            note("合法锚点被误判非法", good[i]);
        }
        if (lv_store_anchor_parse(good[i], seg, &id) != LV_OK) {
            note("合法锚点不可解析", good[i]);
        }
    }
    if (lv_store_anchor_parse("Continues-From: repo#0123456789abcdef", seg,
                              &id) == LV_OK) {
        if (strcmp(seg, "repo") != 0) {
            note("锚点段名解析错误", seg);
        }
        if (id != 0x0123456789abcdefULL) {
            note("锚点提交标识解析错误", "");
        }
    }

    /* 违规主张：非法锚点必须被拒绝 */
    for (i = 0u; i < (uint32_t)(sizeof bad / sizeof bad[0]); ++i) {
        if (lv_store_anchor_validate(bad[i]) == LV_OK) {
            note("非法锚点被 validate 接受", bad[i]);
        }
        seg[0] = 'x';
        id = 777u;
        if (lv_store_anchor_parse(bad[i], seg, &id) == LV_OK) {
            note("非法锚点被 parse 接受", bad[i]);
        }
    }

    /* 失败不产半成品：解析失败不得写输出 */
    seg[0] = 'x';
    id = 777u;
    (void)lv_store_anchor_parse("bad", seg, &id);
    if (seg[0] != 'x' || id != 777u) {
        note("锚点解析失败时改写了输出（失败不零效果）", "");
    }

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_store_anchor_format: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: malformed anchors rejected, valid ones accepted; sample fails as expected.\n");
    return 1;
}
