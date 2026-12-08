/* tests/negative/neg_parse_non_utf8.c -- B2-a 必失败样例：非 UTF-8 字节
 *
 * 被禁止的行为：非法 UTF-8 字节被当作普通字符串接受（parse 返回 TRI_LEGAL）。
 * 派单判据：非 UTF-8 字节 -> TRI_UNDECIDABLE（输入不完整/编码不合法）。
 *
 * 正确实现 -> 条件不成立 -> EXIT_FAILURE；错误实现 -> EXIT_SUCCESS。
 */
#include "manifest.h"

#include <stdio.h>
#include <stdlib.h>

static int forbidden_accepted(const char *label, const char *bytes, size_t len)
{
    lv_arena *a = lv_arena_create(1u << 16);
    lv_doc *doc = NULL;
    lv_pos pos = { 0u, 0u };
    const char *msg = NULL;
    lv_tri t;

    if (a == NULL) {
        (void)fprintf(stderr, "neg_parse_non_utf8: arena create failed\n");
        return 0;
    }
    t = lv_doc_parse(a, bytes, len, &doc, &pos, &msg);
    if (t == TRI_LEGAL && doc != NULL) {
        (void)fprintf(stderr, "VIOLATION: invalid UTF-8 bytes [%s] were accepted\n", label);
        lv_arena_destroy(a);
        return 1;
    }
    (void)fprintf(stderr,
                  "neg_parse_non_utf8: bytes [%s] rejected as required"
                  " (tri=%s pos=%u:%u msg=%s)\n",
                  label, lv_tri_name(t), pos.line, pos.col,
                  msg != NULL ? msg : "(null)");
    lv_arena_destroy(a);
    return 0;
}

int main(void)
{
    static const char k_lead_ff[] = { 'a', ':', ' ', (char)0xFF };
    static const char k_stray_cont[] = { 'a', ':', ' ', (char)0x80 };
    static const char k_truncated[] = { 'a', ':', ' ', (char)0xE4, (char)0xB8 };
    static const char k_overlong[] = { (char)0xC0, (char)0xAF };
    static const char k_surrogate[] = { (char)0xED, (char)0xA0, (char)0x80 };

    int a = forbidden_accepted("lead_ff", k_lead_ff, sizeof k_lead_ff);
    int b = forbidden_accepted("stray_cont", k_stray_cont, sizeof k_stray_cont);
    int c = forbidden_accepted("truncated", k_truncated, sizeof k_truncated);
    int d = forbidden_accepted("overlong", k_overlong, sizeof k_overlong);
    int e = forbidden_accepted("surrogate", k_surrogate, sizeof k_surrogate);

    if (a || b || c || d || e) {
        (void)fprintf(stderr, "VIOLATION: invalid UTF-8 was accepted as a string\n");
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_parse_non_utf8: invalid UTF-8 rejected as required;"
                  " this sample asserts the forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
