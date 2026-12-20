# M10 WP-07 独立验证计划

- 任务：task-94 / M10.WP07V；owner：m10-wp07-verifier；独立于实现方 task-90 `m10-wp07-manifest`。
- 日期：2026-12-20（Asia/Shanghai）。
- 写区：`audit/verification/v111/M10/wp07/**`、`tests/v111/independent/m10/wp07/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交。

## 1 验证对象与权威依据

验证对象：`include/lvmps/kernel/initial.h`（M10 C6 清单/快照/核对契约）、`src/v111/kernel/initial/kernel_plugin_manifest.c`、`kernel_plugin_snapshot.c`、`initial_host_ops.c`、`src/v111/internal/initial/initial_manifest_internal.h`、`src/v111/plugins/initial/kplug_*.c`（23 个包装器，其中 9 个 WP-07 新增）以及真实 `src/v111/boot/plugin_loader.c`。

权威依据（按优先级）：
1. 用户/lead 任务要求（task-94；C6/D-9 裁定；final5/final6 冻结口径）。
2. D13 v1.11 §18/§19 与附录 C MPS-30/53；P-013 D1 内核插件清单及 WP-07 任务包；T5 §3.0 内核插件清单。
3. 冻结公共头 `include/lvmps/kernel/initial.h`（清单 flags/类/版本/artifact/ops_symbol/depends_on 语义，`loaded_snapshot`/`manifest_check` 计数与错误映射），`kernel/plugin.h`（真实 loader/A1 记录/A2 解析/卸载状态机），以及各服务公共 ops 头（effect/revocation/outbox/fault/store/recovery/artifact/bridge/ownership/control/deps/lifecycle/slots/protocol/update/meta/auth/type/judge）。
4. P-013 D1 与 `v111-m10-contract-review.md` D-9：22 REQUIRED|AVAILABLE、resource 仅 AVAILABLE、scheduler 声明-only、verify_hooks OPTIONAL。

明确不作为 oracle：实现方测试 `tests/v111/unit/m10_manifest_test.c`、`m10_kplug_wrappers_test.c`、`m10_manifest_test_util.h`、fixtures/negative/adversarial 实现测试，以及实现报告 §2 的期望表。探针只包含公共头、只链接公共 ABI 产物；需求/期望由 `ORACLE.md` 独立推导。

## 2 独立探针设计

| 探针 | 文件 | 覆盖 | cases |
|---|---|---|---:|
| M10-WP07-STATIC | `scripts/static_surface.py` | 23 个真实 `.so` 文件集合、9 个新包装器 `nm -D` 定义符号精确集合、旧 14 导出必需符号、6 个独立夹具产物 | 26 |
| M10-WP07-P01 | `probes/wp07_p01_manifest.c` | O1–O2：25 清单 oracle、flags/classes/hash/artifact/ops/依赖不变量、M1 catalogue 不变、kplug 目录恰 23 `.so` | 114 |
| M10-WP07-P02 | `probes/wp07_p02_snapshot.c` | O3–O4、O6：真实 loader 记录快照/核对矩阵（空、全装、resource、optional、卸载、重载、重复 ACTIVE、缺失、失败 init、版本/种类不符、未列、NULL 身份、容量/参数、只读、双 loader/分区） | 89 |
| M10-WP07-P03 | `probes/wp07_p03_newwrappers.c` | O5：9 个新包装器直接 dlopen 描述符/导出符号/init/fini 生命周期（含 effects+revocation、bridge/bridge_python 共享符号）与真实 loader 装载/解析/卸载/重载 | 61 |
| M10-WP07-P04 | `probes/wp07_p04_oldwrappers.c` | O5：旧 14 包装器经真实 loader 装载 ACTIVE、解析 ops 表并校验 api/struct/关键回调 | 31 |

夹具：`fixtures/wp07_fixture.c` 以 `-DWP07_VARIANT=n` 编译为 6 个验证侧敌对/对照插件（unlisted_probe、verify_hooks、effects v2、decider_cic generic、effects decider、store 失败 init）；仅存在于私有 BUILD 的 fixture 目录，不进入产品 kplug 目录。

## 3 真实性与独立性

- loader 环境由公共 ABI 创建：真实 arena、handle table、CellCore、fault_log、judge、gate、mechanism table、`lvmps_plugin_loader_create`；探针通过 `lvmps_plugin_loader_load` 装载真实 `kplug_*.so`（`dlopen RTLD_NOW|RTLD_LOCAL` + descriptor 校验 + Cell 创建 + init）。
- 快照枚举结果逐条与 `lvmps_plugin_loader_get` / `lvmps_plugin_loader_count` 交叉核对；每条记录的 id/flags/expected_version/manifest_matches/duplicate 由独立 oracle 表复算。
- 不调用实现内部函数/内部头；`wp07_common.c` 仅做公共函数调用与独立 FNV-1a 64 计算。
- 9 新包装器直接 `dlopen` 检查导出/init/fini；符号精确集合由 `nm -D --defined-only` 独立提取。
- 未复跑实现方 unit/negative/adversarial；未将其结果作为本 WP oracle（其回归属于实现方自测，独立证据仅为本预检 run）。

## 4 执行与证据

```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp07/scripts/run_all.py \
  --mode precheck --run-id 20261220-wp07-precheck-01 \
  --build-root /var/tmp/lv-mps-m10-wp07-precheck01
# 正式 signoff（最终执行命令，final6 25 项 freeze；20261220-wp07-signoff-02）：
# python3 tests/v111/independent/m10/wp07/scripts/run_all.py \
#   --mode signoff --freeze-file audit/verification/v111/M10/freeze-sha-final6.txt \
#   --run-id 20261220-wp07-signoff-02 --build-root /var/tmp/lv-mps-m10-wp07-final6-02
```

runner 每次在全新私有 BUILD 中 `make _v111_lib _v111_cic _v111_plugins`，编译 4 个探针与 6 个夹具，运行全部并写 `runs/<run-id>/`（append-only；已存在 run-id 拒绝）：`result.json`、`env.md`、`summary.md`、`observed-artifacts-sha256.txt`、`raw/*.log`。退出码：0=全通过；1=有失败；2=阻断/构建或探针不可用；3=signoff 前提拒签。

## 5 判定与 signoff 前提

1. 每个探针必须 summary 一致：`expected>0`、`expected==checked`、`checked==passes+failures+blocked`、`count_formula_ok=true`、cases 数与 summary 一致；崩溃/超时/启动失败不计通过。
2. signoff 模式必须提供 lead 的 final6 冻结 SHA manifest（`--freeze-file`，实际 25 项：2 库 + 23 kplug）；解析到 >=15 条且每条在新构建产物与 freeze 源路径均 SHA-256 匹配，否则拒签（exit 3）；预检模式不作为签收。
3. `--mode signoff` 不得复用 precheck run-id；正式 run 以新 run-id 落盘并记录 freeze 核对行、fresh/source 两路 SHA 与匹配数。**已执行：20261220-wp07-signoff-02，25/25 matched，321/321 pass。**

## 6 未覆盖/边界

见 `runs/20261220-wp07-precheck-01/summary.md` 与 `PREFLIGHT-REPORT.md` §5。关键点：MPS-30/53 整项不由此切片关闭；resource/scheduler/verify_hooks 的声明口径；同 wrapper 单映射单实例；M1 7 项 seal/commit 不在本 WP 复跑；U3/U6/U7 外部证据不在本 WP。