# O1 规范哈希与独立复算

依据：`include/lvmps/kernel/update.h` L124–L141 注释；`common.h` FNV-1a 64 定义；冻结报告 D-2。

## 1 FNV-1a 64（独立实现）

offset basis = 0xcbf29ce484222325, prime = 0x100000001b3；每字节 `h ^= b; h *= prime`（mod 2^64）。探针 `m6cv_model.c` 自实现，不调用库内哈希函数；以公开已知向量附加自检（"a" -> 0xaf63dc4c8601ec8c；"" -> offset basis）。

## 2 A2 contract_hash

规范字节（小端、无填充）：
```
u32 item_count
for item in items sorted ascending by item_id bytes:
  u32 kind | u32 required | str(item_id) | str(expectation) | str(expected_ref) |
  u32 has_expected_digest | (lv_digest if has_expected_digest)
```
`str(s) = u32 length + bytes`（不含 NUL）。`lv_digest` 为 40 字节（u32 algorithm、u32 reserved、32 字节）；按小端逐字段写出。
hash = FNV1a64(规范字节)。

Oracle：探针自行构造契约（含乱序输入验证排序）、算得 hash 写入 `contract.contract_hash` 交给服务；服务接受并 stage 后 `attempt.a2_contract_hash` 与探针值相等；把契约 hash 改 1 位后 stage/check 被拒（self_approval 类别）。若实现算得不同值，按头注释判实现偏差。

## 3 artifact_set_digest

```
u32 count
for (name, digest) sorted ascending by name bytes:
  str(name) | lv_digest (40 bytes)
```
hash = FNV1a64。候选 product.artifact_set_digest 与 generation.artifact_set_digest 由独立函数计算并与实现接受/返回值比对。

## 4 文件/制品摘要

探针以自实现 SHA-256 对 `/bin/sleep` 等文件与制品内容计算 `lv_digest`（algorithm=SHA256, reserved=0），用于 artifact 摘要校验路径。

## 5 takeover-list digest

公共头只规定语义（complete takeover list: realm/instance/generation/instance_generation/execution_generation/image_commit/process pid,start_time,boot_generation；按 cell id 排序），具体持久化 codec 为 implementation-versioned（D-9、Q-M6c-06）。探针不把特定字节布局当 oracle：只校验服务要求非零 digest / 非空 list_ref、列表缺失或与计数不符时拒绝发布，以及 digest 一旦写入后跨查询稳定。探针可提供自己算的非零 digest 作为输入。
