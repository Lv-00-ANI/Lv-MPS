/* neg_bridge_capacity_full.c -- 必须失败的违规样例（B8-b：语言数容量）
 *
 * 违规主张：语言数超过 create 给的 capacity 时注册仍成功（静默截断 / 覆盖旧项 / 越界写）。
 * 正确行为：超容量注册返回 E_ARENA_FULL；语言数保持 capacity；已有语言全部仍可用
 *           （不是「满了就丢掉旧的」）。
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

static unsigned g_lua_attach_calls;
static lv_err lua_attach(void **out_rt) { ++g_lua_attach_calls; *out_rt = g_rt; return LV_OK; }
static const lv_bridge_ops g_ops_lua = { "lua", lua_attach, st_detach, st_retain, st_release, st_refcount };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;
    lv_bridge_ops third;

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 2u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    if (lv_bridge_register(b, &g_ops) != LV_OK || lv_bridge_register(b, &g_ops_lua) != LV_OK) {
        lv_arena_destroy(a); SETUP();
    }
    if (lv_bridge_count(b) != 2u) { lv_arena_destroy(a); SETUP(); }

    third = g_ops;
    third.lang = "ruby";
    if (lv_bridge_register(b, &third) == LV_OK) {
        BAD("超过 capacity 的注册成功（静默截断/越界）");
    }
    if (lv_bridge_register(b, &third) != E_ARENA_FULL) {
        BAD("超容量注册没有报 E_ARENA_FULL（与其它码混用）");
    }
    if (lv_bridge_count(b) != 2u) {
        BAD("被拒的超容量注册改变了语言数");
    }
    if (lv_bridge_attach(b, "ruby") == LV_OK) {
        BAD("被拒的第三个语言仍可 attach（残留半成品）");
    }
    if (lv_bridge_attach(b, "python") != LV_OK || g_attach_calls != 1u) {
        BAD("满额后已注册 python 不可用（满了丢旧项）");
    }
    if (lv_bridge_attach(b, "lua") != LV_OK || g_lua_attach_calls != 1u) {
        BAD("满额后已注册 lua 不可用");
    }
    lv_arena_destroy(a);
    GOOD("capacity overflow rejected with E_ARENA_FULL");
}
