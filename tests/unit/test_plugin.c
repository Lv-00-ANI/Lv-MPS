/* test_plugin.c —— B8-a 单元测试：C 插件宿主（ABI 门 / 生命周期逆 / 三态一致性）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）
 * 覆盖：lv_host_create / lv_host_check_abi / lv_host_register / lv_host_init /
 *       lv_host_call / lv_host_fini / lv_host_unregister / lv_host_state /
 *       lv_host_count / lv_host_consistency / lv_plugin_state_name
 *       （plugin.h 全部函数符号，无遗漏）
 * 三层（与 test_registry.c 同法）：
 *   等价类：三成员 NULL / 非 NULL、三态 x 四操作、回调返回值闭集内/外、
 *           REGISTERED/READY/FAILED 的可达路径；
 *   边界：id 0/63/64 字符、capacity 0/1/上限+1、arena 不足、重复 id、
 *         未登记 id、回调期间重入、嵌套 call；
 *   性质：fini 是 init 的逆（状态往返 + 可再次 init）、未 fini 不能注销、
 *         回调期间状态仍是迁移前态（不存在半初始化中间态）、
 *         register/init/call/fini/unregister 热路径零分配、
 *         外部代码返回闭集外错误码不得穿透。
 *
 * 判据来源：派单表 + plugin.h 契约 + audit/domain-registry.md 的 FAILED 清理语义；
 * 期望值不抄 host.c 的实现（实现与期望两个来源，否则测的是自己）。
 */
#include "plugin/plugin.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---------- 记账 ---------- */

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                      \
    } while (0)

#define CHECK_ERR_EQ(actual, expected)                                         \
    do {                                                                       \
        lv_err a_ = (actual);                                                  \
        lv_err x_ = (expected);                                                \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual, lv_err_name(a_),        \
                          lv_err_name(x_));                                    \
        }                                                                      \
    } while (0)

#define CHECK_STATE_EQ(actual, expected)                                       \
    do {                                                                       \
        lv_plugin_state a_ = (actual);                                         \
        lv_plugin_state x_ = (expected);                                       \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual,                         \
                          lv_plugin_state_name(a_), lv_plugin_state_name(x_)); \
        }                                                                      \
    } while (0)

#define CHECK_U32_EQ(actual, expected)                                         \
    do {                                                                       \
        uint32_t a_ = (uint32_t)(actual);                                      \
        uint32_t x_ = (uint32_t)(expected);                                    \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %u, expected %u\n",        \
                          __FILE__, __LINE__, #actual, (unsigned)a_,           \
                          (unsigned)x_);                                       \
        }                                                                      \
    } while (0)

#define CHECK_TRI_EQ(actual, expected)                                         \
    do {                                                                       \
        lv_tri a_ = (actual);                                                  \
        lv_tri x_ = (expected);                                                \
        ++g_checks;                                                            \
        if (a_ != x_) {                                                        \
            ++g_failures;                                                      \
            (void)fprintf(stderr, "FAIL %s:%d  %s = %s, expected %s\n",        \
                          __FILE__, __LINE__, #actual, lv_tri_name(a_),        \
                          lv_tri_name(x_));                                    \
        }                                                                      \
    } while (0)

/* ---------- 夹具：一个“探头”插件 + 一个“安静”插件 ---------- */

typedef struct {
    unsigned init_calls;
    unsigned fini_calls;
    unsigned call_calls;
    lv_err   init_rc;
    lv_err   fini_rc;
    lv_err   call_rc;
    uint64_t last_op;
    uint64_t last_arg;
    bool     ctx_ok_in_init;
    bool     ctx_ok_in_fini;
    bool     ctx_ok_in_call;
    bool     found_in_init;
    lv_plugin_state state_in_init;
    bool     found_in_fini;
    lv_plugin_state state_in_fini;
    lv_err   re_register_self_rc;
    lv_err   re_register_other_rc;
    lv_err   re_init_rc;
    lv_err   re_fini_rc;
    lv_err   re_unregister_rc;
    lv_err   nested_call_rc;
    lv_err   nested_unregister_rc;
    uint32_t arena_used_before;
    uint32_t arena_used_after;
    bool     alloc_ok;
} fixture;

static fixture g_fx;   /* 探头插件 “probe” 的观测点 */
static fixture g_fx2;  /* 安静插件 “other” 的观测点 */
static lv_arena *g_arena;

#define G_ARENA_BYTES ((size_t)4u * 1024u * 1024u)

static void fx_reset(void)
{
    (void)memset(&g_fx, 0, sizeof g_fx);
    (void)memset(&g_fx2, 0, sizeof g_fx2);
    g_fx.init_rc = LV_OK;
    g_fx.fini_rc = LV_OK;
    g_fx.call_rc = LV_OK;
    g_fx2.init_rc = LV_OK;
    g_fx2.fini_rc = LV_OK;
    g_fx2.call_rc = LV_OK;
}

/* ---------- 回调前置声明（vtable 需要先看到） ---------- */

static lv_err probe_init(lv_plugin_ctx *ctx);
static lv_err probe_fini(lv_plugin_ctx *ctx);
static lv_err probe_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg);

static lv_err other_init(lv_plugin_ctx *ctx);
static lv_err other_fini(lv_plugin_ctx *ctx);
static lv_err other_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg);

/* ---------- vtable 表 ---------- */

static const lv_plugin_vtable g_vt_probe  = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe",  probe_init,  probe_fini,  probe_call  };
static const lv_plugin_vtable g_vt_other  = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "other",  other_init,  other_fini,  other_call  };
static const lv_plugin_vtable g_vt_cap_a  = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "cap_a",  other_init,  other_fini,  other_call  };
static const lv_plugin_vtable g_vt_cap_b  = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "cap_b",  other_init,  other_fini,  other_call  };
static const lv_plugin_vtable g_vt_cap_c  = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "cap_c",  other_init,  other_fini,  other_call  };

/* 缺成员 / 缺 id 的 vtable：注册必须被拒 */
static const lv_plugin_vtable g_vt_null_init = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "null_init", NULL,       other_fini, other_call };
static const lv_plugin_vtable g_vt_null_fini = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "null_fini", other_init, NULL,       other_call };
static const lv_plugin_vtable g_vt_null_call = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "null_call", other_init, other_fini, NULL       };
static const lv_plugin_vtable g_vt_null_id   = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, NULL,        other_init, other_fini, other_call };

/* 可改的 id 缓冲：验证注册时复制 id、63/64 字符边界 */
static char g_id_buf[80];
static const lv_plugin_vtable g_vt_mutable_id = { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, g_id_buf, other_init, other_fini, other_call };

static void set_id(char *buf, size_t len, char ch)
{
    (void)memset(buf, ch, len);
    buf[len] = '\0';
}

/* ---------- 回调实现 ---------- */

static bool ctx_is_expected(const lv_plugin_ctx *ctx)
{
    return ctx != NULL
        && ctx->abi_major == LV_PLUGIN_ABI_MAJOR
        && ctx->abi_minor == LV_PLUGIN_ABI_MINOR
        && ctx->arena == g_arena
        && ctx->host != NULL
        && ctx->host != (void *)ctx->arena;
}

static void observe_reentrancy(lv_plugin_ctx *ctx, const char *self_id)
{
    lv_host *h = (lv_host *)ctx->host;

    /* 回调期间的重入：四个改状态入口都必须被拒（只读查询不拦） */
    g_fx.re_register_self_rc = lv_host_register(h, &g_vt_probe);
    g_fx.re_register_other_rc = lv_host_register(h, &g_vt_other);
    g_fx.re_init_rc = lv_host_init(h, self_id);
    g_fx.re_fini_rc = lv_host_fini(h, self_id);
    g_fx.re_unregister_rc = lv_host_unregister(h, self_id);
}

static lv_err probe_init(lv_plugin_ctx *ctx)
{
    bool found = false;
    lv_host *h;

    g_fx.init_calls += 1u;
    if (ctx == NULL) {
        g_fx.ctx_ok_in_init = false;
        return g_fx.init_rc;
    }
    h = (lv_host *)ctx->host;
    g_fx.ctx_ok_in_init = ctx_is_expected(ctx);
    g_fx.state_in_init = lv_host_state(h, "probe", &found);
    g_fx.found_in_init = found;
    observe_reentrancy(ctx, "probe");

    /* 故意在 init 里分配内存（不入逆账，见攻击性负例 neg_plugin_attack_no_inverse） */
    g_fx.arena_used_before = (uint32_t)lv_arena_used(ctx->arena);
    g_fx.alloc_ok = lv_arena_alloc(ctx->arena, 32u, 8u) != NULL;
    g_fx.arena_used_after = (uint32_t)lv_arena_used(ctx->arena);
    return g_fx.init_rc;
}

static lv_err probe_fini(lv_plugin_ctx *ctx)
{
    bool found = false;
    lv_host *h;

    g_fx.fini_calls += 1u;
    if (ctx == NULL) {
        g_fx.ctx_ok_in_fini = false;
        return g_fx.fini_rc;
    }
    h = (lv_host *)ctx->host;
    g_fx.ctx_ok_in_fini = ctx_is_expected(ctx);
    g_fx.state_in_fini = lv_host_state(h, "probe", &found);
    g_fx.found_in_fini = found;
    observe_reentrancy(ctx, "probe");
    return g_fx.fini_rc;
}

/* 特殊 op：0xFFFF = 嵌套调用 other；0xEEEE = 尝试嵌套注销 other */
#define OP_NESTED_CALL       0xFFFFu
#define OP_NESTED_UNREGISTER 0xEEEEu

static lv_err probe_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    g_fx.call_calls += 1u;
    g_fx.last_op = op;
    g_fx.last_arg = arg;
    if (ctx == NULL) {
        g_fx.ctx_ok_in_call = false;
        return g_fx.call_rc;
    }
    g_fx.ctx_ok_in_call = ctx_is_expected(ctx);
    if (op == OP_NESTED_CALL) {
        g_fx.nested_call_rc = lv_host_call((lv_host *)ctx->host, "other", 7u, 8u);
        g_fx.nested_unregister_rc = lv_host_unregister((lv_host *)ctx->host, "other");
    }
    return g_fx.call_rc;
}

static lv_err other_init(lv_plugin_ctx *ctx)
{
    g_fx2.init_calls += 1u;
    g_fx2.ctx_ok_in_init = ctx_is_expected(ctx);
    return g_fx2.init_rc;
}

static lv_err other_fini(lv_plugin_ctx *ctx)
{
    g_fx2.fini_calls += 1u;
    g_fx2.ctx_ok_in_fini = ctx_is_expected(ctx);
    return g_fx2.fini_rc;
}

static lv_err other_call(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg)
{
    g_fx2.call_calls += 1u;
    g_fx2.last_op = op;
    g_fx2.last_arg = arg;
    g_fx2.ctx_ok_in_call = ctx_is_expected(ctx);
    return g_fx2.call_rc;
}

/* ---------- 帮助函数 ---------- */

static lv_host *make_host(uint32_t cap)
{
    return lv_host_create(g_arena, cap);
}

static lv_plugin_state state_of(lv_host *h, const char *id, bool *found)
{
    return lv_host_state(h, id, found);
}

/* ---------- 1. ABI 门 ---------- */

static void test_check_abi(void)
{
    CHECK_U32_EQ(LV_PLUGIN_ABI_MAJOR, 1u);
    CHECK_U32_EQ(LV_PLUGIN_ABI_MINOR, 0u);

    CHECK_ERR_EQ(lv_host_check_abi(LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR), LV_OK);
    CHECK_ERR_EQ(lv_host_check_abi(1u, 0u), LV_OK);
    /* 主版本不符：没有兼容层 */
    CHECK_ERR_EQ(lv_host_check_abi(0u, 0u), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_host_check_abi(2u, 0u), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_host_check_abi(2u, 9u), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_host_check_abi(UINT32_MAX, 0u), E_TYPE_MISMATCH);
    /* 次版本：插件要的比宿主新 -> 拒绝；插件更旧 -> 向后兼容 */
    CHECK_ERR_EQ(lv_host_check_abi(1u, 1u), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_host_check_abi(1u, UINT32_MAX), E_TYPE_MISMATCH);
    /* 纯函数：同一输入同一结果 */
    CHECK_ERR_EQ(lv_host_check_abi(2u, 0u), lv_host_check_abi(2u, 0u));
    CHECK_TRUE(strcmp(LV_PLUGIN_ENTRY_SYMBOL, "lv_plugin_entry") == 0);
}

/* 用 plugin.h 声明的入口函数形态演示握手：主版本不符 -> 入口返回 NULL（不提供 vtable） */
static const lv_plugin_vtable *demo_entry(uint32_t major, uint32_t minor)
{
    if (lv_host_check_abi(major, minor) != LV_OK) {
        return NULL;
    }
    return &g_vt_probe;
}

static void test_entry_handshake(void)
{
    lv_plugin_entry_fn entry = demo_entry;

    CHECK_TRUE(entry(LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR) == &g_vt_probe);
    CHECK_TRUE(entry(2u, 0u) == NULL);
    CHECK_TRUE(entry(0u, 0u) == NULL);
    CHECK_TRUE(entry(1u, 1u) == NULL);
}

/* ---------- 2. create ---------- */

static void test_create_rejects_bad_arguments(void)
{
    CHECK_TRUE(lv_host_create(NULL, 4u) == NULL);
    CHECK_TRUE(lv_host_create(g_arena, 0u) == NULL);
    CHECK_TRUE(lv_host_create(g_arena, 0xFFFFFu + 1u) == NULL);
    CHECK_TRUE(lv_host_create(g_arena, UINT32_MAX) == NULL);
}

static void test_create_ok_and_empty(void)
{
    lv_host *h = make_host(4u);
    bool found = true;

    CHECK_TRUE(h != NULL);
    CHECK_U32_EQ(lv_host_count(h), 0u);
    CHECK_U32_EQ(lv_host_count(NULL), 0u);
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_LEGAL);
    CHECK_TRI_EQ(lv_host_consistency(NULL), TRI_UNDECIDABLE);
    CHECK_STATE_EQ(lv_host_state(h, "absent", &found), PLUGIN__COUNT);
    CHECK_TRUE(found == false);
}

static void test_create_arena_exhaustion(void)
{
    lv_arena *tiny = lv_arena_create(8u);
    lv_arena *small = lv_arena_create(64u);

    CHECK_TRUE(tiny != NULL);
    CHECK_TRUE(lv_host_create(tiny, 4u) == NULL);
    CHECK_TRUE(small != NULL);
    CHECK_TRUE(lv_host_create(small, 4u) == NULL);
    lv_arena_destroy(tiny);
    lv_arena_destroy(small);
}

/* ---------- 3. register ---------- */

static void test_register_rejects_invalid(void)
{
    lv_host *h = make_host(8u);
    char id64[80];

    fx_reset();
    CHECK_ERR_EQ(lv_host_register(NULL, &g_vt_probe), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_register(h, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_null_id), E_INTERNAL);
    /* 空 id 不是身份 */
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &(const lv_plugin_vtable){ LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "", other_init, other_fini, other_call }), E_INTERNAL);
    /* 64 字符 id 无法内联承载（63 + NUL 上限） */
    set_id(id64, 64u, 'x');
    CHECK_ERR_EQ(lv_host_register(h, &(const lv_plugin_vtable){ LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, id64, other_init, other_fini, other_call }), E_INTERNAL);
    CHECK_U32_EQ(lv_host_count(h), 0u); /* 拒绝不留下登记项 */
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_LEGAL);
}

static void test_register_rejects_null_members(void)
{
    lv_host *h = make_host(8u);

    fx_reset();
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_null_init), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_null_fini), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_null_call), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_host_count(h), 0u);
    /* 拒绝的码不得与「调用方编程错误」混用：三成员缺失属 ABI 契约不符 */
    CHECK_TRUE(lv_host_register(h, &g_vt_null_init) != E_INTERNAL);
}

static void test_register_version_gate(void)
{
    static const lv_plugin_vtable vt_abi2 =
        { 2u, 0u, "abi2", other_init, other_fini, other_call };
    static const lv_plugin_vtable vt_abi0 =
        { 0u, 0u, "abi0", other_init, other_fini, other_call };
    static const lv_plugin_vtable vt_newer =
        { LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR + 1u, "newer", other_init, other_fini, other_call };
    lv_host *h = make_host(8u);

    fx_reset();
    CHECK_TRUE(h != NULL);
    /* 注册门用**插件自报的版本**（B8v U-2 / G76）：主版本 2 必须被拒 */
    CHECK_ERR_EQ(lv_host_register(h, &vt_abi2), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_host_register(h, &vt_abi0), E_TYPE_MISMATCH);
    /* 插件要求的次版本高于宿主：拒绝 */
    CHECK_ERR_EQ(lv_host_register(h, &vt_newer), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_host_count(h), 0u);
    /* 自报 1.0 的插件被接受：版本门不是一律拒绝 */
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_other), LV_OK);
    CHECK_U32_EQ(lv_host_count(h), 1u);
}

static void test_register_happy_and_duplicate(void)
{
    lv_host *h = make_host(8u);
    bool found = false;
    uint32_t used0;

    fx_reset();
    CHECK_TRUE(h != NULL);
    used0 = (uint32_t)lv_arena_used(g_arena);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);
    CHECK_U32_EQ(lv_host_count(h), 1u);
    /* 注册路径零分配：id 复制进预分配槽位 */
    CHECK_U32_EQ(lv_arena_used(g_arena), used0);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_REGISTERED);
    CHECK_TRUE(found == true);
    /* id 是身份：重复注册必须被拒，且不覆盖原登记项 */
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), E_TYPE_MISMATCH);
    CHECK_ERR_EQ(lv_host_register(h, &(const lv_plugin_vtable){ LV_PLUGIN_ABI_MAJOR, LV_PLUGIN_ABI_MINOR, "probe", other_init, other_fini, other_call }), E_TYPE_MISMATCH);
    CHECK_U32_EQ(lv_host_count(h), 1u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_REGISTERED);
    CHECK_TRUE(found == true);
}

static void test_register_id_copy_semantics(void)
{
    lv_host *h = make_host(8u);
    bool found = false;
    char want[80];
    char copy_buf[80];

    fx_reset();
    CHECK_TRUE(h != NULL);
    set_id(g_id_buf, 63u, 'a');
    (void)memcpy(copy_buf, g_id_buf, sizeof copy_buf);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_mutable_id), LV_OK);
    /* 注册时复制 id：之后改源缓冲不得改变登记项身份 */
    set_id(g_id_buf, 63u, 'b');
    CHECK_STATE_EQ(state_of(h, copy_buf, &found), PLUGIN_REGISTERED);
    CHECK_TRUE(found == true);
    CHECK_STATE_EQ(state_of(h, g_id_buf, &found), PLUGIN__COUNT);
    CHECK_TRUE(found == false);
    /* 63 字符边界可登记，且可正常初始化 */
    CHECK_ERR_EQ(lv_host_init(h, copy_buf), LV_OK);
    CHECK_STATE_EQ(state_of(h, copy_buf, &found), PLUGIN_READY);
    (void)want;
}

static void test_register_capacity_full_and_slot_reuse(void)
{
    lv_host *h = make_host(2u);

    fx_reset();
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_cap_a), LV_OK);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_cap_b), LV_OK);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_cap_c), E_ARENA_FULL);
    CHECK_U32_EQ(lv_host_count(h), 2u);
    /* 注销一个后可复用槽位，且唯一性检查跨空闲链仍可靠 */
    CHECK_ERR_EQ(lv_host_unregister(h, "cap_a"), LV_OK);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_cap_c), LV_OK);
    CHECK_U32_EQ(lv_host_count(h), 2u);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_cap_a), E_ARENA_FULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_cap_b), E_TYPE_MISMATCH);
}

/* ---------- 4. 生命周期：fini 是 init 的逆 ---------- */

static void test_lifecycle_roundtrip(void)
{
    lv_host *h = make_host(8u);
    bool found = true;

    fx_reset();
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);

    /* 未 init：call / fini 都必须是 E_NOT_READY，且插件回调未被调用 */
    CHECK_ERR_EQ(lv_host_call(h, "probe", 1u, 2u), E_NOT_READY);
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), E_NOT_READY);
    CHECK_U32_EQ(g_fx.call_calls, 0u);
    CHECK_U32_EQ(g_fx.fini_calls, 0u);

    /* init：成功后 READY */
    CHECK_ERR_EQ(lv_host_init(h, "probe"), LV_OK);
    CHECK_U32_EQ(g_fx.init_calls, 1u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_READY);
    CHECK_TRUE(found == true);
    /* 回调上下文：只有 arena 与不透明 host，ABI 版本由宿主填写 */
    CHECK_TRUE(g_fx.ctx_ok_in_init);
    /* 回调期间状态仍是迁移前态（不存在半初始化中间态） */
    CHECK_TRUE(g_fx.found_in_init);
    CHECK_STATE_EQ(g_fx.state_in_init, PLUGIN_REGISTERED);
    /* 回调期间重入改状态：四条路径全部 E_NOT_READY */
    CHECK_ERR_EQ(g_fx.re_register_self_rc, E_NOT_READY);
    CHECK_ERR_EQ(g_fx.re_register_other_rc, E_NOT_READY);
    CHECK_ERR_EQ(g_fx.re_init_rc, E_NOT_READY);
    CHECK_ERR_EQ(g_fx.re_fini_rc, E_NOT_READY);
    CHECK_ERR_EQ(g_fx.re_unregister_rc, E_NOT_READY);
    /* 插件确实能从 ctx->arena 分配（窄签名只给 arena 与不透明 host） */
    CHECK_TRUE(g_fx.alloc_ok);
    CHECK_TRUE(g_fx.arena_used_after > g_fx.arena_used_before);

    /* call 透传 op/arg */
    CHECK_ERR_EQ(lv_host_call(h, "probe", 0x1122334455667788ULL, 0x99u), LV_OK);
    CHECK_U32_EQ(g_fx.call_calls, 1u);
    CHECK_TRUE(g_fx.last_op == 0x1122334455667788ULL);
    CHECK_TRUE(g_fx.last_arg == 0x99u);
    CHECK_TRUE(g_fx.ctx_ok_in_call);

    /* 重复 init 被拒 */
    CHECK_ERR_EQ(lv_host_init(h, "probe"), E_NOT_READY);
    CHECK_U32_EQ(g_fx.init_calls, 1u);

    /* fini：成功后回到注册态（init 的逆） */
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), LV_OK);
    CHECK_U32_EQ(g_fx.fini_calls, 1u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_REGISTERED);
    CHECK_TRUE(found == true);
    CHECK_TRUE(g_fx.ctx_ok_in_fini);
    /* fini 回调期间状态仍是 READY（逆尚未完成） */
    CHECK_TRUE(g_fx.found_in_fini);
    CHECK_STATE_EQ(g_fx.state_in_fini, PLUGIN_READY);
    CHECK_ERR_EQ(g_fx.re_register_self_rc, E_NOT_READY);
    CHECK_ERR_EQ(g_fx.re_unregister_rc, E_NOT_READY);

    /* fini 之后不能再 call；重复 fini 被拒 */
    CHECK_ERR_EQ(lv_host_call(h, "probe", 3u, 4u), E_NOT_READY);
    CHECK_U32_EQ(g_fx.call_calls, 1u);
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), E_NOT_READY);
    CHECK_U32_EQ(g_fx.fini_calls, 1u);

    /* 往返性质：init(fini(x)) = x —— fini 后可再次 init */
    CHECK_ERR_EQ(lv_host_init(h, "probe"), LV_OK);
    CHECK_U32_EQ(g_fx.init_calls, 2u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_READY);

    /* 未 fini 不能注销 */
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), E_NOT_READY);
    CHECK_U32_EQ(lv_host_count(h), 1u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_READY);

    /* fini 之后再注销：成功；同样的 id 可重新注册（新登记） */
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), LV_OK);
    CHECK_U32_EQ(g_fx.fini_calls, 2u);
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), LV_OK);
    CHECK_U32_EQ(lv_host_count(h), 0u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN__COUNT);
    CHECK_TRUE(found == false);
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_REGISTERED);
    CHECK_TRUE(found == true);
}

static void test_failed_init_path(void)
{
    lv_host *h = make_host(8u);
    bool found = true;

    fx_reset();
    g_fx.init_rc = E_INTERNAL;
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);
    CHECK_ERR_EQ(lv_host_init(h, "probe"), E_INTERNAL);
    CHECK_U32_EQ(g_fx.init_calls, 1u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_FAILED);
    /* FAILED：init / call 仍不可走（不可复活到服务态） */
    CHECK_ERR_EQ(lv_host_init(h, "probe"), E_NOT_READY);
    CHECK_ERR_EQ(lv_host_call(h, "probe", 1u, 1u), E_NOT_READY);
    CHECK_U32_EQ(g_fx.init_calls, 1u);
    CHECK_U32_EQ(g_fx.call_calls, 0u);
    /* B8v U-1 / G75：必须先 fini，直接注销被拒（partial effect 不得静默丢弃） */
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), E_NOT_READY);
    CHECK_U32_EQ(lv_host_count(h), 1u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_FAILED);
    /* 成功的 fini 清理 partial effect 并回到注册态 -> 可以注销 */
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), LV_OK);
    CHECK_U32_EQ(g_fx.fini_calls, 1u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_REGISTERED);
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), LV_OK);
    CHECK_U32_EQ(lv_host_count(h), 0u);
}

static void test_failed_fini_path(void)
{
    lv_host *h = make_host(8u);
    bool found = true;

    fx_reset();
    g_fx.fini_rc = E_DRAINING;
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);
    CHECK_ERR_EQ(lv_host_init(h, "probe"), LV_OK);
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), E_DRAINING);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_FAILED);
    /* 逆未完成：不得假装回到注册态，也不能直接注销 */
    CHECK_ERR_EQ(lv_host_init(h, "probe"), E_NOT_READY);
    CHECK_ERR_EQ(lv_host_call(h, "probe", 1u, 1u), E_NOT_READY);
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), E_NOT_READY);
    CHECK_U32_EQ(lv_host_count(h), 1u);
    /* B8v U-1 / G75：FAILED 允许重试 fini（逆义务留了可达路径） */
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), E_DRAINING);
    CHECK_U32_EQ(g_fx.fini_calls, 2u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_FAILED);
    CHECK_STATE_EQ(g_fx.state_in_fini, PLUGIN_FAILED); /* 回调期间仍是迁移前态 */
    g_fx.fini_rc = LV_OK;
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), LV_OK);
    CHECK_U32_EQ(g_fx.fini_calls, 3u);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_REGISTERED);
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), LV_OK);
}

/* ---------- 5. 三态 x 四操作：12 格穷尽 ---------- */

/* 把插件驱动到目标态；返回 host 或 NULL。 */
static lv_host *drive_to(lv_plugin_state target)
{
    lv_host *h = make_host(8u);
    bool found = false;

    fx_reset();
    if (h == NULL) {
        return NULL;
    }
    if (lv_host_register(h, &g_vt_probe) != LV_OK) {
        return NULL;
    }
    if (target == PLUGIN_READY) {
        if (lv_host_init(h, "probe") != LV_OK) {
            return NULL;
        }
    } else if (target == PLUGIN_FAILED) {
        g_fx.init_rc = E_INTERNAL;
        if (lv_host_init(h, "probe") != E_INTERNAL) {
            return NULL;
        }
    }
    (void)state_of(h, "probe", &found);
    return found ? h : NULL;
}

static void test_ops_x_states_exhaustive(void)
{
    uint32_t st;
    uint32_t op;

    for (st = 0u; st < (uint32_t)PLUGIN__COUNT; ++st) {
        for (op = 0u; op < 4u; ++op) {
            lv_host *h = drive_to((lv_plugin_state)st);
            lv_err rc;
            bool found = true;
            lv_err expected;

            CHECK_TRUE(h != NULL);
            if (h == NULL) {
                continue;
            }
            /* 期望由「状态机语义」写出，不抄实现表（B8v U-1/G75 新前置集）：
             *   INIT 仅在 REGISTERED；FINI 在 READY 与 FAILED；CALL 仅在 READY；
             *   UNREGISTER 仅在 REGISTERED（FAILED 必须先 fini）。 */
            switch (op) {
            case 0u: /* init */
                expected = (st == (uint32_t)PLUGIN_REGISTERED) ? LV_OK : E_NOT_READY;
                rc = lv_host_init(h, "probe");
                break;
            case 1u: /* fini */
                expected = (st == (uint32_t)PLUGIN_READY || st == (uint32_t)PLUGIN_FAILED)
                               ? LV_OK : E_NOT_READY;
                rc = lv_host_fini(h, "probe");
                break;
            case 2u: /* call */
                expected = (st == (uint32_t)PLUGIN_READY) ? LV_OK : E_NOT_READY;
                rc = lv_host_call(h, "probe", 0u, 0u);
                break;
            default: /* unregister */
                expected = (st == (uint32_t)PLUGIN_REGISTERED) ? LV_OK : E_NOT_READY;
                rc = lv_host_unregister(h, "probe");
                break;
            }
            CHECK_ERR_EQ(rc, expected);
            /* 后置：允许的迁移生效；拒绝的迁移不改状态 */
            if (rc == LV_OK) {
                if (op == 0u) {
                    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_READY);
                } else if (op == 1u) {
                    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_REGISTERED);
                } else if (op == 3u) {
                    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN__COUNT);
                    CHECK_TRUE(found == false);
                }
            } else {
                bool still = false;
                CHECK_STATE_EQ(state_of(h, "probe", &still), (lv_plugin_state)st);
                CHECK_TRUE(still == true);
            }
        }
    }
}

/* ---------- 6. 外部代码返回值归一化（14.7 闭集） ---------- */

static void test_plugin_rc_normalization(void)
{
    lv_host *h = make_host(8u);
    bool found = true;

    fx_reset();
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);

    /* init 返回闭集外值：不得穿透，状态必须 FAILED */
    g_fx.init_rc = (lv_err)7;
    CHECK_ERR_EQ(lv_host_init(h, "probe"), E_INTERNAL);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_FAILED);
    /* U-1/G75：FAILED 必须先 fini 才能注销 */
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), E_NOT_READY);
    g_fx.init_rc = LV_OK;
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), LV_OK);
    CHECK_ERR_EQ(lv_host_unregister(h, "probe"), LV_OK);

    /* call 返回闭集外值：归一化 E_INTERNAL，但不改变生命周期态 */
    fx_reset();
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);
    CHECK_ERR_EQ(lv_host_init(h, "probe"), LV_OK);
    g_fx.call_rc = (lv_err)200;
    CHECK_ERR_EQ(lv_host_call(h, "probe", 1u, 1u), E_INTERNAL);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_READY);

    /* 闭集内的失败码原样透传（不吞、不改写） */
    g_fx.call_rc = E_OUT_OF_SCOPE;
    CHECK_ERR_EQ(lv_host_call(h, "probe", 1u, 1u), E_OUT_OF_SCOPE);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_READY);
    g_fx.fini_rc = E_LEASE_EXPIRED;
    CHECK_ERR_EQ(lv_host_fini(h, "probe"), E_LEASE_EXPIRED);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_FAILED);
}

/* ---------- 7. call 时序与嵌套 ---------- */

static void test_nested_call_allowed_mutation_blocked(void)
{
    lv_host *h = make_host(8u);
    bool found = false;

    fx_reset();
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_other), LV_OK);
    CHECK_ERR_EQ(lv_host_init(h, "probe"), LV_OK);
    CHECK_ERR_EQ(lv_host_init(h, "other"), LV_OK);

    /* call 里嵌套 call 另一个插件：允许（不改变宿主登记状态） */
    CHECK_ERR_EQ(lv_host_call(h, "probe", OP_NESTED_CALL, 0u), LV_OK);
    CHECK_ERR_EQ(g_fx.nested_call_rc, LV_OK);
    CHECK_U32_EQ(g_fx2.call_calls, 1u);
    CHECK_TRUE(g_fx2.last_op == 7u);
    CHECK_TRUE(g_fx2.last_arg == 8u);
    /* 但嵌套 registry 变更（注销 other）必须被拒，other 仍在 */
    CHECK_ERR_EQ(g_fx.nested_unregister_rc, E_NOT_READY);
    CHECK_U32_EQ(lv_host_count(h), 2u);
    CHECK_STATE_EQ(state_of(h, "other", &found), PLUGIN_READY);
}

/* ---------- 8. 状态 / 计数 ---------- */

static void test_state_and_count(void)
{
    lv_host *h = make_host(8u);
    bool found = false;

    fx_reset();
    CHECK_TRUE(h != NULL);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_other), LV_OK);
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_cap_a), LV_OK);
    CHECK_U32_EQ(lv_host_count(h), 3u);

    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_REGISTERED);
    CHECK_TRUE(found == true);
    CHECK_STATE_EQ(state_of(h, "other", &found), PLUGIN_REGISTERED);
    CHECK_STATE_EQ(state_of(h, "cap_a", &found), PLUGIN_REGISTERED);

    CHECK_ERR_EQ(lv_host_init(h, "probe"), LV_OK);
    CHECK_STATE_EQ(state_of(h, "probe", &found), PLUGIN_READY);
    g_fx2.init_rc = E_INTERNAL;
    CHECK_ERR_EQ(lv_host_init(h, "other"), E_INTERNAL);
    CHECK_STATE_EQ(state_of(h, "other", &found), PLUGIN_FAILED);
    CHECK_STATE_EQ(state_of(h, "cap_a", &found), PLUGIN_REGISTERED);

    /* 计数含不可服务态（登记表口径，不是可服务口径） */
    CHECK_U32_EQ(lv_host_count(h), 3u);
    /* U-1/G75：FAILED 不能直接注销；fini 后回到 REGISTERED 才可注销 */
    CHECK_ERR_EQ(lv_host_unregister(h, "other"), E_NOT_READY);
    CHECK_U32_EQ(lv_host_count(h), 3u);
    g_fx2.init_rc = LV_OK;
    CHECK_ERR_EQ(lv_host_fini(h, "other"), LV_OK);
    CHECK_ERR_EQ(lv_host_unregister(h, "other"), LV_OK);
    CHECK_U32_EQ(lv_host_count(h), 2u);

    /* 未命中：found=false + 闭集哨兵，不得冒名三态 */
    CHECK_STATE_EQ(state_of(h, "absent", &found), PLUGIN__COUNT);
    CHECK_TRUE(found == false);
    /* 入参缺失：不崩溃，found 置 false */
    found = true;
    CHECK_STATE_EQ(lv_host_state(NULL, "probe", &found), PLUGIN__COUNT);
    CHECK_TRUE(found == false);
    found = true;
    CHECK_STATE_EQ(lv_host_state(h, NULL, &found), PLUGIN__COUNT);
    CHECK_TRUE(found == false);
    CHECK_STATE_EQ(lv_host_state(h, "probe", NULL), PLUGIN__COUNT);
}

static void test_state_names(void)
{
    static const char *const valid[] = { "REGISTERED", "READY", "FAILED" };
    const char *name;
    size_t i;

    CHECK_TRUE(strcmp(lv_plugin_state_name(PLUGIN_REGISTERED), "REGISTERED") == 0);
    CHECK_TRUE(strcmp(lv_plugin_state_name(PLUGIN_READY), "READY") == 0);
    CHECK_TRUE(strcmp(lv_plugin_state_name(PLUGIN_FAILED), "FAILED") == 0);

    /* 哨兵与闭集外造型：非 NULL 且不冒名三态 */
    name = lv_plugin_state_name(PLUGIN__COUNT);
    CHECK_TRUE(name != NULL);
    CHECK_TRUE(strcmp(name, "INVALID_PLUGIN_STATE") == 0);
    name = lv_plugin_state_name((lv_plugin_state)99);
    CHECK_TRUE(name != NULL);
    CHECK_TRUE(strcmp(name, "INVALID_PLUGIN_STATE") == 0);
    for (i = 0u; i < 3u; ++i) {
        CHECK_TRUE(strcmp(name, valid[i]) != 0);
    }
}

/* ---------- 9. consistency：半初始化中间态只能由闭集外状态构造 ---------- */

/* 测试专用内部符号（host.c 末尾，不进公共头） */
extern bool lv_host__inject_state(lv_host *h, const char *id, unsigned raw);

static void test_consistency(void)
{
    lv_host *h = make_host(8u);
    bool found = false;

    fx_reset();
    CHECK_TRUE(h != NULL);
    /* 空宿主：全称命题在空集上为真 */
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_LEGAL);

    CHECK_ERR_EQ(lv_host_register(h, &g_vt_probe), LV_OK);
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_LEGAL);
    CHECK_ERR_EQ(lv_host_init(h, "probe"), LV_OK);
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_LEGAL);
    /* 回调进行中的宿主（由 init 内部证据覆盖）：回调期间 consistency 仍 LEGAL，
     * 因为槽位状态是注册态而不是「第 4 态」——见 test_lifecycle_roundtrip。 */

    CHECK_ERR_EQ(lv_host_register(h, &g_vt_other), LV_OK);
    g_fx2.init_rc = E_INTERNAL;
    CHECK_ERR_EQ(lv_host_init(h, "other"), E_INTERNAL);
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_LEGAL); /* READY + FAILED 混合仍合法 */

    /* 注入闭集外状态：consistency 必须检出 PROBLEM（这是「半初始化中间态」的唯一可构造形态） */
    CHECK_TRUE(lv_host__inject_state(h, "probe", 3u));  /* 3 == PLUGIN__COUNT 哨兵 */
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_PROBLEM);
    CHECK_TRUE(lv_host__inject_state(h, "probe", 99u));
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_PROBLEM);
    /* 查询不替损坏状态挑一个「看起来合法」的值：原样返回，伪造必被 consistency 抓 */
    CHECK_STATE_EQ(state_of(h, "probe", &found), (lv_plugin_state)99);
    CHECK_TRUE(found == true);
    /* 修复后回到 LEGAL */
    CHECK_TRUE(lv_host__inject_state(h, "probe", (unsigned)PLUGIN_READY));
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_LEGAL);
    /* 注入接口自身的边界：未知 id / NULL / >255 全部拒绝 */
    CHECK_TRUE(!lv_host__inject_state(h, "absent", 0u));
    CHECK_TRUE(!lv_host__inject_state(NULL, "probe", 0u));
    CHECK_TRUE(!lv_host__inject_state(h, NULL, 0u));
    CHECK_TRUE(!lv_host__inject_state(h, "probe", 256u));
}

/* ---------- 10. 窄签名（结构层面） ---------- */

static void test_ctx_narrow_signature(void)
{
    /* 窄签名的结构判据：ctx = 2 个 u32 + 2 个指针，无第三个指针/无内核类型字段。
     * 任何加宽（例如塞进 lv_registry* / 长度 / 容量）都会让下列等式失败。 */
    CHECK_TRUE(sizeof(lv_plugin_ctx) == 2u * sizeof(void *) + 2u * sizeof(uint32_t));
    CHECK_U32_EQ((uint32_t)offsetof(lv_plugin_ctx, abi_major), 0u);
    CHECK_U32_EQ((uint32_t)offsetof(lv_plugin_ctx, abi_minor), (uint32_t)sizeof(uint32_t));
    CHECK_U32_EQ((uint32_t)offsetof(lv_plugin_ctx, arena),
                 (uint32_t)(2u * sizeof(uint32_t)));
    CHECK_U32_EQ((uint32_t)offsetof(lv_plugin_ctx, host),
                 (uint32_t)(2u * sizeof(uint32_t) + sizeof(void *)));
    /* 字段类型层面的可检查事实：host 是 void*（不透明），arena 是 lv_arena*。
     * 运行期无法证明「没有更多字段」，故另有负例 neg_plugin_ctx_narrow 做结构绊线。 */
    CHECK_TRUE(sizeof(((lv_plugin_ctx *)0)->host) == sizeof(void *));
}

/* ---------- 11. 空/未登记/边界 id 的输入处理 ---------- */

static void test_null_and_unknown_inputs(void)
{
    lv_host *h = make_host(8u);
    char id64[80];

    fx_reset();
    CHECK_TRUE(h != NULL);
    set_id(id64, 64u, 'z');

    CHECK_ERR_EQ(lv_host_init(NULL, "x"), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_init(h, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_call(NULL, "x", 0u, 0u), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_call(h, NULL, 0u, 0u), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_fini(NULL, "x"), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_fini(h, NULL), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_unregister(NULL, "x"), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_unregister(h, NULL), E_INTERNAL);

    /* 未登记 id：存在性失败只返回码，绝不崩溃（I2） */
    CHECK_ERR_EQ(lv_host_init(h, "absent"), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_host_call(h, "absent", 0u, 0u), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_host_fini(h, "absent"), E_STALE_HANDLE);
    CHECK_ERR_EQ(lv_host_unregister(h, "absent"), E_STALE_HANDLE);

    /* 超长 / 空 id：不可能被登记，入口与 register 同口径拒绝 */
    CHECK_ERR_EQ(lv_host_init(h, id64), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_call(h, id64, 0u, 0u), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_fini(h, id64), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_unregister(h, id64), E_INTERNAL);
    CHECK_ERR_EQ(lv_host_init(h, ""), E_INTERNAL);
    CHECK_U32_EQ(lv_host_count(h), 0u);
    CHECK_TRI_EQ(lv_host_consistency(h), TRI_LEGAL);
}

/* ---------- 12. 热路径零分配 ---------- */

static void test_zero_alloc_hot_path(void)
{
    lv_host *h;
    uint32_t used;

    fx_reset();
    h = make_host(4u);
    CHECK_TRUE(h != NULL);
    used = (uint32_t)lv_arena_used(g_arena);

    CHECK_ERR_EQ(lv_host_register(h, &g_vt_other), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), used);
    CHECK_ERR_EQ(lv_host_init(h, "other"), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), used);
    CHECK_ERR_EQ(lv_host_call(h, "other", 1u, 2u), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), used);
    CHECK_ERR_EQ(lv_host_fini(h, "other"), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), used);
    CHECK_ERR_EQ(lv_host_unregister(h, "other"), LV_OK);
    CHECK_U32_EQ(lv_arena_used(g_arena), used);
    /* 注销不归还 arena（bump 分配器语义）：只证明热路径不新增消耗 */
    CHECK_TRUE(lv_arena_used(g_arena) == used);
}

/* ---------- 13. 与负例一一对应的“核心拒绝”再断言 ---------- */

static void test_required_negative_expectations_are_false(void)
{
    /* 这些断言与 tests/negative/neg_plugin_*.c 的主张逐条对应：
     * 单测里再断言一次，使「负例是否真的指向被拒绝的行为」在本文件内自证。 */
    lv_host *h = make_host(8u);
    bool found = false;

    fx_reset();
    CHECK_TRUE(h != NULL);

    /* ABI 主版本 2 不被接受（负例 1） */
    CHECK_TRUE(lv_host_check_abi(2u, 0u) == E_TYPE_MISMATCH);
    /* 三成员缺失均被拒（负例 2/3/4） */
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_null_init), E_TYPE_MISMATCH);
    CHECK_TRUE(lv_host_register(h, &g_vt_null_fini) == E_TYPE_MISMATCH);
    CHECK_TRUE(lv_host_register(h, &g_vt_null_call) == E_TYPE_MISMATCH);
    /* 未 init 就 fini / 重复 fini / 未 fini 就注销（负例 5/6/7） */
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_other), LV_OK);
    CHECK_TRUE(lv_host_fini(h, "other") == E_NOT_READY);
    CHECK_ERR_EQ(lv_host_init(h, "other"), LV_OK);
    CHECK_ERR_EQ(lv_host_fini(h, "other"), LV_OK);
    CHECK_TRUE(lv_host_fini(h, "other") == E_NOT_READY);
    CHECK_ERR_EQ(lv_host_init(h, "other"), LV_OK);
    CHECK_TRUE(lv_host_unregister(h, "other") == E_NOT_READY);
    CHECK_STATE_EQ(state_of(h, "other", &found), PLUGIN_READY);
    CHECK_TRUE(found == true);
    /* U-1/G75：FAILED 不能直接注销；fini 必须可达（负例 failed_unfini_unregister /
     * failed_fini_unreachable） */
    CHECK_ERR_EQ(lv_host_fini(h, "other"), LV_OK);
    CHECK_ERR_EQ(lv_host_unregister(h, "other"), LV_OK);
    g_fx2.init_rc = E_INTERNAL;
    CHECK_ERR_EQ(lv_host_register(h, &g_vt_other), LV_OK);
    CHECK_ERR_EQ(lv_host_init(h, "other"), E_INTERNAL);
    CHECK_TRUE(lv_host_unregister(h, "other") == E_NOT_READY);
    g_fx2.init_rc = LV_OK;
    CHECK_TRUE(lv_host_fini(h, "other") == LV_OK);
    CHECK_ERR_EQ(lv_host_unregister(h, "other"), LV_OK);
    /* U-2/G76：自报 major-2 的 vtable 被注册门拒绝（负例 self_abi_mismatch） */
    CHECK_TRUE(lv_host_register(h, &(const lv_plugin_vtable)
        { 2u, 0u, "abi2", other_init, other_fini, other_call }) == E_TYPE_MISMATCH);
}

/* ---------- main ---------- */

int main(void)
{
    g_arena = lv_arena_create(G_ARENA_BYTES);
    if (g_arena == NULL) {
        (void)fprintf(stderr, "FATAL: cannot create test arena\n");
        return 1;
    }

    test_check_abi();
    test_entry_handshake();
    test_create_rejects_bad_arguments();
    test_create_ok_and_empty();
    test_create_arena_exhaustion();
    test_register_rejects_invalid();
    test_register_rejects_null_members();
    test_register_version_gate();
    test_register_happy_and_duplicate();
    test_register_id_copy_semantics();
    test_register_capacity_full_and_slot_reuse();
    test_lifecycle_roundtrip();
    test_failed_init_path();
    test_failed_fini_path();
    test_ops_x_states_exhaustive();
    test_plugin_rc_normalization();
    test_nested_call_allowed_mutation_blocked();
    test_state_and_count();
    test_state_names();
    test_consistency();
    test_ctx_narrow_signature();
    test_null_and_unknown_inputs();
    test_zero_alloc_hot_path();
    test_required_negative_expectations_are_false();

    lv_arena_destroy(g_arena);

    (void)printf("unit test_plugin: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "RESULT: FAIL\n");
        return 1;
    }
    (void)printf("RESULT: PASS\n");
    return 0;
}
