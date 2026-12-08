/* neg_constraint_m3_associativity.c —— 必须失败的违规样例（M3 再合并不变）
 *
 * 违规主张：merge(merge(a,b), c) 与 merge(a,b,c) 结果不同。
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
    lv_arena *a = lv_arena_create(1024u * 1024u);
    lv_cs *ca;
    lv_cs *cb;
    lv_cs *cc;
    const lv_cs *ab[2];
    const lv_cs *abc[3];
    const lv_cs *tw[2];
    lv_cs *inner = NULL;
    lv_cs *outer = NULL;
    lv_cs *flat = NULL;

    if (a == NULL) { OK_GOOD("setup failed"); }
    ca = lv_cs_create(a, 2u);
    cb = lv_cs_create(a, 2u);
    cc = lv_cs_create(a, 1u);
    if (ca == NULL || cb == NULL || cc == NULL) { OK_GOOD("setup failed"); }
    if (lv_cs_set(ca, "x", 0x1u, "a") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(ca, "z", 0x4u, "a") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(cb, "x", 0x2u, "b") != LV_OK) { OK_GOOD("setup failed"); }
    if (lv_cs_set(cc, "y", 0x8u, "c") != LV_OK) { OK_GOOD("setup failed"); }

    ab[0] = ca;
    ab[1] = cb;
    if (lv_cs_merge(a, ab, 2u, &inner) != LV_OK || inner == NULL) { OK_GOOD("setup failed"); }
    abc[0] = ca;
    abc[1] = cb;
    abc[2] = cc;
    if (lv_cs_merge(a, abc, 3u, &flat) != LV_OK || flat == NULL) { OK_GOOD("setup failed"); }
    tw[0] = inner;
    tw[1] = cc;
    if (lv_cs_merge(a, tw, 2u, &outer) != LV_OK || outer == NULL) { OK_GOOD("setup failed"); }

    if (!same_canonical(outer, flat)) {
        lv_arena_destroy(a);
        OK_BAD("merge(merge(a,b),c) != merge(a,b,c) (M3 violated)");
    }
    lv_arena_destroy(a);
    OK_GOOD("merge is associative over re-merge (M3 holds)");
}
