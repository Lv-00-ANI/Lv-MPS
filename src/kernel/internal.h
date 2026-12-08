/* lv-MPS 内核内部接口 -- 不得被插件或外部模块包含。
 *
 * 纪律：任何只在内核与测试之间可见的符号，声明在这里而不是各自 extern。
 * 这些符号不是 ABI 面：它们可以随时重命名/删除，不受接口冻结约束。
 * 测试可以包含本头；src/ 之外的代码不得包含。
 */
#ifndef LV_MPS_KERNEL_INTERNAL_H
#define LV_MPS_KERNEL_INTERNAL_H

#include "lv_mps.h"

/* 给定当前计数器值，返回下一个可自动分配的 epoch。
 *   cur == UINT64_MAX -> TRI_PROBLEM，且不写 *out（配额耗尽）
 *   否则                -> TRI_LEGAL，*out = cur
 * 纯函数，不读不写全局状态；抽出来是为了让溢出分支有不依赖符号名的常规覆盖。
 */
lv_tri lv_ht_next_epoch_from(uint64_t cur, uint64_t *out);

#endif /* LV_MPS_KERNEL_INTERNAL_H */