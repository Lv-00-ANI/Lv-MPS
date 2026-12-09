/* neg_bridge_per_handle_accounting.c -- 必须失败的违规样例（B8v 裁定 U-3）
 *
 * 违规主张（裁定前的「只看总数」记账）：in h0 之后 out 一个**从未搬入**的 h1，
 * 若语言侧宽松地返回 OK，桥侧总数归零 -> detach 返回 LV_OK，而 h0 的真实引用仍为 1
 * ——「成功 + 泄漏 + 无痕迹」。
 * 正确行为（U-3：按 (lang,handle) 分别记账）：
 *   - out h1 在桥层被拒（该句柄没有记账项），语言侧 release 零调用；
 *   - detach 必须 E_NOT_READY（h0 的账还在），不得 LV_OK；
 *   - 只有配对归还 h0 之后 detach 才成功。
 *
 * 判读方式（与 Makefile 的 negative 目标一致）：
 *   退出码 0  = 违规主张成立（实现发生违反） -> make negative 判「应当失败但通过了」
 *   退出码非 0 = 违规主张如期失败（实现正确） -> make negative 判「OK: failed as expected」
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/bridge.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

#define MAX_REFS 8u

static const lv_handle H0 = { 1u, 1u, 1u, 0u };
static const lv_handle H1 = { 1u, 2u, 1u, 0u };

static unsigned g_release_calls;
static unsigned g_detach_calls;
static struct { lv_handle h; unsigned n; int used; } g_refs[MAX_REFS];

static int ref_index(const lv_handle *h)
{
    unsigned i;

    for (i = 0u; i < MAX_REFS; ++i) {
        if (g_refs[i].used && memcmp(&g_refs[i].h, h, sizeof(*h)) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static lv_err st_attach(void **out_rt) { *out_rt = (void *)(uintptr_t)0x99u; return LV_OK; }
static lv_err st_detach(void *rt) { (void)rt; ++g_detach_calls; return LV_OK; }
static lv_err st_retain(const lv_handle *h)
{
    int i = ref_index(h);
    unsigned k;

    if (i < 0) {
        for (k = 0u; k < MAX_REFS; ++k) {
            if (!g_refs[k].used) {
                g_refs[k].used = 1;
                g_refs[k].h = *h;
                g_refs[k].n = 0u;
                i = (int)k;
                break;
            }
        }
    }
    if (i < 0) {
        return E_ARENA_FULL;
    }
    g_refs[i].n += 1u;
    return LV_OK;
}
static lv_err st_release(const lv_handle *h)
{
    int i = ref_index(h);

    ++g_release_calls;
    /* 宽松语言侧：不校验句柄身份，一律 OK（这正是 U-3 的攻击前提） */
    if (i >= 0 && g_refs[i].n > 0u) {
        g_refs[i].n -= 1u;
    }
    return LV_OK;
}
static uint32_t st_refcount(const lv_handle *h)
{
    int i = ref_index(h);
    return (i < 0) ? 0u : g_refs[i].n;
}
static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, st_release,
                                     st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 2u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK || lv_bridge_attach(b, "python") != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }

    /* in h0：只有 h0 有真实引用 */
    if (lv_bridge_transfer_in(b, "python", &H0) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (st_refcount(&H0) != 1u) { lv_arena_destroy(a); SETUP(); }

    /* out h1：h1 从未搬入。桥必须自己拒绝，不得把 release 转给宽松语言侧。 */
    if (lv_bridge_transfer_out(b, "python", &H1) == LV_OK) {
        BAD("out 一个从未搬入的句柄被放行（错配搬出抵账）");
    }
    if (g_release_calls != 0u) {
        BAD("错配搬出调用了语言侧 release（依赖语言侧兜底，U-3 未闭合）");
    }
    if (st_refcount(&H0) != 1u) {
        BAD("错配搬出改变了 h0 的语言侧引用计数");
    }

    /* 核心判据：错配搬出之后 detach 必须 E_NOT_READY，不能 LV_OK */
    if (lv_bridge_detach(b, "python") == LV_OK) {
        BAD("in h0 / out h1 后 detach 成功（成功 + 泄漏 + 无痕迹）");
    }
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("仍有 h0 在途时 detach 没有报 E_NOT_READY");
    }
    if (g_detach_calls != 0u) {
        BAD("被拒的 detach 仍调用了语言侧 detach");
    }

    /* 配对归还后才允许 detach */
    if (lv_bridge_transfer_out(b, "python", &H0) != LV_OK) {
        BAD("配对搬出 h0 被拒");
    }
    if (st_refcount(&H0) != 0u) {
        BAD("配对搬出后语言侧引用没有归零");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("全部句柄归零后 detach 仍失败");
    }
    if (g_detach_calls != 1u) {
        BAD("detach 回调调用次数不是 1");
    }
    lv_arena_destroy(a);
    GOOD("per-(lang,handle) accounting: mismatched out cannot pay for h0; detach refuses");
}
