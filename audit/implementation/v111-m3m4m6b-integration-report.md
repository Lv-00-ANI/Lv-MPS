# lv-MPS M3/M4/M6b 公共头与 README/harness/contract_check 统一整合报告

| 项 | 内容 |
|---|---|
| 任务 | task-42：M3/M4/M6b 头与 README/harness/contract_check/入口矩阵统一整合（在 task-37 M7 CPython 构建接入之上） |
| 执行者 | m0-contract（L0 构建/契约检查 owner） |
| 日期 | 2026-12-19 |
| 状态 | **完成（冻结快照 277/277 全绿：lead 复跑 v111-test 277/277、harness 31/31、legacy 309、lock-test ALL PASS、check-ascii/doc OK；见 §5.4；本代理 03:01 轮 273/273 见 §5.3）**；未提交、未推送 |
| 依据 | lead task-42；[v111-m3-contract-review.md](v111-m3-contract-review.md)、[v111-m4-contract-review.md](v111-m4-contract-review.md)、[v111-m6b-contract-report.md](v111-m6b-contract-report.md)；[v111-m7-build-report.md](v111-m7-build-report.md) |
| 写区 | `include/lvmps/README.md`、`tests/v111/harness/{check-headers.sh,contract_check.c,run-build-checks.sh,README.md}`、`tests/v111/README.md`、`scripts/{README.md,check-doc.sh}`、`tests/v111/independent/config/entrypoints.conf`、本报告 |
| 未改动 | `include/lvmps/**/*.h`（头声明全部保持 M3/M4/M6b 冻结内容，未改字段/常量/符号）；`src/v111/**` 实现；旧 `src/tests/examples`；`external/level-cic-kernel`（只读）；D13/提案正文；未 commit/push |

## 0 结论摘要

1. `include/lvmps/README.md` 更新为 **41 头**（M0 19 + M1 6 + M2 1 + M3 10 + M4 2 + M6b 3），分层表补齐 protocol/kernel M3/M4/M6b 服务/plugin 追加；新增 M3（协议/装配/槽位/交接/生命周期/retire/unit）、M4（绑定/模式/完整授权）、M6b（存储/恢复/制品/git/image 追加）契约摘要；契约变更登记新增 **L0-08..L0-12**。
2. `tests/v111/harness/check-headers.sh`：required 由 26 扩为 **41**（补 M3 10、M4 2、M6b 3）；user-facing 隔离集合加入 `protocol.h`、`plugin/protocol.h`、`plugin/meta.h`；实测 `PASS: 41 public headers compile standalone (C17, -Werror); required set (41) present; user/kernel surface separated`。
3. `tests/v111/harness/contract_check.c`：加入 M3/M4/M6b 头 include、编译期 API/格式/上界/枚举/魔数静态断言，以及 ops 符号/魔数/诊断 token 字符串检查；总检查 `104 → 143`，独立实跑 `[contract-check] PASS: 143 checks`。
4. 文档与矩阵：`tests/v111/README.md`（41 头/M7 CPython 构建/示例/宏）、`tests/v111/harness/README.md`（check-headers 41、contract_check 143、run-build-checks 31 项）、`scripts/README.md`（CPython M7、入口矩阵）、`scripts/check-doc.sh`（加入 M7/M3M4M6b 整合报告）；`tests/v111/independent/config/entrypoints.conf` 补 `v111-cic`/`v111-plugins`/`v111-examples`，run-build-checks 增入口矩阵覆盖检查（30 → **31** 项）。
5. 入口矩阵覆盖全部 11 个公开 v111 入口（`v111-build/v111/v111-check/v111-cic/v111-plugins/v111-examples/v111-harness/v111-unit/v111-negative/v111-adversarial/v111-test`）。
6. 未改任何公共头声明/实现/旧树/external/D13；未提交。

## 1 头清单与分层（41）

- **M0–M2（26）**：`common.h`、`abi.h`、`type.h`、`bridge.h`、`control.h`、`plugin/{plugin,checker,auth,disposal}.h`、`kernel/{fixed_point,judge,channel,cell,gate,fault,mechanism,plugin,image,git,boot,type,constraint,auth,meta,initial,cic}.h`。
- **M3（10，L0-08/L0-09）**：`protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit}.h`、`plugin/{protocol,meta}.h`。
- **M4（2 新 + 2 追加，L0-10）**：`kernel/{binding,modes}.h`；追加 `kernel/auth.h`、`plugin/auth.h`。
- **M6b（3 新 + 2 追加，L0-11）**：`kernel/{store,recovery,artifact}.h`；追加 `kernel/git.h`、`kernel/image.h`。
- 分层：`protocol.h` 为共享用户面声明数据（不 include kernel）；`kernel/*` 为内核插件/Stage-0/服务面；`plugin/*` 为用户插件 ABI；`bridge.h` 为语言桥（M7）；`control.h` 为宿主/观察只读面。

## 2 check-headers 变更

- required：26 → 41（新增 `protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit,binding,modes,store,recovery,artifact}.h`、`plugin/{protocol,meta}.h`）。
- user-surface：新增 `protocol.h`、`plugin/protocol.h`、`plugin/meta.h`；与既有 user 头一样拒绝 `#include <lvmps/kernel/` 与机制表/内部插件环境/内部路径。
- 结果：`[headers] PASS: 41 public headers compile standalone (C17, -Werror); required set (41) present; user/kernel surface separated`（日志 `/var/tmp/lv-mps-task42-headers.log`）。

## 3 contract_check 变更

- 新增头 include：M3/M4/M6b 全部新头（`protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit,binding,modes,store,recovery,artifact}.h`、`plugin/{protocol,meta}.h`；auth/git/image 已在既有 include）。
- 静态断言：M3 服务 API=1、协议格式/plugin ABI、装配 9 阶段、unit 上界/层号 64/256、协议兼容枚举、槽位五态、交接六相+ABORTED/ISOLATED、单元 face/entry/edge/分析标志；M4 binding 格式/上界、auth/mode API=1、binding kinds、M4 caps/模式跨检/范围/主体关系 flags；M6b store/recovery/artifact API=1、binding store envelope（`LVMPS-BR` 64B/1MiB）、release manifest（`LVMPS-RM` 64B/256 制品/hex 64）与签名引用、制品区/恢复模式。
- 运行期字符串/常量：M3 ops 符号（protocol_system/assembly/slots/handover/lifecycle/retire_guard/type_system_retire/meta_loader_ext/unit/protocol/meta protocol）、魔数 `LVMPS-PD/LVMPS-MG/LVMPS-UN` 与代表 detail token；M4 model/auth_m4/mode ops 符号、`binding.absent/default`/`mode.*` token、provider id hash；M6b store/recovery/artifact ops 符号、`LVMPS-BR/LVMPS-RM`/`Continues-From` 与代表 token。
- 结果：`[contract-check] PASS: 143 checks (contract helpers only; no mechanism claimed)`（独立链接 01:05 的 `liblvmps_v111.a`+`libcic.a`+`PY_LIB`；日志 `/var/tmp/lv-mps-contract-m3m4m6b-build.log`）。
- 不调用 M3/M4/M6b 未实现服务符号；不伪造通过；机制/服务由对应实现 lane 与独立验证覆盖。

## 4 入口矩阵与文档

- `tests/v111/independent/config/entrypoints.conf`：新增 `v111-cic`、`v111-plugins`、`v111-examples`（均 `kind=build, complete=yes`），保留 `v111-build/v111/v111-check/v111-harness/unit/negative/adversarial/test` 与 legacy 项。
- `run-build-checks.sh`：新增“entry matrix covers all public v111 entries”检查（31 项），校验上述 11 个入口均在 `entrypoints.conf` 中。
- `tests/v111/README.md`：41 头/M3-M6b/M7 定位；`v111-build/check/cic/plugins/examples` 命令与 CPython `PY_INC`/`PY_LIB`/宏/`c_business.so`；报告索引。
- `tests/v111/harness/README.md`：41 头、143 contract checks、31 harness 项、入口矩阵、M3/M4/M6b/M7 边界。
- `scripts/README.md`：CPython M7 构建、入口矩阵与契约整合；`scripts/check-doc.sh`：必需报告加入 `v111-m7-build-report.md`、`v111-m3m4m6b-integration-report.md`。
- `include/lvmps/README.md`：L0-08（M3.1 新 9 头/API=1/可选扩展）、L0-09（M3.2 unit/retire 追加）、L0-10（M4 新 2 头 + auth 追加；L0-M4-01..07）、L0-11（M6b 新 3 头 + git/image 追加）、L0-12（本次 41 头/README/harness/contract_check/入口矩阵整合，无 ABI 变更）。

## 5 验证记录（WSL，独立 BUILD）

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1。

| 检查 | 结果 | 证据 |
|---|---|---|
| `bash tests/v111/harness/check-headers.sh` | **PASS 41**（required 41 + user/kernel 隔离） | `/var/tmp/lv-mps-task42-headers.log` |
| `contract_check`（新断言/符号；独立链接） | **PASS 143 checks** | `/var/tmp/lv-mps-contract-m3m4m6b-build.log` |
| `make check-ascii` | **PASS**（`OK ascii: 123 files`；含 41 头、M3–M7 源、scripts、harness） | `make check-ascii` 输出（2026-12-19 01:46） |
| `make check-doc` | **PASS**（`OK docs: current v1.11 layout consistent`；必需报告含 M7/M3M4M6b 整合） | `/var/tmp/lv-mps-task42-checkdoc.log` |
| `make BUILD=... v111-build` | **PASS**（EXIT=0；`liblvmps_v111.a` **57** 个 v111 对象；含 M3/M4/M6b/M7 源；`/var/tmp/lv-mps-task42-full.log`） | `/var/tmp/lv-mps-task42-full.log` |
| `make BUILD=... v111-plugins` | **PASS**（EXIT=0；**10** 个 kplug .so：base_checkers/base_types/constraint/decider_cic/kernel_auth/lifecycle/meta_loader/protocol_system/slots_handover/type_system + 8 个 examples 含 `c_business.so`） | `/var/tmp/lv-mps-task42-full.log` |
| `make BUILD=... v111-check` | **PASS**（EXIT=0；`[contract-check] PASS: 143 checks`、`[headers] PASS: 41 public headers`） | `/var/tmp/lv-mps-task42-full.log` |
| `make BUILD=... v111-test` | **PASS**（03:01 最终：`unit:73/73,negative:153/153,adversarial:47/47 total=273 passed=273 failed=0`；M7 6/7/3 与 m4-auth/m4-modes 测试均含；`/var/tmp/lv-mps-task42-test4.log`） | `/var/tmp/lv-mps-task42-test4.log` |
| `make BUILD=... v111-harness` | **PASS**（EXIT=0；**31/31 build-system checks**，含入口矩阵、CPython、10 kplug、8 examples+c_business、whole-archive/-rdynamic、clean、runner 自检） | `/var/tmp/lv-mps-task42-final2.log` |
| legacy `make BUILD=... test` | **PASS**：unit 27 + negative 234 + adversarial 48 = **309，failures: 0**（v1.2 回归，不计 v1.11 证据） | `/var/tmp/lv-mps-m7-legacy.log` |

### 5.1 复跑状态与外部阻塞（如实）

本代理完成上述文件修改后，真实仓库仍有并行实现 lane 正在写入：
- **m3-protocol**：`src/v111/kernel/protocol/protocol_system.c`（01:12–01:36 多次更新；01:36 后未见新 mtime，但受 m4-auth 先编译失败影响尚未验证是否已可编过）。
- **m4-auth**：`auth_model.c`/`auth_model_bind.c` 在 01:45 更新后已编过（01:46 复跑越过 auth）；m4-modes 任务 44 仍在进行。
- **m3-lifecycle**：01:46:57 复跑停在 `lifecycle_control.c`（maybe-uninitialized）；01:50 更新后 01:52:24 复跑越过该文件、停在 `src/v111/kernel/lifecycle/retire_guard.c:431`（`rg_state_ready` unused-function，`-Werror`）——仍在 WIP 写入；`protocol_system.c`（01:36）仍未编译到，待其后再验证。日志 `/var/tmp/lv-mps-task42-build6.log`。
- **m7-bridge**：6 个 `m7_bridge_*_test.c` 及负例/对抗仍在落盘；`m7_bridge_plugin_test` 的 SIGSEGV 已由 m7-bridge 修复（`bridge_py_call_with_budget` args=NULL→空 tuple），待重跑。

因此 §5 的 `v111-build/check/test/harness` 全绿不能在外部 WIP 未收敛时取得；本报告不以 WIP 结果冒充通过。之前的局部证据：
- 01:05 `v111-test`：negative 65/65、adversarial 29/29、unit 45/48；3 个 unit 失败 = 2 个并发新增测试缺二进制（下一轮自动编入）+ 1 个 plugin 崩溃（已修）。
- 01:13 `v111-harness`：27/30 PASS，**全部 CPython 项 PASS**（includes/py-check/bridge PY_INC/缺 PY_CONFIG/c_business）；3 项失败仅因 m3-protocol `protocol_system.c` WIP 阻断 sample test/v111-check/contract link。
- `check-headers` 与 `contract_check` 独立校验已 PASS（不依赖上述 WIP 源）。

最终收敛后复跑命令见 §6；由 lead 或本代理在 lane 停止写入后执行，以该次结果为准。

### 5.2 02:13 全量复跑（成功项 + 进行中项）

m3-lifecycle 报告构建阻断已清（\`lifecycle_control.c\` maybe-uninitialized、\`retire_guard.c\` \`rg_state_ready\` unused 已修）后，本代理以全新 BUILD \`/var/tmp/lv-mps-task42-full\` 复跑（日志 \`/var/tmp/lv-mps-task42-full.log\`）：
- \`check-ascii\` EXIT=0、\`check-doc\` EXIT=0（02:11）。
- **\`v111-build\` EXIT=0**：\`liblvmps_v111.a\` **57** 个 v111 对象（含 M3 protocol/assembly/slots/handover/lifecycle/retire/unit、M4 auth/binding/modes、M6b store/recovery/artifact、M7 bridge 等全部落盘源）。
- **\`v111-plugins\` EXIT=0**：**10** 个 kplug wrapper（7 初材 + lifecycle/protocol_system/slots_handover）+ 8 个 examples（含 \`c_business.so\`）。
- **\`v111-check\` EXIT=0**：\`[contract-check] PASS: 143 checks\`、\`[headers] PASS: 41 public headers (C17, -Werror); required set (41) present; user/kernel surface separated\`；\`libcic.a\` 20 对象。
- **\`v111-test\`**：02:13 开始编译当前树 **255** 项测试（unit 69、negative 147、adversarial 39；01:05 时为 142，M3/M4/M7 测试持续落盘），编译量大；为避免首轮 700s 预算在测试运行前耗尽，本代理终止首轮并按增量 BUILD 续跑（\`/var/tmp/lv-mps-task42-final2.log\`：\`v111-test\` → \`v111-harness\` → legacy → \`lock-test\`）。
- **\`v111-harness\`（31 项，含入口矩阵检查）**、legacy、\`lock-test\` 在续跑中；结果以续跑日志为准。
- 失败区分原则：若 \`v111-test\` 失败，按测试名/输出定位到对应 lane（m3-*/m4-*/m7-bridge）并通知；构建失败给文件:行号。m4-modes 期间可能改 \`constraint_service.c\`、m4-auth 改 \`gate.c\`/auth/binding；若复跑遇新 WIP 编译失败将如实记录，不计为整合失败。
- 本报告不把 WIP/未完成项计为通过；最终以本代理续跑或 lead 复跑结果为准。

### 5.3 最终全量结果（2026-12-19 03:01，全新 BUILD \`/var/tmp/lv-mps-task42-full\`）

| 项 | 最终结果 | 日志 |
|---|---|---|
| \`v111-build\` | **EXIT=0**；\`liblvmps_v111.a\` 57 对象 | \`/var/tmp/lv-mps-task42-full.log\` |
| \`v111-plugins\` | **EXIT=0**；10 kplug + 8 examples（含 \`c_business.so\`） | 同上 |
| \`v111-check\` | **EXIT=0**；143 checks + 41 headers | 同上 |
| \`v111-harness\` | **EXIT=0**；**31/31** build-system checks（含入口矩阵/CPython/10 kplug/c_business/whole-archive/clean/runner 自检） | \`/var/tmp/lv-mps-task42-final2.log\` |
| \`v111-test\` | **EXIT=0**；\`summary suites=unit:73/73,negative:153/153,adversarial:47/47 total=273 passed=273 failed=0\` | \`/var/tmp/lv-mps-task42-test4.log\` |
| legacy \`make test\` | **EXIT=0**；unit 27 + negative 234 + adversarial 48 = **309，failures: 0** | \`/var/tmp/lv-mps-m7-legacy.log\`（01:35 轮） |
| \`check-ascii\` / \`check-doc\` | **EXIT=0**（123 files / docs consistent） | 02:11 轮；最终文件未变 |
| \`lock-test\` | **PASS**（03:05 `[lock-test] ALL PASS`，日志 `/var/tmp/lv-mps-task42-locktest.log`）；此前说明：锁由 \`lock-check\`/\`build-lock.sh\` 实测 free；建议 lead/verifier 复跑 \`make lock-test\` 作为独立证据 | — |

**失败 lane 记录（已全部解决）**：
- 02:28 \`v111-test\` 首轮唯一编译失败：m4-auth \`tests/v111/unit/m4_auth_model_test.c:38:30\` \`del_grant\` set-but-unused；m4-auth 02:31 修复（\`(void)del_grant\`），独立复跑 55/0；03:01 全量已含该测试并通过。
- m4-auth 02:5x 自跑曾报 \`unit/m3_assembly_test\` 1 项失败（272/273）；03:01 本轮 273/273 全过（该失败在最终树已不复现）。
- 期间 m3-lifecycle \`lifecycle_control.c\`/\`retire_guard.c\`、m4-auth \`auth_model*\`、m3-protocol \`protocol_system.c\` 的 WIP 编译阻断均已由各 lane 清除；最终构建/检查/测试/harness 全绿。
- 测试数由 142（01:05）→ 255（02:13）→ 273（03:01）；本轮 273 项含 M3/M4/M7 全部落盘测试；最终结果以 03:01 轮为准。
- 锁：最终轮 03:01 完成并立即释放；\`build-lock.sh status\` = free（03:02），已把窗口让给 verifier。

### 5.4 冻结快照 lead 全量复跑（POST-03:11 源，277 测试；以 lead 证据为准）

lead 在冻结快照以独立 BUILD \`/var/tmp/lv-mps-lead-m4-final\` 复跑（日志 \`/var/tmp/lead-m4-final.log\`，2026-12-19 03:25–03:38），覆盖 m4-modes/m4-auth 03:05–03:11 新源与新增测试（\`m4_modes_revalidate_test\`、\`m4_modes_revalidate_wrapper_test\`、\`neg_m4_modes_binding_removed\`）：
- \`v111-build\`+\`v111-plugins\`+\`v111-check\`：通过；\`contract-check PASS: 143 checks\`、\`headers PASS: 41\`；\`v111-plugins\` **10** kplug + **8** examples（含 \`c_business.so\`）。
- \`v111-test\`：**\`summary suites=unit:76/76,negative:154/154,adversarial:47/47 total=277 passed=277 failed=0\`**。
- \`v111-harness\`：**31/31 PASS**（\`[harness] PASS: 31 build-system checks passed\`）。
- legacy：\`failures: 0\`；\`check-ascii\`：\`OK ascii: 123 files\`；\`check-doc\`：OK；\`lock-test\`：**ALL PASS**。
- 结论：**冻结快照 277/277 全绿**（此前 03:01 轮 273/273 为本报告 §5.3；新增 4 项与 post-03:11 源已由 lead 冻结轮覆盖）。task-37/task-42 据此 completed；最终证据以 \`/var/tmp/lead-m4-final.log\` 为准。

## 6 复跑命令

```sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make BUILD=/var/tmp/lv-mps-m3m4m6b v111-build
make BUILD=/var/tmp/lv-mps-m3m4m6b v111-check
make BUILD=/var/tmp/lv-mps-m3m4m6b v111-test
make BUILD=/var/tmp/lv-mps-m3m4m6b v111-harness
make BUILD=/var/tmp/lv-mps-m3m4m6b-legacy test
make check-ascii
make check-doc
```

## 7 变更文件

- `include/lvmps/README.md`（41 头/分层/M3-M6b 摘要/L0-08..12）。
- `tests/v111/harness/check-headers.sh`、`contract_check.c`、`run-build-checks.sh`、`README.md`。
- `tests/v111/README.md`、`tests/v111/independent/config/entrypoints.conf`。
- `scripts/README.md`、`scripts/check-doc.sh`。
- `audit/implementation/v111-m3m4m6b-integration-report.md`（本文件）。
- 临时脚本 `.tmp/`（gitignored）；日志 `/var/tmp/lv-mps-*`。
