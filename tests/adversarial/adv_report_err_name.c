/* adv_report_err_name.c —— A5 证伪攻击用例：主张 8
 *
 * 主张原文：「lv_err_name 对未知码不返回 NULL、不崩溃」
 * 主张者：A3（k-report），依据规格 §14.7（错误码闭集）与 §15.9（名称取论域名）；
 * 论域版本 DOMAIN-1（audit/domain-registry.md §2.3：错误码 = 规格 §14.7 的闭集枚举）。论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0（make adversarial 报 PASS）；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md（证伪包报告）与 Makefile 的 adversarial 目标。
 *
 * 攻击方向：闭集内每个码的精确名称、0/255/负数强转/INT_MIN/INT_MAX/任意随机值、
 *            连续大范围扫描、三态名称函数（扩展检查）。
 *
 * 收尾批次任务 A 后：闭集从 17 码减为 15 码（删除无发射点的 22 E_CONSTRAINT_CHANGED /
 * 50 E_DEPTH_EXCEEDED，见 audit/spec-gaps.md G79）。本用例相应缩减已知表，
 * 并新增「已删除码值必须回落到 E_UNKNOWN_CODE」的独立断言 —— 删除不等于改个名字，
 * 而是这两个值不再是闭集成员。
 */
#include "lv_mps.h"

#include <stdarg.h>
#include <stdint.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;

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

#define ADV_CHECK(cond, ...) \
    do { if (!(cond)) { adv_fail(__FILE__, __LINE__, __VA_ARGS__); } } while (0)

struct known_code {
    lv_err code;
    const char *name;
};

int main(void)
{
    /* ---------- 1. 闭集内每个码：精确名称、非 NULL、非空 ---------- */
    static const struct known_code known[] = {
        {LV_OK, "E_OK"},
        {E_STALE_HANDLE, "E_STALE_HANDLE"},
        {E_TYPE_MISMATCH, "E_TYPE_MISMATCH"},
        {E_OWNER_MISMATCH, "E_OWNER_MISMATCH"},
        {E_OUT_OF_SCOPE, "E_OUT_OF_SCOPE"},
        {E_UNJUDGED, "E_UNJUDGED"},
        {E_LEASE_EXPIRED, "E_LEASE_EXPIRED"},
        {E_NOT_READY, "E_NOT_READY"},
        {E_DRAINING, "E_DRAINING"},
        {E_DESTROYED, "E_DESTROYED"},
        {E_POOL_GONE, "E_POOL_GONE"},
        {E_POOL_EPOCH, "E_POOL_EPOCH"},
        {E_POOL_FULL, "E_POOL_FULL"},
        {E_NOT_POOLABLE, "E_NOT_POOLABLE"},
        {E_ARENA_FULL, "E_ARENA_FULL"},
        {E_INTERNAL, "E_INTERNAL"},
    };
    size_t i;

    for (i = 0u; i < sizeof(known) / sizeof(known[0]); ++i) {
        const char *s = lv_err_name(known[i].code);

        ADV_CHECK(s != NULL, "已知错误码 %d 的 name 返回 NULL", (int)known[i].code);
        if (s == NULL) {
            continue;
        }
        ADV_CHECK(s[0] != '\0', "已知错误码 %d 的 name 为空串", (int)known[i].code);
        ADV_CHECK(strcmp(s, known[i].name) == 0,
                  "错误码 %d 的名称应为 %s，实际 %s",
                  (int)known[i].code, known[i].name, s);
    }

    /* ---------- 1b. 已删除码（22 / 50）：必须回落到未知哨兵，不得冒名旧名 ---------- */
    {
        static const struct { int value; const char *old_name; } deleted[] = {
            {22, "E_CONSTRAINT_CHANGED"},
            {50, "E_DEPTH_EXCEEDED"},
        };
        size_t k;

        for (k = 0u; k < sizeof(deleted) / sizeof(deleted[0]); ++k) {
            const char *s = lv_err_name((lv_err)deleted[k].value);

            ADV_CHECK(s != NULL && strcmp(s, "E_UNKNOWN_CODE") == 0,
                      "已删除码 %d 的 name 应为 E_UNKNOWN_CODE，实际 %s",
                      deleted[k].value, s == NULL ? "NULL" : s);
            ADV_CHECK(s == NULL || strcmp(s, deleted[k].old_name) != 0,
                      "已删除码 %d 仍被名称表认领为旧名 %s",
                      deleted[k].value, deleted[k].old_name);
        }
    }

    /* ---------- 2. 未知码：0 以外全范围扫描 + 极端强转，必须非 NULL、非空、不崩溃 ---------- */
    {
        int v;

        for (v = -1024; v <= 4096; ++v) {
            const char *s = lv_err_name((lv_err)v);
            size_t k;
            int is_known = 0;

            for (k = 0u; k < sizeof(known) / sizeof(known[0]); ++k) {
                if ((int)known[k].code == v) {
                    is_known = 1;
                    break;
                }
            }
            if (is_known != 0) {
                continue;
            }
            if (s == NULL || s[0] == '\0') {
                ADV_CHECK(0, "未知错误码 %d 的 name 返回 %s（必须为非空哨兵串）",
                          v, s == NULL ? "NULL" : "空串");
                break;
            }
        }
    }
    {
        static const int extremes[] = {
            INT_MIN, INT_MIN + 1, -2, -1, 1, 2, 9, 13, 19, 24, 29, 33, 39, 44, 49,
            52, 99, 254, 256, 1000, 65535, 65536, (int)0xDEADBEEFu, INT_MAX - 1, INT_MAX
        };

        for (i = 0u; i < sizeof(extremes) / sizeof(extremes[0]); ++i) {
            const char *s = lv_err_name((lv_err)extremes[i]);

            ADV_CHECK(s != NULL, "极端强转值 %d 的 name 返回 NULL（主张 8 被证伪）", extremes[i]);
            if (s != NULL) {
                ADV_CHECK(s[0] != '\0', "极端强转值 %d 的 name 为空串", extremes[i]);
            }
        }
    }
    /* 2^32 个 int 全扫不可行；补一轮伪随机抽样（LCG，确定性可复现） */
    {
        uint64_t seed = 0xC0FFEE123456789ull;
        int n;

        for (n = 0; n < 100000; ++n) {
            const char *s;
            int v;

            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            v = (int)(uint32_t)(seed >> 32);
            s = lv_err_name((lv_err)v);
            if (s == NULL || s[0] == '\0') {
                ADV_CHECK(0, "伪随机错误码 %d（第 %d 次）的 name 返回 %s",
                          v, n, s == NULL ? "NULL" : "空串");
                break;
            }
        }
    }

    /* ---------- 3. 扩展：三态名称对闭集外值同样不返回 NULL、不崩溃 ---------- */
    {
        static const lv_tri tris[3] = {TRI_LEGAL, TRI_PROBLEM, TRI_UNDECIDABLE};
        static const char *const tri_names[3] = {"LEGAL", "PROBLEM", "UNDECIDABLE"};

        for (i = 0u; i < 3u; ++i) {
            const char *s = lv_tri_name(tris[i]);

            ADV_CHECK(s != NULL, "三态 %d 的 name 返回 NULL", (int)tris[i]);
            if (s != NULL) {
                ADV_CHECK(strcmp(s, tri_names[i]) == 0,
                          "三态 %d 的名称应为 %s，实际 %s", (int)tris[i], tri_names[i], s);
            }
        }
        {
            static const int bad_tris[] = {3, 4, 99, -1, INT_MIN, INT_MAX};

            for (i = 0u; i < sizeof(bad_tris) / sizeof(bad_tris[0]); ++i) {
                const char *s = lv_tri_name((lv_tri)bad_tris[i]);

                ADV_CHECK(s != NULL, "闭集外三态 %d 的 name 返回 NULL", bad_tris[i]);
                if (s != NULL) {
                    ADV_CHECK(s[0] != '\0', "闭集外三态 %d 的 name 为空串", bad_tris[i]);
                }
            }
        }
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 8 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 8（未知错误码不返回 NULL、不崩溃）未找到反例\n");
    return EXIT_SUCCESS;
}
