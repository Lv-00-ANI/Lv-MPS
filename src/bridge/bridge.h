/* lv-MPS 跨语言桥 -- 哑桥三约束、句柄搬运、引用计数协议
 *
 * 依据：规格 S4.4（一个语言一个桥，桥在内核态）。
 *
 * 本层验证的是「桥」这个抽象，不是某一门语言 —— 所以它不绑定具体运行时。
 * 具体语言（Python）只需实现 lv_bridge_ops 里的函数表；
 * 本层负责的是三件与语言无关的事：
 *   1. 哑桥三约束的强制（结构上限制，不靠约定）
 *   2. 句柄搬运（跨语言只传 lv_handle，不传语言对象）
 *   3. 引用计数协议（谁加谁减，减到零谁负责）
 *
 * 纪律：类型只在此声明一次（S15.9）。论域版本 DOMAIN-1。
 */
#ifndef LV_MPS_BRIDGE_H
#define LV_MPS_BRIDGE_H

#include "lv_mps.h"

/* 语言侧必须实现的函数表。**故意只有句柄与标量，没有任何语言对象指针** ——
 * 这就是哑桥三约束之一「只做句柄搬运，不做语义解释」的结构实现：
 * 类型上就传不了语言对象，所以不存在「桥顺手解释语义」的可能。 */
typedef struct {
    const char *lang;                                  /* 语言名，如 python */
    lv_err (*attach)(void **out_rt);                   /* 初始化运行时 */
    lv_err (*detach)(void *rt);                        /* 必须是 attach 的逆 */
    lv_err (*retain)(const lv_handle *h);              /* 引用计数 +1 */
    lv_err (*release)(const lv_handle *h);             /* 引用计数 -1，到零由语言侧释放 */
    uint32_t (*refcount)(const lv_handle *h);          /* 观测：当前引用计数 */
} lv_bridge_ops;

typedef struct lv_bridge lv_bridge;

/* 注册一个语言桥。三约束在此处强制：
 *   - ops 任一必填项为 NULL -> E_TYPE_MISMATCH
 *   - lang 为 NULL 或空串 -> E_INTERNAL
 *   - 同一 lang 重复注册 -> E_TYPE_MISMATCH（一个语言一个桥） */
lv_bridge *lv_bridge_create(lv_arena *a, uint32_t capacity);
lv_err lv_bridge_register(lv_bridge *b, const lv_bridge_ops *ops);

/* 句柄搬运：跨语言只传 lv_handle。
 * 目标语言未注册 -> E_TYPE_MISMATCH；句柄无效 -> E_STALE_HANDLE。
 * 搬运成功即 retain 一次（引用计数 +1）。 */
lv_err lv_bridge_transfer_in(lv_bridge *b, const char *lang, const lv_handle *h);
lv_err lv_bridge_transfer_out(lv_bridge *b, const char *lang, const lv_handle *h);

/* 桥的生命周期：attach 后才能 transfer；detach 前必须所有引用计数归零。
 *   detach 时仍有人持有 -> E_NOT_READY（不静默丢弃） */
lv_err lv_bridge_attach(lv_bridge *b, const char *lang);
lv_err lv_bridge_detach(lv_bridge *b, const char *lang);

/* 三约束的可测判据：
 *   C1 只搬句柄：ops 函数表里没有语言对象指针参数（类型上不可能）
 *   C2 不持内核指针：桥侧拿到的只有 lv_handle 与自己的 rt
 *   C3 写入经内核分配器：本层不提供任何分配入口，桥只能用 arena
 * 本函数检查已注册桥是否满足「可测的部分」。 */
lv_tri lv_bridge_check_constraints(const lv_bridge *b, const char *lang);

uint32_t lv_bridge_count(const lv_bridge *b);
const char *lv_bridge_lang_at(const lv_bridge *b, uint32_t i);

#endif /* LV_MPS_BRIDGE_H */