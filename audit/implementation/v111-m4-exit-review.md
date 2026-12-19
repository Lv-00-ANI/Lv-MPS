# M4 出口评审（完整内核授权/多来源/模式/绑定，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 范围 | M4：完整内核默认授权（P/T/B/L、多来源委托/独立、撤销/到期/响应期限、策略版本/决策计划、跨对象 OP facts）、用户授权 provider 绑定、binding 四类结构记录/规范编码/代际、模式服务（受限/非受限、权威、禁自授、独立授予、Cell 模式、跨模式）、gate/mode/auth fast hook、strict-hot 语义 |
| 结论 | **M4 通过（M4 切片）；不关闭任何 MPS 整项或 G3/G4/G5 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + M4 冻结评审（`v111-m4-contract-review.md`，含 L0-M4-08/09） |
| 证据边界 | 旧 309 不计；M4 仅进程内 auth/mode/binding 逻辑；持久化/恢复、处置/响应期限执行、用户插件卸载/引用保护、跨进程/隔离/性能未覆盖 |

## 1 交付物

- 契约：M4 5 头（`kernel/{binding,modes}.h` 新增；`kernel/auth.h`/`plugin/auth.h` 追加；M1 API=1 保持）；L0-M4-01..09。
- 实现：`src/v111/kernel/{auth,binding,modes}/**`、`internal/{auth,binding,modes}/**`、`src/v111/plugins/initial/kplug_kernel_auth.c`（v1/model/mode ops）、`gate.c` flags accessor + `internal/cell/gate_internal.h`、`constraint_service.c` unrestricted allow-set 豁免、`cell_core.c` 内部 `lvmps_cell_internal_add_ex`（公共 add 仍拒非受限）。
- 测试：unit 76、negative 154、adversarial 47（总计 277）；M4 独立 13 探针/460 case。
- 报告：`audit/implementation/v111-m4-{contract,auth,modes}-report.md`；独立验证 `audit/verification/v111/M4/**`；本文件。

## 2 Lead 冻结快照复跑

- `BUILD=/var/tmp/lv-mps-lead-m4-final`（日志 `/var/tmp/lead-m4-final.log`）：`v111-test` **277/277**（unit 76、negative 154、adversarial 47）；`v111-harness` **31/31**；`v111-plugins` 10 kplug + 8 examples；`v111-check` 143 checks/41 headers；legacy 309；`check-ascii` 123 files；`check-doc`；`lock-test` ALL PASS。
- 产物 SHA-256：`liblvmps_v111.a=973bc31004ac0201b2794102c1f46d4edd3bd8ece0dce23d6c543a3a5ad8dc50`；`libcic.a=fba38930…c0b0`；`kplug_kernel_auth.so=0e16bd99…6a05`；`kplug_constraint.so=abd63b68…7994`；其余 8 kplug SHA 已记录。

## 3 独立验证 signoff（m4-verifier）

- **Signoff run**：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-06/`（全新 BUILD `/var/tmp/lv-mps-m4v-signoff3`；tree `fe7403436d15efb7`，dirty/未提交）。
- **13/13 探针 pass，460/460 case**：P01 50、P02 32、P03 41、P04 20、P05 52、P06 44、P07 31、P08 77、P09 21、P10 22、P11 50、P12 12、P13 8；failures=0/error=0/blocked=0/timeout=0/signal=null/start_error=false；`legacy_309_counted=false`。
- **EU1–EU9 全部通过**；MPS-33/34/39/40/46/51/54 仅 M4 切片通过，不关闭整项或 G3/G4/G5。
- run-05 为同树同产物 pre-freeze 强证据，保留；run-06 为最终 signoff。
- 独立 oracle（binding 字节/FNV、P/T/B/L 多来源、模式权威、拒绝/恢复反例）、自建用户授权 provider 夹具、P12 静态面、P13 运行器自检；不复用实现预期表/旧 309。

## 4 闭环缺陷

| 编号 | 问题 | 处理 |
|---|---|---|
| D-1 | TYPE_BINDING `lvmps_binding_decode` 无法解出自身 encode 的合法记录（checker_id 借用缓冲无 NUL） | m4-auth 修复；P05 52/52 |
| D-2 | `grant_get` latest 未赋值致未撤销有效 grant 返回 `auth.grant_stale` | m4-auth 修复；P03/P10/P11 通过 |
| L0-M4-09 | AuthBinding 移除/替换后旧 `DOMAIN_AUTH_PLUGIN` ModeGrant 仍 ACTIVE | m4-auth notifier + m4-modes lazy 重验/REVOKED 新代/到期收敛；rebind 不复活须重授；P08 E2 16 case 全过（P08 77/77） |
| 其他 | RESERVED_MASK 误用、DOMAIN{0} KERNEL_MATERIAL 口径、constraint unrestricted 豁免、gate strict-hot flags accessor | 已修/已裁定；对应测试加入 |

## 5 已知限制与未覆盖（M4）

- 未覆盖：M6b 持久化/崩溃/断电/存储降级；M6a 效果结算/响应期限执行/处置；M6c 内核更新；M7 桥/语言放置；M8 跨进程/隔离/信任锚/性能/插桩；MPS-34 五维所有权与双确认；M3 完整生命周期/交接/retire guard/user plugin loader；AuthBinding 损坏注入（公开 ABI 无可注入面，由 validate/实现测试覆盖）。
- 模式/授权 fast hook 依赖 notifier/控制路径失效；Cell 模式/授予内存态；TRIAL_ONLY 仍不强制（M6a/后续）；gate 不传 hook diag.detail（断言经 ops/cell_mode/grant_check）。
- 未宣称完整 P/T/B/L 与并发热路径性能/隔离；旧 309 不计；不关闭 MPS 整项/G 门。

## 7 结论与下一步

- **M4 出口通过（M4 切片）**；实现、冻结复跑与独立 signoff 一致。
- 下一步：M5（依赖/选择性撤销）、M6a（效果/outbox/持久故障）、M6b（存储/恢复/git/映像/发布）实现与 M6c/M8/M9；M3 signoff 同步收口。
- 本文件与全部 M4 证据未提交；最终统一审核/重构与批准后提交。


## 8 第二版冻结快照最终 signoff（2026-12-19 更新）

- 最终 M4 signoff run：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/`（tree `897efd7422287c78`；全新 BUILD `/var/tmp/lv-mps-m4v-signoff4`；build rc=0）。
- **13/13 探针、460/460 case、EU1–EU9 全通过**；failures=0/blocked=0/timeout=0/signal=null/start_error=false；12 项产物 SHA 与 lead 第二版冻结清单逐项一致（`liblvmps_v111.a=88cdd725…c66b9b`、`libcic.a=360eb27c…aa83` 及各 kplug）。
- M4 源码零改动；第二版库 SHA 变化来自 M6b/M3/M7 最终构建。旧 run-05/run-06（tree `fe740343`、lib `973bc310`）为前冻结时点 pre-freeze 强证据，保留历史，不作最终判定。
- D-1/D-2/L0-M4-09 在最终 signoff 复验；M4 出口结论不变：**M4 通过（M4 切片）**，不关闭 MPS 整项/G 门。
