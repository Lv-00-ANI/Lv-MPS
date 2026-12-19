# M2 出口评审（完整 CIC / 类型 / 检查链 / 快照 / 重验，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-18 |
| 范围 | M2：完整 CIC 前端/判定池/缓存（IND/CONSTRUCT/CASE/FIX 边界）、用户类型/检查器链、编译检查视图/重验/失效、类型快照导出/导入/恢复同绑定、TypePin/current/supersede、ownership 五维扩展/11 项基础目录 |
| 结论 | **M2 通过（M2 切片）；不关闭任何 MPS 整项或 G 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + M2 契约冻结评审（`v111-m2-contract-review.md`，含 L0-M2-01/02） |
| 证据边界 | 旧 309 不计；M2 仅进程内类型/CIC/快照逻辑；M6b 持久化/恢复编排、M3 retire/unload、M8 隔离/性能未覆盖 |

## 1 交付物

- 契约：26 公共头（新增 `kernel/cic.h`；`type.h`/`kernel/type.h` 追加式 M2、API=2、CIC evidence=2；L0-04–07、L0-M2-01/02）。
- 实现：`src/v111/cic/**`（模型/翻译/判定/配置/缓存/池/运行时/ops）；`src/v111/kernel/type/**`（type_system/type_view/type_snapshot/base_types/base_checkers）；`plugins/initial/kplug_decider_cic.c` 等；`internal/{type,cic}/**`。
- 测试：`v111-test` 137 项（unit 43、negative 65、adversarial 29）；CIC 独立 29 项；M2 独立 11 探针/287 case。
- 报告：`audit/implementation/v111-m2-{contract,cic,types}-report.md`；独立验证 `audit/verification/v111/M2/**`；本文件。

## 2 Lead 冻结快照复跑

- 命令：`BUILD=/var/tmp/lv-mps-lead-m2-final`（日志 `/var/tmp/lead-m2-final.log`）。
- 结果：`v111-plugins` RC=0；`v111-check` RC=0（104 checks/26 headers）；`v111-test` **137/137 PASS**；`v111-harness` **24/24 PASS**；`check-ascii` 78 files；`check-doc` OK；`lock-test` ALL PASS。
- 产物 SHA-256：`liblvmps_v111.a=3dbe5aeb…b5e3`；`libcic.a=fba38930…c0b0`；`kplug_decider_cic.so=e95ff5e5…bd81`。

## 3 独立验证 signoff（m2-verifier）

- **Signoff run**：`audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/`；tree `a24f7af6d50eb26e`；工作树 dirty/未提交；产物 SHA 与 lead 冻结快照逐项一致。
- **11 探针全部 pass，287/287**：P01 28、P02 30、P03 23、P04 54、P05 25、P06 31、P07 26、P08 26、P09 26、P10 11、P11 7；`failures=0/blocked=0/timeout=0/signal=null/start_error=false`；`legacy_309_counted=false`。
- **EU1–EU8 全部通过**；MPS-41/42/43/45/47 仅 M2 切片通过，不关闭整项/G 门。
- 同树同库的 `…-a24f7af6-real-abi-01` 亦 287/287，但 env 元数据沿用 M1 文本（元数据瑕疵）；run-02 为最终签收，run-01 保留历史、不计最终证据。
- 探针仅用公共头 + 真实库 + 真实 7 kplug + 自编 C 夹具；独立容器解析/哈希重算/篡改/冲突/不复活/VERIFY_ONLY/generation 由 P04 覆盖。

## 4 闭环缺陷

| 编号 | 问题 | 处理 |
|---|---|---|
| I-1 | `import_snapshot` 追加 type slot 后元素字符串指针未重绑，scratch 释放后悬空，export SIGSEGV | `ts_type_slot_rebind` 重建全部元素/字符串指针；堆 churn/export/get_type/旧快照合并逐字节回归；P04 54/54；valgrind 无错误 |
| L0-M2-01 | `kplug_decider_cic` 描述符 version 与 evidence 版本混用 → boot E_TYPE_MISMATCH | 插件描述符 version 独立为 1；evidence/decider 版本=2；initial_plan/M1 不变；复验通过 |
| 测试/纪律 | `adv_cic_m2_cache_isolation` 硬编码并发 misses 导致调度敏感；`cic_model.c` 非 ASCII；M2 契约头曾影响构建 | 测试改为 barrier 确定性断言 + 明确未缓存首 miss 区间；非 ASCII 清理；`check-ascii` 78 files；复跑 137/137 与 50/50 压力稳定 |
| 契约澄清 | 快照 generation “empty registry” 语义 | L0-M2-02 注释澄清为“无 USER 类型记录（仅内核 base 根）”，行为不变 |

## 5 已知限制与未覆盖（M2）

- M2 无 checker/type unregister/retire/delete（引用保护/插件卸载归 M3，MPS-45 不冒充整项）；无持久化快照/缓存/恢复编排（M6b）；P04 三 fixture 采用复制 kplug 目录+独立 boot（等价面：独立映射/初材/decider 状态与快照字节/绑定逻辑；不等价面：同进程/共享宿主静态段；不声称产品跨进程恢复）。
- CIC 边界：Const 头归纳/消去 resolver 未覆盖；indexed 保守拒绝（CIC 头部分支持，按冻结头保持边界）；递归 Ind infer 不运行；池隔离后不自动重建；缓存为内存级、键不含绑定/view_epoch（绑定/视图/重验归 type_system）；CIC 缓存篡改/漂移/队列满注入公共 ABI 无注入面，不假通过。
- 未覆盖：M3 协议/装配/槽位/交接/生命周期；M4 用户授权/多来源/非受限/绑定/模式；M5 依赖/选择性撤销；M6a 效果/outbox/持久故障；M6b 存储/恢复/git 写入/映像/发布；M6c A1–A3/元进程重建；M7 Python 桥；M8 跨进程/隔离/性能/TSan；U1–U10 外部证据。

## 6 结论与下一步

- **M2 出口通过（M2 切片）**；实现、构建、测试与独立 signoff 一致；签收后无实现变更。
- 下一 wave：并行推进 **M3**（协议/元协议/装配/槽位/交接/生命周期）、**M4**（授权/模式/绑定）、**M6b**（存储/恢复/git/映像/发布）、**M7**（Python 桥）；先契约后实现，M5/M6a/M6c/M8/M9 随后。
- 本文件与全部 M2 证据未提交；最终统一审核/重构与批准后提交。
