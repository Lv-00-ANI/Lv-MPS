/* tests/unit/test_blocks.c -- B3-b 元协议七块与装载链单元测试（必须 PASS）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 覆盖（七块 + 三条判据）：
 *   A 入口与自检：创建 / 固定点清单 / 8 项自检 / I-R1 / I-R2 / I-R3
 *   B 模块组加载：schema 门 -> 预检 -> 登记（逆先于效果）
 *   C 插件加载  ：协议先于实现（加载序硬约束）
 *   D 卸载      ：逆日志 LIFO + 快照逐字节等价 + 差异为空
 *   E 激活      ：加载序与激活序正交；激活的逆回到旧值
 *   F 自举三抓手：序列化 / 接管 / 开始服务（与交接同构，I-D）
 *   G 域表      ：四域容器、容量、槽位复用、跨域隔离
 * 三层：等价类（合法/非法/缺语境）、边界（容量/长度/NULL）、
 *       性质（I-R3、I0、R-2、I-D、快照等价、原子性）。
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "meta/blocks.h"

static unsigned g_checks = 0u;
static unsigned g_failures = 0u;

#define CHECK_TRUE(cond)                                                          \
    do {                                                                          \
        ++g_checks;                                                               \
        if (!(cond)) {                                                            \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                         \
    } while (0)

#define CHECK_ERR(actual, expected)                                               \
    do {                                                                          \
        lv_err a_ = (actual);                                                     \
        lv_err x_ = (expected);                                                   \
        ++g_checks;                                                               \
        if (a_ != x_) {                                                           \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  err %s(%d) != %s(%d)\n",          \
                          __FILE__, __LINE__, lv_err_name(a_), (int)a_,            \
                          lv_err_name(x_), (int)x_);                              \
        }                                                                         \
    } while (0)

#define CHECK_U32(actual, expected)                                               \
    do {                                                                          \
        uint32_t a_ = (uint32_t)(actual);                                         \
        uint32_t x_ = (uint32_t)(expected);                                       \
        ++g_checks;                                                               \
        if (a_ != x_) {                                                           \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  %u != %u\n", __FILE__, __LINE__,   \
                          (unsigned)a_, (unsigned)x_);                            \
        }                                                                         \
    } while (0)

#define CHECK_STR(actual, expected)                                               \
    do {                                                                          \
        const char *a_ = (actual);                                                \
        const char *x_ = (expected);                                              \
        ++g_checks;                                                               \
        if (a_ == NULL || x_ == NULL || strcmp(a_, x_) != 0) {                    \
            ++g_failures;                                                         \
            (void)fprintf(stderr, "FAIL %s:%d  \"%s\" != \"%s\"\n", __FILE__,     \
                          __LINE__, a_ ? a_ : "(null)", x_ ? x_ : "(null)");      \
        }                                                                         \
    } while (0)

/* I-R3：checked == passes + failures + unknowns */
#define CHECK_IR3(r)                                                              \
    CHECK_TRUE((r).checked == (uint32_t)((r).passes + (r).failures + (r).unknowns))

/* 合法的固定点检查入口（定义在 A 块测试之后，此处先声明） */
static lv_tri test_fp_ok(const lv_meta *m, void *user);

/* ------------------------------------------------------------------ 夹具 */

#define H_STORAGE "9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a"
#define H_AUDIT   "e49a8f55bebaa92613ed202697d1743f431863e2b606abd1f85b4f0222597dac"
#define H_RUNTIME "2a1e7ef9f5525386626a6e14348ce67a1c35f64807d200d16fd44678cf4a5b2c"
#define H_IFACE   "c377370924b12c044fb2d205cbe99eef7025cd6c82de982827552bf9ca373b92"
#define C_STORAGE "content:" H_STORAGE
#define C_AUDIT   "content:" H_AUDIT
#define C_RUNTIME "content:" H_RUNTIME

/* 模块组：声明两条协议（协议先于实现的「协议」来源） */
static const char *Y_MOD_CORE =
    "module: core_group\n"
    "protocols:\n"
    "  - id: demo.storage\n"
    "    version: 1.0\n"
    "    interface_hash: " H_STORAGE "\n"
    "  - id: demo.audit\n"
    "    version: 1.0\n"
    "    interface_hash: " H_AUDIT "\n";

static const char *Y_MOD_SOLO = "module: solo_group\n";

static const char *Y_MOD_DEP =
    "module: dep_group\n"
    "requires_modules:\n"
    "  - core_group\n";

static const char *Y_MOD_UNKNOWN_DEP =
    "module: dep_group\n"
    "requires_modules:\n"
    "  - ghost_core\n";

static const char *Y_MOD_BAD_NAME = "module: BadName\n";

static const char *Y_MOD_PROTO_DUP =
    "module: other_group\n"
    "protocols:\n"
    "  - id: demo.storage\n"
    "    version: 1.0\n"
    "    interface_hash: " H_STORAGE "\n";

/* 插件：实现 demo.storage（需要模块组先声明该协议） */
static const char *Y_PL_A =
    "id: plugin_a\n"
    "version: 1.0\n"
    "interface_hash: " H_IFACE "\n"
    "handover_class: stateless\n"
    "implements:\n"
    "  - id: demo.storage@1.0\n"
    "    content: " C_STORAGE "\n";

static const char *Y_PL_B =
    "id: plugin_b\n"
    "version: 1.0\n"
    "interface_hash: " H_IFACE "\n"
    "handover_class: stateless\n"
    "implements:\n"
    "  - id: demo.audit@1.0\n"
    "    content: " C_AUDIT "\n";

static const char *Y_PL_NONE =
    "id: plugin_none\n"
    "version: 1.0\n"
    "interface_hash: " H_IFACE "\n"
    "handover_class: stateless\n";

static const char *Y_PL_REQUIRES =
    "id: plugin_req\n"
    "version: 1.0\n"
    "interface_hash: " H_IFACE "\n"
    "handover_class: stateless\n"
    "requires:\n"
    "  - id: demo.runtime@1.0\n"
    "    content: " C_RUNTIME "\n";

static const char *Y_PL_BAD_HANDOVER =
    "id: plugin_bad\n"
    "version: 1.0\n"
    "interface_hash: " H_IFACE "\n"
    "handover_class: hybrid\n";

/* 64 字符 id：schema §11.4 允许（<=64），登记表 char[64] 存不下（须留 NUL）。 */
static const char *Y_PL_ID64 =
    "id: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n"
    "version: 1.0\n"
    "interface_hash: " H_IFACE "\n"
    "handover_class: stateless\n";

typedef struct {
    lv_arena    *state;
    lv_arena    *reg_arena;
    lv_arena    *scratch;
    lv_arena    *snap_arena;
    lv_registry *reg;
    lv_meta     *m;
} env;

static bool env_open(env *e, uint32_t entry_cap, uint32_t proto_cap, uint32_t journal_cap)
{
    lv_meta_config cfg;

    (void)memset(e, 0, sizeof *e);
    e->state = lv_arena_create(4u << 20);
    e->reg_arena = lv_arena_create(1u << 20);
    e->scratch = lv_arena_create(1u << 20);
    e->snap_arena = lv_arena_create(4u << 20);
    if (e->state == NULL || e->reg_arena == NULL || e->scratch == NULL
        || e->snap_arena == NULL) {
        return false;
    }
    e->reg = lv_reg_create(e->reg_arena, 32u);
    if (e->reg == NULL) {
        return false;
    }
    cfg.entry_capacity = entry_cap;
    cfg.protocol_capacity = proto_cap;
    cfg.journal_capacity = journal_cap;
    e->m = lv_meta_create(e->state, e->reg, &cfg);
    return e->m != NULL;
}

static void env_close(env *e)
{
    lv_arena_destroy(e->state);
    lv_arena_destroy(e->reg_arena);
    lv_arena_destroy(e->scratch);
    lv_arena_destroy(e->snap_arena);
    (void)memset(e, 0, sizeof *e);
}

/* 语境 CTX-1 子集：已知模块 core_group + 三条协议。 */
static lv_ctx *make_ctx(env *e, bool with_runtime)
{
    lv_ctx *ctx = lv_ctx_create(e->scratch);

    if (ctx == NULL) {
        return NULL;
    }
    if (lv_ctx_add_module(ctx, "core_group") != LV_OK) {
        return NULL;
    }
    if (lv_ctx_add_protocol(ctx, "demo.storage@1.0", C_STORAGE) != LV_OK) {
        return NULL;
    }
    if (lv_ctx_add_protocol(ctx, "demo.audit@1.0", C_AUDIT) != LV_OK) {
        return NULL;
    }
    if (with_runtime && lv_ctx_add_protocol(ctx, "demo.runtime@1.0", C_RUNTIME) != LV_OK) {
        return NULL;
    }
    return ctx;
}

static lv_tri load_text(env *e, const char *text, lv_load_kind kind, const lv_ctx *ctx,
                        lv_load_result *out)
{
    return lv_meta_load_text(e->m, e->scratch, text, strlen(text), kind, ctx, out);
}

/* 加载成功：LEGAL + LV_OK + 有加载序/组号 + schema 记账非零 */
static void expect_load_ok(env *e, const char *text, lv_load_kind kind, const lv_ctx *ctx,
                           uint32_t expect_seq)
{
    lv_load_result r;
    lv_tri         t = load_text(e, text, kind, ctx, &r);

    CHECK_TRUE(t == TRI_LEGAL);
    CHECK_ERR(r.err, LV_OK);
    CHECK_TRUE(r.rule == NULL);
    CHECK_U32(r.load_seq, expect_seq);
    CHECK_TRUE(r.group > 0u);
    CHECK_TRUE(r.checks > 0u);
}

/* 快照差异为空（D 的完成判据） */
static void expect_snapshot_equal(env *e, lv_snapshot *snap, const char *tag)
{
    lv_report d;
    bool      eq = lv_meta_snapshot_equal(e->m, snap, &d);

    ++g_checks;
    if (!eq || d.failures != 0u || d.unknowns != 0u
        || d.checked != LV_META_SNAPSHOT_CHECKS || d.expected != LV_META_SNAPSHOT_CHECKS) {
        ++g_failures;
        (void)fprintf(stderr,
                      "FAIL snapshot[%s] eq=%d checked=%u exp=%u p=%u f=%u u=%u\n",
                      tag, (int)eq, d.checked, d.expected, d.passes, d.failures,
                      d.unknowns);
    }
    CHECK_IR3(d);
}

/* 静态规范字节缓冲（快照规范长度 ~8KB，留足余量） */
static unsigned char g_ser[1u << 16];

/* ================================================================== A 块 */

static void test_a_create_rejects_bad_config(void)
{
    lv_arena    *a = lv_arena_create(1u << 16);
    lv_registry *r = lv_reg_create(a, 4u);
    lv_meta_config cfg = { 4u, 4u, 8u };

    CHECK_TRUE(lv_meta_create(NULL, r, &cfg) == NULL);
    CHECK_TRUE(lv_meta_create(a, NULL, &cfg) == NULL);
    CHECK_TRUE(lv_meta_create(a, r, NULL) == NULL);

    cfg.entry_capacity = 0u;
    CHECK_TRUE(lv_meta_create(a, r, &cfg) == NULL);
    cfg.entry_capacity = 4u;
    cfg.protocol_capacity = 0u;
    CHECK_TRUE(lv_meta_create(a, r, &cfg) == NULL);
    cfg.protocol_capacity = 4u;
    cfg.journal_capacity = 0u;
    CHECK_TRUE(lv_meta_create(a, r, &cfg) == NULL);
    cfg.journal_capacity = 8u;
    cfg.entry_capacity = LV_META_CAP_MAX + 1u; /* 超上限：拒绝而不静默截断 */
    CHECK_TRUE(lv_meta_create(a, r, &cfg) == NULL);

    lv_arena_destroy(a);
}

static void test_a_builtin_fixed_points(void)
{
    env e;

    if (!env_open(&e, 4u, 4u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_U32(lv_meta_fixed_point_count(e.m), LV_META_BUILTIN_FIXED_POINTS);
    CHECK_STR(lv_meta_fixed_point_id(e.m, 0u), "kernel.arena");
    CHECK_STR(lv_meta_fixed_point_id(e.m, 1u), "kernel.handletab");
    CHECK_STR(lv_meta_fixed_point_id(e.m, 2u), "kernel.judge");
    CHECK_TRUE(lv_meta_fixed_point_id(e.m, LV_META_BUILTIN_FIXED_POINTS) == NULL);
    CHECK_TRUE(lv_meta_fixed_point_id(NULL, 0u) == NULL);
    /* 固定点不是插件：不在模块/插件域（§1.5.1 判据） */
    {
        lv_meta_view v;
        CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "kernel.arena", &v), E_STALE_HANDLE);
        CHECK_ERR(lv_meta_get(e.m, LV_DOM_MODULE, "kernel.arena", &v), E_STALE_HANDLE);
        CHECK_ERR(lv_meta_get(e.m, LV_DOM_FIXED_POINT, "kernel.arena", &v), LV_OK);
        CHECK_U32(v.type, LV_META_REG_TYPE);
    }
    env_close(&e);
}

static void test_a_register_fixed_point_rules(void)
{
    env         e;
    lv_meta_view v;

    if (!env_open(&e, 4u, 4u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_ERR(lv_meta_register_fixed_point(e.m, "kernel.channel", NULL, NULL), LV_OK);
    CHECK_U32(lv_meta_fixed_point_count(e.m), LV_META_BUILTIN_FIXED_POINTS + 1u);
    /* 重复 id：身份不是标签 */
    CHECK_ERR(lv_meta_register_fixed_point(e.m, "kernel.channel", NULL, NULL),
              E_TYPE_MISMATCH);
    /* 形态非法 */
    CHECK_ERR(lv_meta_register_fixed_point(e.m, "Kernel.Upper", NULL, NULL), E_INTERNAL);
    CHECK_ERR(lv_meta_register_fixed_point(e.m, "", NULL, NULL), E_INTERNAL);
    CHECK_ERR(lv_meta_register_fixed_point(NULL, "kernel.x", NULL, NULL), E_INTERNAL);
    /* 容量：固定点域上界 LV_META_MAX_FIXED_POINTS */
    while (lv_meta_fixed_point_count(e.m) < LV_META_MAX_FIXED_POINTS) {
        char id[32];
        (void)snprintf(id, sizeof id, "kernel.extra_%u", lv_meta_fixed_point_count(e.m));
        CHECK_ERR(lv_meta_register_fixed_point(e.m, id, NULL, NULL), LV_OK);
    }
    CHECK_ERR(lv_meta_register_fixed_point(e.m, "kernel.overflow", NULL, NULL), E_ARENA_FULL);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_FIXED_POINT, "kernel.channel", &v), LV_OK);
    env_close(&e);
}

static void test_a_selfcheck_fresh_is_legal(void)
{
    env       e;
    lv_report r;

    if (!env_open(&e, 4u, 4u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_TRUE(lv_selfcheck(e.m, &r) == TRI_LEGAL);
    CHECK_U32(r.expected, LV_META_SELFCHECK_CHECKS);
    CHECK_U32(r.checked, LV_META_SELFCHECK_CHECKS); /* I-R1/R2：不允许零判据通过 */
    CHECK_U32(r.passes, LV_META_SELFCHECK_CHECKS);
    CHECK_U32(r.failures, 0u);
    CHECK_U32(r.unknowns, 0u);
    CHECK_IR3(r);
    env_close(&e);
}

static void test_a_selfcheck_null_input_undecidable(void)
{
    lv_report r;

    (void)memset(&r, 0, sizeof r);
    /* 输入缺失 -> 无法判定；不得以 LEGAL 兜底（I-R1/I-R2） */
    CHECK_TRUE(lv_selfcheck(NULL, &r) == TRI_UNDECIDABLE);
    CHECK_U32(r.expected, LV_META_SELFCHECK_CHECKS);
    CHECK_U32(r.checked, LV_META_SELFCHECK_CHECKS);
    CHECK_U32(r.unknowns, LV_META_SELFCHECK_CHECKS);
    CHECK_U32(r.failures, 0u);
    CHECK_IR3(r);
    /* 报告指针可为 NULL：不得崩溃，投影仍不得假绿 */
    CHECK_TRUE(lv_selfcheck(NULL, NULL) == TRI_UNDECIDABLE);
}

static void test_a_selfcheck_catches_incomplete_fixed_point(void)
{
    env       e;
    lv_report r;

    if (!env_open(&e, 4u, 4u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 固定点没有检查入口 = 「不能给出逆却没有自检载体」，§1.5.1 判据必须失败 */
    CHECK_ERR(lv_meta_register_fixed_point(e.m, "kernel.no_check", NULL, NULL), LV_OK);
    CHECK_TRUE(lv_selfcheck(e.m, &r) == TRI_PROBLEM);
    CHECK_TRUE(r.failures > 0u);
    CHECK_IR3(r);
    env_close(&e);
}

static void test_a_selfcheck_catches_fixed_point_in_plugin_domain(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_report   r;
    lv_load_result lr;

    if (!env_open(&e, 4u, 4u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(ctx != NULL);
    CHECK_TRUE(load_text(&e, Y_PL_NONE, LV_LOAD_PLUGIN, ctx, &lr) == TRI_LEGAL);
    /* 同一个 id 既是固定点又是插件：§1.5.1 判据违反 -> 自检必须红
     * （检查入口合法，故失败只可能来自「固定点出现在插件域」这一项） */
    CHECK_ERR(lv_meta_register_fixed_point(e.m, "plugin_none", test_fp_ok, NULL), LV_OK);
    CHECK_TRUE(lv_selfcheck(e.m, &r) == TRI_PROBLEM);
    CHECK_IR3(r);
    env_close(&e);
}

static void test_a_selfcheck_catches_hidden_allocation(void)
{
    env       e;
    lv_report r;

    if (!env_open(&e, 4u, 4u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 状态 arena 必须由 meta 独占：create 后再分配 = 热路径零分配判据被破坏 */
    CHECK_TRUE(lv_arena_alloc(e.state, 16u, 1u) != NULL);
    CHECK_TRUE(lv_selfcheck(e.m, &r) == TRI_PROBLEM);
    CHECK_IR3(r);
    env_close(&e);
}

static void test_a_block_name_table(void)
{
    CHECK_STR(lv_meta_block_name(LV_META_A_ENTRY_SELFCHECK), "A_ENTRY_SELFCHECK");
    CHECK_STR(lv_meta_block_name(LV_META_B_MODULE_LOAD), "B_MODULE_LOAD");
    CHECK_STR(lv_meta_block_name(LV_META_C_PLUGIN_LOAD), "C_PLUGIN_LOAD");
    CHECK_STR(lv_meta_block_name(LV_META_D_UNLOAD), "D_UNLOAD");
    CHECK_STR(lv_meta_block_name(LV_META_E_ACTIVATE), "E_ACTIVATE");
    CHECK_STR(lv_meta_block_name(LV_META_F_BOOTSTRAP), "F_BOOTSTRAP");
    CHECK_STR(lv_meta_block_name(LV_META_G_DOMAIN), "G_DOMAIN");
    CHECK_STR(lv_meta_block_name(LV_META__COUNT), "INVALID_BLOCK");
    CHECK_STR(lv_meta_block_name((lv_meta_block)99), "INVALID_BLOCK");
    CHECK_U32(LV_META__COUNT, 7u); /* 七块：闭集基数 */
}

/* ================================================================== G 块 */

static void test_g_fresh_domains(void)
{
    env e;

    if (!env_open(&e, 4u, 6u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_U32(lv_meta_domain_capacity(e.m, LV_DOM_FIXED_POINT), LV_META_MAX_FIXED_POINTS);
    CHECK_U32(lv_meta_domain_capacity(e.m, LV_DOM_PROTOCOL), 6u);
    CHECK_U32(lv_meta_domain_capacity(e.m, LV_DOM_MODULE), 4u);
    CHECK_U32(lv_meta_domain_capacity(e.m, LV_DOM_PLUGIN), 4u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_FIXED_POINT), LV_META_BUILTIN_FIXED_POINTS);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PROTOCOL), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    CHECK_U32(lv_meta_domain_count(NULL, LV_DOM_PLUGIN), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM__COUNT), 0u);
    CHECK_U32(lv_meta_domain_capacity(NULL, LV_DOM_PLUGIN), 0u);
    env_close(&e);
}

static void test_g_domain_names(void)
{
    CHECK_STR(lv_domain_name(LV_DOM_FIXED_POINT), "FIXED_POINT");
    CHECK_STR(lv_domain_name(LV_DOM_PROTOCOL), "PROTOCOL");
    CHECK_STR(lv_domain_name(LV_DOM_MODULE), "MODULE");
    CHECK_STR(lv_domain_name(LV_DOM_PLUGIN), "PLUGIN");
    CHECK_STR(lv_domain_name(LV_DOM__COUNT), "INVALID_DOMAIN");
    CHECK_STR(lv_domain_name((lv_domain)42), "INVALID_DOMAIN");
    CHECK_STR(lv_inv_op_name(LV_INV_NONE), "NONE");
    CHECK_STR(lv_inv_op_name(LV_INV_SEQ), "SEQ");
    CHECK_STR(lv_inv_op_name(LV_INV_REG_INSERT), "REG_INSERT");
    CHECK_STR(lv_inv_op_name(LV_INV_DOM_ADD), "DOM_ADD");
    CHECK_STR(lv_inv_op_name(LV_INV_ACTIVATE), "ACTIVATE");
    CHECK_STR(lv_inv_op_name(LV_INV_PAYLOAD), "PAYLOAD");
    CHECK_STR(lv_inv_op_name(LV_INV_SERVICE), "SERVICE");
    CHECK_STR(lv_inv_op_name(LV_INV__COUNT), "INVALID_INV");
    CHECK_STR(lv_load_kind_name(LV_LOAD_MODULE_GROUP), "MODULE_GROUP");
    CHECK_STR(lv_load_kind_name(LV_LOAD_PLUGIN), "PLUGIN");
    CHECK_STR(lv_load_kind_name(LV_LOAD__COUNT), "INVALID_LOAD_KIND");
}

static void test_g_at_view_and_bounds(void)
{
    env         e;
    lv_meta_view v;

    if (!env_open(&e, 4u, 6u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_ERR(lv_meta_at(e.m, LV_DOM_FIXED_POINT, 0u, &v), LV_OK);
    CHECK_STR(v.id, "kernel.arena");
    CHECK_ERR(lv_meta_at(e.m, LV_DOM_FIXED_POINT, LV_META_BUILTIN_FIXED_POINTS, &v),
              E_STALE_HANDLE);
    CHECK_ERR(lv_meta_at(e.m, LV_DOM_PLUGIN, 0u, &v), E_STALE_HANDLE);
    CHECK_ERR(lv_meta_at(NULL, LV_DOM_PLUGIN, 0u, &v), E_INTERNAL);
    CHECK_ERR(lv_meta_at(e.m, LV_DOM__COUNT, 0u, &v), E_INTERNAL);
    CHECK_ERR(lv_meta_at(e.m, LV_DOM_FIXED_POINT, 0u, NULL), E_INTERNAL);
    CHECK_ERR(lv_meta_get(NULL, LV_DOM_PLUGIN, "x", &v), E_INTERNAL);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "x", NULL), E_INTERNAL);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "ghost", &v), E_STALE_HANDLE);
    env_close(&e);
}

static void test_g_protocol_view_fields(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_meta_view v;

    if (!env_open(&e, 4u, 6u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    expect_load_ok(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, 1u);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PROTOCOL, "demo.storage", &v), LV_OK);
    CHECK_STR(v.version, "1.0");
    CHECK_STR(v.owner, "core_group");
    CHECK_STR(v.hash, H_STORAGE);
    CHECK_U32(v.type, LV_META_REG_TYPE);
    CHECK_U32(v.state, ST_READY);
    CHECK_U32(v.load_seq, 1u);
    CHECK_U32(v.payload_len, LV_META_PAYLOAD_MAX);
    CHECK_TRUE(v.payload != NULL);
    /* 非协议域不暴露协议字段 */
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_MODULE, "core_group", &v), LV_OK);
    CHECK_TRUE(v.version == NULL && v.owner == NULL && v.hash == NULL);
    env_close(&e);
}

static void test_g_protocol_capacity_is_checked_atomically(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;
    lv_snapshot   *s;

    if (!env_open(&e, 2u, 1u, 16u)) { /* 协议域只放得下 1 条 */
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    s = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s != NULL);
    /* Y_MOD_CORE 声明 2 条协议 > 容量 1：必须整体拒绝且零效果（原子） */
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_ARENA_FULL);
    CHECK_STR(r.rule, "meta.capacity");
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PROTOCOL), 0u);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    expect_snapshot_equal(&e, s, "capacity atomic");
    env_close(&e);
}

/* ================================================================== main 占位 */

/* ================================================================== 测试用固定点检查入口 */

/* 合法的固定点检查入口（恒 LEGAL）：用于把「自检第 4 项」单独隔离出来。 */
static lv_tri test_fp_ok(const lv_meta *m, void *user)
{
    (void)m;
    (void)user;
    return TRI_LEGAL;
}

/* ================================================================== B 块 */

static const char *Y_PL_GHOST =
    "id: plugin_ghost\n"
    "version: 1.0\n"
    "interface_hash: " H_IFACE "\n"
    "handover_class: stateless\n"
    "implements:\n"
    "  - id: demo.ghost@1.0\n"
    "    content: content:" H_STORAGE "\n";

static const char *Y_PL_AS_MODULE =
    "id: solo_group\n"
    "version: 1.0\n"
    "interface_hash: " H_IFACE "\n"
    "handover_class: stateless\n";

static void test_b_load_module_group_registers(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;
    lv_meta_view   v;
    lv_state       st;
    uint32_t       ty = 0u;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_ERR(r.err, LV_OK);
    CHECK_U32(r.load_seq, 1u);
    CHECK_U32(r.group, 1u);
    CHECK_TRUE(r.checks > 0u); /* 解析/校验/登记三层同构：校验层记账透传 */

    /* 登记表：id -> type + 状态（初始 CREATED 后被内核推进到 READY） */
    CHECK_ERR(lv_reg_lookup(e.reg, "core_group", &st, &ty), LV_OK);
    CHECK_U32(st, ST_READY);
    CHECK_U32(ty, LV_META_REG_TYPE);

    /* G 域表：模块组一条 + 协议两条 */
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 1u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PROTOCOL), 2u);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_MODULE, "core_group", &v), LV_OK);
    CHECK_U32(v.state, ST_READY);
    CHECK_U32(v.load_seq, 1u);
    CHECK_U32(v.group, 1u);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PROTOCOL, "demo.audit", &v), LV_OK);
    CHECK_STR(v.owner, "core_group");
    CHECK_U32(v.load_seq, 1u);
    /* 逆日志：SEQ + REG_INSERT + 2*DOM_ADD + 模块 DOM_ADD = 5 条（R-2 登记数） */
    CHECK_U32(lv_meta_journal_len(e.m), 5u);
    env_close(&e);
}

static void test_b_schema_problem_rejected_without_effect(void)
{
    env            e;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 校验层判 PROBLEM：装载链必须原样拒绝（不降格、不登记） */
    CHECK_TRUE(load_text(&e, Y_MOD_BAD_NAME, LV_LOAD_MODULE_GROUP, NULL, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_TYPE_MISMATCH);
    CHECK_STR(r.rule, "module.module");
    CHECK_U32(r.load_seq, 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 0u);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    {
        lv_state st;
        uint32_t ty;
        CHECK_ERR(lv_reg_lookup(e.reg, "BadName", &st, &ty), E_STALE_HANDLE);
    }
    env_close(&e);
}

static void test_b_undecidable_not_degraded(void)
{
    env            e;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 语境为空 -> 引用类检查判 UNDECIDABLE；不得降格成 PROBLEM（§13.0） */
    CHECK_TRUE(load_text(&e, Y_MOD_UNKNOWN_DEP, LV_LOAD_MODULE_GROUP, NULL, &r)
               == TRI_UNDECIDABLE);
    CHECK_ERR(r.err, E_UNJUDGED);
    CHECK_TRUE(r.rule != NULL);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 0u);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    env_close(&e);
}

static void test_b_requires_modules_load_order(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    /* 语境里有 core_group（schema 可判），但装载链还没加载它 -> 违反加载序 */
    CHECK_TRUE(load_text(&e, Y_MOD_DEP, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_NOT_READY);
    CHECK_STR(r.rule, "meta.load_order");
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 0u);

    /* 先加载依赖，再加载依赖者：合法（协议先于实现/依赖先于依赖者） */
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_MOD_DEP, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_U32(r.load_seq, 2u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 2u);
    env_close(&e);
}

static void test_b_duplicate_module_id(void)
{
    env      e;
    lv_ctx  *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    /* 同 id 重复登记：id 是身份，不是可覆盖标签 */
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_TYPE_MISMATCH);
    CHECK_STR(r.rule, "meta.id_dup");
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 1u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PROTOCOL), 2u);
    env_close(&e);
}

static void test_b_duplicate_protocol_cross_manifest(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    /* 另一模块组重复声明 demo.storage@1.0：协议身份全局唯一（跨清单判据） */
    CHECK_TRUE(load_text(&e, Y_MOD_PROTO_DUP, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_TYPE_MISMATCH);
    CHECK_STR(r.rule, "meta.proto_dup");
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 1u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PROTOCOL), 2u);
    env_close(&e);
}

static void test_b_module_without_ctx_is_legal(void)
{
    env            e;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 协议声明是「定义」而不是「引用」：不需要语境 */
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, NULL, &r) == TRI_LEGAL);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PROTOCOL), 2u);
    /* 零协议模块组：逆日志 3 条（SEQ + REG_INSERT + DOM_ADD） */
    CHECK_TRUE(load_text(&e, Y_MOD_SOLO, LV_LOAD_MODULE_GROUP, NULL, &r) == TRI_LEGAL);
    CHECK_U32(lv_meta_journal_len(e.m), 8u);
    env_close(&e);
}

static void test_b_parse_and_input_errors(void)
{
    env            e;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 16u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 语法错误：解析器判 PROBLEM + rule=parse + 位置非零（不进入校验/登记） */
    CHECK_TRUE(load_text(&e, "module: [unclosed\n", LV_LOAD_MODULE_GROUP, NULL, &r)
               == TRI_PROBLEM);
    CHECK_ERR(r.err, E_TYPE_MISMATCH);
    CHECK_STR(r.rule, "parse");
    CHECK_TRUE(r.pos.line > 0u);
    /* 合法标量文档但不是清单：校验层拒绝（问题在结构，不在语法） */
    CHECK_TRUE(load_text(&e, "not a manifest", LV_LOAD_MODULE_GROUP, NULL, &r)
               == TRI_PROBLEM);
    CHECK_ERR(r.err, E_TYPE_MISMATCH);
    CHECK_TRUE(r.rule != NULL);
    /* 非 UTF-8：UNDECIDABLE（编码不合法，不得降格为 PROBLEM） */
    {
        const char bad[] = "module: \xFF\xFE\n";
        CHECK_TRUE(lv_meta_load_text(e.m, e.scratch, bad, sizeof bad - 1u,
                                     LV_LOAD_MODULE_GROUP, NULL, &r) == TRI_UNDECIDABLE);
        CHECK_ERR(r.err, E_UNJUDGED);
        CHECK_STR(r.rule, "parse");
    }
    /* 入参缺失：UNDECIDABLE（不得以 LEGAL 兜底） */
    CHECK_TRUE(lv_meta_load_text(NULL, e.scratch, "x", 1u, LV_LOAD_MODULE_GROUP, NULL, &r)
               == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_meta_load_text(e.m, NULL, "x", 1u, LV_LOAD_MODULE_GROUP, NULL, &r)
               == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_meta_load_text(e.m, e.scratch, NULL, 1u, LV_LOAD_MODULE_GROUP, NULL, &r)
               == TRI_UNDECIDABLE);
    CHECK_TRUE(lv_meta_load_text(e.m, e.scratch, "x", 1u, LV_LOAD_MODULE_GROUP, NULL, NULL)
               == TRI_UNDECIDABLE);
    /* 非法装载种类：明确拒绝（闭集外） */
    CHECK_TRUE(lv_meta_load_text(e.m, e.scratch, Y_MOD_SOLO, strlen(Y_MOD_SOLO),
                                 LV_LOAD__COUNT, NULL, &r) == TRI_PROBLEM);
    CHECK_STR(r.rule, "meta.load_kind");
    /* 文档入口：NULL 根 */
    CHECK_TRUE(lv_meta_load_doc(e.m, NULL, LV_LOAD_MODULE_GROUP, NULL, &r)
               == TRI_UNDECIDABLE);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    env_close(&e);
}

/* ================================================================== C 块 */

static void test_c_load_plugin_registers(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;
    lv_meta_view   v;
    lv_state       st;
    uint32_t       ty = 0u;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_ERR(r.err, LV_OK);
    CHECK_U32(r.load_seq, 2u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 1u);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_a", &v), LV_OK);
    CHECK_U32(v.state, ST_READY);
    CHECK_U32(v.load_seq, 2u);
    CHECK_U32(v.act_seq, 0u);
    CHECK_TRUE(!v.serving);
    CHECK_ERR(lv_reg_lookup(e.reg, "plugin_a", &st, &ty), LV_OK);
    CHECK_U32(st, ST_READY);
    CHECK_U32(ty, LV_META_REG_TYPE);
    env_close(&e);
}

static void test_c_protocol_before_implementation(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    /* 语境里有 demo.storage（schema 可判），但模块组未加载 -> 实现先于协议：拒绝 */
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_NOT_READY);
    CHECK_STR(r.rule, "meta.load_order");
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);

    /* 协议先加载后，同一插件合法 */
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    env_close(&e);
}

static void test_c_unknown_protocol_reference(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    /* 语境中没有 demo.ghost：schema 判 PROBLEM bad_ref（可判定的明确违反） */
    CHECK_TRUE(load_text(&e, Y_PL_GHOST, LV_LOAD_PLUGIN, ctx, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_TYPE_MISMATCH);
    CHECK_STR(r.rule, "plugin.implements.exist");
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    env_close(&e);
}

static void test_c_empty_context_undecidable(void)
{
    env            e;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 语境为空：引用类检查判 UNDECIDABLE；不得降格成 PROBLEM（D-007 / §13.0） */
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, NULL, &r) == TRI_UNDECIDABLE);
    CHECK_ERR(r.err, E_UNJUDGED);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    /* 无引用声明的插件不需要语境：合法（零依赖最小配置） */
    CHECK_TRUE(load_text(&e, Y_PL_NONE, LV_LOAD_PLUGIN, NULL, &r) == TRI_LEGAL);
    env_close(&e);
}

static void test_c_requires_load_order(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, true);
    /* requires 引用的协议在语境里（schema 可判）但未加载 -> 加载序违反 */
    CHECK_TRUE(load_text(&e, Y_PL_REQUIRES, LV_LOAD_PLUGIN, ctx, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_NOT_READY);
    CHECK_STR(r.rule, "meta.load_order");
    env_close(&e);
}

static void test_c_duplicate_plugin_id_and_cross_domain(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_PL_NONE, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_NONE, LV_LOAD_PLUGIN, ctx, &r) == TRI_PROBLEM);
    CHECK_STR(r.rule, "meta.id_dup");
    /* 模块组与插件共用同一身份空间：id 不能跨域重名 */
    CHECK_TRUE(load_text(&e, Y_MOD_SOLO, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_AS_MODULE, LV_LOAD_PLUGIN, ctx, &r) == TRI_PROBLEM);
    CHECK_STR(r.rule, "meta.id_dup");
    env_close(&e);
}

static void test_c_schema_rule_violation_passthrough(void)
{
    env            e;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    /* handover_class=hybrid 不在三枚举：schema 明确违反，装载链原样拒绝并带规则名 */
    CHECK_TRUE(load_text(&e, Y_PL_BAD_HANDOVER, LV_LOAD_PLUGIN, NULL, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_TYPE_MISMATCH);
    CHECK_STR(r.rule, "plugin.handover_class");
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    env_close(&e);
}

static void test_c_id_fit_gap_rejected_deterministically(void)
{
    env            e;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 规格 §11.4 的 id 上限 64 字符，登记表 char[64] 只能存 63+NUL。
     * 本层按 63 拒绝（可判定、原子），缺口登记在 audit/report-B3b.md。 */
    CHECK_TRUE(load_text(&e, Y_PL_ID64, LV_LOAD_PLUGIN, NULL, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_TYPE_MISMATCH);
    CHECK_STR(r.rule, "meta.id_fit");
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    env_close(&e);
}

static void test_c_unload_plugin_inverse(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;
    lv_snapshot   *snap;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    snap = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(snap != NULL);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_ERR(lv_meta_unload(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "core_group"), LV_OK);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PROTOCOL), 0u);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    expect_snapshot_equal(&e, snap, "unload plugin inverse");
    env_close(&e);
}

/* ================================================================== D 块 */

static uint32_t count_serving(env *e, uint32_t slot)
{
    uint32_t      i;
    uint32_t      n = 0u;
    lv_meta_view  v;

    for (i = 0u; lv_meta_at(e->m, LV_DOM_PLUGIN, i, &v) == LV_OK; ++i) {
        if (v.serving && v.slot == slot) {
            n += 1u;
        }
    }
    return n;
}

static void test_d_full_cycle_byte_equal(void)
{
    env            e;
    lv_ctx        *ctx;
    lv_load_result r;
    lv_snapshot   *s0;
    size_t         ser_len = 0u;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    s0 = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s0 != NULL);

    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_ERR(lv_meta_activate(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_deactivate(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "core_group"), LV_OK);

    /* 判据 1：加载 -> 卸载 -> 状态与加载前逐字节等价 */
    expect_snapshot_equal(&e, s0, "full cycle");
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PROTOCOL), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);

    /* 判据 2：规范字节 memcmp 相等 + 摘要相等（不只是「计数对上」） */
    CHECK_ERR(lv_meta_serialize(e.m, g_ser, sizeof g_ser, &ser_len), LV_OK);
    CHECK_U32(ser_len, lv_snapshot_len(s0) + 8u);
    CHECK_TRUE(ser_len <= sizeof g_ser);
    CHECK_TRUE(memcmp(g_ser, lv_snapshot_bytes(s0), lv_snapshot_len(s0)) == 0);
    CHECK_TRUE(lv_meta_digest(g_ser, lv_snapshot_len(s0)) == lv_snapshot_digest(s0));
    env_close(&e);
}

static void test_d_unload_errors(void)
{
    env      e;
    lv_ctx  *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_ERR(lv_meta_unload(e.m, "ghost"), E_STALE_HANDLE);
    CHECK_ERR(lv_meta_unload(e.m, NULL), E_INTERNAL);
    CHECK_ERR(lv_meta_unload(NULL, "x"), E_INTERNAL);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    /* 固定点不可撤销（§1.5.1）；协议声明随模块组卸载，不单独卸载 */
    CHECK_ERR(lv_meta_unload(e.m, "kernel.arena"), E_TYPE_MISMATCH);
    CHECK_ERR(lv_meta_unload(e.m, "demo.storage"), E_TYPE_MISMATCH);
    env_close(&e);
}

static void test_d_double_unload_returns_dedicated_code(void)
{
    env      e;
    lv_ctx  *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_SOLO, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_ERR(lv_meta_unload(e.m, "solo_group"), LV_OK);
    /* 第二次卸载：不得返回 0（否则调用方会以为又释放了一次） */
    CHECK_ERR(lv_meta_unload(e.m, "solo_group"), E_STALE_HANDLE);
    env_close(&e);
}

static void test_d_non_top_unload_is_atomic(void)
{
    env      e;
    lv_ctx  *ctx;
    lv_load_result r;
    lv_snapshot *s;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    s = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s != NULL);
    /* LIFO 纪律：core_group 的逆被更晚的加载压住 -> 拒绝 */
    CHECK_ERR(lv_meta_unload(e.m, "core_group"), E_NOT_READY);
    /* 原子：一个字节都没动 */
    CHECK_U32(lv_meta_journal_len(e.m), 8u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 1u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 1u);
    expect_snapshot_equal(&e, s, "non-top unload atomic");
    env_close(&e);
}

static void test_d_unwind_to_unreachable_snapshot(void)
{
    env      e;
    lv_ctx  *ctx;
    lv_load_result r;
    lv_snapshot *s_after;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_SOLO, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    s_after = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s_after != NULL);
    CHECK_ERR(lv_meta_unload(e.m, "solo_group"), LV_OK);
    /* 逆栈比快照还短：快照不可达（不能凭空重放逆） */
    CHECK_ERR(lv_meta_unwind_to(e.m, s_after), E_INTERNAL);
    CHECK_ERR(lv_meta_unwind_to(NULL, s_after), E_INTERNAL);
    CHECK_ERR(lv_meta_unwind_to(e.m, NULL), E_INTERNAL);
    env_close(&e);
}

static void test_d_snapshot_api_boundaries(void)
{
    env      e;
    lv_ctx  *ctx;
    lv_load_result r;
    lv_report d;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    CHECK_TRUE(lv_meta_snapshot(NULL, e.snap_arena) == NULL);
    CHECK_TRUE(lv_meta_snapshot(e.m, NULL) == NULL);
    CHECK_TRUE(lv_meta_snapshot(e.m, e.snap_arena) != NULL);

    /* 快照缺失：无法判定不得降格（不返回「相等」） */
    (void)memset(&d, 0, sizeof d);
    CHECK_TRUE(!lv_meta_snapshot_equal(e.m, NULL, &d));
    CHECK_U32(d.checked, LV_META_SNAPSHOT_CHECKS);
    CHECK_U32(d.unknowns, LV_META_SNAPSHOT_CHECKS);
    CHECK_IR3(d);
    (void)memset(&d, 0, sizeof d);
    CHECK_TRUE(!lv_meta_snapshot_equal(NULL, lv_meta_snapshot(e.m, e.snap_arena), &d));
    CHECK_U32(d.unknowns, LV_META_SNAPSHOT_CHECKS);
    /* 快照访问器 NULL 安全 */
    CHECK_U32(lv_snapshot_len(NULL), 0u);
    CHECK_U32(lv_snapshot_journal_len(NULL), 0u);
    CHECK_TRUE(lv_snapshot_digest(NULL) == 0u);
    CHECK_TRUE(lv_snapshot_bytes(NULL) == NULL);
    CHECK_U32(lv_meta_journal_len(NULL), 0u);

    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_SOLO, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    env_close(&e);
}

static void test_d_reload_cycle_idempotent(void)
{
    env      e;
    lv_ctx  *ctx;
    lv_load_result r;
    lv_snapshot *s0;
    uint32_t cycle;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    s0 = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s0 != NULL);
    for (cycle = 0u; cycle < 3u; ++cycle) {
        CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
        /* 逆回到旧值：序号计数器也回到快照值（加载序从 1 重来） */
        CHECK_U32(r.load_seq, 1u);
        CHECK_ERR(lv_meta_unload(e.m, "core_group"), LV_OK);
        expect_snapshot_equal(&e, s0, "reload cycle");
    }
    env_close(&e);
}

/* ================================================================== E 块 */

static void test_e_activation_orthogonal_to_load_order(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    lv_meta_view a;
    lv_meta_view b;
    lv_snapshot *s0;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    s0 = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s0 != NULL);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL); /* 加载序 2 */
    CHECK_TRUE(load_text(&e, Y_PL_B, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL); /* 加载序 3 */

    /* 激活序与加载序相反：B 先开始服务、A 后开始服务 —— 合法（两序正交） */
    CHECK_ERR(lv_meta_activate(e.m, "plugin_b"), LV_OK);
    CHECK_ERR(lv_meta_activate(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_a", &a), LV_OK);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_b", &b), LV_OK);
    CHECK_TRUE(a.load_seq < b.load_seq);   /* 加载序：A 先 */
    CHECK_TRUE(b.act_seq < a.act_seq);     /* 激活序：B 先 */
    CHECK_TRUE(a.serving && b.serving);

    /* 逆序拆除（LIFO）：停服 -> 卸载 */
    CHECK_ERR(lv_meta_deactivate(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_deactivate(e.m, "plugin_b"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "plugin_b"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "core_group"), LV_OK);
    expect_snapshot_equal(&e, s0, "orthogonal teardown");
    env_close(&e);
}

static void test_e_activation_rejections(void)
{
    env      e;
    lv_ctx  *ctx;
    lv_load_result r;
    lv_meta_view v;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);

    CHECK_ERR(lv_meta_activate(e.m, "ghost"), E_STALE_HANDLE);
    CHECK_ERR(lv_meta_activate(e.m, "core_group"), E_TYPE_MISMATCH); /* 分类器不可激活 */
    CHECK_ERR(lv_meta_activate(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_activate(e.m, "plugin_a"), E_NOT_READY); /* 重复激活不是幂等成功 */
    CHECK_ERR(lv_meta_activate(NULL, "plugin_a"), E_INTERNAL);

    CHECK_ERR(lv_meta_deactivate(e.m, "ghost"), E_STALE_HANDLE);
    CHECK_ERR(lv_meta_deactivate(e.m, "plugin_b"), E_STALE_HANDLE);
    CHECK_ERR(lv_meta_deactivate(NULL, "plugin_a"), E_INTERNAL);

    /* 激活不改生命周期态（READY 保持），也不改加载序 */
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_a", &v), LV_OK);
    CHECK_U32(v.state, ST_READY);
    CHECK_U32(v.load_seq, 2u);
    CHECK_TRUE(v.act_seq > 0u);
    env_close(&e);
}

static void test_e_activation_inverse_restores_snapshot(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    lv_snapshot *s;
    lv_report   d;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    s = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s != NULL);

    CHECK_ERR(lv_meta_activate(e.m, "plugin_a"), LV_OK);
    CHECK_TRUE(!lv_meta_snapshot_equal(e.m, s, &d)); /* 激活改变了状态 */
    CHECK_TRUE(d.failures > 0u);
    CHECK_IR3(d);

    /* 激活的逆（停服）必须把状态逐字节还原（含激活序计数器） */
    CHECK_ERR(lv_meta_unwind_to(e.m, s), LV_OK);
    expect_snapshot_equal(&e, s, "activation inverse");
    env_close(&e);
}

static void test_e_deactivate_restores_old_value(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    lv_meta_view v;
    uint32_t    act;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_ERR(lv_meta_activate(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_a", &v), LV_OK);
    act = v.act_seq;
    CHECK_TRUE(act > 0u);
    CHECK_ERR(lv_meta_deactivate(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_a", &v), LV_OK);
    /* 逆回到旧值：不是「删除激活历史」，而是回到激活前的值 */
    CHECK_U32(v.act_seq, 0u);
    CHECK_TRUE(!v.serving);
    CHECK_U32(lv_meta_journal_len(e.m), 8u);
    CHECK_ERR(lv_meta_deactivate(e.m, "plugin_a"), E_NOT_READY);
    env_close(&e);
}

static void test_e_activation_lifo_conflict(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_B, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_ERR(lv_meta_activate(e.m, "plugin_a"), LV_OK);
    /* A 的激活组压在 B 的加载组之上：卸载 B 必须先撤销 A 的激活 */
    CHECK_ERR(lv_meta_unload(e.m, "plugin_b"), E_NOT_READY);
    CHECK_ERR(lv_meta_deactivate(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "plugin_b"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "plugin_a"), LV_OK);
    CHECK_ERR(lv_meta_unload(e.m, "core_group"), LV_OK);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    env_close(&e);
}

/* ================================================================== F 块 */

static void pattern_fill(unsigned char *p, unsigned char seed)
{
    uint32_t i;
    for (i = 0u; i < LV_META_PAYLOAD_MAX; ++i) {
        p[i] = (unsigned char)(seed + (unsigned char)i);
    }
}

static void test_f_serialize_rules(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    unsigned char buf[256];
    size_t      len = 0u;
    unsigned char pat[LV_META_PAYLOAD_MAX];

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    pattern_fill(pat, 0x11u);
    CHECK_ERR(lv_meta_write_state(e.m, "plugin_a", pat, LV_META_PAYLOAD_MAX), LV_OK);

    CHECK_ERR(lv_boot_serialize(e.m, "plugin_a", buf, sizeof buf, &len), LV_OK);
    CHECK_TRUE(len >= 16u + 20u + LV_META_PAYLOAD_MAX + 8u);
    CHECK_TRUE(len <= lv_meta_boot_serialized_max());
    CHECK_TRUE(memcmp(buf + len - 8u - LV_META_PAYLOAD_MAX, pat,
                      LV_META_PAYLOAD_MAX) == 0); /* 状态 S 来自受治理载荷 */
    CHECK_U32(lv_meta_boot_ser_version(), 1u);
    CHECK_U32(lv_meta_digest_version(), 1u);

    /* 容量不足：返回所需长度，不写越界 */
    {
        size_t need = 0u;
        CHECK_ERR(lv_boot_serialize(e.m, "plugin_a", buf, 8u, &need), E_ARENA_FULL);
        CHECK_U32(need, len);
        CHECK_ERR(lv_boot_serialize(e.m, "plugin_a", NULL, 256u, &need), E_ARENA_FULL);
    }
    CHECK_ERR(lv_boot_serialize(e.m, "ghost", buf, sizeof buf, &len), E_STALE_HANDLE);
    CHECK_ERR(lv_boot_serialize(e.m, "core_group", buf, sizeof buf, &len), E_TYPE_MISMATCH);
    CHECK_ERR(lv_boot_serialize(e.m, "plugin_a", buf, sizeof buf, NULL), E_INTERNAL);
    CHECK_ERR(lv_boot_serialize(NULL, "plugin_a", buf, sizeof buf, &len), E_INTERNAL);

    /* 受治理状态写入口：容量/域/形态检查 */
    CHECK_ERR(lv_meta_write_state(e.m, "plugin_a", NULL, LV_META_PAYLOAD_MAX), E_INTERNAL);
    CHECK_ERR(lv_meta_write_state(e.m, "plugin_a", pat, LV_META_PAYLOAD_MAX - 1u), E_INTERNAL);
    CHECK_ERR(lv_meta_write_state(e.m, "core_group", pat, LV_META_PAYLOAD_MAX),
              E_TYPE_MISMATCH);
    CHECK_ERR(lv_meta_write_state(e.m, "ghost", pat, LV_META_PAYLOAD_MAX), E_STALE_HANDLE);
    env_close(&e);
}

static void test_f_takeover_transfers_state_and_inverse_restores(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    lv_snapshot *s;
    lv_meta_view v;
    unsigned char buf[256];
    size_t      len = 0u;
    unsigned char pa[LV_META_PAYLOAD_MAX];
    unsigned char pb[LV_META_PAYLOAD_MAX];

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_B, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    pattern_fill(pa, 0x21u);
    pattern_fill(pb, 0x42u);
    CHECK_ERR(lv_meta_write_state(e.m, "plugin_a", pa, LV_META_PAYLOAD_MAX), LV_OK);
    CHECK_ERR(lv_meta_write_state(e.m, "plugin_b", pb, LV_META_PAYLOAD_MAX), LV_OK);
    s = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s != NULL);

    CHECK_ERR(lv_boot_serialize(e.m, "plugin_a", buf, sizeof buf, &len), LV_OK);
    /* 新者接管 S：状态逐字节来自序列化面（§8.11 细节一） */
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", buf, len), LV_OK);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_b", &v), LV_OK);
    CHECK_TRUE(memcmp(v.payload, pa, LV_META_PAYLOAD_MAX) == 0);

    /* 逆回到旧值，不是删除（§8.11 细节二）：B 的旧值 pb 必须回来 */
    CHECK_ERR(lv_meta_unwind_to(e.m, s), LV_OK);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_b", &v), LV_OK);
    CHECK_TRUE(memcmp(v.payload, pb, LV_META_PAYLOAD_MAX) == 0);
    expect_snapshot_equal(&e, s, "takeover inverse");
    env_close(&e);
}

static void test_f_takeover_rejections(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    unsigned char buf[256];
    size_t      len = 0u;
    lv_meta_view v;
    unsigned char zero[LV_META_PAYLOAD_MAX];

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    (void)memset(zero, 0, sizeof zero);
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_B, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_ERR(lv_boot_serialize(e.m, "plugin_a", buf, sizeof buf, &len), LV_OK);

    /* 字节被改动：摘要不等不得判等价；且状态零变更（原子） */
    buf[len - 12u] ^= 0xFFu;
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", buf, len), E_TYPE_MISMATCH);
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_b", &v), LV_OK);
    CHECK_TRUE(memcmp(v.payload, zero, LV_META_PAYLOAD_MAX) == 0);
    buf[len - 12u] ^= 0xFFu;

    /* 长度/魔数/版本不符：显式失败，不静默重算 */
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", buf, len - 1u), E_INTERNAL);
    buf[0] ^= 0xFFu;
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", buf, len), E_TYPE_MISMATCH);
    buf[0] ^= 0xFFu;
    buf[4] ^= 0xFFu;
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", buf, len), E_TYPE_MISMATCH);
    buf[4] ^= 0xFFu;
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", buf, 8u), E_INTERNAL);

    CHECK_ERR(lv_boot_takeover(e.m, "ghost", buf, len), E_STALE_HANDLE);
    CHECK_ERR(lv_boot_takeover(e.m, "core_group", buf, len), E_TYPE_MISMATCH);
    CHECK_ERR(lv_boot_takeover(NULL, "plugin_b", buf, len), E_INTERNAL);
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", NULL, len), E_INTERNAL);

    /* 开始服务之后不得再接管（§8.9 步 3 先于步 4） */
    CHECK_ERR(lv_boot_start_service(e.m, "plugin_b", 1u), LV_OK);
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", buf, len), E_NOT_READY);
    env_close(&e);
}

static void test_f_start_service_and_revert(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    char        sbuf[64];
    lv_meta_view v;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_B, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);

    CHECK_ERR(lv_boot_start_service(e.m, "ghost", 1u), E_STALE_HANDLE);
    CHECK_ERR(lv_boot_start_service(e.m, "plugin_a", 0u), E_INTERNAL);
    CHECK_ERR(lv_boot_start_service(NULL, "plugin_a", 1u), E_INTERNAL);
    CHECK_ERR(lv_boot_start_service(e.m, "plugin_a", 1u), LV_OK);
    CHECK_ERR(lv_meta_slot_server(e.m, 1u, sbuf, sizeof sbuf), LV_OK);
    CHECK_STR(sbuf, "plugin_a");
    CHECK_U32(count_serving(&e, 1u), 1u); /* I-D：恰好一个服务者 */

    /* 原子切换：新者开始服务，旧者同时停服（边界上仍恰好一个） */
    CHECK_ERR(lv_boot_start_service(e.m, "plugin_b", 1u), LV_OK);
    CHECK_U32(count_serving(&e, 1u), 1u);
    CHECK_ERR(lv_meta_slot_server(e.m, 1u, sbuf, sizeof sbuf), LV_OK);
    CHECK_STR(sbuf, "plugin_b");
    CHECK_ERR(lv_meta_get(e.m, LV_DOM_PLUGIN, "plugin_a", &v), LV_OK);
    CHECK_TRUE(!v.serving);
    CHECK_ERR(lv_boot_start_service(e.m, "plugin_b", 1u), E_NOT_READY);

    /* 切回原服务者（E 步的逆） */
    CHECK_ERR(lv_boot_revert_service(e.m, "plugin_b"), LV_OK);
    CHECK_ERR(lv_meta_slot_server(e.m, 1u, sbuf, sizeof sbuf), LV_OK);
    CHECK_STR(sbuf, "plugin_a");
    CHECK_U32(count_serving(&e, 1u), 1u);
    CHECK_ERR(lv_boot_revert_service(e.m, "plugin_b"), E_NOT_READY);
    CHECK_ERR(lv_boot_revert_service(e.m, "ghost"), E_NOT_READY);
    CHECK_ERR(lv_boot_revert_service(NULL, "plugin_b"), E_INTERNAL);
    /* 槽位容量边界：槽位缓冲不足 -> 专用码，不越界 */
    CHECK_ERR(lv_meta_slot_server(e.m, 1u, sbuf, 4u), E_ARENA_FULL);
    CHECK_ERR(lv_meta_slot_server(e.m, 99u, sbuf, sizeof sbuf), E_STALE_HANDLE);
    env_close(&e);
}

static void test_f_full_bootstrap_inverse(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    lv_snapshot *s0;
    unsigned char buf[256];
    size_t      len = 0u;
    unsigned char pat[LV_META_PAYLOAD_MAX];

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    s0 = lv_meta_snapshot(e.m, e.snap_arena);
    CHECK_TRUE(s0 != NULL);

    /* 自举统一流程（§8.9）：加载 -> 序列化 -> 接管 -> 开始服务 -> 逆序回退 */
    CHECK_TRUE(load_text(&e, Y_MOD_CORE, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_A, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    CHECK_TRUE(load_text(&e, Y_PL_B, LV_LOAD_PLUGIN, ctx, &r) == TRI_LEGAL);
    pattern_fill(pat, 0x5Au);
    CHECK_ERR(lv_meta_write_state(e.m, "plugin_a", pat, LV_META_PAYLOAD_MAX), LV_OK);
    CHECK_ERR(lv_boot_serialize(e.m, "plugin_a", buf, sizeof buf, &len), LV_OK);
    CHECK_ERR(lv_boot_takeover(e.m, "plugin_b", buf, len), LV_OK);
    CHECK_ERR(lv_boot_start_service(e.m, "plugin_b", 3u), LV_OK);
    CHECK_ERR(lv_boot_revert_service(e.m, "plugin_b"), LV_OK);
    CHECK_ERR(lv_meta_unwind_to(e.m, s0), LV_OK);
    expect_snapshot_equal(&e, s0, "bootstrap full inverse");
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    env_close(&e);
}

/* ================================================================== 跨块判据 */

static void test_x_three_layer_chain_isomorphic(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result rm;
    lv_load_result rp;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    /* 解析 / 校验 / 登记 三层同构：同一装载链，同一记账口径 */
    CHECK_TRUE(lv_meta_load_text(e.m, e.scratch, Y_MOD_CORE, strlen(Y_MOD_CORE),
                                 LV_LOAD_MODULE_GROUP, ctx, &rm) == TRI_LEGAL);
    CHECK_TRUE(lv_meta_load_text(e.m, e.scratch, Y_PL_A, strlen(Y_PL_A),
                                 LV_LOAD_PLUGIN, ctx, &rp) == TRI_LEGAL);
    CHECK_TRUE(rm.checks > 0u && rp.checks > 0u);
    CHECK_TRUE(rp.load_seq == rm.load_seq + 1u);
    CHECK_TRUE(rp.group > rm.group);
    CHECK_TRUE(rm.rule == NULL && rp.rule == NULL);
    CHECK_ERR(rm.err, LV_OK);
    CHECK_ERR(rp.err, LV_OK);
    /* 自检把 R-2 记账（每个在册对象都有 REG_INSERT 逆）做成可检查项 */
    {
        lv_report rep;
        CHECK_TRUE(lv_selfcheck(e.m, &rep) == TRI_LEGAL);
        CHECK_U32(rep.checked, LV_META_SELFCHECK_CHECKS);
    }
    env_close(&e);
}

static void test_x_i0_journal_exhaustion_blocks_effect(void)
{
    env         e;
    lv_ctx     *ctx;
    lv_load_result r;
    lv_state    st;
    uint32_t    ty = 0u;

    /* 逆日志只有 4 格：一次 plain 加载要 3 格，第二次放不下 -> 效果不得发生（I0） */
    if (!env_open(&e, 4u, 6u, 4u)) {
        CHECK_TRUE(false);
        return;
    }
    ctx = make_ctx(&e, false);
    CHECK_TRUE(load_text(&e, Y_MOD_SOLO, LV_LOAD_MODULE_GROUP, ctx, &r) == TRI_LEGAL);
    CHECK_U32(lv_meta_journal_len(e.m), 3u);
    CHECK_TRUE(load_text(&e, Y_PL_NONE, LV_LOAD_PLUGIN, ctx, &r) == TRI_PROBLEM);
    CHECK_ERR(r.err, E_ARENA_FULL);
    CHECK_STR(r.rule, "meta.capacity");
    /* 原子：插件没有「先登记再失败」 */
    CHECK_ERR(lv_reg_lookup(e.reg, "plugin_none", &st, &ty), E_STALE_HANDLE);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    CHECK_U32(lv_meta_journal_len(e.m), 3u);
    /* 逆日志耗尽的实例仍可正常卸载（逆恰好放得下） */
    CHECK_ERR(lv_meta_unload(e.m, "solo_group"), LV_OK);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    env_close(&e);
}

static void test_x_rollback_does_not_undo_foreign_registration(void)
{
    env         e;
    lv_load_result r;
    lv_state    st;
    uint32_t    ty = 0u;

    if (!env_open(&e, 4u, 6u, 64u)) {
        CHECK_TRUE(false);
        return;
    }
    /* 旁路注册：有人绕过装载链先占了同一个 id（注入的「别人的效果」） */
    CHECK_ERR(lv_reg_insert(e.reg, "plugin_none", LV_META_REG_TYPE), LV_OK);
    CHECK_TRUE(load_text(&e, Y_PL_NONE, LV_LOAD_PLUGIN, NULL, &r) == TRI_PROBLEM);
    CHECK_STR(r.rule, "meta.registry");
    /* 回滚只撤自己的效果：别人的登记必须还在（applied 记账的意义） */
    CHECK_ERR(lv_reg_lookup(e.reg, "plugin_none", &st, &ty), LV_OK);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    env_close(&e);
}

static void test_x_zero_plugin_minimal_config_boots(void)
{
    env       e;
    lv_report r;

    if (!env_open(&e, 1u, 1u, 3u)) {
        CHECK_TRUE(false);
        return;
    }
    /* P-15：零插件最小配置必须能启动（自检 LEGAL 且无加载对象） */
    CHECK_TRUE(lv_selfcheck(e.m, &r) == TRI_LEGAL);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_MODULE), 0u);
    CHECK_U32(lv_meta_domain_count(e.m, LV_DOM_PLUGIN), 0u);
    CHECK_U32(lv_meta_journal_len(e.m), 0u);
    CHECK_IR3(r);
    env_close(&e);
}

/* ================================================================== main */

int main(void)
{
    /* A 块 */
    test_a_create_rejects_bad_config();
    test_a_builtin_fixed_points();
    test_a_register_fixed_point_rules();
    test_a_selfcheck_fresh_is_legal();
    test_a_selfcheck_null_input_undecidable();
    test_a_selfcheck_catches_incomplete_fixed_point();
    test_a_selfcheck_catches_fixed_point_in_plugin_domain();
    test_a_selfcheck_catches_hidden_allocation();
    test_a_block_name_table();

    /* G 块 */
    test_g_fresh_domains();
    test_g_domain_names();
    test_g_at_view_and_bounds();
    test_g_protocol_view_fields();
    test_g_protocol_capacity_is_checked_atomically();

    /* B 块 */
    test_b_load_module_group_registers();
    test_b_schema_problem_rejected_without_effect();
    test_b_undecidable_not_degraded();
    test_b_requires_modules_load_order();
    test_b_duplicate_module_id();
    test_b_duplicate_protocol_cross_manifest();
    test_b_module_without_ctx_is_legal();
    test_b_parse_and_input_errors();

    /* C 块 */
    test_c_load_plugin_registers();
    test_c_protocol_before_implementation();
    test_c_unknown_protocol_reference();
    test_c_empty_context_undecidable();
    test_c_requires_load_order();
    test_c_duplicate_plugin_id_and_cross_domain();
    test_c_schema_rule_violation_passthrough();
    test_c_id_fit_gap_rejected_deterministically();
    test_c_unload_plugin_inverse();

    /* D 块 */
    test_d_full_cycle_byte_equal();
    test_d_unload_errors();
    test_d_double_unload_returns_dedicated_code();
    test_d_non_top_unload_is_atomic();
    test_d_unwind_to_unreachable_snapshot();
    test_d_snapshot_api_boundaries();
    test_d_reload_cycle_idempotent();

    /* E 块 */
    test_e_activation_orthogonal_to_load_order();
    test_e_activation_rejections();
    test_e_activation_inverse_restores_snapshot();
    test_e_deactivate_restores_old_value();
    test_e_activation_lifo_conflict();

    /* F 块 */
    test_f_serialize_rules();
    test_f_takeover_transfers_state_and_inverse_restores();
    test_f_takeover_rejections();
    test_f_start_service_and_revert();
    test_f_full_bootstrap_inverse();

    /* 跨块 */
    test_x_three_layer_chain_isomorphic();
    test_x_i0_journal_exhaustion_blocks_effect();
    test_x_rollback_does_not_undo_foreign_registration();
    test_x_zero_plugin_minimal_config_boots();

    (void)fprintf(stderr, "test_blocks: %u checks, %u failed\n", g_checks, g_failures);
    if (g_failures != 0u) {
        (void)fprintf(stderr, "test_blocks FAILED\n");
        return 1;
    }
    (void)printf("test_blocks PASS (%u checks)\n", g_checks);
    return 0;
}

