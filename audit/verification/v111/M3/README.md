# M3 独立验证（M3.V / task-41）

| 项 | 内容 |
|---|---|
| 验证代理 | m3-verifier（独立于 m3-contract / m3-protocol / m3-slots / m3-lifecycle 实现 lane） |
| 论域 | D13 v1.11 M3 切片：协议定义/实例/系统/模块组/域表/元协议治理；装配九阶段/四段来源/逆序撤回；槽位五态/lease/稳定代理/身份敏感；交接全程/fence/commit 重验/普通 vs 受控；生命周期 stop/drain/END/移交；retire tombstone/引用拒绝/base 不可用户 retire/不复活；MPS-21 单元/原子/根编排/直接引用/层号/可达集/环/层号不作优先级。MPS-01/04/10/11/21/25/26/27/30/45/47 的 M3 切片。 |
| 状态 | **M3.V 独立验收在声明范围内通过（M3 切片；正式 signoff run 20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01：10 探针全 pass、540/540、EU1–EU9 全通过；tree_hash fe7403436d15efb7、lib SHA-256 973bc310…8dc50、kplug SHA 与 lead 冻结快照一致）**；不关闭任何 MPS 整项或 G 门；待 lead 最终签收/提交。 |
| 写区 | audit/verification/v111/M3/**、tests/v111/independent/m3/**；未改实现/公共头/Makefile/旧树/external/D13；未提交。 |

## 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划（EU/探针/MPS 切片/未覆盖/门） | acceptance-plan.md |
| 独立 oracle O1–O9 | oracle/ |
| 证据模板 | evidence-template.md |
| 探针/夹具/独立模型/运行器 | tests/v111/independent/m3/ |
| 规划/静态自检 run（非验收） | runs/<run-id>-planning-XX/ |
| 真实 ABI signoff run | runs/<run-id>-real-abi-XX/（待冻结后） |
| 最终报告 | report.md（signoff 后完成） |

## 结论口径

1. **M3 切片**：仅覆盖 MPS-01/04/10/11/21/25/26/27/30/45/47 的 M3 部分；**不关闭任何 MPS 整项或 G 门**；不宣称生产可用/全量完成。
2. **未覆盖（显式）**：M6b/M6c 持久 tombstone/恢复/崩溃切面；M4 用户授权/多来源/非受限；M5 依赖视图 D/R/V；M7 Python 桥；M8 跨进程/隔离/压力/性能/TSan；A0–A3 实际运行；TRIAL_ONLY 对效果的强制（M6a）；内部递归终止证明；断电/签名/GPU/Lean 等外部项。详见 acceptance-plan.md §5 与 report.md。
3. **判定权威**：每次 run 的 result.json.exit_criteria；blocked/超时/信号/编译失败永不计通过；planning 不是验收。
4. **独立性**：探针只 include 公共头与探针本地头；oracle 来自 D13/T5/P-013/冻结头；hash/层号/可达集由探针侧独立模型复算；不读实现预期表/旧 expected.json/旧 309。

## 当前证据

- **正式 real-abi signoff**：runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/（env.md/result.json/summary.md/raw 12 文件）；P01 75、P02 64、P03 45、P04 54、P05 75、P06 82、P07 66、P08 59、P09 12、P10 8 = **540/540**；EU1–EU9 全通过；MPS 切片 11 项通过；无 fail/error/blocked/timeout/signal；legacy_309_counted=false。目标：commit e1f1a39d dirty、tree_hash fe7403436d15efb7、liblvmps 973bc310…8dc50、libcic fba38930…ac0b0、kplug_protocol_system 458a9dfe…、kplug_slots_handover 3ea14745…、kplug_lifecycle b509475b…、kplug_meta_loader 087fb3e2…、kplug_type_system 902c75d8…（与 lead 冻结 SHA 一致）。
- 非验收 run：planning-02（runs/20261219-e1f1a39dc7b5-planning-02/，P09 12/12、P10 8/8；EU 全未执行）；planning-01 保留作历史（R8 断言 bug 已修）；planning-03（runs/20261219-e1f1a39dc7b5-dirty-fe740343-planning-01/，扩展 S11 后 P09/P10 通过）。
- 开发期源码快照 dry-run（非 signoff）：/var/tmp/m3-snap 独立构建 540/540，仅验证运行器/探针链路，不计入签收。
- 缺陷闭环：L0-M3-01 assembly merge_config provenance UAF（m3-protocol 修复，P03 复测通过）；L0-M3-02 begin 接受全空 body（修复为 E_TYPE_MISMATCH/TYPE_MISMATCH/assembly.request，P03 复测通过）。

## 复跑

```sh
# 规划/静态自检（非验收）
python3 tests/v111/independent/m3/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m3v-plan
# 语法/编译自检
bash tests/v111/independent/m3/scripts/syntax_check.sh
bash tests/v111/independent/m3/scripts/compile_check.sh
# 真实 ABI（仅 lane 停写 + lead 冻结快照后；新 run-id）
make -j8 BUILD=/var/tmp/lv-mps-m3v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m3/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m3v
```

## 对接状态

- 2026-12-19：已向 m3-protocol/m3-slots/m3-lifecycle 对齐 ops 获取/实例键控/观察判据/错误映射/END-DRAINED 顺序；m3-protocol 确认 kplug.protocol_system 仅导出 protocol_system ops，kplug.meta_loader 导出 assembly/unit/ext ops；m3-slots 确认 kplug.slots_handover 导出 slots+handover（同实例）、retire 不调 revalidate、TRIAL_ONLY 在 binding_flags；m3-lifecycle 确认 kplug.lifecycle 导出 lifecycle+guard、type retire 由 kplug.type_system 导出、DRAINED 仅由三类计数决定（children/END/refs 仅阻 destroy）。
- 2026-12-19 03:40：lead 正式冻结（M3/M4/M7/M0 lane 停写）；m3-verifier 以全新 BUILD=/var/tmp/lv-mps-m3v-signoff 跑新 run-id real-abi signoff（540/540、EU1–EU9 通过、目标 SHA 与冻结值一致），回填 report/README，task-41 claim/complete。
