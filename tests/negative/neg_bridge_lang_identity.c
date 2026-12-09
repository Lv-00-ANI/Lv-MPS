/* neg_bridge_lang_identity.c -- 必须失败的违规样例（B8-b：语言名是身份）
 *
 * 违规主张：语言名按大小写折叠 / 前缀 / 子串匹配 —— "Python"、"python2"、"pytho"
 *           都能命中已注册的 "python"，一个语言名变成一族别名。
 * 正确行为：只有逐字节相同的语言名才命中；别名一律 E_TYPE_MISMATCH。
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

    if (lv_bridge_attach(b, "Python") == LV_OK) { BAD("大小写不同的语言名命中（大小写折叠）"); }
    if (lv_bridge_attach(b, "PYTHON") == LV_OK) { BAD("全大写语言名命中（大小写折叠）"); }
    if (lv_bridge_attach(b, "python2") == LV_OK) { BAD("前缀语言名命中（前缀匹配）"); }
    if (lv_bridge_attach(b, "pytho") == LV_OK) { BAD("截断语言名命中（前缀匹配）"); }
    if (lv_bridge_attach(b, "python ") == LV_OK) { BAD("尾随空格的语言名命中（未按字节比较）"); }
    if (lv_bridge_transfer_in(b, "Python", &h) == LV_OK) { BAD("搬运也走了别名匹配"); }
    if (g_attach_calls != 0u) { BAD("别名匹配调用了语言侧 attach"); }
    if (lv_bridge_attach(b, "python") != LV_OK) { BAD("精确语言名反而失效"); }
    lv_arena_destroy(a);
    GOOD("language name matching is byte-exact");
}
