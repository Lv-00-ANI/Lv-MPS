# M6b 出口评审（存储/恢复/git/程序映像/发布，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 范围 | M6b：三平面存储（结构 git/运行日志/派生缓存/辅助区）、AT0–AT4/显式降级、对象/分段日志/缓存/归档/原子发布/同步、git 写入/CAS/tag/回滚/段归档/Continues-From、ProgramImage/LVMPS-RM/签名引用（不验签）/可复现、关键绑定 LVMPS-BR 持久化、恢复编排/2x2/待定/对账/责任、D-4 结构层 retirement record 应用不复活 |
| 结论 | **M6b 通过（M6b 切片）；不关闭任何 MPS 整项或 G 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + M6b 冻结评审（`v111-m6b-contract-review.md`，含 L0-M6b-01） |
| 证据边界 | 旧 309 不计；真实 GitHub Releases/断电/真实验签/信任锚、M6c/M8 跨进程、M6a 外发、性能/隔离/TSan 未覆盖 |

## 1 交付物

- 契约：M6b 5 头（`kernel/{store,recovery,artifact}.h` 新增；`kernel/{git,image}.h` 追加；L0-M6b-01 注释修正）。
- 实现：`src/v111/kernel/{store,artifact,recovery}/**`、`internal/{store,artifact,recovery}/**`、`src/v111/boot/git_cli.c`（写入/段归档）；`lvmps_store_ops_v1`、`lvmps_artifact_provider_open/close`、`lvmps_recovery_ops_v1`、artifact/build/release ops；故障注入 `LVMPS_STORE_FAULT`/`LVMPS_ARTIFACT_FAULT`。
- 测试：`v111-test` 307 项（含 M6b store/git/artifact/recovery unit、negative、adversarial）；M6b 独立 10 探针/442 case。
- 报告：`audit/implementation/v111-m6b-{contract,store,recovery}-report.md`；独立验证 `audit/verification/v111/M6b/**`；本文件。

## 2 Lead 二轮冻结快照复跑

- `BUILD=/var/tmp/lv-mps-lead-m6b-final2`（日志 `/var/tmp/lead-m6b-final2.log`）：`v111-test` **307/307**；`v111-harness` 31/31；`v111-plugins` 10 kplug+8 examples；`v111-check` 163/48；legacy 309；`check-ascii` 146；`check-doc`；`lock-test` 全过。
- 产物 SHA：`liblvmps_v111.a=88cdd725…c66b9b`；`libcic.a=360eb27c…aa83`；kplug 10 项已记录。

## 3 独立验证 signoff（m6b-verifier）

- **Signoff run**：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/`（全新 BUILD `/var/tmp/lv-mps-m6bv-signoff`；tree `897efd7422287c78`；lib/kplug 与冻结清单逐项一致；legacy_309_counted=false）。
- **P01–P10 442/442**：P01 59、P02 58、P03 51、P04 97、P05 39、P06 45、P07 44、P08 27、P09 13、P10 9；**EU1–EU9 全通过**；MPS-12/14/15/18/32/54 仅 M6b 切片通过，不关闭整项/G 门；0 fail/error/blocked/timeout/signal；exit 0。
- 独立模型复算 FNV/SHA-256/LVMPS-RM/LVMPS-BR/绑定规范字节/LVMPS-TS/首差异；不复用实现预期表/旧 309；工具与 scratch 位于 `/var/tmp`。
- pre-freeze runs（`f49bc1b5`）保留为非最终证据。

## 4 闭环缺陷

| 编号 | 问题 | 处理 |
|---|---|---|
| V-M6b-01 | artifact manifest decode 对非 NUL 切片用 strlen→release.malformed/越界 | 按 (ptr,len) 校验并复制 NUL 字符串 arena；P05 39/39 |
| V-M6b-02 | manifest_serialize 在 memcpy payload 前算 content_digest | 先拷贝 payload 再算 digest；encode→decode→verify 往返/独立字节对照通过 |
| V-M6b-03 | recovery LOST/dev 实例空串 signature_ref 被 artifact.zone 拒 | 归一化 NULL；P06 45/45 |
| V-M6b-04 | recovery report.ledger_writer_id 恒 0 | 赋 writer_id；P06 45/45 |
| L0-M6b-01 | git rollback no_change 错误码两处矛盾 | 统一 `LV_E_TYPE_MISMATCH/TYPE_MISMATCH/git.no_change`；负例通过 |
| 其他 | store 自测修复（snapshot 掩码/读取、hex 字节序、list 前缀、binding key、archive、递归锁、double-free、NOT_PUBLISHED 默认等） | 修复并入测试 |

## 5 已知限制与未覆盖（M6b）

- 快照导入重导出首差异正例、用户类型 retirement 不复活正例：公共 ABI 无法构造第二合法 registry 状态，记未覆盖（已覆盖锚点缺失阻断、base retirement fail-closed、M3 retire 语义/M2 独立字节）；不伪装通过。
- U2 真实 GitHub Releases/发布流程、U3 断电耐久、U4 真实验签/信任锚；M6c/M8 多进程/控制代/存活实例、M6a 真实 outbox/外发与响应期限、M8 性能/隔离/TSan；内部 codec 仅作构造输入；日志 checksum 布局未独立复算；archive 内存态、文件区对象需 expected_digest/verify 固定、snapshot record.commit=head 语义。
- 不关闭 MPS 整项/G 门；旧 309 不计；不宣称生产可用。

## 6 结论与下一步

- **M6b 出口通过（M6b 切片）**；实现、冻结复跑与独立 signoff 一致。
- 下一步：M7 最终 signoff；M5（依赖/选择性撤销）与 M6a（效果/outbox/持久故障）实现；M6c（A1–A3/元进程重建/跨进程）与 M8（隔离/性能）；M9 全量 MPS 证据。
- 本文件与全部 M6b 证据未提交；最终统一审核/重构与批准后提交。
