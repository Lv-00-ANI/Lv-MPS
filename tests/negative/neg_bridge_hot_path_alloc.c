/* neg_bridge_hot_path_alloc.c -- 必须失败的违规样例（B8-b：C3 写入经内核分配器）
 *
 * 违规主张：create 之后的热路径（register/attach/transfer/detach/check/count）继续从 arena
 *           分配 —— 桥引入了第二条分配路径，I3「桥不得分配交还给内核的内存」的结构前提被破坏。
 * 正确行为：create 之后 arena_used 不变（槽位与语言名在 create/register 时一次落位，
 *           register 只写已分配槽位，不下新分配）。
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
    size_t used;
    lv_handle h = { 1u, 1u, 1u, 0u };

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    used = lv_arena_used(a);

    if (lv_bridge_register(b, &g_ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_arena_used(a) != used) { BAD("register 在热路径上分配了 arena 字节"); }
    if (lv_bridge_attach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_arena_used(a) != used) { BAD("attach 在热路径上分配了 arena 字节"); }
    if (lv_bridge_transfer_in(b, "python", &h) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_transfer_out(b, "python", &h) != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_arena_used(a) != used) { BAD("transfer 在热路径上分配了 arena 字节"); }
    if (lv_bridge_check_constraints(b, "python") != TRI_LEGAL) {
        lv_arena_destroy(a); SETUP();
    }
    if (lv_arena_used(a) != used) { BAD("check_constraints 分配了 arena 字节"); }
    if (lv_bridge_detach(b, "python") != LV_OK) { lv_arena_destroy(a); SETUP(); }
    if (lv_arena_used(a) != used) { BAD("detach 在热路径上分配了 arena 字节"); }
    if (lv_bridge_count(b) != 1u || lv_bridge_lang_at(b, 0u) == NULL) {
        BAD("观测接口行为异常");
    }
    if (lv_arena_used(a) != used) { BAD("观测接口分配了 arena 字节"); }
    lv_arena_destroy(a);
    GOOD("no arena allocation after create");
}
