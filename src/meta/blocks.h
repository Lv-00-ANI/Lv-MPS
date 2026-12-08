/* src/meta/blocks.h -- B3-b 元协议七块与装载链（规格 §4.1 / §4.2 / §1.5.2）
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 *
 * 纪律：
 *   - 本头是 meta 层的唯一定义点（规格 §15.9）。只在 src/ 与 tests/ 内使用。
 *   - 依赖方向：meta -> kernel/registry.h（登记表）+ manifest/schema.h（校验器）。
 *     不反向依赖，不改任何共享头。
 *   - 七块 = A 入口与自检 / B 模块组加载 / C 插件加载 / D 卸载 / E 激活 /
 *     F 自举三抓手 / G 域表（规格 §4.1 表）。
 *   - 热路径零 malloc：全部状态在 lv_meta_create 时从调用方 arena 一次性预分配；
 *     加载/卸载/激活/自举路径不再分配一个字节（A 块自检断言 arena 用量不增长）。
 *   - 逆在内核（R-2 / I0）：每个效果发生之前，其逆动作先写入内核持有的逆日志；
 *     卸载 = 逆日志 LIFO 执行 + 快照逐字节比对（D 块，规格 §4.1）。
 *   - 加载序（协议先于实现）与激活序（谁先开始服务）分开建模，互不约束（§4.2）。
 */

#ifndef LV_MPS_META_BLOCKS_H
#define LV_MPS_META_BLOCKS_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "lv_mps.h"
#include "kernel/registry.h"
#include "manifest/schema.h"

/* ---------- 编译期常量（也是测试的容量上界） ----------
 * 注意：id 在登记表里是 char[64]，必须留 NUL，故有效长度 <= 63。
 * 规格 §11.4 允许 id 长 64 字符，与本登记表接口不一致：本层按 63 拒绝，
 * 该不一致已登记在 audit/report-B3b.md 的「未完成」。 */
#define LV_META_ID_MAX            64u   /* 含 NUL */
#define LV_META_VER_MAX           16u
#define LV_META_HASH_MAX          64u   /* 64 位十六进制，不含 NUL */
#define LV_META_OWNER_MAX         64u
#define LV_META_PAYLOAD_MAX       32u   /* 受治理状态字节（交接面） */

#define LV_META_CAP_MAX           0xFFFFFu /* 容量上限（与登记表一致，防乘法溢出） */
#define LV_META_MAX_FIXED_POINTS  8u    /* A 块固定点清单上界 */
#define LV_META_BUILTIN_FIXED_POINTS 3u /* 本包实现的机制内核固定点：arena/handletab/judge */

#define LV_META_SELFCHECK_CHECKS  8u    /* A 块自检项数（expected 基数） */
#define LV_META_SNAPSHOT_CHECKS   10u   /* D 块快照差异项数（expected 基数） */

#define LV_META_SER_VERSION       1u    /* 规范序列化版本（快照/自举共用） */
#define LV_META_DIGEST_VERSION    1u    /* 摘要算法版本（FNV-1a 64） */
#define LV_META_BOOT_VERSION      1u    /* 自举状态 S 的序列化版本 */

/* 登记表 type tag：模块组/插件都是「元资源」，统一 KIND_META。
 * 细分靠 G 域表，禁止把 B/C 的名词塞进 lv_kind 六值槽（规格 §3.7.1 / 台账 B1 裁决 2）。 */
#define LV_META_REG_TYPE ((uint32_t)KIND_META)

/* ---------- 七块（规格 §4.1） ---------- */
typedef enum {
    LV_META_A_ENTRY_SELFCHECK = 0, /* 入口与自检 */
    LV_META_B_MODULE_LOAD     = 1, /* 模块组加载 */
    LV_META_C_PLUGIN_LOAD     = 2, /* 插件加载 */
    LV_META_D_UNLOAD          = 3, /* 卸载（加载的逆） */
    LV_META_E_ACTIVATE        = 4, /* 激活（与加载序正交） */
    LV_META_F_BOOTSTRAP       = 5, /* 自举三抓手：序列化/接管/开始服务 */
    LV_META_G_DOMAIN          = 6, /* 域表 */
    LV_META__COUNT            = 7
} lv_meta_block;

const char *lv_meta_block_name(lv_meta_block b);

/* ---------- G 域表：各域的容器 ----------
 * 域表是容器层，条目仍是论域内的登记（id -> type + 状态），不新增论域实体类型。
 * 固定点域不是插件（§1.5.1）：它不是可卸载对象，故不持有逆。 */
typedef enum {
    LV_DOM_FIXED_POINT = 0, /* 机制内核固定点（A 块登记） */
    LV_DOM_PROTOCOL    = 1, /* 协议声明（模块组清单 §11.3 protocols） */
    LV_DOM_MODULE      = 2, /* 模块组实例 */
    LV_DOM_PLUGIN      = 3, /* 插件实例 */
    LV_DOM__COUNT      = 4
} lv_domain;

const char *lv_domain_name(lv_domain d);

/* ---------- D 块逆日志的动作闭集（R-2） ----------
 * 每个动作的执行入口都是内核静态函数（不是插件私有回调），满足 R-2 判据 2。 */
typedef enum {
    LV_INV_NONE       = 0, /* 空槽（未被使用 / 已弹出并清零） */
    LV_INV_SEQ        = 1, /* 逆：恢复加载序/激活序/动作组计数器到旧值 */
    LV_INV_REG_INSERT = 2, /* 逆：lv_reg_end 注销（END 删除登记项，id 可复用） */
    LV_INV_DOM_ADD    = 3, /* 逆：清空并归还 G 域表槽位 */
    LV_INV_ACTIVATE   = 4, /* 逆：撤销服务栅栏 + 清激活序（E 块） */
    LV_INV_PAYLOAD    = 5, /* 逆：恢复受治理载荷旧值（回到旧值，不是删除） */
    LV_INV_SERVICE    = 6, /* 逆：切回原服务者（I-D，F 块） */
    LV_INV__COUNT     = 7
} lv_inv_op;

const char *lv_inv_op_name(lv_inv_op op);

/* ---------- 上下文 ---------- */
typedef struct lv_meta lv_meta;

/* A 块固定点自检入口：返回该固定点是否仍在位。
 * TRI_LEGAL = 在位；TRI_PROBLEM = 明确缺失；TRI_UNDECIDABLE = 判不了（输入不可得）。 */
typedef lv_tri (*lv_meta_check_fn)(const lv_meta *m, void *user);

typedef struct {
    uint32_t entry_capacity;    /* 模块组域 / 插件域各自的条目容量（>0） */
    uint32_t protocol_capacity; /* 协议声明域容量（>0） */
    uint32_t journal_capacity;  /* 逆日志容量（>0，R-2 的载体） */
} lv_meta_config;

/* ------------------------------------------------------------------ A 块 */
/* 入口：加载元协议。窄签名（规格 §4.8）；a 必须是 meta 独占的 arena。
 * 返回 NULL：入参非法 / arena 不足。NULL 时不写任何输出。
 * 副作用：登记内置机制内核固定点清单（arena / handletab / judge），
 * 之后 lv_selfcheck 校验清单完整性。 */
lv_meta *lv_meta_create(lv_arena *a, lv_registry *reg, const lv_meta_config *cfg);

/* 自检（启动前验证自身完整性）。each checked item 恰好记一次 pass/fail/unknown。
 * 报告遵守 I-R1（expected 非零时 checked 不得为零）、I-R2（不存在零判据通过）、
 * I-R3（checked == passes+failures+unknowns）。返回投影结果（§13.0）。 */
lv_tri lv_selfcheck(const lv_meta *m, lv_report *out);

/* 登记机制内核固定点（A 块清单；B8 桥层可追加 channel）。不是插件加载，无逆：
 * 固定点不可撤销正是它的定义（§1.5.1）。重复 id -> E_TYPE_MISMATCH；
 * 容量满 -> E_ARENA_FULL；id 形态非法 -> E_INTERNAL。 */
lv_err lv_meta_register_fixed_point(lv_meta *m, const char *id, lv_meta_check_fn fn, void *user);
uint32_t lv_meta_fixed_point_count(const lv_meta *m);
const char *lv_meta_fixed_point_id(const lv_meta *m, uint32_t index); /* 越界 NULL */

/* ------------------------------------------------------------------ G 块 */
uint32_t lv_meta_domain_count(const lv_meta *m, lv_domain d);
uint32_t lv_meta_domain_capacity(const lv_meta *m, lv_domain d);

/* 条目只读视图（指针指向 meta 内部，生命周期随 meta；不得写）。 */
typedef struct {
    const char *id;
    const char *version;  /* 协议域：版本串；其余 NULL */
    const char *owner;    /* 协议域：声明它的模块组 id；其余 NULL */
    const char *hash;     /* 协议域：interface_hash（64 位十六进制）；其余 NULL */
    uint32_t type;        /* 登记表 type tag（= LV_META_REG_TYPE） */
    lv_state state;       /* 生命周期态（内核强制后的镜像） */
    uint32_t load_seq;    /* 加载序（0 = 无） */
    uint32_t act_seq;     /* 激活序（0 = 未激活） */
    uint32_t group;       /* 产生它的动作组号（逆日志分组依据） */
    uint32_t slot;        /* 服务槽位（0 = 未绑定槽位） */
    bool serving;         /* 服务栅栏：是否正在服务（I-D 判据的载体） */
    const unsigned char *payload; /* 受治理状态字节（交接/序列化的源，§8.11 细节一） */
    uint32_t payload_len;
} lv_meta_view;

lv_err lv_meta_get(const lv_meta *m, lv_domain d, const char *id, lv_meta_view *out);
lv_err lv_meta_at(const lv_meta *m, lv_domain d, uint32_t index, lv_meta_view *out);

/* 当前服务某槽位的实例 id（I-D）：槽位空 -> E_STALE_HANDLE；
 * 写 buf 成功 -> LV_OK；buf 太小 -> E_ARENA_FULL。 */
lv_err lv_meta_slot_server(const lv_meta *m, uint32_t slot, char *buf, size_t cap);

/* ------------------------------------------------------------------ B/C 块 */
typedef enum {
    LV_LOAD_MODULE_GROUP = 0,
    LV_LOAD_PLUGIN       = 1,
    LV_LOAD__COUNT       = 2
} lv_load_kind;

const char *lv_load_kind_name(lv_load_kind k);

/* 装载结果。verdict 是三态判定（不降格）；err 是内核错误码闭集（lv_err）。
 * 失败时状态零变更（原子）：校验不过 / 逆登记失败 / 容量不足都不发生效果。 */
typedef struct {
    lv_tri      verdict; /* LEGAL / PROBLEM / UNDECIDABLE */
    lv_err      err;     /* LV_OK / E_TYPE_MISMATCH / E_NOT_READY / E_UNJUDGED / ... */
    const char *rule;    /* 首个失败规则的稳定 ASCII 名（schema 规则名或 meta.* 名） */
    lv_pos      pos;     /* 失败位置（解析/校验失败时非零） */
    uint32_t    load_seq;/* 成功时的加载序号；失败为 0 */
    uint32_t    group;   /* 成功时的动作组号；失败为 0 */
    uint32_t    checks;  /* schema 层实际检查数（I-R3 记账，透传） */
} lv_load_result;

void lv_load_result_init(lv_load_result *r);

/* 装载链核心：解析（调用方）-> 校验（schema 层）-> 登记（registry + G 域表）
 * 三层同构（§4.1）。内核只收已解析的不可变对象，不解析文本、不读文件。
 * ctx 是判定语境（D-007）：为空时引用类检查判 UNDECIDABLE，不降格。 */
lv_tri lv_meta_load_doc(lv_meta *m, const lv_doc *root, lv_load_kind kind,
                        const lv_ctx *ctx, lv_load_result *out);

/* 文本便捷入口：用调用方的 scratch arena 解析，然后走同一条装载链。
 * 该入口只服务启动/测试；核心路径仍是 load_doc。 */
lv_tri lv_meta_load_text(lv_meta *m, lv_arena *scratch, const char *text, size_t len,
                         lv_load_kind kind, const lv_ctx *ctx, lv_load_result *out);

/* B 块：加载模块组（协议先于实现；requires_modules 必须已加载） */
lv_tri lv_meta_load_module_group(lv_meta *m, const lv_doc *root, const lv_ctx *ctx,
                                 lv_load_result *out);

/* C 块：加载插件（implements / requires 引用的协议必须已由模块组先加载） */
lv_tri lv_meta_load_plugin(lv_meta *m, const lv_doc *root, const lv_ctx *ctx,
                           lv_load_result *out);

/* ------------------------------------------------------------------ D 块 */
/* 卸载 = 加载的逆：沿逆日志 LIFO 执行该实例的动作组的逆，最后快照比对为空。
 * 只允许卸载逆栈顶的实例（LIFO 纪律：独占其逆，故不得越过更晚的加载）：
 *   - id 未登记 -> E_STALE_HANDLE
 *   - id 已登记但不是逆栈顶 -> E_NOT_READY
 *   - 固定点 / 协议声明 -> E_TYPE_MISMATCH（不是可卸载对象）
 * 第二次卸载同 id -> E_STALE_HANDLE（不是 0，避免调用方误以为又释放了一次）。 */
lv_err lv_meta_unload(lv_meta *m, const char *id);

uint32_t lv_meta_journal_len(const lv_meta *m);

/* 快照：创建时的（规范字节 + 摘要 + 逐项计数）。字节与摘要算法版本一并记录，
 * 版本不符显式失败（不静默重算）。快照对象分配在调用方 arena 上（分析用途）。 */
typedef struct lv_snapshot lv_snapshot;

lv_snapshot *lv_meta_snapshot(lv_meta *m, lv_arena *a);
size_t   lv_snapshot_len(const lv_snapshot *s);          /* 规范字节长度 */
uint64_t lv_snapshot_digest(const lv_snapshot *s);
const unsigned char *lv_snapshot_bytes(const lv_snapshot *s); /* 逐字节比对用 */
uint32_t lv_snapshot_journal_len(const lv_snapshot *s);   /* 逆栈边界 */

/* 沿逆日志 LIFO 回退到快照边界（只执行逆，绝不从快照回写 —— 回写会让比对恒真）。
 * 返回 LV_OK 表示已到达边界；任一逆执行失败即停并返回该错误（不掩盖）。
 * 快照版本不符 -> E_TYPE_MISMATCH；快照不可达（逆栈比快照还短）-> E_INTERNAL。 */
lv_err lv_meta_unwind_to(lv_meta *m, const lv_snapshot *snap);

/* 快照差异比对（D 的完成判据「差异为空」）。diff 非 NULL 时按 10 项记账，
 * checked == expected == LV_META_SNAPSHOT_CHECKS；返回 failures == 0。 */
bool lv_meta_snapshot_equal(const lv_meta *m, const lv_snapshot *snap, lv_report *diff);

/* 规范序列化（快照/诊断共用）：字节布局版本 = LV_META_SER_VERSION。
 * cap 不足 -> E_ARENA_FULL（同时写所需长度到 *out_len，便于调用方重试）。 */
size_t lv_meta_serialized_size(const lv_meta *m);
lv_err lv_meta_serialize(const lv_meta *m, unsigned char *buf, size_t cap, size_t *out_len);

/* ------------------------------------------------------------------ E 块 */
/* 激活插件 = 置服务栅栏 + 记激活序。不改生命周期态：RUNNING 属于任务处理层（B4+），
 * B3-b 不产生 RUNNING。这样激活的逆能回到旧值（RESERVED 讨论见报告降级说明）。
 * 只有插件可激活；模块组是分类器，激活返回 E_TYPE_MISMATCH。
 * 未加载 -> E_STALE_HANDLE；已在服务 -> E_NOT_READY。 */
lv_err lv_meta_activate(lv_meta *m, const char *id);
/* E 的逆（逐条执行激活动作的逆，且遵守逆栈 LIFO）：回到激活前的旧值
 * （服务栅栏清零、激活序归零、序计数器回退）。未在服务 -> E_NOT_READY；
 * 不是逆栈顶（更晚还有加载/激活）-> E_NOT_READY。 */
lv_err lv_meta_deactivate(lv_meta *m, const char *id);

/* ------------------------------------------------------------------ F 块 */
/* 受治理状态写入（最小写入口；任务层在 B4+ 用真实状态驱动）。
 * 写入进入快照面（§8.11 细节一）：旧值进逆日志，逆回到旧值而不是删除（§8.11 细节二）。
 * 否则「撤销校验比的是快照，而 S 不在快照里」会让校验假通过。 */
lv_err lv_meta_write_state(lv_meta *m, const char *id,
                           const unsigned char *bytes, size_t len);

/* 自举三抓手：序列化(C) / 接管(D) / 开始服务(E)，与交接同构（§8.9）。
 * 状态 S 必须进快照面（§8.11 细节一）：序列化只读受治理条目载荷。 */
size_t lv_meta_boot_serialized_max(void);
lv_err lv_boot_serialize(const lv_meta *m, const char *id,
                         unsigned char *buf, size_t cap, size_t *out_len);
lv_err lv_boot_takeover(lv_meta *m, const char *id, const unsigned char *buf, size_t len);
lv_err lv_boot_start_service(lv_meta *m, const char *id, uint32_t slot);
/* E 步的逆：切回原服务者（恢复 start_service 之前的服务者分配）。 */
lv_err lv_boot_revert_service(lv_meta *m, const char *id);

uint16_t lv_meta_boot_ser_version(void);
uint16_t lv_meta_digest_version(void);
/* 稳定摘要（FNV-1a 64），算法版本 LV_META_DIGEST_VERSION。 */
uint64_t lv_meta_digest(const unsigned char *data, size_t len);

#endif /* LV_MPS_META_BLOCKS_H */
