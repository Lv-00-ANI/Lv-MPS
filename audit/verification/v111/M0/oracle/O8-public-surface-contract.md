# O8 — 公共面与契约 helper 独立 oracle

- 条款：P-013 D1/D9；架构 §3.4.2/§4/§15；D13 附录 B.1、§16 I-R1/I-R2；M0 出口条件（公共头/构建骨架/固定点不可替换/故障不可删）。
- 对象：M0-P10（静态面）、M0-P11（真实 ABI 契约 helper）。

## P10 静态面

| 断言 | 判据 | 当前结果 |
|---|---|---|
| C1 公共头自包含 | `include/lvmps/**/*.h` 每个单独以 C17 `-Wall -Wextra -Werror -Wswitch-enum` 编译通过；不得用引号/内部 include | 19/19 pass |
| C2 声明齐全 | arena/handle/gate/fault/plugin loader/boot/ABI 版本/插件入口符号均在公共头声明 | pass |
| C3 固定点不可替换/不透明 | 无 `lvmps_(set|replace|register|override|install)_(arena|handle*|gate|fault*|clock|judge|fixed_point)`；公共头不定义内核对象结构体 | pass |
| C4 故障不可删公开面 | 公共头无 fault delete/remove/clear/purge/suppress/drop/reset/truncate/overwrite 声明；库导出 `lvmps_fault_*` 仅 {log_create,emit,count,get,find}（机制实现后复核） | 头 pass；库当前无 fault 符号（未实现） |
| C5 装载清单 vs 实际装载 | 需要 loader/Stage-0 实现与观察面；M0.1 仅 contract helpers → 无法观察 | 阻断（待 A lane + I5 夹具） |
| C6 公共 ABI 无旧头引用 | 公共头不引用 `lv_mps.h` | pass |

## P11 契约 helper（真实 ABI）

独立 oracle：公共头注释/契约 + 标准向量（FNV-1a 公开测试向量；三态格按 `PROBLEM > UNDECIDABLE > LEGAL`；ABI 兼容“同 major 且 provider minor≥required”；时间比较/到期；ID 全字段非零；未知枚举报 `E_UNKNOWN/TRI_UNKNOWN/REASON_UNKNOWN`；非法三态输入聚合为 `UNDECIDABLE`；机制表未知能力位即使广告也 fail-closed）。

| Case | 断言 | 当前结果 |
|---|---|---|
| C1 版本/runtime | `lvmps_versions` = 宏值；`runtime_info` 接口哈希与 `lvmps_interface_hash` 一致且非零；dev 构建含 DEV/UNSIGNED、无保留位；control API 版本 | pass |
| C2 ABI 兼容 | 同 major、provider minor≥required；低 minor/异 major/major 0 拒绝；`LVMPS_ABI_CURRENT` 一致 | pass |
| C3 三态格 | 9 项全表 + 非法值→UNDECIDABLE | pass |
| C4 名称 | 闭集名、未知值安全名、原因名 | pass |
| C5 ID | cell/op 三字段全非零才有效 | pass |
| C6 时间/到期 | 同 boot 比较、不同 boot→E_LEASE_EXPIRED 且 out=0、NULL→E_INTERNAL、now==deadline 到期 | pass |
| C7 FNV-1a | 空串/“a”/“foobar”公开向量；NULL len>0→0；NULL len=0→basis | pass |
| C8 diag_clear | 全字段复位；NULL 安全 | pass |
| C9 机制表能力 | NULL 拒绝；全部已定义位+函数指针→true；缺位/NULL 函数/版本不符/短表/未定义位→false | pass |

判定：P10 的 C1–C4/C6 通过、C5 阻断 → P10 阻断；P11 全过。P10/P11 通过不替代 P01–P05 机制行为验收。
