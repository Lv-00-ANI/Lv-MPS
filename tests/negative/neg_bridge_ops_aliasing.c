/* neg_bridge_ops_aliasing.c -- 必须失败的违规样例（B8-b：注册按值拷贝）
 *
 * 违规主张：桥只保存调用方 ops 表/语言名缓冲区的指针 —— 注册后调用方改表或释放/改写缓冲区，
 *           桥的行为随之改变（悬垂指针 / 表被替换）。
 * 正确行为：注册按值拷贝；调用方之后改表与名字缓冲区都不影响桥的查找、attach、搬运。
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

static unsigned g_other_attach_calls;
static lv_err other_attach(void **out_rt) { ++g_other_attach_calls; *out_rt = g_rt; return LV_OK; }

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_bridge *b;
    char namebuf[16];
    lv_bridge_ops ops;
    lv_handle h = { 1u, 1u, 1u, 0u };

    if (a == NULL) { SETUP(); }
    b = lv_bridge_create(a, 4u);
    if (b == NULL) { lv_arena_destroy(a); SETUP(); }

    (void)strcpy(namebuf, "python");
    ops.lang = namebuf;
    ops.attach = st_attach;
    ops.detach = st_detach;
    ops.retain = st_retain;
    ops.release = st_release;
    ops.refcount = st_refcount;
    if (lv_bridge_register(b, &ops) != LV_OK) { lv_arena_destroy(a); SETUP(); }

    /* 注册后篡改调用方的表与名字（栈上的局部量） */
    (void)strcpy(namebuf, "hacked");
    ops.lang = namebuf;
    ops.attach = other_attach;
    ops.retain = st_retain;

    if (strcmp(lv_bridge_lang_at(b, 0u), "python") != 0) {
        BAD("语言名跟随调用方缓冲区变化（注册只存了指针）");
    }
    if (lv_bridge_attach(b, "python") != LV_OK) {
        BAD("注册后调用方改表导致 attach 失败（桥依赖调用方内存）");
    }
    if (g_other_attach_calls != 0u) { BAD("attach 用了调用方篡改后的表"); }
    if (g_attach_calls != 1u) { BAD("attach 没有走注册时那份表"); }
    if (lv_bridge_transfer_in(b, "python", &h) != LV_OK) {
        BAD("注册后调用方改表导致搬运失败");
    }
    if (g_retain_calls != 1u) { BAD("搬运没有走注册时那份 retain"); }
    lv_arena_destroy(a);
    GOOD("registration copies ops and language name by value");
}
