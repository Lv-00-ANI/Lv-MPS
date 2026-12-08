/* tests/negative/neg_parse_tab_indent.c -- B2-a 必失败样例：tab 缩进
 *
 * 被禁止的行为：tab 作为缩进仍被接受（parse 返回 TRI_LEGAL）。
 * 派单判据：tab 缩进 -> TRI_PROBLEM，位置指向 tab。
 *
 * 本程序把「被禁止的行为成立」写成唯一成功条件：
 *   - 正确实现 -> 条件不成立 -> EXIT_FAILURE -> make negative 报 OK
 *   - 错误实现 -> 条件成立 -> EXIT_SUCCESS -> make negative 报 FAIL
 * 刻意不用 assert()：NDEBUG 下 assert 会被编译掉，阴性样例会假通过。
 */
#include "manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    static const char k_text[] = "a:\n\tb: 1\n";
    lv_arena *a = lv_arena_create(1u << 16);
    lv_doc *doc = NULL;
    lv_pos pos = { 0u, 0u };
    const char *msg = NULL;
    lv_tri t;

    if (a == NULL) {
        (void)fprintf(stderr, "neg_parse_tab_indent: arena create failed\n");
        return EXIT_FAILURE;
    }
    t = lv_doc_parse(a, k_text, strlen(k_text), &doc, &pos, &msg);
    if (t == TRI_LEGAL && doc != NULL) {
        (void)fprintf(stderr, "VIOLATION: tab-indented document was accepted (tri=LEGAL)\n");
        lv_arena_destroy(a);
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_parse_tab_indent: tab indentation rejected as required"
                  " (tri=%s pos=%u:%u msg=%s); this sample asserts the forbidden"
                  " behaviour, so it fails as expected.\n",
                  lv_tri_name(t), pos.line, pos.col, msg != NULL ? msg : "(null)");
    lv_arena_destroy(a);
    return EXIT_FAILURE;
}
