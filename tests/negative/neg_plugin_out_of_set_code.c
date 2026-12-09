/* neg_plugin_out_of_set_code.c —— 必须失败的违规样例（14.7 错误码闭集）
 *
 * 违规主张：插件回调返回闭集外错误码时，宿主把该值原样穿透给调用方
 *           （调用方 switch 出现未定义分支，且「插件违约」被伪装成一个码）。
 * 正确行为：闭集外返回值归一化为 E_INTERNAL；init 失败态仍为 FAILED，
 *           call 的返回值不改变生命周期态。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

#define BOGUS_INIT 7
#define BOGUS_CALL 200

static lv_err p_init(lv_plugin_ctx *ctx) { (void)ctx; return (lv_err)BOGUS_INIT; }
static lv_err p_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err p_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return (lv_err)BOGUS_CALL;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "bogus", p_init, p_fini, p_call };

static lv_err good_init(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static const lv_plugin_vtable g_vt_good = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "bogus2", good_init, p_fini, p_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;
    bool found = false;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt) != LV_OK) { BAD("register failed"); }

    rc = lv_host_init(h, "bogus");
    if ((int)rc == BOGUS_INIT) {
        BAD("out-of-set plugin return code leaked to caller");
    }
    if (rc != E_INTERNAL) { BAD("out-of-set init code not normalized to E_INTERNAL"); }
    if (lv_host_state(h, "bogus", &found) != PLUGIN_FAILED) {
        BAD("failing init did not end in FAILED");
    }
    /* B8v U-1 / G75：FAILED 不能直接注销；必须先 fini（这里同样验归一化后的失败态
     * 走的是义务路径，不是静默丢弃路径） */
    if (lv_host_unregister(h, "bogus") == LV_OK) {
        BAD("FAILED unregister bypassed the required fini (U-1 regression)");
    }
    if (lv_host_fini(h, "bogus") != LV_OK) { BAD("fini from FAILED not reachable"); }
    if (lv_host_unregister(h, "bogus") != LV_OK) { BAD("cleanup unregister after fini failed"); }

    /* call 侧同样归一化，且不改变生命周期态 */
    if (lv_host_register(h, &g_vt_good) != LV_OK) { BAD("register good failed"); }
    if (lv_host_init(h, "bogus2") != LV_OK) { BAD("init good failed"); }
    rc = lv_host_call(h, "bogus2", 1u, 2u);
    if ((int)rc == BOGUS_CALL) {
        BAD("out-of-set call return code leaked to caller");
    }
    if (rc != E_INTERNAL) { BAD("out-of-set call code not normalized to E_INTERNAL"); }
    if (lv_host_state(h, "bogus2", &found) != PLUGIN_READY) {
        BAD("call failure changed lifecycle state");
    }
    lv_arena_destroy(a);
    GOOD("out-of-set plugin return codes normalized to E_INTERNAL");
}
