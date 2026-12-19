# M7 出口评审（Python 桥与跨语言，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 范围 | M7：CPython 3.10 桥（单解释器生命周期、值/48B 句柄身份/写回、GIL/引用/异常/清理、C↔Python 握手/交接、用户插件角色慢路径、strict-hot 拒绝、fork 崩溃边界） |
| 结论 | **M7 通过（M7 切片）；不关闭 MPS-13/17/29 整项或 G 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + M7 报告/独立验证 |
| 证据边界 | 旧 309 不计；同进程 CPython 崩溃不恢复（仅 fork 边界）；M8 不可信隔离/性能/分位、M3/M4/M6a 接线、M6b 持久化未覆盖 |

## 1 交付物

- 实现：`src/v111/kernel/bridge/{bridge_value,bridge_core,bridge_python,bridge_python_plugin,bridge_python_roles,bridge_handover}.c`、`src/v111/internal/bridge/**`、示例 `examples/v111/python/**`。
- 测试：`v111-test` 307 项（含 M7 unit 6/negative 9/adversarial 3）；M7 独立 11 探针/363 case。
- 报告：`audit/implementation/v111-m7-bridge-report.md`、`v111-m7-build-report.md`；独立验证 `audit/verification/v111/M7/**`；本文件。

## 2 Lead 二轮冻结复跑

- `BUILD=/var/tmp/lv-mps-lead-m6b-final2`：`v111-test` **307/307**、harness 31/31、plugins 10+8、check 163/48、legacy 309、ascii 146、doc、lock；lib SHA `88cdd725…`、libcic `360eb27c…`。

## 3 独立验证 signoff（m7-verifier）

- **Signoff run**：`audit/verification/v111/M7/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/`（全新 BUILD `/var/tmp/lv-mps-m7v-signoff`；tree `897efd7422287c78`；lib `88cdd725…`、libcic `360eb27c…`、10 kplug SHA 与冻结清单逐项一致；m7_bridge_self_independent_reused=false）。
- **P01–P11 363/363**：P01 32、P02 17、P03 30、P04 66、P05 23、P06 42、P07 57、P08 33、P09 24、P10 15、P11 24；**EU1–EU10 全通过**；MPS-13/17/29 仅 M7 切片通过；0 fail/error/blocked/timeout/signal；exit 0；legacy_309_counted=false。
- 独立探针/夹具/运行器（`tests/v111/independent/m7v/**`）；不复用 m7-bridge 自建 independent/实现预期表/旧 309；planning P10 15/15、P11 24/24。

## 4 闭环缺陷

| 编号 | 问题 | 处理 |
|---|---|---|
| D-M7-01 | `lv_mps.Handle` 未设 tp_new，可从 Python 构造全零对象 | 显式拒绝构造（TypeError），内部 PyObject_New 保留；P04 66/66 |
| D-M7-02 | Python checker dependencies 丢失（先 memset 后判断） | 独立计数并正确写回 dependency_count/dependencies；P07 57/57 |
| D-M7-03/04 | session.failures 未递增；插件短写回未计 stat_writeback_short | 修复并断言（P03 failures>=30、P07 23、P05 writeback_short=3） |
| D-M7-05 | C 恒等桥 entry 名未文档化 | `identity`/`c` 写入 bridge_service.h/README |

## 5 已知限制与未覆盖（M7）

- 同进程 CPython 崩溃不恢复（fork 边界证明进程隔离；不可信 Python 独立进程/最小权限归 M8）；trace 不能抢占 C 阻塞；桥不持句柄表（结构校验）；CPython 3.10 finalize 后重建对第三方扩展不保证；证据仅 digest 传递。
- M3 槽位/生命周期、M4 auth host、M6a 处置 host、M6b 持久化/恢复、M6c 更新、M8 隔离/性能/分位、U9 等未覆盖；不关闭 MPS 整项/G 门。

## 6 结论与下一步

- **M7 出口通过（M7 切片）**；实现、冻结复跑与独立 signoff 一致。
- 下一步：M5/M6a 实现与验证、M6c/M8 契约与实现、M9 全量 MPS-01–54 证据。
- 本文件与全部 M7 证据未提交；最终统一审核/重构与批准后提交。
