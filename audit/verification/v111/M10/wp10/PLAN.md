# M10 WP-10 独立验证计划（五维所有权 / kplug.resource）

- 任务：task-89（M10.WP10V），owner：m10-ownership-verifier；独立于实现方 m10-ownership（task-83）。
- 日期：2026-12-20（Asia/Shanghai）。
- 写区：`audit/verification/v111/M10/wp10/**`、`tests/v111/independent/m10/wp10/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交。

## 1. 验证对象与依据

验证对象：`src/v111/kernel/ownership/**`、`src/v111/internal/ownership/**`、`src/v111/plugins/initial/kplug_resource.c`，以及其依赖的真实内核设施（type pin、CellCore、gate op id、fault_log、M6b store journal、plugin loader、kernel plugin manifest/loaded snapshot）。

权威依据（按优先级）：
1. 用户/lead 任务要求（task-89；C5/C6 裁定）。
2. D13 v1.11 §8.1、§8.2、§12.1、§12.2、§12.5、§19.2 与附录 C MPS-34/35/46/28。
3. P-013 D2/D3/D7/D8/D9 与 `v111-m10-contract-review.md`（D-8/D-9）。
4. 冻结公共头 `include/lvmps/kernel/ownership.h`（C5 语义/错误映射/END 三选一/义务/持久化条款）、`kernel/initial.h`（kplug.resource 清单）、`kernel/type.h`（类型派生声明/TypePin）、`kernel/store.h`、`kernel/plugin.h`。

明确不作为 oracle：实现方 `tests/v111/unit|negative|adversarial/*m10_ownership*`、`m10_ownership_test_util.h`、实现报告的“期望表”。实现源码仅在预检发现可疑行为后用于定位/复现根因，不用于生成期望。探针仅包含公共头；辅助夹具来自独立侧公开 ABI 夹具（WP-11/12，已注明）。

## 2. 独立 oracle 与探针设计

见 `ORACLE.md`：由契约逐条推导不变量 O1–O12；每个 case 的名称/断言直接对应不变量，而不是实现内部事件或表。

| 探针 | 文件 | 覆盖不变量 | cases |
|---|---|---|---:|
| M10-WP10-P01 | `probes/wp10_p01_dims.c` | O1–O5、O9（参数/容量/故障事实/查询/out NULL） | 73 |
| M10-WP10-P02 | `probes/wp10_p02_transfer_end.c` | O6–O9（双确认、义务结清/移交、unknown、END 三选一、活跃池、错误映射） | 84 |
| M10-WP10-P03 | `probes/wp10_p03_persist.c` | O10（真实 store 日志、双确认间崩溃回放、故障注入失败关闭） | 31 |
| M10-WP10-P04 | `probes/wp10_p04_race.c` | O11（8 路 acquire / 7 路 begin / 6 路 confirm 竞态；END×迟到 unknown 16 轮两种交错；40 轮 check_write×confirm） | 13 |
| M10-WP10-P05 | `probes/wp10_p05_kplug.c` | O12（真实 loader 装载/解析/卸载/重载、manifest/loaded、多实例、缺 gate 等 fail closed） | 31 |

## 3. 夹具与真实性

- `probes/wp10_fx.[ch]`：真实 arena、handle table、CellCore、fault_log、judge、gate、plugin loader、Stage-0 boot；按 `lvmps_initial_catalog` 的 7 项 required 初始材料从真实 `.so` 装载并 commit（含真实 type system/base types/CIC）。
- 所有权服务通过**真实 plugin loader 装载 `kplug_resource.so`，`lvmps_plugin_loader_resolve(LVMPS_OWNERSHIP_OPS_SYMBOL)` 取 ops**，经 `ops->open` 打开；不是直接调用内部 helper。
- 类型派生规则使用真实 bootstrap 后的 base type（`base.memory`/`base.path`）`get_type_by_tag` 记录构造 TypePin；类型服务不可用通过公开 `lv_type_system_ops` 的 `verify_type_pin` 替身/低 api_version 副本注入。
- 持久化使用真实 M6b store（`lvmps_store_ops_v1()`，/var/tmp 新目录，AT2），故障注入使用公开 `LVMPS_STORE_FAULT=write_fail|fsync_file_fail`（在 store open 前设置），以及真实关闭/重开模拟进程崩溃。
- 并发使用 pthread（真实服务单实例单锁）；未使用内部头、内部符号或实现测试辅助。

## 4. 执行与证据

`scripts/run_all.py` 每次在全新 `BUILD` 目录构建 `_v111_lib _v111_plugins _v111_cic`，编译 5 个探针，运行并校验计数公式，写：
- `runs/<run-id>/raw/build-v111.log`、`build-probes.log`、`M10-WP10-P0x.log`；
- `runs/<run-id>/result.json`（cases/passes/failures/blocked、失败 case 明细、环境、15 项输入 SHA-256、git status/HEAD）；
- `runs/<run-id>/env.md`、`summary.md`。

退出码：0=无 fail/blocked；1=有 fail；2=仅 blocked/异常；3=signoff 前置不满足（runner 拒绝）。

## 5. 预检/签收边界

1. 先做预检（当前工作树，其他 lane 仍在写），如实报告缺口；不改实现。
2. 正式 signoff 必须等待 lead 提供新冻结的 15 项 SHA（本报告只记录观察到的工作树 15 项 SHA，不冒充冻结清单）。
3. `--mode signoff` 需 `audit/verification/v111/M10/wp10/FREEZE-SHA256.txt` 存在且 tracked 工作树干净，否则拒绝执行；当前**未**创建冻结清单、**未**签收。
4. 未覆盖项：断电/介质耐久（U3，需真实 VM/硬件）；真实多进程/隔离进程（WP-18）；与 lifecycle/effect/outbox/revocation 的自动联调（WP-16/17）；MPS 整项关闭由 lead 在独立证据汇总后裁定。
5. 不改实现；发现缺口报 lead + 写入 `GAP-ANALYSIS.md`，等实现方修复后在新冻结树重跑。
