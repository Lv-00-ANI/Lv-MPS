/* tests/negative/neg_parse_anchor_alias.c -- B2-a 必失败样例：锚点 / 别名
 *
 * 被禁止的行为：锚点 '&x' 与别名 '*x' 被接受并解析。
 * 派单判据：锚点/别名不支持，必须显式拒绝（TRI_PROBLEM），不得静默当字符串。
 *
 * 正确实现 -> 条件不成立 -> EXIT_FAILURE；错误实现 -> EXIT_SUCCESS。
 */
#include "manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int forbidden_accepted(const char *text)
{
    lv_arena *a = lv_arena_create(1u << 16);
    lv_doc *doc = NULL;
    lv_pos pos = { 0u, 0u };
    const char *msg = NULL;
    lv_tri t;
    int accepted = 0;

    if (a == NULL) {
        (void)fprintf(stderr, "neg_parse_anchor_alias: arena create failed\n");
        return 0;
    }
    t = lv_doc_parse(a, text, strlen(text), &doc, &pos, &msg);
    if (t == TRI_LEGAL && doc != NULL) {
        accepted = 1;
    } else {
        (void)fprintf(stderr,
                      "neg_parse_anchor_alias: rejected as required for input"
                      " [%s] (tri=%s pos=%u:%u msg=%s)\n",
                      text, lv_tri_name(t), pos.line, pos.col,
                      msg != NULL ? msg : "(null)");
    }
    lv_arena_destroy(a);
    return accepted;
}

int main(void)
{
    int anchor_ok = forbidden_accepted("base: &x 1\ncopy: *x\n");
    int alias_ok = forbidden_accepted("value: *x\n");

    if (anchor_ok || alias_ok) {
        (void)fprintf(stderr,
                      "VIOLATION: anchors/aliases were accepted"
                      " (anchor=%d alias=%d)\n", anchor_ok, alias_ok);
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_parse_anchor_alias: anchors and aliases rejected as required;"
                  " this sample asserts the forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
