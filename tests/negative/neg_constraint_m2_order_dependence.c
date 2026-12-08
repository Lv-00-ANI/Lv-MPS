/* neg_constraint_m2_order_dependence.c —— 必须失败的违规样例（M2 喂入序无关）
 *
 * 违规主张：同一组段（键集互斥，故段位置不改变任何键的赢家）以不同喂入顺序
 * 合并得到不同的规范化结果（实现内部遍历序泄漏进结果）。
 * 规范口径：键序 + 每键 mask + provenance 逐项相同。
 */
#include <stdio.h>
#include <string.h>

#include "kernel/constraint.h"

#define OK_BAD(msg) do { (void)printf("BAD EXPECTATION HELD: %s\n", (msg)); return 0; } while (0)
#define OK_GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static bool same_canonical(const lv_cs *x, const lv_cs *y)
{
    uint32_t i;
    uint32_t n;

    if (x == NULL || y == NULL || lv_cs_count(x) != lv_cs_count(y)) {
        return false;
    }
    n = lv_cs_count(x);
    for (i = 0u; i < n; ++i) {
        const char *kx = lv_cs_key_at(x, i);
        const char *ky = lv_cs_key_at(y, i);
        const char *px;
        const char *py;

        if (kx == NULL || ky == NULL || strcmp(kx, ky) != 0) {
            return false;
        }
        if (lv_cs_mask(x, kx, NULL) != lv_cs_mask(y, ky, NULL)) {
            return false;
        }
        px = lv_cs_provenance(x, kx);
        py = lv_cs_provenance(y, ky);
        if (px == NULL || py == NULL || strcmp(px, py) != 0) {
            return false;
        }
    }
    return true;
}

int main(void)
{
    static const uint8_t orders[6][3] = {
        { 0u, 1u, 2u }, { 0u, 2u, 1u }, { 1u, 0u, 2u },
        { 1u, 2u, 0u }, { 2u, 0u, 1u }, { 2u, 1u, 0u }
    };
    lv_arena *a = lv_arena_create(1024u * 1024u);
    lv_cs *segs[3];
    lv_cs *first = NULL;
    uint32_t which;

    if (a == NULL) { OK_GOOD("setup failed"); }
    segs[0] = lv_cs_create(a, 2u);
    segs[1] = lv_cs_create(a, 2u);
    segs[2] = lv_cs_create(a, 1u);
    if (segs[0] == NULL || segs[1] == NULL || segs[2] == NULL) {
        OK_GOOD("setup failed");
    }
    if (lv_cs_set(segs[0], "k.a", 0x1u, "s0") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(segs[0], "k.c", 0x4u, "s0") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(segs[1], "k.b", 0x2u, "s1") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(segs[1], "k.e", 0x10u, "s1") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(segs[2], "k.d", 0x8u, "s2") != LV_OK) { OK_GOOD("setup failed"); }

    for (which = 0u; which < 6u; ++which) {
        const lv_cs *layers[3];
        lv_cs *out = NULL;
        uint32_t i;

        for (i = 0u; i < 3u; ++i) {
            layers[i] = segs[orders[which][i]];
        }
        if (lv_cs_merge(a, layers, 3u, &out) != LV_OK || out == NULL) {
            lv_arena_destroy(a);
            OK_GOOD("setup failed");
        }
        if (first == NULL) {
            first = out;
        } else if (!same_canonical(first, out)) {
            lv_arena_destroy(a);
            OK_BAD("merge result depends on feed order (M2 violated)");
        }
    }
    lv_arena_destroy(a);
    OK_GOOD("merge result independent of feed order (M2 holds)");
}
