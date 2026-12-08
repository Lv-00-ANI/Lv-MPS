/* tests/negative/neg_parse_multi_doc.c -- B2-a 必失败样例：多文档
 *
 * 被禁止的行为：'---' 多文档流被接受（parse 返回 TRI_LEGAL）。
 * 派单判据：多文档不支持，必须显式拒绝（TRI_PROBLEM）。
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
        (void)fprintf(stderr, "neg_parse_multi_doc: arena create failed\n");
        return 0;
    }
    t = lv_doc_parse(a, text, strlen(text), &doc, &pos, &msg);
    if (t == TRI_LEGAL && doc != NULL) {
        (void)fprintf(stderr, "VIOLATION: multi-document input [%s] was accepted\n", label);
        lv_arena_destroy(a);
        return 1;
    }
    (void)fprintf(stderr,
                  "neg_parse_multi_doc: input [%s] rejected as required"
                  " (tri=%s pos=%u:%u msg=%s)\n",
                  label, lv_tri_name(t), pos.line, pos.col,
                  msg != NULL ? msg : "(null)");
    lv_arena_destroy(a);
    return 0;
}

int main(void)
{
    int second_doc = forbidden_accepted("second_doc", "a: 1\n---\nb: 2\n");
    int leading = forbidden_accepted("leading_marker", "---\na: 1\n");
    int trailing = forbidden_accepted("trailing_marker", "a: 1\n---\n");

    if (second_doc || leading || trailing) {
        (void)fprintf(stderr, "VIOLATION: '---' multi-document syntax was accepted\n");
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_parse_multi_doc: '---' rejected as required;"
                  " this sample asserts the forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
