/* neg_bridge_empty_lang.c -- 必须失败的违规样例（B8-b：语言名入参域）
 *
 * 违规主张：lang 为 NULL / 空串 / 超长的 ops 被注册成功（bridge.h 明确：NULL 或空串 -> E_INTERNAL）——
 *           语言名是身份，空名会让「一个语言一个桥」的判定点失效。
 * 正确行为：NULL / "" / 64 字节（超 63+NUL）均返回 E_INTERNAL，语言数不变；
 *           63 字节合法名可注册。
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
    lv_bridge_ops ops;
    static char name63[64];
    static char name64[65];

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }
    (void)memset(name63, 'a', 63u);
    name63[63] = '\0';
    (void)memset(name64, 'a', 64u);
    name64[64] = '\0';

    ops = g_ops;
    ops.lang = NULL;
    if (lv_bridge_register(b, &ops) == LV_OK) { BAD("lang=NULL 的 ops 被注册"); }
    if (lv_bridge_register(b, &ops) != E_INTERNAL) { BAD("lang=NULL 没有报 E_INTERNAL"); }
    ops.lang = "";
    if (lv_bridge_register(b, &ops) == LV_OK) { BAD("lang 为空串的 ops 被注册"); }
    if (lv_bridge_register(b, &ops) != E_INTERNAL) { BAD("空语言名没有报 E_INTERNAL"); }
    ops.lang = name64;
    if (lv_bridge_register(b, &ops) == LV_OK) { BAD("64 字节语言名被注册（截断接受）"); }
    if (lv_bridge_register(b, &ops) != E_INTERNAL) { BAD("超长语言名没有报 E_INTERNAL"); }
    if (lv_bridge_count(b) != 0u) { BAD("被拒的注册改变了语言数"); }

    ops.lang = name63;
    if (lv_bridge_register(b, &ops) != LV_OK) { BAD("63 字节合法语言名被拒"); }
    if (lv_bridge_count(b) != 1u) { BAD("合法注册后语言数不为 1"); }
    if (lv_bridge_attach(b, name63) != LV_OK) { BAD("合法语言名 attach 失败"); }
    lv_arena_destroy(a);
    GOOD("NULL/empty/overlong language names rejected with E_INTERNAL");
}
