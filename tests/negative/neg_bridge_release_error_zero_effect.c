/* neg_bridge_release_error_zero_effect.c -- 必须失败的违规样例（B8v 裁定 U-4）
 *
 * 违规主张：语言侧 retain/release 返回失败时桥侧记账已被改变：
 *   - release 失败却先 -1 -> 记账被吞，detach 提前放行（静默丢弃）；
 *   - retain 失败却先 +1 -> 记账永久 +1，detach 永不可达（U-4 的「不可恢复」形态）。
 * 正确行为（U-4：失败必须是零效果，先校验后修改）：
 *   - release 失败 -> 该 (lang,handle) 的记账不变，detach 仍被拒；修复后重试成功；
 *   - retain 失败（含闭集外码归一化）-> 不建记账项，detach 可立即成功。
 */
#include <stdint.h>
#include <stdio.h>

#include "bridge/bridge.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

static unsigned g_retain_calls;
static unsigned g_release_calls;
static unsigned g_detach_calls;
static lv_err g_retain_rc;
static lv_err g_release_rc;
static unsigned g_refs;

static lv_err st_attach(void **out_rt) { *out_rt = (void *)(uintptr_t)0x71u; return LV_OK; }
static lv_err st_detach(void *rt) { (void)rt; ++g_detach_calls; return LV_OK; }
static lv_err st_retain(const lv_handle *h)
{
    (void)h;
    ++g_retain_calls;
    if (g_retain_rc != LV_OK) {
        return g_retain_rc;
    }
    ++g_refs;
    return LV_OK;
}
static lv_err st_release(const lv_handle *h)
{
    (void)h;
    ++g_release_calls;
    if (g_release_rc != LV_OK) {
        return g_release_rc;
    }
    if (g_refs > 0u) {
        --g_refs;
    }
    return LV_OK;
}
static uint32_t st_refcount(const lv_handle *h) { (void)h; return g_refs; }
static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, st_release,
                                     st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;
    lv_handle h = { 1u, 1u, 1u, 0u };

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }

    /* ---- release 失败：记账不得被吞 ---- */
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_transfer_in(b, "python", &h) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    g_release_rc = E_ARENA_FULL;
    if (lv_bridge_transfer_out(b, "python", &h) == LV_OK) {
        BAD("release 返回失败却报成功");
    }
    if (lv_bridge_detach(b, "python") == LV_OK) {
        BAD("release 失败时记账被吞（detach 提前放行 = 静默丢弃）");
    }
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("release 失败后 detach 没有报 E_NOT_READY（记账未保留）");
    }
    g_release_rc = LV_OK;
    if (lv_bridge_transfer_out(b, "python", &h) != LV_OK) {
        BAD("语言侧修复后重试搬出失败");
    }
    if (g_refs != 0u) {
        BAD("重试搬出后语言侧引用未归零");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("记账归零后 detach 仍被拒（失败路径留下了残账）");
    }

    /* ---- retain 失败：不得建记账项 ---- */
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    g_retain_rc = E_ARENA_FULL;
    if (lv_bridge_transfer_in(b, "python", &h) != E_ARENA_FULL) {
        BAD("retain 失败码没有透传");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("retain 失败却留下了记账项（detach 永不可达）");
    }
    /* 闭集外码归一化后同样零效果 */
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    g_retain_rc = (lv_err)200;
    if (lv_bridge_transfer_in(b, "python", &h) != E_INTERNAL) {
        BAD("闭集外 retain 返回值没有归一化为 E_INTERNAL");
    }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("失败的 retain 留下了记账项");
    }
    if (g_detach_calls != 3u) {
        BAD("detach 回调调用次数不是 3（被拒的 detach 不该调用语言侧）");
    }
    lv_arena_destroy(a);
    GOOD("retain/release failure is zero-effect: accounting unchanged, retry works");
}
