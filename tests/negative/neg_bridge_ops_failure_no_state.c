/* neg_bridge_ops_failure_no_state.c -- 必须失败的违规样例（B8-b：ops 失败不得半成品）
 *
 * 违规主张：语言侧 ops 返回失败后桥留下了半完成状态：
 *   - attach 失败却记为 attached（后续 transfer 被放行 / detach 去操作不存在的运行时）；
 *   - detach 失败却记为 detached（逆未完成却声称完成，重试无入口）；
 *   - retain 失败却记了在途引用（detach 永远不可达）；
 *   - release 失败却扣了在途账（detach 提前放行 -> 静默丢弃）。
 * 正确行为：失败路径零状态变更，可原地重试。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/bridge.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)
#define SETUP() do { (void)fprintf(stderr, "SETUP FAILED\n"); return 2; } while (0)

static void *g_rt = (void *)(uintptr_t)0xABC0u;
static unsigned g_attach_calls;
static unsigned g_detach_calls;
static unsigned g_retain_calls;
static unsigned g_release_calls;
static lv_err g_attach_rc = LV_OK;
static lv_err g_detach_rc = LV_OK;
static lv_err g_retain_rc = LV_OK;
static lv_err g_release_rc = LV_OK;
static void *g_detach_arg;

static lv_err st_attach(void **out_rt)
{
    ++g_attach_calls;
    *out_rt = g_rt;
    return g_attach_rc;
}
static lv_err st_detach(void *rt) { ++g_detach_calls; g_detach_arg = rt; return g_detach_rc; }
static lv_err st_retain(const lv_handle *h) { (void)h; ++g_retain_calls; return g_retain_rc; }
static lv_err st_release(const lv_handle *h) { (void)h; ++g_release_calls; return g_release_rc; }
static uint32_t st_refcount(const lv_handle *h) { (void)h; return 0u; }
static const lv_bridge_ops g_ops = { "python", st_attach, st_detach, st_retain, st_release, st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;
    lv_handle h = { 1u, 1u, 1u, 0u };

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }

    /* attach 失败：不得记为 attached */
    g_attach_rc = E_NOT_READY;
    if (lv_bridge_attach(b, "python") != E_NOT_READY) { BAD("attach 失败码被改"); }
    if (lv_bridge_transfer_in(b, "python", &h) != E_NOT_READY) {
        BAD("失败的 attach 之后 transfer 被放行");
    }
    if (lv_bridge_detach(b, "python") != E_NOT_READY) {
        BAD("失败的 attach 之后 detach 去操作了不存在的运行时");
    }
    /* 修复后可重试 */
    g_attach_rc = LV_OK;
    if (lv_bridge_attach(b, "python") != LV_OK) { BAD("失败后无法重试 attach"); }

    /* detach 失败：不得记为 detached */
    g_detach_rc = E_ARENA_FULL;
    if (lv_bridge_detach(b, "python") != E_ARENA_FULL) { BAD("detach 失败码被改"); }
    if (lv_bridge_transfer_in(b, "python", &h) != LV_OK) {
        BAD("失败的 detach 之后 transfer 被拒（逆未完成却被当成完成）");
    }
    if (lv_bridge_transfer_out(b, "python", &h) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    g_detach_rc = LV_OK;
    if (lv_bridge_detach(b, "python") != LV_OK) { BAD("失败后无法重试 detach"); }

    /* retain 失败：不得记在途（否则 detach 永不可达） */
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    g_retain_rc = E_ARENA_FULL;
    if (lv_bridge_transfer_in(b, "python", &h) != E_ARENA_FULL) { BAD("retain 失败码被改"); }
    if (lv_bridge_detach(b, "python") != LV_OK) {
        BAD("失败的 retain 留下了在途记账（detach 被永久拒绝）");
    }

    /* release 失败：不得扣在途账（否则 detach 提前放行 = 静默丢弃） */
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    g_retain_rc = LV_OK;
    if (lv_bridge_transfer_in(b, "python", &h) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    g_release_rc = E_NOT_READY;
    if (lv_bridge_transfer_out(b, "python", &h) != E_NOT_READY) { BAD("release 失败码被改"); }
    if (lv_bridge_detach(b, "python") == LV_OK) {
        BAD("失败的 release 扣掉了在途账（detach 提前放行，句柄被静默丢弃）");
    }
    lv_arena_destroy(a);
    GOOD("ops failure leaves zero state change and retry works");
}
