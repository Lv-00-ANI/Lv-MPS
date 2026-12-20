# lv-MPS M10 公共头与 53 头最终整合报告（52→53）

| 项 | 内容 |
|---|---|
| 任务 | task-80：M10 C1–C6 头冻结后 52→53 头整合（+ownership.h；update API=2/type API=3；auth/unit WP-13 追加） |
| 执行者 | m0-contract（L0 构建/契约检查 owner） |
| 日期 | 2026-12-20 |
| 状态 | **完成（53 头/README/L0-17、check-headers 53、contract_check 179、v111-build/plugins/check、check-ascii 186→192、check-doc 全通过；按 lead 指示未跑全量 v111-test）**；未提交、未推送 |
| 依据 | lead task-80；[v111-m10-contract-review.md](v111-m10-contract-review.md)、[v111-m10-contract-report.md](v111-m10-contract-report.md)；[v111-m6c-integration-report.md](v111-m6c-integration-report.md) |
| 写区 | `include/lvmps/README.md`、`tests/v111/harness/**`、`tests/v111/README.md`、`scripts/{README.md,check-doc.sh}`、`tests/v111/independent/config/entrypoints.conf`（注释/复核）、本报告 |
| 未改动 | `include/lvmps/**/*.h` 头声明（保持 M10 冻结内容）；`src/v111/**` 实现；旧 `src/tests/examples`；`external/level-cic-kernel`（只读）；D13/提案正文；未 commit/push |

## 0 结论摘要

1. 公共头 **52 → 53**：新增 C5 `kernel/ownership.h`（第 53 头，kernel-only）；M10 C1–C6 对 `kernel/{fault,gate,assembly,update,type,initial}.h` 追加；WP-13（m10-auth-unit-gaps）对 `kernel/{auth,unit}.h` 追加；`LVMPS_UPDATE_API_VERSION=2`（`_V1=1` 保留）、`LVMPS_TYPE_SYSTEM_API_VERSION=3`（`_M2=2` 保留）。
2. `include/lvmps/README.md`：计数 52→53；新增 `kernel M10 服务` 层行；新增 M10 C1–C6 + WP-13 契约摘要；登记 **L0-17**；隔离/无假桩约定加入 M10（ownership 为 kernel-only；C6 WP-07 kplug_resource 已落盘，当前 14 wrapper，仍由 v111-plugins 自动发现）。
3. `check-headers.sh`：required **52→53**（补 `kernel/ownership.h`）；user-surface 不加入 M10 kernel 头；实测 **PASS 53**。
4. `contract_check.c`：版本断言更新 `LVMPS_UPDATE_API_VERSION==2`（+V1=1）、`LVMPS_TYPE_SYSTEM_API_VERSION==3`（+M2=2）；新增 M10 静态断言（ownership owner/state/obligation/transfer/END/resolution、fault minimal-projection flag、assembly verifier 5 维与状态、A1 exec 状态、manifest 类/flags/loaded flags、snapshot diff、auth parent depth 16、unit cycle chain 64）与 ownership ops/诊断 token、`auth.parent_depth`、`update.a3_version_only` 字符串检查；总检查 **172 → 179**；独立实跑 `PASS: 179 checks`。
5. 入口矩阵：**无新增公开 BUILD 目标** — C6 WP-07 kplug_resource 已落盘，仍由既有 `v111-plugins` 自动发现 `src/v111/plugins/initial/kplug_*.c` 构建（当前 14 个 wrapper）；`entrypoints.conf` 仅补注释，仍覆盖 11 个公开 v111 入口 + legacy；`run-build-checks.sh` 31 项不变。
6. 文档：`tests/v111/README.md`、`tests/v111/harness/README.md`（53 头/179 checks）、`scripts/README.md`（53 头/L0-08..17）、`scripts/check-doc.sh`（加入本报告）；入口矩阵复核不变。
7. 未改实现/旧树/external/D13；未提交；按 lead 指示**不跑全量 v111-test**（lead 统一冻结）。

## 1 头清单与分层（53）

- **M0–M6c（52）**：见 L0-01..L0-16 与前序报告。
- **M10（1 新 + 8 追加，L0-17）**：新增 `kernel/ownership.h`（kernel-only，不加入 user-surface）；追加 `kernel/{fault,gate,assembly,update,type,initial}.h`（C1–C6）与 `kernel/{auth,unit}.h`（WP-13 parent depth/cycle chain）。
- 非初材 kplug：当前 `src/v111/plugins/initial/kplug_*.c` 共 14 个（新增 M10 C6/WP-07 `kplug_resource.c`，及 boot_update/control/deps + 初材 7 + lifecycle/protocol_system/slots_handover）；由既有 `v111-plugins` 自动发现，无新公开 BUILD 目标。

## 2 README 与检查面变更

- `include/lvmps/README.md`：52→53 计数、`kernel M10 服务` 层行、M10 摘要（C1 observer/minimal projection；C2 verifier 5 维/stage 9 全量就绪；C3 derived type/snapshot diff；C4 A1 真实执行/update API=2；C5 ownership 五维/双确认/义务/END；C6 manifest 类/flags/required 集合；WP-13 auth parent depth/unit cycle chain）、L0-17、约定同步。
- `check-headers.sh`：required 补 `kernel/ownership.h`（53）；M10 头均为 kernel-only，不加入 user-surface；注释/输出 53。
- `contract_check.c`：版本断言 update=2/type=3（保留 V1/M2 常量）；M10 静态断言与字符串检查（见 §0.4）；172→179。
- `tests/v111/harness/README.md`：53 头、179 checks、M10 摘要/边界、报告链接；`run-build-checks.sh` 31 项不变（自动发现当前 14 kplug）。
- `tests/v111/README.md`：53 头自包含/隔离、M10 kernel-only/C6 WP-07 kplug_resource（14 wrapper）、报告索引。
- `scripts/README.md`：53 头/L0-08..17、179 checks、M10 说明、C6 WP-07 kplug_resource 自动发现；`scripts/check-doc.sh` 加入本报告。
- `entrypoints.conf`：注释登记 C6 `kplug_resource`（WP-07 已落盘，当前 14 wrapper）仍由 `v111-plugins` 自动发现，无新增公开 BUILD 入口；条目不变。

## 3 M10 契约摘要

- **C1（fault/gate 追加）**：`lv_fault_observer`（`LVMPS_FAULT_OBSERVER_API_VERSION=1`）；`lv_gate_config.fault_observer` 一次配置、不可由用户插件删除/替换/抑制、无 setter/remove；拒绝（BLOCKED）/UNKNOWN 失败路径门锁外构造全字段事实交 observer；observer OK 不另写最小日志（一事件一事实）；缺失/失败→最小日志 + `LV_FAULT_FLAG_MINIMAL_PROJECTION=1<<3`（RESERVED_MASK ~15u）+ FALLBACK_USED；最小也失败→FAULT_UNRECORDED；成功热路径零额外成本；`lv_gate_stats` 追加 4 投递计数。
- **C2（assembly 追加）**：`lv_assembly_verifier`（`LVMPS_ASSEMBLY_VERIFIER_API_VERSION=1`，ops `verify_admission/get_verification`）；五维 TYPE/AUTH/DISPOSAL/MODE/CONSTRAINT；状态 READY/ABSENT/MISMATCH/CORRUPT/UNAVAILABLE/UNDECIDABLE/NOT_APPLICABLE；stage 8 深层核验报告可查询（失败后仍可读）；gate tuple 用真实观测版本（admission auth/disposal version 0=观测/未声明、非 0 必须相等）；stage 9 全量就绪先检后发、零部分发布。
- **C3（type 追加）**：`register_derived_type`（受治理派生类型，复用父规范 CIC model bytes、相同判定/根/闭包/哈希/视图，不暴露编码器）；`compare_snapshot` + `lvmps_type_snapshot_first_diff`/`lv_type_snapshot_diff`（EQUAL/CONTENT/LENGTH）；type API 2→3。
- **C4（update 追加）**：A1 执行上下文（真实 loader/cell core/handle/gate/fault log + 隔离执行器 launch/stop）与执行记录；请求/结果尾部追加；A1 状态 NOT_STARTED..STOPPED；legacy 无上下文 fail closed；candidate_rules_active 始终 0；update API 1→2。
- **C5（ownership.h 新）**：`LVMPS_OWNERSHIP_API_VERSION=1`、`lvmps_ownership_ops_v1`（kplug.resource）；五维所有权、单主记录/代际、acquire/derive/transfer_begin/transfer_confirm/end/check_write、obligation_add/resolve、查询/stats/open/close；双确认转移、义务结清/显式移交、未知效果保留、END RELEASE/TRANSFER/POOL；`ownership.*` detail；错误码/原因闭集不扩。
- **C6（initial 追加）**：material id 9..25；`LVMPS_KPLUG_MANIFEST_API_VERSION=1`；manifest/loaded_snapshot/check 三 API；类 INITIAL_ROOT/BOOT_UPDATE/KERNEL_PLUGIN/OPTIONAL_VERIFY；flags REQUIRED/AVAILABLE/OPTIONAL/MERGED_SO；loaded flags UNLISTED/VERSION_MISMATCH/ID_MISMATCH/DUPLICATE；effects/outbox/faults/store/recovery/artifact/diag/bridge/bridge_python REQUIRED|AVAILABLE；resource/scheduler 仅声明；verify_hooks OPTIONAL；M1 catalogue/7 项必需组不变。
- **WP-13（auth/unit 追加）**：`LVMPS_AUTH_MAX_PARENT_DEPTH=16u` + `auth.parent_depth`（超过深度界 DEPTH_EXCEEDED 失败关闭）；`LVMPS_UNIT_CYCLE_CHAIN_MAX=64u`、`lv_unit_analysis_report.cycle_chain/len/truncated`、`LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE`（旧前缀兼容）；既有字段/前序不变。

## 4 验证记录

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0；GNU Make 4.3；Python 3.10.12。

| 检查 | 结果 | 证据 |
|---|---|---|
| `bash tests/v111/harness/check-headers.sh` | **PASS**：53 public headers compile standalone（C17, -Werror）；required set (53) present；user/kernel surface separated | `/var/tmp/lv-mps-task80-headers.log` |
| `contract_check`（M10 新断言/符号；独立链接） | **PASS**：179 checks | `/var/tmp/lv-mps-contract-m10-build.log` |
| `make check-ascii` | **PASS**：`OK ascii: 186 files`（08:21）；最终复验 `OK ascii: 192 files`（08:23，文件数随后续 lane 落盘增加） | `/var/tmp/lv-mps-task80-full.log` |
| `make check-doc` | **PASS**：`OK docs: current v1.11 layout consistent`（含本报告） | `/var/tmp/lv-mps-task80-full.log` |
| `make BUILD=/var/tmp/lv-mps-m10 v111-build` | **EXIT=0**：`liblvmps_v111.a` 构建成功 | 同上 |
| `make BUILD=/var/tmp/lv-mps-m10 v111-plugins` | **EXIT=0**：自动发现并构建 **14** kplug wrapper（含 `kplug_resource.so`，M10 C6/WP-07 已落盘）+ 8 examples（含 c_business.so） | 同上 |
| `make BUILD=/var/tmp/lv-mps-m10 v111-check` | **PASS（重跑，EXIT=0）**：`[contract-check] PASS: 179 checks`、`[headers] PASS: 53 public headers`。首次 08:13 尝试曾因 m8-hotpath-fix 的 `gate.c` 写入中 WIP 失败（`gate.c:1311` atomic_store_explicit macro 未闭合等）；gate.c 恢复（1445 行）后 08:21 增量重跑通过（`check2` 日志）。 | `/var/tmp/lv-mps-task80-check2.log` |
| `make BUILD=... v111-test` | **按 lead 指示不跑全量**（lead 统一冻结） | — |

### 4.1 复跑状态

- **最终结果（2026-12-20 08:21，独立 BUILD `/var/tmp/lv-mps-m10`）**：`check-doc` EXIT=0、`check-ascii` EXIT=0（08:21 186 files；最终复验 192 files）、`v111-build` EXIT=0（`[ok] liblvmps_v111.a`）、`v111-plugins` EXIT=0（**14** kplug 含 `kplug_resource.so` + 8 examples）、`v111-check` **EXIT=0**（`contract-check PASS: 179 checks`、`headers PASS: 53`；日志 `/var/tmp/lv-mps-task80-check2.log`）。
- 过程：08:13 首次 v111-check 因 m8-hotpath-fix 的 `gate.c` 写入中 WIP 失败（`gate.c:1311` atomic_store_explicit macro 未闭合，`gate.c:1231/1228/1227/622` unused）；gate.c 恢复 1445 行后 08:21 增量重跑通过；非 53 头整合问题。`m10-auth-unit-gaps` 已按当前树 auth.h/unit.h 实际内容纳入断言（`LVMPS_AUTH_MAX_PARENT_DEPTH=16u`、`LVMPS_AUTH_DETAIL_PARENT_DEPTH`、`LVMPS_UNIT_CYCLE_CHAIN_MAX=64u`）。
- 未运行全量 `v111-test`/`v111-harness`（按 lead 指示由 lead 统一冻结）；入口矩阵无新增公开 BUILD 入口（C6 WP-07 `kplug_resource` 已落盘，14 wrapper 由 `v111-plugins` 自动发现）。
- 我方进程已结束、不占锁；报告落盘后复验 check-doc/check-ascii。

## 5 复跑命令

```sh
# WSL Ubuntu；仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make BUILD=/var/tmp/lv-mps-m10 v111-build
make BUILD=/var/tmp/lv-mps-m10 v111-plugins
make BUILD=/var/tmp/lv-mps-m10 v111-check
make check-ascii
make check-doc
# 全量 v111-test/harness 由 lead 统一冻结
```

## 6 变更文件

- `include/lvmps/README.md`（53 头/分层/M10 摘要/L0-17）。
- `tests/v111/harness/{check-headers.sh,contract_check.c,README.md}`。
- `tests/v111/README.md`、`scripts/{README.md,check-doc.sh}`、`tests/v111/independent/config/entrypoints.conf`（注释）。
- `audit/implementation/v111-m10-integration-report.md`（本文件）。
