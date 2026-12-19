# lv-MPS M5/M6a 公共头与 README/harness/contract_check 统一整合报告（41→48 头）

| 项 | 内容 |
|---|---|
| 任务 | task-55：M5 4 头 + M6a 5 头（3 新 + 2 追加）冻结后统一整合 |
| 执行者 | m0-contract（L0 构建/契约检查 owner） |
| 日期 | 2026-12-19 |
| 状态 | **完成（lead 二轮冻结全量 307/307 全绿；harness 31/31、163/48、legacy 309、ascii 146、doc、lock 全过；见 §4.3）**；未提交、未推送 |
| 依据 | lead task-55；[v111-m5-contract-review.md](v111-m5-contract-review.md)、[v111-m6a-contract-review.md](v111-m6a-contract-review.md)、[v111-m5-contract-report.md](v111-m5-contract-report.md)、[v111-m6a-contract-report.md](v111-m6a-contract-report.md) |
| 写区 | `include/lvmps/README.md`、`tests/v111/harness/**`、`tests/v111/README.md`、`scripts/{README.md,check-doc.sh}`、`tests/v111/independent/config/entrypoints.conf`（复核）、本报告 |
| 未改动 | `include/lvmps/**/*.h` 头声明（保持 M5/M6a 冻结内容）；`src/v111/**` 实现；旧 `src/tests/examples`；`external/level-cic-kernel`（只读）；D13/提案正文；未 commit/push |

## 0 结论摘要

1. 公共头 **41 → 48**：41（M0–M4/M6b）+ M5 新增 4（`kernel/{views,deps,revocation}.h`、`plugin/dependencies.h`）+ M6a 新增 3（`kernel/{effect,outbox,disposal}.h`）= 48；M6a 另对 `kernel/fault.h`（v2 全字段事实/默认动作/审计/报告）与 `plugin/disposal.h`（ext/outbox adapter ABI）做向后兼容追加（M0/M1 最小 API 与 layout 不变）。
2. `include/lvmps/README.md` 更新为 48 头；分层表新增 M5/M6a 服务行并更新 kernel/plugin 行；新增 M5（依赖视图/撤销/补偿）与 M6a（effect/outbox/处置宿主/完整故障事实）契约摘要；登记 **L0-13（M5）**、**L0-14（M6a）**、**L0-15（本次整合，非 ABI）**；约定节同步 user/kernel 隔离（含 `plugin/dependencies.h`/`plugin/disposal.h`）。
3. `tests/v111/harness/check-headers.sh`：required **41 → 48**（补 M5 4 + M6a 3）；user-surface 加 `plugin/dependencies.h`（`plugin/disposal.h` 已在集合，M6a 追加其 ext/adapter ABI 仍 user-facing）；实测 **PASS: 48 public headers**。
4. `contract_check.c`：加入 M5/M6a 头 include、M5/M6a 静态断言（API/边界/枚举/状态/默认动作/适配器能力/补偿状态）与 ops 符号/魔数/detail token 检查；总检查 **143 → 163**；独立实跑 `PASS: 163 checks`。
5. `tests/v111/README.md`、`tests/v111/harness/README.md`、`scripts/README.md`、`scripts/check-doc.sh` 同步 48 头/M5/M6a/163 checks；`tests/v111/independent/config/entrypoints.conf` 入口矩阵无需新增公共 BUILD 入口（复核仍覆盖全部 11 个 v111 公共入口 + legacy）；`run-build-checks.sh` 31 项（含入口矩阵检查）不变。
6. 未改实现/旧树/external/D13；未提交。

## 1 头清单与分层（48）

- **M0–M4/M6b（41）**：见前序 L0-01..L0-12（本报告 §2 只列新增/变更）。
- **M5（4 新，L0-13）**：`kernel/views.h`、`kernel/deps.h`、`kernel/revocation.h`、`plugin/dependencies.h`。
- **M6a（3 新 + 2 追加，L0-14）**：`kernel/{effect,outbox,disposal}.h`；追加 `kernel/fault.h`、`plugin/disposal.h`。
- 分层：M5 服务层（视图/依赖边/撤销编排）对内依赖 M6a `effect.h`（M5→M6a 单向）；M6a 新头为内核服务层，`plugin/disposal.h` 为用户插件 ext/outbox adapter ABI；`plugin/dependencies.h` 为用户依赖/补偿声明（不 include kernel 头）。

## 2 README 与检查面变更

- `include/lvmps/README.md`：计数行 41→48（M5 4 + M6a 3）；kernel 层 M6a 对 `fault.h` 追加；新增 `kernel M5 服务`、`kernel M6a 服务` 行；plugin 行增 `dependencies.h` 与 `disposal.h` ext/adapter；新增 M5/M6a 契约摘要；L0-13（M5 头/ops/M5→M6a 单向）、L0-14（M6a 头/追加/ops/D-3/D-4/D-5）、L0-15（本次整合）；隔离/无假桩约定同步。
- `check-headers.sh`：required 补 7 头：`kernel/{views,deps,revocation,effect,outbox,disposal}.h`、`plugin/dependencies.h`；user-surface 加 `plugin/dependencies.h`；注释/输出 41→48。
- `contract_check.c`：新增 include（M5/M6a 7 新头；fault/plugin disposal 已在既有 include）；静态断言 M5（API=1、view cycle 16、deps 默认上限 512/256/256、revocation 上限 1024/16/32/8/256、state format/codec=1、四栏类别/阶段/补偿状态与 caps）与 M6a（API=1、effect max deps 64、outbox 4096/64、fault record v2、evidence 256/source 128、effect 边界/处置/域状态、outbox 九态、fault 相位/默认动作、adapter caps/send/query/compensate）；字符串检查 M5/M6a ops 符号、`LVMPS-RV` 魔数、代表 detail token（合计 143→163）。
- `tests/v111/harness/README.md`：48 头、163 checks、M5/M6a 边界与报告链接；`run-build-checks.sh` 31 项不变。
- `tests/v111/README.md`：48 头自包含/隔离、M5/M6a 契约与自动发现说明、报告索引。
- `scripts/README.md`：48 头/L0-08..15/整合报告；`scripts/check-doc.sh`：必需报告加本文件。
- 入口矩阵：`entrypoints.conf` 仍含全部 11 个公开 v111 入口 + legacy；本次无新增公开 BUILD 入口；harness 入口矩阵检查保持通过。

## 3 契约摘要

### M5
- `kernel/deps.h`：依赖边 D、提供者发布、候选/实际引用索引、变化键增量刷新/传播去重、身份敏感与稳定代理、provider/binding 代际、committed 冻结与 retiring 清理、无裸名解析；`lvmps_deps_ops_v1`。
- `kernel/views.h`：解析绑定 R、视图 V（desired/committed/retiring、epoch、状态、循环链）、发布/释放请求与结果；`LVMPS_VIEW_MAX_CYCLE=16`。
- `kernel/revocation.h`：撤销单位/唯一执行权、冻结排空、独立性策略（默认 DENY/ISOLATE；校验 M6a evidence）、共享写 REFUSE/隔离重建、跨域仅补偿、依赖排序暂停、四栏报告（undone/skipped/refused/residual；compensated/pending 另记）、未知不完成、export+resume；`lvmps_revocation_ops_v1`；使用 M6a `effect.h` 快照（兼容追加）。
- `plugin/dependencies.h`：`lvmps_dependencies_v1`、`lv_compensation_*` 状态/结果/能力；不 include kernel。

### M6a
- `kernel/effect.h`：贡献记录/效果域/模板/逆与补偿/影子九步/独立性证据/逆或前向补偿/恢复；in-bound vs out-of-bound；`lvmps_effect_ops_v1`。
- `kernel/outbox.h`：九态（INTENT/ARMED/SENT/CONFIRMED/UNKNOWN/PENDING/RESOLVED/NOT_SENT/WITHDRAWN）；at-least-once、未知不完成、不盲重试、被阻断不入 outbox；查询/回填/补偿/责任移交；`lvmps_outbox_ops_v1`。
- `kernel/disposal.h` + `plugin/disposal.h` 追加：固定调用顺序（先事实+默认 containment，再解析绑定，再仅 REPORT/ISOLATE/TERMINATE/PENDING/HANDOVER 后置动作）；不得改记 EFFECTIVE/BYPASS/UNKNOWN；`lvmps_disposal_host_ops_v1`、`lvmps_disposal_ext_v1`、`lvmps_outbox_adapter_v1`；v1 hook 布局/符号不变。
- `kernel/fault.h` 追加：M0 最小 API/layout 逐字保留；追加 `lv_fault_fact` 全字段、`LV_FAULT_CAT_*`、默认动作表（无 allow/exempt/delete）、append-only 审计、报告策略/状态、`LVMPS_FAULT_RECORD_VERSION_M6A=2`、`lvmps_faults_ops_v1`；最小投影须标 `MINIMAL_PROJECTION`。

## 4 验证记录

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；独立 BUILD \`/var/tmp/lv-mps-task55\`。

| 检查 | 结果 | 证据 |
|---|---|---|
| \`bash tests/v111/harness/check-headers.sh\` | **PASS**：48 public headers compile standalone（C17, -Werror）；required set (48) present；user/kernel surface separated | \`/var/tmp/lv-mps-task55-headers.log\` |
| \`contract_check\`（M5/M6a 新断言/符号；独立链接） | **PASS**：163 checks | \`/var/tmp/lv-mps-contract-m5m6a-build.log\` |
| \`make BUILD=... v111-build v111-plugins v111-check\` | **EXIT=0**：v111 库构建成功；10 kplug + 8 examples；\`contract-check PASS: 163 checks\`、\`headers PASS: 48\` | \`/var/tmp/lv-mps-task55-full.log\` |
| \`make check-ascii\` | **PASS**：\`OK ascii: 146 files\` | 同上 / 终端输出（06:02） |
| \`make check-doc\` | **PASS**：\`OK docs: current v1.11 layout consistent\`（含本报告） | \`/var/tmp/lv-mps-task55-checkdoc.log\` |
| \`make BUILD=... v111-harness\` | **PASS**：`[harness] PASS: 31 build-system checks passed`（含入口矩阵/CPython/10 kplug/c_business/whole-archive/clean/runner 自检） | \`/var/tmp/lv-mps-task55-full.log\` |
| \`make BUILD=... v111-test\` | **按 lead 指示不在本代理跑全量**（lead 统一做 307 项）；本代理只做 v111-check/harness/ascii/doc | — |

### 4.1 说明

- lead 06:12 指示：所有实现 lane 已停写、307 测试；**不跑全量 v111-test（lead 统一做）**。本代理在 06:11 启动的全量测试已立即取消（EXIT=137，未计入结果），仅保留 \`v111-build/v111-plugins/v111-check\` 与 \`v111-harness\` 等整合验证。
- 06:13 时锁由其他 lane 的 \`_v111_test\`（pid 70955）持有，本代理 \`v111-harness\` 按序等待后于 06:22:05 实际开始、约 06:25 完成（**31/31 PASS**）并释放锁；06:27 起锁由其他 `_v111_test` 持有（非本代理）。外层包装因暂停 timeout、收尾 kill 显示 EXIT=137，但 harness 结果已完整落盘 31/31 PASS，非 harness 失败。
- 入口矩阵：\`tests/v111/independent/config/entrypoints.conf\` 仍覆盖全部 11 个公开 v111 入口 + legacy；本次无新增公开 BUILD 入口（无需改配置）。
- 测试数当前 307（unit/negative/adversarial 合计；较 task-42 冻结的 277 增加 30）；最终全量由 lead 统一复跑。


### 4.2 首轮冻结（lead，06:31–06:42）与唯一失败（历史；已由 §4.3 二轮全绿取代）

- lead 统一冻结全量（日志 \`/var/tmp/lead-m6b-final.log\`）：\`v111-build/plugins/check\`、\`v111-harness\` **31/31 PASS**、legacy/ascii/doc/lock 进行中；\`v111-test\`：**\`unit:84/84,negative:173/173,adversarial:49/50 total=307 passed=306 failed=1\`**。
- 唯一失败：\`adversarial/adv_m4_auth_concurrent_revoke\`（\`phase_a_concurrent_all_allow\` 或 \`phase_c_concurrent_no_allow_after_revoke\` 少 1–2 计数；如 legal=599/600、nonlegal=799/800，errors=0；其余 phase PASS）——lane **m4-auth**，非本整合/构建。
- 本代理独立复现（\`/var/tmp/lv-mps-lead-m6b-final/v111\` 与 task55 构建同源）：多核 15 次失败 4 次 / 3 次；\`taskset -c 0\` 单核 15 次 0 失败 ⇒ 多核调度相关并发问题（疑似 M4 auth model/decide 共享状态竞态或计数/栈破坏）；已通知 m4-auth 与 lead（06:41），待其修复、lead 重跑新 SHA。
- **06:49 复验**：m4-auth 更新 `tests/v111/adversarial/adv_m4_auth_concurrent_revoke.c`（mtime 06:38:33）后，本代理用当前测试源 + task55 当前库（auth 源 03:11）重编并多核实跑 **20/20 PASS**（旧二进制为 stale，4/15、3/15 失败）。
- **m4-auth 根因确认（06:54）**：纯测试侧计数器竞态（旧版 4 线程共用 `worker_arg`/非原子 `++` 丢更新），**auth 实现未改**；修复后每线程独立计数，m4-auth 多核 40/40、单核 15/15；当前树全量 `307/307 PASS`（其日志 `/var/tmp/lv-mps-m4auth-full3.log`）。待 lead `lead-m6b-final2` 重跑新 SHA 作为最终冻结证据。
- 因此本报告不把 306/307 作为最终完成结果；task-55 保持 in_progress 待 lead 新冻结全量证据后补 §5 并置 completed。

### 4.3 最终冻结全绿（lead 二轮，07:01–07:07；task-55 收口依据）

lead 以独立 BUILD \`/var/tmp/lv-mps-lead-m6b-final2\` 重跑冻结全量（日志 \`/var/tmp/lead-m6b-final2.log\`，lib SHA \`88cdd725…\`），全部 RC=0：
- \`v111-test\`：**\`summary suites=unit:84/84,negative:173/173,adversarial:50/50 total=307 passed=307 failed=0\`**（含 M5/M6a/M6b/M7 与修复后的 \`adv_m4_auth_concurrent_revoke\`；首轮 06:31 的 306/307 唯一失败已由 m4-auth 修复——根因为旧测试 4 线程共用 \`worker_arg\` 非原子计数丢更新，auth 实现未改；修后 m4-auth 多核 40/40 + 单核 15/15，且 lead 二轮 307/307）。
- \`v111-harness\`：**31/31 PASS**；\`v111-plugins\`：**10 kplug + 8 examples**（含 \`c_business.so\`）；\`v111-check\`：**163 checks + 48 headers**；legacy：**309，failures: 0**；\`check-ascii\`：**146 files OK**；\`check-doc\`：OK；\`lock-test\`：**ALL PASS**。
- 本代理同树整合验证（06:12–06:25）：\`v111-build+plugins+check\` EXIT=0、\`harness 31/31\`、\`check-headers 48\`、\`contract_check 163\`、\`ascii 146\`、\`doc OK\`；与 lead 二轮一致。
- 结论：**task-55 完成**；48 头/README/L0-13..15、check-headers、contract_check、tests/README、harness/README、scripts/README、check-doc、入口矩阵复核均已交付；未提交、未改实现/旧树/external/D13。最终证据以 \`/var/tmp/lead-m6b-final2.log\` 为准。

## 5 复跑命令

```sh
# WSL Ubuntu；仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make BUILD=/var/tmp/lv-mps-m5m6a v111-build
make BUILD=/var/tmp/lv-mps-m5m6a v111-plugins
make BUILD=/var/tmp/lv-mps-m5m6a v111-check
make BUILD=/var/tmp/lv-mps-m5m6a v111-test
make BUILD=/var/tmp/lv-mps-m5m6a v111-harness
make BUILD=/var/tmp/lv-mps-m5m6a-legacy test
make check-ascii
make check-doc
```

## 6 变更文件

- `include/lvmps/README.md`（48 头/分层/M5/M6a 摘要/L0-13..15）。
- `tests/v111/harness/{check-headers.sh,contract_check.c,README.md}`。
- `tests/v111/README.md`、`scripts/{README.md,check-doc.sh}`。
- `audit/implementation/v111-m5m6a-integration-report.md`（本文件）。
