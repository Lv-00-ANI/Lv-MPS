# M5 出口评审（依赖/视图/服务解析/选择性撤销，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 范围 | M5：依赖边 D/R/V/两索引/变化键增量刷新/committed 冻结/retiring/epoch、稳定代理/身份敏感/等待环、plugin/dependencies 扩展宿主、撤销单位/唯一执行权/冻结排空/独立性策略/共享写拒绝或隔离/跨域补偿/四栏报告/export+resume |
| 结论 | **M5 通过（M5 切片）；不关闭任何 MPS 整项或 G 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + M5 契约冻结评审（含 V-M5-01..05 口径接受/L0） |
| 证据边界 | 旧 309 不计；真实 M6a effect 串联/重启后 resume/断电/跨进程/TSan/性能未覆盖 |

## 1 交付物

- 契约：M5 4 头（`kernel/{deps,views,revocation}.h`、`plugin/dependencies.h`；L0-M5-01 登记）。
- 实现：`src/v111/kernel/{deps,views,revocation}/**`、`internal/{deps,views,revocation}/**`、`kplug_deps.c`；`lvmps_deps_ops_v1`、`lvmps_revocation_ops_v1`（直接库符号，配置由调用方注入 effect/host；不单独 kplug.effects 包装）。
- 测试：`v111-test` 364 项（含 M5 unit/negative/adversarial）；M5 独立 9 探针/311 case。
- 报告：`audit/implementation/v111-m5-{contract,deps,revocation}-report.md`；独立验证 `audit/verification/v111/M5/**`；本文件。

## 2 Lead 最终冻结复跑（VM1 / lead-final3）

- 日志 `/var/tmp/lead-final3.log`：`v111-plugins` 0（13 kplug+8 examples）、`v111-check` 172/52、`v111-test` **364/364**（unit 108、negative 198、adversarial 58）、`v111-harness` 31/31、ascii 184、doc、lock 全过。
- legacy：final3 首次 1 项瞬时失败，单独及同 BUILD 重跑 `LEGACY_RC=0 failures=0`（`/var/tmp/legacy-final.log`、`/var/tmp/lead-final3-legacy.log`）；历史 309 不计入 v1.11。
- 产物 SHA：`liblvmps_v111.a=79bc5d5b…345d`、`libcic.a=360eb27c…aa83`；13 kplug 清单已发（`kplug_deps=6ea1a30e…0b53` 等）。

## 3 独立验证 signoff（m5-verifier）

- **Signoff run**：`audit/verification/v111/M5/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-03/`（全新 BUILD `/var/tmp/lv-mps-m5v-signoff-01`；tree 957223e4ae8e1c79，commit e1f1a39 dirty）。
- **9 探针 311/311 PASS**：P01 56、P02 50、P03 33、P04 69、P05 58、P06 22、P07 13、P08 5、P09 5；**expected=checked=passes=311、failures=0、blocked=0、exit_criteria.pass=true**；各探针 rc=0。
- **15/15 产物 SHA** 与 lead 冻结清单逐项匹配（lib/libcic/13 kplug；0 mismatch/0 extra）。
- 独立 oracle O1–O6、自建模型/effect 边界替身/host API 本地头/探针（公共头+本地头）；不复用实现预期表/旧 309。
- 预冻结 run-01（301/7 探针）、run-02（311/9 探针）、planning-01..03 保留为历史；正式为 run-03（311/9 探针）。
- MPS-03/09/10/36/37/38 仅 M5 切片通过；不关闭整项/G 门。

## 4 缺陷/口径闭环

- V-M5-01..05 契约口径接受并登记（含终态 run 不执行、已 UNDONE 保持、PENDING retry_limit 默认 0、PROVIDER 变更需非零 realm、optional absent detail 字段规则、同域 OOB 前向 dispose/跨域仅补偿、四栏报告与未验证不得 UNDONE）。
- V-M5-06 裁剪负例、V-M5-07 可选钩子缺失由 m5-verifier 新增 P08/P09 关闭：无 compensate 钩子→foreign 项 REFUSED/Failed/零 dispose/零补偿调用；无 isolate 钩子→ISOLATE 项 REFUSED/FAILED/零 dispose、不冒充隔离。
- 同域 OUT_OF_BOUND ENTRY_UNAVAILABLE 无适配器路径显式登记未覆盖（不伪装通过）。

## 5 已知限制与未覆盖（M5）

- 真实 M6a effect 串联：P04/P05 用探针 effect 边界替身（真实 effect service 的 M6a 自身测试由 M6a 验证）；真正新服务实例/重启后 resume 与 resume 时重现 APPLIED；同域 OOB ENTRY_UNAVAILABLE 无适配器；真实崩溃/断电/跨进程/TSan/并发压力；M6b/M6c 集成；U 外部证据未覆盖。
- 不关闭 MPS 整项/G 门；旧 309 不计；不宣称生产可用。

## 6 结论与下一步

- **M5 出口通过（M5 切片）**；实现、冻结复跑与独立 signoff 一致。
- 下一步：等待 M6a/M6c signoff 与出口评审；随后 M8（隔离/性能）与 M9（MPS-01–54 全量证据、最终审核/重构）。
- 本文件与全部 M5 证据未提交；最终统一审核/重构与批准后提交。


## 7 元数据修正与重出 signoff（2026-12-19）

- m9-verifier 发现 M5 runner `MPS_SLICE/EU_MAP/UNCOVERED` 误用了 M6a 内容；已由 m5-verifier 修正 runner 元数据（MPS-03/09/10/36/37/38；EU1–EU7 按 M5 plan），探针本体/断言数未变。
- 最新 signoff-of-record：`audit/verification/v111/M5/runs/20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02/`；全新 BUILD `/var/tmp/lv-mps-m5v-signoff-03`；**311/311、exit_criteria.pass=true**；`mps_slice` 六项 M5 口径正确；15/15 SHA 与 VM1 冻结一致。
- 原 run `…957223e4…-real-abi-03` 的探针计数有效但元数据错位，作废为历史记录；`…-real-abi-01` 因 UNCOVERED 文案含禁词导致 P06 fail 的尝试也历史保留。source/tests 未改，旧证据 append-only。
- M5 结论不变：M5 切片通过，不关闭 MPS 整项/G 门。
