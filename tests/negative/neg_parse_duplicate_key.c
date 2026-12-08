/* tests/negative/neg_parse_duplicate_key.c -- B2-a 必失败样例：重复键
 *
 * 被禁止的行为：同一 map 里重复键被接受，且后值覆盖前值（last-wins）。
 * 派单判据：重复键 -> TRI_PROBLEM（清单里重复键是错误，不是后者覆盖）。
 *
 * 本样例是「删掉重复键检测」变异测试的判别器：
 *   - 正确实现 -> 重复键被拒绝 -> EXIT_FAILURE -> make negative 报 OK
 *   - 删掉检测 -> 解析成功且 get(a)==2 -> EXIT_SUCCESS -> make negative 报 FAIL（变红）
 */
#include "manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <stdint.h>

static int last_wins_accepted(const char *label, const char *text, const char *key,
                              uint64_t expect_last)
{
    lv_arena *a = lv_arena_create(1u << 16);
    lv_doc *doc = NULL;
    lv_pos pos = { 0u, 0u };
    const char *msg = NULL;
    lv_tri t;
    int violation = 0;

    if (a == NULL) {
        (void)fprintf(stderr, "neg_parse_duplicate_key: arena create failed\n");
        return 0;
    }
    t = lv_doc_parse(a, text, strlen(text), &doc, &pos, &msg);
    if (t == TRI_LEGAL && doc != NULL) {
        int have = 0;
        uint64_t v = 0u;
        have = lv_doc_as_u64(lv_doc_get(doc, key), &v);
        violation = 1;
        (void)fprintf(stderr,
                      "VIOLATION: duplicate keys [%s] were accepted"
                      " (tri=LEGAL, get(%s)=%s%llu, expected last=%llu)\n",
                      label, key, have ? "" : "not-u64 ",
                      have ? (unsigned long long)v : 0ull,
                      (unsigned long long)expect_last);
    } else {
        (void)fprintf(stderr,
                      "neg_parse_duplicate_key: input [%s] rejected as required"
                      " (tri=%s pos=%u:%u msg=%s)\n",
                      label, lv_tri_name(t), pos.line, pos.col,
                      msg != NULL ? msg : "(null)");
    }
    lv_arena_destroy(a);
    return violation;
}

int main(void)
{
    int top = last_wins_accepted("top_level", "a: 1\na: 2\n", "a", 2u);
    int nested = last_wins_accepted("nested", "m:\n  k: 1\n  k: 2\n", "m", 0u);
    int quoted = last_wins_accepted("quoted_vs_plain", "\"a\": 1\na: 2\n", "a", 2u);

    if (top || nested || quoted) {
        (void)fprintf(stderr, "VIOLATION: duplicate mapping keys were accepted\n");
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_parse_duplicate_key: duplicate keys rejected as required;"
                  " this sample asserts the forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
