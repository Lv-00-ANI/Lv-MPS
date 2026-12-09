/* neg_plugin_attack_no_inverse.c —— 必须失败的攻击性违规样例（派单要求）
 *
 * 攻击构造：一个故意违纪的插件，在 init 里从 ctx->arena 分配内存，
 *           但**不登记任何逆动作**（本层也没有逐效果逆登记入口 —— 见报告 C-6/G-b），
 *           然后尝试 unregister。宿主必须在「未 fini」这道门上拒绝它；
 *           绝不能静默成功（静默成功 = 效果残留且从登记表消失 = 假绿）。
 *
 * 违规主张：宿主允许该插件在未 fini 时注销；或允许它在自己的 init 回调里注销自己。
 * 正确行为：
 *   - init 内重入 unregister -> E_NOT_READY（回调期间宿主不可重入）；
 *   - init 返回后 unregister -> E_NOT_READY（READY 态必须先 fini）；
 *   - 登记项、状态、计数保持不变；arena 消耗不会因「被拒绝的注销」而回收
 *     （bump 分配器语义；宿主不按插件记账，残留只能靠 arena 生命周期兜底）。
 */
#include <stdio.h>

#include "plugin/plugin.h"

#define BAD(msg) do { (void)printf("BAD: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static int g_allocated;
static uint32_t g_used_before;
static uint32_t g_used_after;
static lv_err g_reentrant_unregister_rc;

/* 故意违纪：分配资源 -> 不登记逆动作 -> 返回成功 */
static lv_err evil_init(lv_plugin_ctx *ctx)
{
    lv_host *h = (lv_host *)ctx->host;

    g_used_before = (uint32_t)lv_arena_used(ctx->arena);
    g_allocated = lv_arena_alloc(ctx->arena, 64u, 8u) != NULL;
    g_used_after = (uint32_t)lv_arena_used(ctx->arena);
    /* 攻击动作 1：在 init 里把自己注销掉 */
    g_reentrant_unregister_rc = lv_host_unregister(h, "evil");
    return LV_OK; /* 声称初始化成功，但没有登记任何逆 */
}

static lv_err evil_fini(lv_plugin_ctx *ctx) { (void)ctx; return LV_OK; }
static lv_err evil_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    (void)ctx; (void)op; (void)arg; return LV_OK;
}

static const lv_plugin_vtable g_vt = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "evil", evil_init, evil_fini, evil_call };

int main(void)
{
    lv_arena *a = lv_arena_create(64u * 1024u);
    lv_host *h;
    lv_err rc;
    bool found = false;

    if (a == NULL) { BAD("cannot create arena"); }
    h = lv_host_create(a, 4u);
    if (h == NULL) { BAD("cannot create host"); }
    if (lv_host_register(h, &g_vt) != LV_OK) { BAD("register evil failed"); }

    if (lv_host_init(h, "evil") != LV_OK) { BAD("evil init failed unexpectedly"); }
    if (!g_allocated) { BAD("attack precondition: allocation did not happen"); }
    if (g_used_after <= g_used_before) { BAD("attack precondition: arena not consumed"); }

    /* 攻击动作 1 结果：init 内注销必须被拒 */
    if (g_reentrant_unregister_rc == LV_OK) {
        BAD("host allowed plugin to unregister itself from inside init (half-init escape)");
    }
    if (g_reentrant_unregister_rc != E_NOT_READY) {
        BAD("reentrant unregister reported with wrong code");
    }

    /* 攻击动作 2：init 返回后立刻尝试注销，绕过 fini */
    rc = lv_host_unregister(h, "evil");
    if (rc == LV_OK) {
        BAD("unregistered a READY plugin with unreversed allocation (silent success)");
    }
    if (rc != E_NOT_READY) {
        BAD("unregister-before-fini reported with wrong code");
    }
    if (lv_host_count(h) != 1u) { BAD("rejected unregister removed the entry"); }
    if (lv_host_state(h, "evil", &found) != PLUGIN_READY || !found) {
        BAD("rejected unregister changed plugin state");
    }
    if (lv_arena_used(a) < (size_t)g_used_after) {
        BAD("rejected unregister reclaims arena bytes (host accounting would be a lie)");
    }

    /* 只有走了 fini（插件自报逆完成）之后才允许注销 —— 这是本层能强制的最小语义 */
    if (lv_host_fini(h, "evil") != LV_OK) { BAD("fini failed"); }
    if (lv_host_unregister(h, "evil") != LV_OK) { BAD("unregister after fini failed"); }
    if (lv_host_count(h) != 0u) { BAD("unregister after fini did not remove entry"); }
    lv_arena_destroy(a);
    GOOD("evil plugin (allocation without inverse) cannot be unregistered before fini");
}
