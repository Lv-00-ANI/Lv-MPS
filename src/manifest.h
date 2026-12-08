/* lv-MPS manifest layer -- document tree + schema validation
 *
 * 纪律：类型只在此声明一次；其他文件只消费（规格 §15.9 定义权）。
 * 格式：受限 YAML 子集。JSON 是 YAML 1.2 的子集，故本解析器同时接受 JSON。
 * flow style 接受两种：严格 JSON 语法，以及 flow 内的裸标量（如 [read, write]）。
 * 不支持：锚点/别名、多文档、块标量（| / >）、tab 缩进。
 */
#ifndef LV_MANIFEST_H
#define LV_MANIFEST_H

#include "lv_mps.h"

/* ---------- 文档树 ---------- */
typedef enum {
    NODE_NULL = 0,
    NODE_SCALAR = 1,
    NODE_MAP = 2,
    NODE_SEQ = 3,
    NODE__COUNT = 4
} lv_node_kind;

typedef struct lv_doc lv_doc;

typedef struct {
    uint32_t line;      /* 1-based，错误定位用 */
    uint32_t col;       /* 1-based */
} lv_pos;

/* 解析。成功时 *out 非空；失败时返回 lv_tri：
 *   TRI_LEGAL       解析成功
 *   TRI_PROBLEM     语法错误（*pos 给出位置，*msg 给出原因）
 *   TRI_UNDECIDABLE 输入不完整或编码不合法（如非 UTF-8 字节）
 */
lv_tri lv_doc_parse(lv_arena *a, const char *text, size_t len,
                   lv_doc **out, lv_pos *pos, const char **msg);

/* 根节点 */
const lv_doc *lv_doc_root(const lv_doc *d);

/* 导航：对 map 按键取子节点；不存在返回 NULL（不是错误） */
const lv_doc *lv_doc_get(const lv_doc *node, const char *key);

/* 对 seq 按下标取子节点；越界返回 NULL */
const lv_doc *lv_doc_at(const lv_doc *node, uint32_t index);

/* 子节点计数：map 返回键数，seq 返回元素数，标量返回 0 */
uint32_t lv_doc_count(const lv_doc *node);

/* 第 i 个 map 键名；越界或非 map 返回 NULL */
const char *lv_doc_key_at(const lv_doc *node, uint32_t i);

lv_node_kind lv_doc_kind(const lv_doc *node);

/* 位置（用于违规报告） */
lv_pos lv_doc_pos(const lv_doc *node);

/* 标量访问：类型不符返回 false，不修改输出 */
bool lv_doc_as_str(const lv_doc *node, const char **out, size_t *len);
bool lv_doc_as_u64(const lv_doc *node, uint64_t *out);
bool lv_doc_as_bool(const lv_doc *node, bool *out);

#endif /* LV_MANIFEST_H */