# lv-MPS M6c 公共头与 52 头最终整合报告（48→52）

| 项 | 内容 |
|---|---|
| 任务 | task-66：M6c 4 头（update/process/host/trust）冻结后 48→52 头最终整合 |
| 执行者 | m0-contract（L0 构建/契约检查 owner） |
| 日期 | 2026-12-19 |
| 状态 | **完成（52 头/README/L0-16、check-headers 52、contract_check 172、v111-build/plugins/check、check-ascii 184、check-doc 全通过；按 lead 指示未跑全量 v111-test）**；未提交、未推送 |
| 依据 | lead task-66；[v111-m6c-contract-review.md](v111-m6c-contract-review.md)、[v111-m6c-contract-report.md](v111-m6c-contract-report.md)；[v111-m5m6a-integration-report.md](v111-m5m6a-integration-report.md) |
| 写区 | `include/lvmps/README.md`、`tests/v111/harness/**`、`tests/v111/README.md`、`scripts/{README.md,check-doc.sh}`、`tests/v111/independent/config/entrypoints.conf`（注释/复核）、本报告 |
| 未改动 | `include/lvmps/**/*.h` 头声明（保持 M6c 冻结内容）；`src/v111/**` 实现；旧 `src/tests/examples`；`external/level-cic-kernel`（只读）；D13/提案正文；未 commit/push |

## 0 结论摘要

1. 公共头 **48 → 52**：新增 M6c 4 头 `kernel/{update,process,host,trust}.h`（kernel-only，不加入 user-surface）；M6c 不新增固定点，`boot_update`/`control` 为内核插件（`lvmps_boot_update_ops_v1`/`lvmps_control_ops_v1`），host/xproc/trust 为直接 API。
2. `include/lvmps/README.md` 更新为 **52 头**；分层表新增 `kernel M6c 服务` 行；新增 M6c 契约摘要（update/process/host/trust 与非初材 kplug）；登记 **L0-16**；隔离/无假桩约定同步。
3. `check-headers.sh`：required **48 → 52**（补 M6c 4 头）；user-surface **不加入** M6c 头（均为 `kernel/` 层；`plugin/dependencies.h` 已在 48 头时加入）；实测 **PASS: 52 public headers**。
4. `contract_check.c`：加入 M6c 头 include、M6c 静态断言（API/记录/上界/更新状态/A2 类与结果/A3 面/进程角色与状态/spawn flags/host/control 状态/信任锚/信任类/隔离形式/已应用 flags）与 ops 符号（`lvmps_boot_update_ops_v1`、`lvmps_control_ops_v1`）、xproc 魔数（`LVMPS-XF`）、代表 detail token 检查；总检查 **163 → 172**；独立实跑 `PASS: 172 checks`。
5. 入口矩阵：**无新增公开 BUILD 目标** — `kplug_boot_update.c`、`kplug_control.c`（以及 M5 `kplug_deps.c`）由既有 `v111-plugins` 自动发现 `src/v111/plugins/initial/kplug_*.c` 构建（当前 **13** 个 wrapper + 8 examples 含 `c_business.so`）；`entrypoints.conf` 仍覆盖全部 11 个公开 v111 入口 + legacy，仅补注释说明非初材 kplug；`run-build-checks.sh` 31 项（含入口矩阵检查）不变。
6. 文档：`tests/v111/README.md`、`tests/v111/harness/README.md`（52 头/172 checks）、`scripts/README.md`（52 头/L0-08..16/13 wrappers）、`scripts/check-doc.sh`（加入本报告）；入口矩阵复核不变。
7. 未改实现/旧树/external/D13；未提交；按 lead 指示**不跑全量 v111-test**（lead 统一做）。

## 1 头清单与分层（52）

- **M0–M6a/M6b（48）**：见 L0-01..L0-15 与前序报告。
- **M6c（4 新，L0-16）**：`kernel/update.h`、`kernel/process.h`、`kernel/host.h`、`kernel/trust.h`；均为 kernel 层（不加入 user-facing 集合）。
- 非初材插件：`src/v111/plugins/initial/kplug_boot_update.c`、`kplug_control.c`（+ M5 `kplug_deps.c`），由既有 `v111-plugins` 自动发现；无新公开目标。

## 2 README 与检查面变更

- `include/lvmps/README.md`：计数 48→52（+M6c 4）；新增 `kernel M6c 服务` 层行；新增 M6c 契约摘要（update A0–A3/A2 契约/代际/rollback；process 控制代/四态/xproc LVMPS-XF/shm/SCM_RIGHTS；host `lvmps_host_*` 直接 API；trust 锚/trust_class/isolation_form/不验签/两轴独立）；L0-16 登记；隔离/无假桩约定加入 M6c kernel-only 与非初材 kplug 自动构建说明。
- `check-headers.sh`：required 补 `kernel/{update,process,host,trust}.h`（52）；user-surface 保持不含 M6c 头（kernel-only）；注释/输出 52。
- `contract_check.c`：M6c includes、静态断言、字符串检查（见 §0.4）；163→172。
- `tests/v111/harness/README.md`：52 头、172 checks、M6c 摘要/边界、报告链接；`run-build-checks.sh` 31 项不变（自动发现 13 kplug）。
- `tests/v111/README.md`：52 头自包含/隔离、M6c kernel-only、非初材 kplug 自动发现、报告索引。
- `scripts/README.md`：52 头/L0-08..16、13 wrappers、无新公开目标；`scripts/check-doc.sh` 加入本报告。
- `entrypoints.conf`：注释登记 `kplug_boot_update`/`kplug_control`/`kplug_deps` 由 `v111-plugins` 自动构建、无新增入口；条目不变。

## 3 契约摘要

### M6c update / process / host / trust
- `kernel/update.h`：A0–A3/A2 契约（MANIFEST/TYPE_PROTOCOL/BUDGET/BEHAVIOR/INSTALL/CUSTOM + canonical contract_hash）；更新状态 IDLE..ROLLED_BACK；代际 ACTIVE/RETAINED/RETIRED/REJECTED/ABORTED/FAILED/ROLLED_BACK；A3 拒绝 IDENTICAL/VERSION_ONLY；旧/当前规则与 kernel-auth 捕获、候选 commit 前不生效、commit CAS；rollback = 新 reverse commit + 新代；旧代 release 需独立服务/责任完整/无 live retire hold；`lvmps_boot_update_ops_v1`（16 操作，`kplug_boot_update`）。
- `kernel/process.h`：`lvmps_control_ops_v1`（33 操作）；控制代持久唯一、handover/rebuild 阶段与事务/观测/步骤 flags（ALLOW_BLOCKED_AFFECTED）；ISOLATED 不发布；INCOMPLETE/BLOCKED 仅受影响 blocked；旧控制无法确认终止不得生成新控制；Stage-0 监督独立于控制进程；远程四态（发送≠执行、UNKNOWN≠零效果）；xproc `LVMPS-XF`（version 1、1MiB payload、4 fds、路径 107、frame 4096 头）；共享内存权限/所有权/撤销/世代；SCM_RIGHTS fd 授权；最小授权证明不替代本地 gate。
- `kernel/host.h`：直接 API `lvmps_host_*`（13 个：create/close/allocate_control_generation/start_control/restart_control/spawn/wait/terminate/get_process/list_processes/status/stop）；host/process 状态与角色、spawn flags、children/restarts/args/env/token 上限。
- `kernel/trust.h`：直接 trust API；锚 OPERATOR_POLICY/KEY/IMAGE_SOURCE/OTHER（operator 声明，底层不解析/不验签、`lower_layer_signature_verified=0`）；trust_class TRUSTED_HOST/UNTRUSTED；isolation_form SAME/MANAGED/INDEPENDENT/ISOLATED；untrusted 必须独立进程+最小 OS 权限+实际 enforced 资源入口；信任/隔离两轴独立。

## 4 验证记录

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0；GNU Make 4.3；Python 3.10.12。

| 检查 | 结果 | 证据 |
|---|---|---|
| `bash tests/v111/harness/check-headers.sh` | **PASS**：52 public headers compile standalone（C17, -Werror）；required set (52) present；user/kernel surface separated | `/var/tmp/lv-mps-task66-headers.log` |
| `contract_check`（M6c 新断言/符号；独立链接） | **PASS**：172 checks | `/var/tmp/lv-mps-contract-m6c-build.log` |
| `make check-ascii` | **PASS**：`OK ascii: 184 files` | 终端输出（2026-12-19 11:31） |
| `make check-doc` | **PASS**：`OK docs: current v1.11 layout consistent`（含本报告） | `/var/tmp/lv-mps-task66-full.log` |
| `make BUILD=/var/tmp/lv-mps-m6c v111-build v111-plugins v111-check` | **EXIT=0**：v111 库构建成功；`v111-plugins` 自动发现并构建 **13** kplug wrapper（含 `kplug_boot_update.so`/`kplug_control.so`/`kplug_deps.so`）+ **8** examples（含 `c_business.so`）；`contract-check PASS: 172 checks`；`headers PASS: 52` | `/var/tmp/lv-mps-task66-full.log` |
| `make BUILD=... v111-test` | **按 lead 指示不跑全量**（lead 统一做） | — |

### 4.1 复跑与边界

- 11:34 本代理以独立 BUILD `/var/tmp/lv-mps-m6c` 复跑：`check-doc` EXIT=0、`check-ascii` EXIT=0（184 files）、`v111-build v111-plugins v111-check` EXIT=0（13 kplug 含 boot_update/control/deps、8 examples、172 checks、52 headers）；日志 `/var/tmp/lv-mps-task66-full.log`。
- 未运行全量 `v111-test`/`v111-harness`（按 lead 指示由 lead 统一冻结复跑）；入口矩阵无新增公开 BUILD 入口（`kplug_boot_update`/`kplug_control`/`kplug_deps` 由 `v111-plugins` 自动发现，实测 13 wrapper 全部产出）。
- 我方进程已结束、不占锁；`make check-doc`/`make check-ascii` 在报告落盘后复验通过。

## 5 复跑命令

```sh
# WSL Ubuntu；仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make BUILD=/var/tmp/lv-mps-m6c v111-build
make BUILD=/var/tmp/lv-mps-m6c v111-plugins
make BUILD=/var/tmp/lv-mps-m6c v111-check
make check-ascii
make check-doc
# 全量 v111-test/harness 由 lead 统一复跑
```

## 6 变更文件

- `include/lvmps/README.md`（52 头/分层/M6c 摘要/L0-16）。
- `tests/v111/harness/{check-headers.sh,contract_check.c,README.md}`。
- `tests/v111/README.md`、`scripts/{README.md,check-doc.sh}`、`tests/v111/independent/config/entrypoints.conf`（注释）。
- `audit/implementation/v111-m6c-integration-report.md`（本文件）。
