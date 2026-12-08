/* tests/negative/neg_parse_indent_mismatch.c -- B2-a 必失败样例：缩进不齐
 *
 * 被禁止的行为：同一 map 的键缩进不同仍被接受（parse 返回 TRI_LEGAL）。
 * 派单判据：缩进不齐 -> TRI_PROBLEM，且报文给出两个位置。
 *
 * 正确实现 -> 条件不成立 -> EXIT_FAILURE；错误实现 -> EXIT_SUCCESS。
 */
#include "manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int forbidden_accepted(const char *label, const char *text)
{
    lv_arena *a = lv_arena_create(1u << 16);
    lv_doc *doc = NULL;
    lv_pos pos = { 0u, 0u };
    const char *msg = NULL;
    lv_tri t;

    if (a == NULL) {
        (void)fprintf(stderr, "neg_parse_indent_mismatch: arena create failed\n");
        return 0;
    }
    t = lv_doc_parse(a, text, strlen(text), &doc, &pos, &msg);
    if (t == TRI_LEGAL && doc != NULL) {
        (void)fprintf(stderr, "VIOLATION: inconsistent indentation [%s] was accepted\n", label);
        lv_arena_destroy(a);
        return 1;
    }
    (void)fprintf(stderr,
                  "neg_parse_indent_mismatch: input [%s] rejected as required"
                  " (tri=%s pos=%u:%u msg=%s)\n",
                  label, lv_tri_name(t), pos.line, pos.col,
                  msg != NULL ? msg : "(null)");
    lv_arena_destroy(a);
    return 0;
}

int main(void)
{
    int map_case = forbidden_accepted("map", "a: 1\n  b: 2\n");
    int seq_case = forbidden_accepted("seq", "- a\n   - b\n");
    int nested_case = forbidden_accepted("nested", "m:\n  a: 1\n    b: 2\n");

    if (map_case || seq_case || nested_case) {
        (void)fprintf(stderr, "VIOLATION: inconsistent indentation was accepted\n");
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_parse_indent_mismatch: inconsistent indentation rejected as required;"
                  " this sample asserts the forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
