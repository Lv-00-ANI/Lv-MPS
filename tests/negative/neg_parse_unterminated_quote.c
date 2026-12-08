/* tests/negative/neg_parse_unterminated_quote.c -- B2-a 必失败样例：未终止引号
 *
 * 被禁止的行为：未终止的引号标量被接受（parse 返回 TRI_LEGAL）。
 * 派单判据：未终止的引号 -> TRI_PROBLEM，位置指向开引号。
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
        (void)fprintf(stderr, "neg_parse_unterminated_quote: arena create failed\n");
        return 0;
    }
    t = lv_doc_parse(a, text, strlen(text), &doc, &pos, &msg);
    if (t == TRI_LEGAL && doc != NULL) {
        (void)fprintf(stderr, "VIOLATION: unterminated quote [%s] was accepted\n", label);
        lv_arena_destroy(a);
        return 1;
    }
    (void)fprintf(stderr,
                  "neg_parse_unterminated_quote: input [%s] rejected as required"
                  " (tri=%s pos=%u:%u msg=%s)\n",
                  label, lv_tri_name(t), pos.line, pos.col,
                  msg != NULL ? msg : "(null)");
    lv_arena_destroy(a);
    return 0;
}

int main(void)
{
    int dq = forbidden_accepted("double", "a: \"x\n");
    int sq = forbidden_accepted("single", "a: 'x\n");
    int span = forbidden_accepted("span_line", "a: \"x\ny\"\n");
    int root_dq = forbidden_accepted("root_double", "\"abc");
    int escape_end = forbidden_accepted("escape_end", "a: \"x\\");

    if (dq || sq || span || root_dq || escape_end) {
        (void)fprintf(stderr, "VIOLATION: unterminated quoted scalar was accepted\n");
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_parse_unterminated_quote: unterminated quotes rejected as required;"
                  " this sample asserts the forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
