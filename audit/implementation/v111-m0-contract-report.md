# lv-MPS M0.1 公共契约与构建骨架报告

| 项 | 内容 |
|---|---|
| 任务 | task-9：M0.1 机制内核公共契约与构建骨架（L0 的 M0 委托实现，最终由 lead 审核冻结） |
| 执行者 | m0-contract |
| 日期 | 2026-12-18 |
| 状态 | **待 lead 审核冻结**；公共头/构建契约未由本代理冻结；未提交、未推送 |
| 依据 | AGENTS.md；P-013；D13 v1.11（§5.3/§6.5/§7–§8/§10/§14/§17–§19、附录 B）；v111-architecture-plan §3.4/§4/§5/§15/§18/§19；v111-code-audit §4/§17（架构 §17）；v111-env-baseline §4/§5/§9；v111-implementation-plan |
| 写区 | `include/lvmps/**`、`src/v111/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、`audit/implementation/v111-m0-contract-report.md`；临时证据脚本在 gitignore 的 `.tmp/`（不交付） |
| 未改动 | 旧 `src/`、`tests/`、`examples/`；`external/`；D13 正文/提案正文；他人已有的 `docs/` 改动；未执行 `git commit/push/reset/checkout` |

## 0 结论摘要

1. 已落盘公共契约：`include/lvmps/` 19 个公共头（common/abi、plugin/、kernel/、bridge.h、control.h）+ README；分层与成熟度明确，M0 冻结面与暂定面分开。
2. 已落盘 `src/v111/` 过渡树骨架：`src/v111/abi/contract.c` 实现纯契约 helper（无假桩）；其余模块仅 README 占位（职责/lane/边界/未实现状态），**未实现任何机制**。
3. 已重写构建：`Makefile` 显式源码列表（legacy 27 个源文件；`V111_SRC` 仅 `contract.c`），新旧不混编；公开入口全部经 `flock` 构建锁；内部/原始产物目标不可裸调；`clean` 支持自定义 `BUILD` 且只删对应目录；legacy 目标保留。
4. 已修 T4 五项：lib-only 等所有 BUILD 入口取锁；test-lock 改为 bash+flock（不再 dash pipefail、不再 `rm -rf .buildlock`）；锁记录 owner/PID（含启动时间/命令）；clean 支持自定义 BUILD 并加路径安全；check-doc 按当前 v1.11 布局重写，旧归档路径引用移除；另修 `run-tests.py` 的 cwd 依赖。
5. 已建 `tests/v111/harness/`：编译期/运行期契约检查（80 checks）、19 个头独立编译检查、11 项构建系统验证（显式列表、独立 BUILD、不混编、自定义 clean、锁绕过拒绝）。
6. WSL 实跑证据（详见 §6）：`check-ascii` 0；`v111-check` 0；`v111` 0；`v111-harness` 0；`lock-test` 0（含 `make lib-only` 等待 2497ms、`make clean` 等待 1819ms）；legacy `test` 309 PASS/0 ERROR/failures 0；legacy `demo` 0；自定义 `clean` 0。
7. **未完成**：机制实现（arena/句柄/判定器/门/Cell/故障/装载/Stage-0）由 A/F lane 落地；当前头中机制符号未实现，链接独立机制探针会 undefined（预期，不补桩）。M0 出口、G1/MPS-21/28/30 均未宣称通过；独立验证由 m0-verifier 另行给出。
8. 已向 m0-verifier 发送对接约定（头/库/编译参数、锁 CLI、故障/装载/Stage-0 入口）；其独立探针已在本 Makefile 锁与 `v111-harness` 上运行。

## 1 公共契约设计

### 1.1 分层与文件清单

| 文件 | 层 | 成熟度 | 内容 |
|---|---|---|---|
| `include/lvmps/common.h` | common | **M0 冻结** | ABI 版本/打包；错误码闭集（D13 附录 B：0/10/11/12/20/21/22/23/30/31/32/40/41/42/43/50/51/255）；三态；约束模式；诊断原因/预算类别/diag；证据/verdict；Cell/Op ID；bytes in/out；单调/墙钟；纯 helper 声明；`lv_arena` 前向声明 |
| `include/lvmps/abi.h` | abi | **M0 冻结** | 48 字节 `lv_handle`、`lv_handle_spec`、`lv_obj_info`（父链/深度，无内部指针）；版本元组与 ABI 兼容；版本化值引用与 kind |
| `include/lvmps/kernel/fixed_point.h` | kernel/MK | **M0 冻结** | arena（有界、强失败保证、mark/rewind）；句柄表（发放/派生/解析/require/退役、级联失效、模式规则）；时钟（boot generation、单调/墙钟） |
| `include/lvmps/kernel/judge.h` | kernel/MK | **M0 冻结** | 判定器接口：`lv_judge_budget`、`lv_judge_request`、`lv_decider`（id/hash/三态/证据）、`lv_judge`（bind/unbind/decide，缺失/异常/非法 fail closed） |
| `include/lvmps/kernel/channel.h` | kernel/MK | **M0 本地冻结** | 消息帧（版本/codec/op/目标代/授权引用/期限/发送方域/负载）；四态远程结果词汇（M6c/M8）；M0 有界本地 FIFO |
| `include/lvmps/kernel/cell.h` | kernel/MK | **M0 冻结** | CellCore：8 态守卫（含允许边/销毁条件）、父子、模式（M0 仅受限）、配额/在途、控制代/映像引用、观察快照、子列表 |
| `include/lvmps/kernel/gate.h` | kernel/MK | **M0 冻结** | 调用门：请求/版本元组/票据/完成报告/hook 决策/配置/统计；admit/finish/invoke/op_id/set/get versions/hooks；拒绝零回调、故障事实联动、幂等与冲突、UNKNOWN 处理、严格热路径 |
| `include/lvmps/kernel/fault.h` | kernel/MK | **M0 最小冻结** | 故障事实（阶段/处置/证据/引用）与追加式日志：emit/get/find/count；无删除/清空；capacity+reserved；证据有界拷贝 |
| `include/lvmps/kernel/mechanism.h` | kernel 供给 | **M0 冻结** | 内核插件机制表（能力位+受治理函数指针，无内部可变对象）；`lvmps_mechanism_has` |
| `include/lvmps/kernel/plugin.h` | kernel 供给 | **M0 冻结（装载/记录/清理）；依赖激活 M3** | 内核 C 插件描述符/入口符号 `lvmps_kernel_plugin_v1`、env、loader（load/unload/get/count）、init/fini 清理、装载记录 |
| `include/lvmps/kernel/image.h` | kernel 供给 | **记录 M0 冻结；A1–A3/旧代 M6c** | ProgramImage（commit/制品 digest/格式/ABI/codec/schema/清单/兼容/签名引用/开发-发布标志）；BootAttempt；启动/Boot 阶段；A0–A3 位 |
| `include/lvmps/kernel/git.h` | kernel 供给 | **M0 只读子集；写入 M6b** | git CLI 封装契约：resolve/verify/read_file/is_repo；不加载工作树、不改历史、不判签名/信任 |
| `include/lvmps/kernel/boot.h` | kernel/Stage-0 | **M0 骨架；A1–A3/回滚 M6c** | Stage-0：create/select/verify_image/load_initial/commit/abort/status；M0 仅声明 A0，不声称 A1–A3 |
| `include/lvmps/plugin/plugin.h` | 用户插件 ABI | **暂定（M1 冻结）** | 用户插件描述符/入口/初始化/fini、hook family 位（非能力类别）、环境仅持借用的 arena/身份 |
| `include/lvmps/plugin/checker.h` | 用户插件 ABI | **暂定（M1/M2 冻结）** | 检查器 ops/查询/依赖；只做类型层三态，不执行约束/处置；快/慢路径与预算 |
| `include/lvmps/plugin/auth.h` | 用户插件 ABI | **暂定（M1/M4 冻结）** | 授权提供者 ops/查询/结果/observe；不固定 grant 结构；失效失败关闭、不回退默认放行 |
| `include/lvmps/plugin/disposal.h` | 用户插件 ABI | **暂定（M1/M6a 冻结）** | 处置 ops/请求/结果；仅阻断后；结果无“放行”项；不得删故障事实；有界重试 |
| `include/lvmps/bridge.h` | bridge | **暂定（M7 冻结）** | 桥 ops/调用/结果；一语言一桥；C 恒等桥；值/完整句柄身份/写回不足显式失败/detach 阻断/失败零未记录效果 |
| `include/lvmps/control.h` | control | **M0 冻结（只读运行信息）** | `lv_runtime_info`、接口哈希、构建标志（开发强制无签名）；不含控制代移交（属 kplug.control） |
| `include/lvmps/README.md` | — | — | 分层/成熟度/约定/内核-用户边界/无假桩规则 |

> 成熟度说明：下表中的“M0 冻结”指拟随 M0 出口冻结的契约面；截至本报告交付，公共头/构建契约**待 lead 审核冻结**，不视为已冻结。

> 文件计数：19 个公共头（common/abi/bridge/control 4 + kernel 11 + plugin 4）+ README。`make v111-check` 对 19 个头逐一做 C17 `-Werror` 自包含编译。

### 1.2 关键契约决策（待 lead 审核；均为实现契约，不改 D13 语义）

1. **错误码闭集与诊断分离**：`lv_err` 严格采用 D13 附录 B 数值，不新增码。22/50 仅由声明它们的接口发出（gate 声明两者：版本变更/深度；depth 目前保留）。版本不符、预算耗尽、缺覆盖、检查器失败、授权失败、处置失败等用 `lv_reason` 区分，不扩码表。非法入参/前置条件违反统一 `LV_E_INTERNAL` 且无副作用（沿用旧发射点登记的先例）。
2. **三态不折叠**：`lvmps_tri_and` 按 `PROBLEM > UNDECIDABLE > LEGAL` 吸收；非法枚举值 fail closed 为 `UNDECIDABLE`；verdict 的 `status != LV_OK` 时不得当 LEGAL 用。
3. **句柄**：`lv_handle` 48 字节；所有字段参与 token 校验（字段被改即 stale）。表分配 `resource_id/generation`；派生记录父链并在父退役时**级联失效**；受限父代不能派生非受限子代；`lvmps_handle_require` 校验类型/模式/actor 所有者，错误具名（分支见头注释）。表并发线性化；arena 单属主、不在热路径隐式加锁。
4. **CellCore**：8 态与允许边在 `cell.h` 冻结；M0 只允许创建受限域（非受限需 M4 显式模式授予，否则 fail closed）；父级 DRAINING/DRAINED/DESTROYED/FAILED 时子代准入被门拒绝（通过 CellCore 祖先检查）；销毁要求 DRAINED/FAILED、零在途/预留、无未终态子代。
5. **门/票据（核心）**：hook 与目标回调一律在锁外；提交点只做结构复核、版本/代际复核、配额/在途预留、一次性票据；请求绑定 `lv_gate_versions`，`set_versions` 要求 `view_epoch/service_gen/binding_gen/task_gen` 全非零（缺失绑定 fail closed），提交点复核，变化返回 `E_CONSTRAINT_CHANGED`（版本类）或 `E_STALE_HANDLE`（服务/绑定/任务代类）；拒绝不调用目标、不预留，并写故障事实（日志满时置 `LV_DIAG_FLAG_FAULT_UNRECORDED` 且计数，不掩盖拒绝原因）；`finish` 幂等（同票据同报告）、冲突具名、UNKNOWN 记故障事实而非零效果；`invoke` 从机制上保证拒绝零回调；严格热路径模式下 slow hook 直接失败关闭。错误映射表在 `gate.h` 头注释完整给出，供实现与独立验证对齐。
6. **故障事实**：无删除/清空/抑制 API；append-only；满时 `E_ARENA_FULL`/`FAULT_LOG_FULL`；capacity+reserved 预留槽；证据有界拷贝（256B）；emit 分配 `fault_id/boot_generation/occurred_at`。完整审计字段/持久化/上报在 kplug.faults（M6a）。
7. **内核插件与机制表**：loader 是供给原语，不判授权；校验 ABI/符号/id-hash/期望值/所需机制；Cell 由 CREATED→LOADING→(init)→READY；init 失败仍调用 fini，清理成功则销毁并记 FAILED，fini 失败保留可重试状态且不谎报成功；unload 要求零在途/无活子代。机制表只含受治理入口，能力位+函数指针；缺失能力 fail closed；用户 ABI 不得到机制表。
8. **映像/Stage-0**：开发版强制无签名（`DEV_UNSIGNED` 且无签名引用），发布版需 `RELEASE_SIGNED` 且有签名引用；只校验标志/引用一致性，**不验证签名**。不自动加载未提交工作树；`image.commit == trusted_commit`。M0 `boot_commit` 只记 A0；A1–A3 未运行且不得声称。
9. **内核/用户 ABI 隔离**：用户面（common/abi/plugin/bridge/control）不含机制表、内部可变对象、内核指针；`lv_arena` 仅前向声明供 env 借用；内部头规划在 `src/v111/internal/`。`plugin/`、`bridge.h` 明确标暂定，冻结里程碑为 M1/M2/M4/M6a/M7。
10. **无假桩**：`src/v111/abi/contract.c` 只实现纯 helper；没有为机制符号提供占位实现。harness 明示“contract helpers only; no mechanism claimed”。

### 1.3 验收对齐的机制（供 A/F lane 实现与 V lane 独立探针）

- arena：有界、强失败、mark/rewind、对齐/容量/空分配/非法 mark；无堆。
- 句柄：ABA/代际、token 篡改、类型/所有者/模式、父派生与级联、容量满、并发线性化；父派生失效反例。
- 门：拒绝零回调、hook 拒绝/未判定/非法、版本变化竞态（hook 内更新版本→提交点拒绝）、模式洗白、过期、配额/在途竞争、票据重用/伪造/冲突/幂等、UNKNOWN 留事实、无锁回调（回调内重入不同 Cell/同 Cell）、严格热路径慢 hook 拒绝、故障日志满时拒绝仍生效且标记未记录。
- 故障：不可删、满时失败关闭、预留槽、证据拷贝/越界拒绝、并发 append、get/find。
- 装载：ABI/符号/id/期望值/机制缺失/路径失败、init 失败调用 fini 并清理、fini 失败可重试、Cell 状态/记录一致、用户角色拒绝（M0）。
- Stage-0：不可信 commit 拒绝、格式/ABI/签名标志规则、无初始材料不回滚提交、A0 位、abort/commit 阶段守卫。
- 构建：上述 §6 证据 + 独立验证的入口锁/PID/clean/旧树不混编/原始目标拒绝。

## 2 构建骨架与 T4 修复

### 2.1 Makefile 结构

- 单一 `Makefile`（ASCII），`SHELL := /bin/bash`。变量与显式源码列表在公共区；规则分两段：
  - 公共区（`LV_MPS_INTERNAL` 未置 1）：只有入口目标，每个触碰 `BUILD` 的入口执行 `bash scripts/build-lock.sh run -- $(MAKE) LV_MPS_INTERNAL=1 _<goal>`；只读检查/锁自检直接执行。
  - 内部区（`LV_MPS_INTERNAL=1`）：全部真实规则（legacy 库/测试/demo、v111 对象/库/契约检查/harness、clean、源码列表打印）。裸调原始产物目标或内部目标时无规则，make 失败，从而不能绕过锁。
- **显式源码列表**：
  - `LEGACY_SRC`：27 个旧源文件逐一列出（不再用 `src/*/*.c` 通配）；旧树只读。
  - `V111_SRC`：当前仅 `src/v111/abi/contract.c`；注释明确新增须 L0 编辑；`v111-harness` 比对 `src/v111/**/*.c` 与列表，未列/多列均失败。
  - 旧测试仍按既有目录通配（旧树只读；不进入 v111 库）；v111 测试独立于 `tests/v111/`。
- **v111 编译口径**：`-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread`；`-Iinclude`；`-MMD -MP` 依赖跟踪；`ar rcs` 归档；库名 `$(BUILD)/v111/liblvmps_v111.a`；契约检查二进制 `$(BUILD)/v111/contract_check`。
- **公开目标**：`all`、`lib-only`、`test`、`unit`、`negative`、`adversarial`、`demo`、`clean`、`v111`、`v111-build`、`v111-check`、`v111-harness`、`lock-check`、`lock-test`、`check-ascii`、`check-doc`、`check-ownership`、`help`。
- **内部目标**：`_legacy_all/_legacy_lib/_legacy_test/_legacy_unit/_legacy_negative/_legacy_adversarial/_legacy_demo/_clean/_v111_lib/_v111_check/_v111_harness/_print-v111-src`。
- 默认 `BUILD=build/linux`；所有示例/证据使用独立 `BUILD=/var/tmp/...`（ext4）。

### 2.2 构建锁（`scripts/build-lock.sh`）

- 机制：`flock` 锁 `.buildlock/lock`（常驻 inode，不删除；位于 `BUILD` 外，clean 不会误删）。持锁进程在整个命令树存活期间持有 fd 9；进程退出/崩溃由内核释放。
- CLI：`run [--] <cmd> [args...]`；`status`（总是 0；`[lock] free` 或 `[lock] held by pid <pid> owner=<owner> started=<epoch> cmd=<...>`）；`check`（空闲 0/被持 1）。**不再提供跨进程 acquire/release**（flock 无法由短命辅助进程跨调用持有）；该变更已通知 m0-verifier，`scripts/README.md` 记录。
- 元数据：`.buildlock/meta` 写 `owner/pid/started/cmd`；`owner` 取 `$USER`（可被测试覆盖以便验证记录），`pid` 为实际持锁 build-lock 进程 PID，`started` 为 epoch 秒，`cmd` 为完整命令。`status` 在锁空闲时清理陈旧 meta；锁被持时读取 holder 元数据。
- 重入：嵌套 make/harness 继承 `LV_MPS_LOCK_HELD=1`、`LV_MPS_LOCK_FD=9`；`run` 探测继承 fd 仍持锁则直接 exec 命令，否则正常取锁。外层统一持锁，子入口不重复获取、不死锁。
- 等待：先 `flock -n` 探测；被持则打印 `[lock] waiting: held by ...` 并 `flock -w $LOCK_SECS`（默认 180s）；超时退出 1。

### 2.3 clean 语义（`scripts/clean-build.sh`）

- `make clean BUILD=<dir>` 只删除解析后的该目录（默认 `build/linux`）；不存在则成功且不报错。
- 安全拒绝（退出 2）：空 BUILD；`/`；`$HOME`；仓库根；仓库根或 HOME 的祖先；常见系统目录（`/tmp`、`/var`、`/var/tmp`、`/home`、`/root`、`/usr`、`/etc`、`/mnt`、`/opt` 等）；仓库内非 `build/` 路径；`.buildlock`。允许仓库内 `build/**` 与仓库外自定义目录（如 `/var/tmp/lv-mps-*`）。
- 不触碰其他 BUILD 目录、源码、`.buildlock`。默认 `make clean` 不会删 `build/` 下其他 lane 的自定义子目录（只删 `build/linux`）。

### 2.4 T4 五项缺陷修正对照

| T4 缺陷 | 修正 | 验证 |
|---|---|---|
| P1 `lib-only` 等入口绕过锁；裸 `$(BUILD)/...` 目标绕过 | 所有 BUILD 入口经 `run`；真实规则仅内部区存在；裸原始/内部目标无规则拒绝 | `test-lock` 阶段2/3（lib-only 等 2497ms、clean 1819ms）；`v111-harness` bare artifact/internal goal 拒绝 |
| P1 `test-lock.sh` 用 `sh`（dash）调 bash 且 pipefail 失败 | 全部脚本 `#!/usr/bin/env bash`；Makefile `SHELL := /bin/bash`；test-lock 由 bash 运行；不再 `rm -rf .buildlock` | `make lock-test` 0；`scripts/test-lock.sh` 0 |
| P2 锁 owner 默认字面量 `$`；release 不校验 owner；PID 复用风险 | `owner=${USER:-id -un}`、`pid=$$`（真实持锁进程）；无跨进程 release；flock 自动释放；stale meta 仅锁空闲时清理 | status 显示数值 pid + owner；测试持锁期间 `kill -0` 校验；m0-verifier 以 `USER=m0v-probe-owner` 运行时可观察到 owner 记录 |
| P2 自定义 BUILD 的 clean 不可用/不删 | `clean-build.sh` 按 `$(BUILD)` 删除并加路径守卫；默认仅删 `build/linux` | `v111-harness` 自定义 clean 删除目标并保留 sibling；demo 后 clean 删除 `/var/tmp/lv-mps-m0-demo`；root/include 拒绝 |
| P2/P3 `check-doc.sh` 过时路径（旧规格/西里尔字符）；`run-tests.py` cwd 依赖；`check-ownership` 旧共享名单 | 重写 check-doc 对齐当前 v1.11 布局（必需文档、D13 版本、无待审块、提案登记、旧路径引用扫描）；`run-tests.py` 由脚本位置解析 ROOT；check-ownership 适配 L0 共享路径；新增 check-ascii 覆盖 Makefile/scripts/公共头/v111 源/harness | §6 实跑 |

### 2.5 其他脚本

- `scripts/check-ascii.sh`：拒绝非 ASCII/CRLF（Makefile、`scripts/*.sh|*.mk`、`include/lvmps/**/*.h`、`src/v111/**/*.c`、`tests/v111/harness/*.sh|*.c`）；文档/中文报告豁免。
- `scripts/check-doc.sh`：必需当前文档、D13 v1.11 标记、有效 D13 无 `PENDING REVIEW`、P-NNN 均在 register、Makefile/scripts 无旧归档路径。
- `scripts/check-ownership.sh`：信息性列出改动并标记 L0/lead 共享路径（`--strict` 可退出 1）；不声称能判定“谁改的”。
- `scripts/run-tests.py`：保留 legacy oracle（expected.json；仅旧 v1.2 回归，非 v1.11 证据），改为 ROOT 解析 + 子进程 cwd=ROOT。

## 3 tests/v111/harness

| 文件 | 作用 | 结果 |
|---|---|---|
| `contract_check.c` | 编译期 `_Static_assert`（错误码/三态/模式/句柄/ID/时间/digest/故障阶段/启动阶段/gate 位）+ 运行期检查 helper（名称、tri 格、ID、FNV-1a 向量、时间/到期边界与 boot gen、ABI 兼容、版本/运行时信息、diag 清空、机制表能力位含缺指针/短结构/版本不符） | 80 checks PASS |
| `check-headers.sh` | 19 个公共头逐一独立 C17 `-Werror` 编译；拒绝公共头中引号/内部 include | 19/19 PASS |
| `run-build-checks.sh` | 显式列表一致；独立 BUILD `v111-build` 仅 v111 对象；`v111-check`；legacy `lib-only` 27 对象且无 v111 对象；自定义 clean 精确；clean 拒绝仓库根/仓库内非 build；裸产物/内部目标拒绝 | 11 PASS |
| `README.md` | 复跑、边界、非机制证据声明 | — |

harness 明确不声称机制实现通过；不调用未实现机制符号；不提供假桩。

## 4 src/v111 骨架

- `src/v111/README.md` + 22 个模块/子模块 README（`abi/`、`fp/`、`boot/`、`cic/`、`host/`、`internal/`、`kernel/` 及 15 个 kernel 子模块）：职责、公共契约、归属 lane、写区/构建/无假桩/锁/证据规则。
- 唯一源文件：`src/v111/abi/contract.c`（纯 helper，L0 所有），无策略/业务/机制实现。
- 未实现模块保持未实现并在 README/本报告登记；未添加任何桩函数或静默降级。

## 5 契约与实现对接（给 A/F lane 与 V lane）

- 公共头路径/编译参数/库名见 §1、§2；独立探针可 `-Iinclude` 链接 `$(BUILD)/v111/liblvmps_v111.a`；当前仅含 contract helper，机制符号在 A/F lane 实现前会 undefined（预期）。
- 给 m0-verifier 的对接要点（已发送）：头清单/链接；锁 CLI 与入口；故障/装载/Stage-0 入口；gate 的版本绑定（`set_versions` 四个非零）、拒绝写故障事实、UNKNOWN 记事实、effect 需 disposal_ref+非零 disposal_version+DISPOSAL hook、失败原因映射见 `gate.h`。
- 独立验证写区（`tests/v111/independent/`、`audit/verification/v111/M0/`）未由本代理修改。

## 6 验证记录（WSL 实跑）

环境（2026-12-18 实跑）：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0（Ubuntu 11.4.0-1ubuntu1~22.04.3）；GNU Make 4.3；Python 3.10.12；git 2.34.1；flock=/usr/bin/flock；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；HEAD `e1f1a39dc7b5057e27a200eda804ed88c39ea408`（工作树未提交；本任务文件均为未跟踪/未暂存修改）。

| # | 命令（WSL，仓库根） | 退出码 | 关键结果 | 日志 |
|---:|---|---:|---|---|
| 1 | `make check-ascii` | 0 | `OK ascii: 30 files ...` | `/var/tmp/lv-mps-m0-evidence.log` |
| 2 | `make BUILD=/var/tmp/lv-mps-m0-check v111-check` | 0 | `[contract-check] PASS: 80 checks`；`[headers] PASS: 19 public headers ...` | 同上 |
| 3 | `make BUILD=/var/tmp/lv-mps-m0-alias v111` | 0 | 同上（`v111` 别名入口） | 同上 |
| 4 | `make BUILD=/var/tmp/lv-mps-m0-check v111-harness` | 0 | `[harness] PASS: 11 build-system checks passed` | 同上 |
| 5 | `make lock-test` | 0 | 互斥/owner-pid/status/check PASS；`make lib-only` 等待 2497ms；`make clean` 等待 1819ms | 同上 + `/var/tmp/lv-mps-m0-lock-test.log` |
| 6 | `make lock-check` | 0 | `[lock] free` | 同上 |
| 7 | `make -j8 BUILD=/var/tmp/lv-mps-m0-legacy2 test` | 0 | `PASS` 309、`ERROR` 0、`failures: 0`、`adversarial 48`；legacy v1.2 基线保留 | `/var/tmp/lv-mps-m0-legacy2.log` |
| 8 | `make BUILD=/var/tmp/lv-mps-m0-demo demo` | 0 | `C generation=1 result=7` / `Python generation=2 result=14` / `C generation=3 result=21` | `/var/tmp/lv-mps-m0-demo.log` |
| 9 | `make BUILD=/var/tmp/lv-mps-m0-demo clean` | 0 | `[clean] removing /var/tmp/lv-mps-m0-demo`；目录已删除 | 同上命令输出 |
| 10 | 裸产物目标 `make BUILD=/var/tmp/lv-mps-m0-raw /var/tmp/lv-mps-m0-raw/v111/liblvmps_v111.a` | 非 0（2） | 无规则拒绝；由 `v111-harness` 同项覆盖（证据脚本预期非零） | `v111-harness` 输出 |
| 11 | `make check-doc` | 0 | 必需文档/版本/无待审块/13 个提案登记/无旧路径引用均 OK | `/var/tmp/lv-mps-m0-checkdoc.log`、`/var/tmp/lv-mps-m0-final.log` |
| 12 | `make check-ownership` | 0 | 信息性：38 个改动路径中 18 个共享路径（含已有 docs/audit 改动及本任务 L0 文件）；报告提示确认 | 命令输出 |
| 13 | `make help` | 0 | 入口列表输出 | `/var/tmp/lv-mps-m0-final.log` |

**诚实说明**：首次整体证据脚本运行在 legacy 全量编译阶段被本代理工具的单次 120s 执行上限中断（输出 `Hangup`，非代码失败，且当时与 m0-verifier 共享构建锁多次等待）。随后单独复跑第 7 项通过（jobs=8）。第 8/9 项在更早一轮单独运行中通过；第 10 项由 harness 同项覆盖。第 2–6 项来自完整未中断的 evidence 运行。`audit/verification/v111/` 的独立验证结果不在本报告范围内。

### 6.1 报告落盘后的最终复跑（2026-12-18 13:54 +08:00，HEAD `e1f1a39`，工作树未提交）

在报告落盘、check-doc 修正自身旧路径误匹配后，运行 `.tmp/m0-final.sh`（完整日志 `/var/tmp/lv-mps-m0-final.log`）：
`check-ascii`、`check-doc`、`v111-check`、`v111-harness`、`lock-test`、`lock-check`、`help` 全部 **EXIT=0**（`FAILED=0`）；其中 `v111-check` 为 80 checks + 19 headers，`v111-harness` 为 11 checks，`lock-test` 中 `make lib-only` 等待 2617ms、`make clean` 等待 1810ms。`lock-check` 在 lock-test 后立即执行时因 m0-verifier 并发持锁显示 `held by pid unknown owner=unknown`（其探针未写 meta 或处于过渡），不影响锁机制；测试结束后锁正常释放。
Legacy 309 项与 demo 证据分别见上表第 7/8 行（不同 BUILD：`lv-mps-m0-legacy2`、`lv-mps-m0-demo`）。

## 7 未完成项与未覆盖范围（必须显式保留）

1. **机制实现未开始**：`lvmps_arena_*`、`lvmps_handle_*`、`lvmps_clock_*`、`lvmps_judge_*`、`lvmps_cell_core_*`、`lvmps_gate_*`、`lvmps_fault_*`、`lvmps_channel_*`、`lvmps_plugin_loader_*`、`lvmps_boot_*`、`lvmps_git_*`、机制表实例均未实现。M0 出口（可加载/门拒绝零效果/故障不可删/合成插件装载等）**尚未达到**，需 A/F lane 实现 + V lane 独立验证。
2. **Stage-0/git/自举**：仅契约与骨架规划；A1–A3、旧代保留、回滚、git 写入/段归档、候选禁止自证属 M6b/M6c。
3. **内核插件装载**：M0 契约含 load/unload/记录/清理；依赖拓扑激活、内核更新替换、内核授权管理属 M3/M6c；M0 拒绝 USER 角色。
4. **用户插件 ABI**：`plugin/` 为暂定；业务/元协议调用面、用户加载器、绑定/模式持久化属 M1/M3/M4；`checker/auth/disposal` 字段在对应里程碑冻结前可能调整。
5. **桥**：`bridge.h` 仅暂定形状；真实 CPython 桥、解释器生命周期、GIL/写回/引用/交接属 M7。
6. **CIC/类型/授权/约束/协议/依赖/效果/outbox/存储/恢复/宿主/跨进程**：仅目录与 README；无实现、无证据。
7. **A 层以外证据**：未执行 MPS-01–54；未做独立验证；未做性能/热路径可达图/隔离/断电/签名/GitHub Releases 证据。
8. **契约冻结**：公共头与构建契约待 lead 审核；`include/lvmps/` 冻结后变更须显式契约变更（版本/兼容声明/测试/证据/通知 lane）。
9. **未提交**：按规则无 commit/push；提交前需 lead 复核并形成 APR。

## 8 需 lead 审核/裁定的契约与风险

1. **锁 CLI 变更**：以 `run/status/check` 取代跨进程 `acquire/release`（flock 语义决定）；`make lock-test` 覆盖入口锁。若需保留旧 CLI，由 lead 决定是否加兼容包装。
2. **裸产物/内部目标拒绝**：防锁绕过；legacy 脚本/文档若直接调用 `make $(BUILD)/...` 需改走公开入口（当前 Makefile 内无此类调用）。
3. **门语义细节**：拒绝即写故障事实（日志满置未记录标志）；UNKNOWN 完成也写故障事实并释放预留；effect 必须 disposal_ref+非零 disposal_version+DISPOSAL hook；`set_versions` 要求 view/service/binding/task 代非零；票据表含 tombstone、`max_tickets` 满即失败关闭（M1 可演进持久效果账）。以上均为实现契约，若与 M1 设计冲突请先裁定。
4. **句柄**：派生级联失效、owner/mode 校验语义、表容量=`E_ARENA_FULL`；A lane 实现时若发现与资源/所有权模型冲突，先报契约变更。
5. **CellCore M0 仅受限**：非受限域/模式授予留 M4；M0 门只测试“受限域 + 非受限能力拒绝/受限能力允许”路径。
6. **故障日志**：M0 内存日志、证据 256B 拷贝、capacity/reserved；完整字段/耐久/外部上报留 M6a；容量满时拒绝仍生效但标记未记录——需确认这是否满足“故障事实存储失败须显式未完成”的 M0 口径。
7. **干净路径政策**：仓库内只允许 `build/**`，仓库外允许自定义目录（拒绝系统目录/HOME/祖先）；若需要 `clean BUILD=out/` 等路径，需扩白名单。
8. **暂定头**：`plugin/`、`bridge.h` 字段在 M1/M2/M4/M6a/M7 前不应视为冻结；已标注。
9. **外部杂项**：仓库根出现空文件 `9`（2026-12-18 13:35:39，非本次任务产物，疑似并行探针重定向残留）；不在本代理写区，未删除，建议 lead/verifier 清理。`docs/README.md`、`docs/proposals/{README,register}.md` 的既有修改非本代理所为。
10. **并行构建锁**：m0-verifier 以 `USER=m0v-probe-owner` 等参数运行 `_v111_harness`/`_clean`；锁工作正常（本代理测试多次观察到等待并最终通过）。若其测试直接创建 `.buildlock/meta`，属其独立探针行为，需 lead 核对不污染正式锁语义。

## 9 复跑命令

```sh
# 在 WSL Ubuntu 内，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；使用独立 ext4 BUILD
make check-ascii
make check-doc
make -j8 BUILD=/var/tmp/lv-mps-m0-legacy test    # 仅 legacy v1.2 回归，非 v1.11 证据
make BUILD=/var/tmp/lv-mps-m0-demo demo
make BUILD=/var/tmp/lv-mps-m0-demo clean
make BUILD=/var/tmp/lv-mps-m0-check v111-build
make BUILD=/var/tmp/lv-mps-m0-check v111-check
make BUILD=/var/tmp/lv-mps-m0-check v111-harness
make lock-check
make lock-test
```

## 10 交付清单

- 公共头：`include/lvmps/{common,abi,bridge,control}.h`、`include/lvmps/kernel/{fixed_point,judge,channel,cell,gate,fault,mechanism,plugin,image,git,boot}.h`、`include/lvmps/plugin/{plugin,checker,auth,disposal}.h`、`include/lvmps/README.md`。
- 过渡树：`src/v111/README.md`、`src/v111/abi/contract.c`、`src/v111/abi/README.md`、`src/v111/kernel/README.md`，以及 fp/boot/cic/host/internal 与 15 个 kernel 子模块共 22 个模块 README。
- 构建/脚本：`Makefile`；`scripts/{build-lock,clean-build,test-lock,check-ascii,check-doc,check-ownership}.sh`、`scripts/run-tests.py`、`scripts/README.md`。
- 自检：`tests/v111/harness/{contract_check.c,check-headers.sh,run-build-checks.sh,README.md}`。
- 报告：本文件。
