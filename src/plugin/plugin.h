/* lv-MPS 插件 ABI -- C 插件与内核共享同一 ABI
 *
 * 依据：PROJECT.md 10.3「先 C（无桥）再 Python（一桥）」的 Owner 决策。
 *
 * 与规格 S17「纯裸 ABI 无桥」被放弃并不矛盾，两者说的不是同一件事：
 *   S17 放弃的是「让裸 ABI 成为所有语言边界的通用方案」；
 *   本文件说的是「C 这一种语言的桥退化为恒等」——因为同语言同 ABI，
 *   跨语言所有权转移不存在，转移就是普通 C 调用。
 * 换言之：**每个语言一个桥（S4.4）仍然成立，C 的桥就是恒等桥。**
 * 其它语言必须有真桥，且桥的哑桥三约束（S4.4）照样适用。
 *
 * 为什么 C 插件不需要桥：桥负责跨语言资源所有权转移，而 C 插件与内核同语言同 ABI，
 * 转移本身就是 ABI 的一部分。所以这条路径验证的是内核本身，不是抽象。
 *
 * 纪律：类型只在此声明一次（S15.9）。论域版本 DOMAIN-1。
 */
#ifndef LV_MPS_PLUGIN_H
#define LV_MPS_PLUGIN_H

#include "lv_mps.h"

#define LV_PLUGIN_ABI_MAJOR 1u
#define LV_PLUGIN_ABI_MINOR 0u

/* 插件入口上下文：窄签名（规格 S4.8：参数越多，启动路径越多）。
 * 插件只能拿到 arena 与不透明宿主句柄，拿不到内核内部指针。 */
typedef struct {
    uint32_t   abi_major;
    uint32_t   abi_minor;
    lv_arena  *arena;
    void      *host;
} lv_plugin_ctx;

/* 插件必须导出五项（含两项 ABI 版本），缺一即拒绝注册。 */
typedef struct {
    /* 插件自报的 ABI 版本。没有这两个字段，lv_host_check_abi 就没有输入 ——
     * 调用方能传任意值，而插件本身根本没声明自己是哪个版本（B8v U-2）。 */
    uint32_t    abi_major;
    uint32_t    abi_minor;
    const char *id;
    lv_err (*init)(lv_plugin_ctx *ctx);
    lv_err (*fini)(lv_plugin_ctx *ctx);
    lv_err (*call)(lv_plugin_ctx *ctx, uint64_t op, uint64_t arg);
} lv_plugin_vtable;

#define LV_PLUGIN_ENTRY_SYMBOL "lv_plugin_entry"

typedef const lv_plugin_vtable *(*lv_plugin_entry_fn)(uint32_t abi_major, uint32_t abi_minor);

typedef struct lv_host lv_host;

lv_host *lv_host_create(lv_arena *a, uint32_t capacity);

/* 注册静态链接的 C 插件。这是「C 插件无桥」的直接证据：
 * 内核只看到一个 vtable 指针，没有任何翻译层。 */
lv_err lv_host_register(lv_host *h, const lv_plugin_vtable *vt);

/* ABI 检查：主版本不符返回 E_TYPE_MISMATCH，不提供兼容层。 */
lv_err lv_host_check_abi(uint32_t major, uint32_t minor);

lv_err lv_host_init(lv_host *h, const char *id);
lv_err lv_host_call(lv_host *h, const char *id, uint64_t op, uint64_t arg);
lv_err lv_host_fini(lv_host *h, const char *id);

/* 卸载 = fini + 注销。未 fini 就 unregister 必须被拒（E_NOT_READY）。
 *
 * **FAILED 态也必须能 fini**（B8v U-1 修正）：
 * 否则插件可用「init 取资源后返回错误」把状态推进 FAILED，使 fini 不可达，
 * 然后 unregister 成功 —— partial effect 被静默丢弃。
 * 这与 R-1「无处置不效果」直接冲突：init 已发生的效果必须有处置路径。
 * 所以 fini 的合法前置是 {READY, FAILED}，不是只有 READY。 */
lv_err lv_host_unregister(lv_host *h, const char *id);

typedef enum {
    PLUGIN_REGISTERED = 0,
    PLUGIN_READY      = 1,
    PLUGIN_FAILED     = 2,
    PLUGIN__COUNT     = 3
} lv_plugin_state;

lv_plugin_state lv_host_state(const lv_host *h, const char *id, bool *found);
uint32_t lv_host_count(const lv_host *h);

/* 判据：注册表里所有插件要么 READY 要么 FAILED 或 REGISTERED，
 * 不存在半初始化中间态；该函数把这条做成可测断言。 */
lv_tri lv_host_consistency(const lv_host *h);

const char *lv_plugin_state_name(lv_plugin_state s);

#endif /* LV_MPS_PLUGIN_H */