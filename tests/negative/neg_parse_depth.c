/* tests/negative/neg_parse_depth.c -- B2-a 必失败样例：嵌套深度超限
 *
 * 被禁止的行为：65 层嵌套被接受（parse 返回 TRI_LEGAL）。
 * 派单判据：深度上限 64（容器层数，根容器计 1），超过 -> TRI_PROBLEM 并给位置。
 *
 * 本样例是「删掉深度检查」变异测试的判别器：
 *   - 正确实现 -> 第 65 层被拒绝 -> EXIT_FAILURE -> make negative 报 OK
 *   - 删掉检查 -> 解析成功 -> EXIT_SUCCESS -> make negative 报 FAIL（变红）
 */
#include "manifest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NEG_LEVELS 65u

static void build_nested_maps(char *buf, size_t cap, unsigned levels)
{
    size_t used = 0u;
    unsigned i;
    for (i = 0u; i + 1u < levels; i++) {
        int n = snprintf(buf + used, cap - used, "%*sa:\n", (int)(2u * i), "");
        if (n <= 0 || (size_t)n >= cap - used) {
            return;
        }
        used += (size_t)n;
    }
    (void)snprintf(buf + used, cap - used, "%*sa: 1\n", (int)(2u * (levels - 1u)), "");
}

static void build_nested_flow(char *buf, size_t cap, unsigned levels)
{
    size_t used = 0u;
    unsigned i;
    for (i = 0u; i < levels; i++) {
        if (used + 3u >= cap) {
            return;
        }
        buf[used] = '[';
        used += 1u;
    }
    if (used + 3u < cap) {
        buf[used] = '1';
        used += 1u;
        buf[used] = ']';
        used += 1u;
    }
    for (i = 0u; i + 1u < levels; i++) {
        if (used + 3u >= cap) {
            return;
        }
        buf[used] = ']';
        used += 1u;
    }
    if (used + 2u < cap) {
        buf[used] = '\n';
        used += 1u;
        buf[used] = '\0';
    }
}

static int forbidden_accepted(const char *label, const char *text)
{
    lv_arena *a = lv_arena_create(1u << 20);
    lv_doc *doc = NULL;
    lv_pos pos = { 0u, 0u };
    const char *msg = NULL;
    lv_tri t;

    if (a == NULL) {
        (void)fprintf(stderr, "neg_parse_depth: arena create failed\n");
        return 0;
    }
    t = lv_doc_parse(a, text, strlen(text), &doc, &pos, &msg);
    if (t == TRI_LEGAL && doc != NULL) {
        (void)fprintf(stderr, "VIOLATION: depth-%u nesting [%s] was accepted\n",
                      (unsigned)NEG_LEVELS, label);
        lv_arena_destroy(a);
        return 1;
    }
    (void)fprintf(stderr,
                  "neg_parse_depth: nesting [%s] rejected as required"
                  " (tri=%s pos=%u:%u msg=%s)\n",
                  label, lv_tri_name(t), pos.line, pos.col,
                  msg != NULL ? msg : "(null)");
    lv_arena_destroy(a);
    return 0;
}

int main(void)
{
    char buf[16384];
    int map_case;
    int flow_case;

    build_nested_maps(buf, sizeof buf, NEG_LEVELS);
    map_case = forbidden_accepted("block_map", buf);

    build_nested_flow(buf, sizeof buf, NEG_LEVELS);
    flow_case = forbidden_accepted("flow_seq", buf);

    if (map_case || flow_case) {
        (void)fprintf(stderr, "VIOLATION: nesting depth above the 64 limit was accepted\n");
        return EXIT_SUCCESS;
    }
    (void)fprintf(stderr,
                  "neg_parse_depth: depth limit enforced as required;"
                  " this sample asserts the forbidden behaviour, so it fails as expected.\n");
    return EXIT_FAILURE;
}
