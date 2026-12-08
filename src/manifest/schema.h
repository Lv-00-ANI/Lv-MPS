/* src/manifest/schema.h -- B2-b 清单 Schema 校验器私有接口
 *
 * 纪律（与 src/kernel/internal.h 同约定）：
 *   - 这不是 ABI 面：不得被插件或外部模块包含；src/ 与 tests/ 之外不得包含。
 *   - 公共化需要协调者写 manifest.h（见 audit/report-B2b.md 的「提议」字段）。
 *   - 输入是「清单 + 语境」（D-007 / CTX-1）：引用类检查必须带语境；
 *     语境中该域为空时判 UNDECIDABLE，不得降格成 PROBLEM。
 *   - 每条规则恰好产生一条 lv_report 记录（pass / fail / unknown 三者之一），
 *     checked == passes + failures + unknowns（I-R3，由 report.c 维护）。
 *
 * 论域版本：DOMAIN-1（audit/domain-registry.md）
 * 规格版本：LV-MPS-ENG-SPEC-001@v1.2
 */
#ifndef LV_MPS_MANIFEST_SCHEMA_H
#define LV_MPS_MANIFEST_SCHEMA_H

#include "manifest.h"

/* ------------------------------------------------------------------ 语境 */
/* 语境 = 已知模块组名集合 + 已知协议集合（含内容地址）。
 * 语境对象在传入的 arena 上分配，生命周期随 arena；本模块不调用 malloc。
 * 语境是判定论域（D-007）：引用类检查的「存在性 / 版本兼容」只在语境上判。 */
typedef struct lv_ctx lv_ctx;

/* a == NULL -> 返回 NULL。 */
lv_ctx *lv_ctx_create(lv_arena *a);

/* 追加已知模块组名。name == NULL 或形态非法（非小写标识）-> E_INTERNAL。
 * arena 耗尽 -> E_ARENA_FULL。重复追加同一名字不报错（集合语义）。 */
lv_err lv_ctx_add_module(lv_ctx *c, const char *name);

/* 追加已知协议。id 形如 demo.storage@1.0（可省版本 = 1.0），
 * content 形如 content:<64 位小写十六进制>（§5.6 / §11.5）。
 * 语境自身必须自洽：id 不可解析或 content 形态非法 -> E_INTERNAL。 */
lv_err lv_ctx_add_protocol(lv_ctx *c, const char *id, const char *content);

bool     lv_ctx_is_empty(const lv_ctx *c);      /* NULL 视作空语境 */
uint32_t lv_ctx_module_count(const lv_ctx *c);
uint32_t lv_ctx_protocol_count(const lv_ctx *c);

/* ------------------------------------------------------------------ 种类 */
typedef enum {
    LV_MANIFEST_MODULE = 0,  /* 规格 §11.3 模块组清单（七键） */
    LV_MANIFEST_PLUGIN = 1,  /* 规格 §11.4 插件清单（二十键） */
    LV_MANIFEST_KIND__COUNT = 2
} lv_manifest_kind;

/* ------------------------------------------------------------------ 结果 */
typedef struct {
    lv_tri      verdict;  /* 投影后的三态（§13.0） */
    const char *code;     /* 首个失败/诊断的具名码；规格未给码时为 NULL */
    const char *rule;     /* 首个失败/诊断的规则标识（稳定 ASCII 名） */
    lv_pos      pos;      /* 首个失败/诊断的位置；没有则 {0,0} */
    lv_report   report;   /* 规则级计数；checked == passes+failures+unknowns */
} lv_schema_result;

void        lv_schema_result_init(lv_schema_result *r);
const char *lv_manifest_kind_name(lv_manifest_kind k);

/* 校验一棵已解析文档树。清单种类由调用方给定（不从内容猜测：
 * 缺必填键时内容特征不足以判定种类，猜测会把「缺 mod_name」误报成「缺 id」）。 */
lv_tri lv_schema_validate_doc(const lv_doc *root, lv_manifest_kind kind,
                              const lv_ctx *ctx, lv_schema_result *out);

/* 从字节解析并校验。解析失败直接沿用解析器的三态（PROBLEM=语法错误 /
 * UNDECIDABLE=编码不合法），不进入规则检查；此时 report.expected == 0。 */
lv_tri lv_schema_validate_text(lv_arena *a, const char *text, size_t len,
                               lv_manifest_kind kind, const lv_ctx *ctx,
                               lv_schema_result *out);

#endif /* LV_MPS_MANIFEST_SCHEMA_H */
