# lv-MPS 环境与基线复核（task-7 / T4）

| 项 | 内容 |
|---|---|
| 任务 | task-7（T4：WSL/构建/基线） |
| 执行者 | env-auditor（子代理） |
| 日期 | 2026-12-18 |
| 复核对象 | 当前提交 `e1f1a39dc7b5057e27a200eda804ed88c39ea408`（master）；WSL2 Ubuntu 22.04.5 LTS |
| 写区 | 仅本报告与 `audit/implementation/v111-env-baseline-*.log`；未修改源码、构建脚本、Makefile、生效文档；未提交、未推送 |
| 状态 | 复核完成；通过/失败事实见 §0；本报告只作环境与基线证据，**不是** D13 v1.11/MPS 通过证据 |

> **方向对齐（2026-12-18 所有者最新方向）**：除 `external/level-cic-kernel` 外，lv-MPS 的代码/设计/前端/适配/测试可在“更优”前提下重写；CIC 内核不得修改，需要改动/新接口时整理成文档提案；先完成“机制内核（固定点 + 最小核心机制）”，其余能力按内核插件/插件实现；当前阶段只做审计/架构/验证规划并写报告。本报告据此把“环境与构建事实”“机制内核/内核插件边界及构建要求”“CIC 外部边界与提案点”列为主要输出；**不把当前 Makefile、构建锁、脚本与 309 项旧测试当作目标架构或 v1.11 验收依据**。

---

## 0. 结论摘要

### 0.1 通过事实（均已实跑）

1. **环境预检通过**：WSL2 Ubuntu 22.04.5，Linux 6.18.33.2-microsoft-standard-WSL2，GCC 11.4.0，CPython 3.10.12，`python3-config --embed` 可用并通过最小嵌入探针；GNU Make 4.3、git 2.34.1、GNU ar 2.38；12 核、7.6 GiB。
2. **当前提交独立构建通过**：在全新目录 `/var/tmp/lv-mps-audit-env-PYRezd` 执行 `make -j8 BUILD=... lib-only`，退出 0，5 s，生成 27 个成员的 `liblvmps.a`，SHA-256 = `6b531f6b514102371ac1bc4972aa12789e094a4245e6e39cccb2888e0014fb88`。
3. **全量现有测试通过**：`make -j8 BUILD=... test` 退出 0，148 s；**27 单元 + 234 负例 + 48 对抗 = 309 项，PASS 309，ERROR 0，failures: 0**。同目录增量重跑（不重编译）退出 0，35 s，仍为 27/234/48、failures: 0。
4. **示例通过**：`make BUILD=... demo` 退出 0，输出 C 第 1 代 7、Python 第 2 代 14、C 第 3 代 21；再次运行 `run_ledger` 结果一致。
5. **独立探针通过**：`audit/verification/value_contract.c` 与 `outbox_crash.c` 以当前库重新编译运行均退出 0；outbox 探针输出“崩溃于外发后、只观察到一个字节、不重放、冲突回执被拒”。
6. **库级可复现**：三个独立构建目录（B1、B2、B3）得到的 `liblvmps.a` SHA-256 完全一致；27 个 `.o` 的聚合哈希一致；`ledger.so`、`run_ledger` 在 B1/B2 间哈希一致；源码无 `__DATE__` / `__TIME__` / `__TIMESTAMP__`；B1 库哈希与 `audit/verification/wsl-baseline.md` 记录的 12/13 库哈希一致。
7. **CIC 外部在 Linux 上基本可构建**：只读复制到 `/var/tmp/lv-mps-cic-par-nYwEUU` 后，按 CIC 自身编译参数与测试清单（仅改为 8 并行）运行：**131/132 通过，1 项编译失败**；失败项 `test_obj_locate_scale_class.c` 加 `-D_POSIX_C_SOURCE=200809L` 后编译并运行通过（14/14）。external 内容未变。
8. **Windows/WSL 边界清晰**：仓库位于 `/mnt/c`（9p），构建输出在 `/var/tmp`（ext4）；Windows 侧旧 `build/` 是 MSYS2 COFF/PE 产物，未作为 Linux 证据；WSL 构建/测试未改动源码（375 个源/脚本/配置指纹前后一致）。

### 0.2 失败/不满足事实

1. **构建锁不变量 I1 被违反**：`make lib-only` 不获取锁。外部持锁期间，`make test` 正确等待（5 s 超时退出 124，建 0 个文件）；但 `make lib-only` 6 s 内直接构建成功，且锁仍由原持有者持有。
2. **`scripts/test-lock.sh` 在当前 Ubuntu 上失败**：退出 1；它对 `build-lock.sh` 使用 `sh` 调用，而 `/bin/sh` 是 dash，第 6 行 `set -uo pipefail` 报 “Illegal option -o pipefail”；互斥测试判据给出 “FAIL: B 在 A 释放前就拿到了锁”。
3. **`make clean` 不支持自定义 `BUILD`**：`make BUILD=/var/tmp/... clean` 退出 2（Makefile:106 的 `test "$(BUILD)" = build/linux` 失败），自定义构建目录无法用 `clean` 清理。
4. **`scripts/build-lock.sh acquire` 不传调用方 PID 时失效**：用法行未要求传 PID；不传时锁文件记录的是字面量 `$`，脚本退出后锁立刻被视为 stale，下一个 acquire 直接接管。
5. **`scripts/check-doc.sh` 已过期且失败**：退出 2；仍检查已归档的 `docs/spec/LV-MPS-ENG-SPEC-001.md`（MISS）；编号唯一性统计为 0，因第 14 行 `grep -rhо` 混入西里尔字母 `о`；随后因缺文件中止。该脚本未接入 Makefile。
6. **CIC external 在 Linux 上不能“零改动全绿”**：`test_obj_locate_scale_class.c:68` 在严格 `-std=c11`（无 POSIX 特性宏）下 `CLOCK_MONOTONIC` 未声明，编译失败；需构建侧补 `-D_POSIX_C_SOURCE=200809L`（或 CIC 侧给该测试加特性宏）。完整 132 项在加宏后的整套重跑尚未执行（仅单独补跑失败项）。
7. **CIC 串行官方运行器未跑完**：`make check` 串行构建 49/132 后停止（受并发负载影响约 13 分钟；stdout 块缓冲未读出逐项结果）；全量结果由等价的 8 并行镜像运行给出（口径见 §6）。

### 0.3 重要边界

- 当前 309 项测试只覆盖早期“受信值转换协议”切片；**outbox 没有专门单测**（仅 `outbox_crash.c` 探针）；它们不构成 D13 v1.11/MPS-01–54 证据。
- WSL 无 `lean` / `lake` / `nvcc` / `clang` / CUDA；本轮可验证 C + Python，Lean/CUDA 不可验证（与 T3 架构方案 C/Python 范围一致，但须在计划中显式声明环境限制）。
- WSL 中 `git status` 读取 CIC external 会显示 190 个文件 “modified”（CRLF vs 索引 LF）；Windows git 因系统级 `core.autocrlf=true` 显示 clean。**不得在 WSL 对 external 做 git add/commit/reset/clean**；本审计只读复制。

---

## 1. 提交、工作树与环境

### 1.1 仓库状态

| 项 | 实测 |
|---|---|
| HEAD | `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，2026-12-18 12:28:36 +0800，`docs(spec): P-012 ...` |
| 分支 | `master`；工作树复核开始时 clean |
| 最近代码提交 | `6f42b230f3480ec30d1622d8e7dddda1612c9589`，2026-12-16 02:28:51 +0800，`feat(runtime): WSL/Linux 原生实现与任务级插件运行时第一阶段` |
| HEAD 与代码提交关系 | 其后 22 个提交；`git diff --name-only 6f42b23..HEAD` 共 48 个路径，其中 `src/ tests/ examples/ Makefile scripts/` 变更数为 **0**（仅文档/提案/AGENTS/README/归档） |
| outbox 源码 | 位于 `src/runtime/outbox.c`，最后一次由 6f42b23 修改，SHA-256 `6d6add29b0764bb6b8dc33cf2f98e40485943c0478a2f885c5d9b7f7378c8735` |
| 源指纹 | Makefile/scripts/src/tests/examples 共 375 个文件；复核前后聚合 SHA-256 均为 `08ead88023bea9eb92d7147f63706c4b565373e001a73a6c80b9b81078374570` |
| 复核后 git status | 仅新增 `audit/implementation/` 下本任务日志/报告与其他代理的 `v111-*.md`；无已跟踪文件改动 |

### 1.2 WSL 环境（实测）

| 项 | 值 |
|---|---|
| 发行版/内核 | Ubuntu 22.04.5 LTS；Linux 6.18.33.2-microsoft-standard-WSL2 x86_64；WSL2 |
| 用户 | root（uid 0）；仓库文件在 9p 上显示 777；脚本文件为 LF |
| 编译器 | gcc / cc：Ubuntu 11.4.0-1ubuntu1~22.04.3；`-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L` |
| Python | CPython 3.10.12；`python3-config --includes` = `-I/usr/include/python3.10`；`--embed --ldflags` 含 `-lpython3.10 -lcrypt -ldl -lm`；最小 `Python.h` 嵌入探针编译运行通过 |
| 构建/工具 | GNU Make 4.3；GNU ar 2.38；git 2.34.1；bash 5.1.16；/bin/sh -> dash；gdb 12.1、valgrind 3.18.1、strace 5.16、cmake 3.22.1、ninja 1.10.1 可用 |
| 缺少工具链 | lean、lake、nvcc、clang、CUDA 均 NOT_FOUND（/usr/local/cuda* 不存在） |
| 机器 | 12 逻辑核，7.6 GiB；复核期间存在其他代理的构建负载（load average 一度约 20），故耗时只作观测值 |
| 系统挂载 | 仓库 `/mnt/c` 为 9p；`/var/tmp` 为 ext4（独立构建目录） |
| 警告 | 每次 `wsl.exe` 调用 stderr 出现 WSL “localhost 代理未镜像到 NAT” 警告（环境性，未影响命令；日志中已抑制）；WSL 启动时 Ubuntu 原为 Stopped 状态 |

> 工具链口径：本次 C17 + CPython 3.10.12 嵌入的构建/测试链路已实跑；Lean/CUDA 插件链路在本环境不可验证，需在后续里程碑先补工具链或显式列为未覆盖。

---

## 2. 当前提交构建、测试、示例

所有命令在仓库根 `/mnt/c/Users/xingg/Desktop/lv-MPS` 执行，构建目录为新建的 `/var/tmp/lv-mps-audit-env-PYRezd`（B1）；源码只读。

| 步骤 | 精确命令 | 退出码 | 关键输出 | 日志 |
|---|---|---|---|---|
| 静态库 | `make -j8 BUILD=$B1 lib-only` | 0 | 27 个源编译并 `ar rcs`；5 s；`[ok] .../liblvmps.a`；库哈希 `6b531f6b...`，大小 1,848,410，27 成员 | `v111-env-baseline-build.log` |
| 全量测试（首跑） | `make -j8 BUILD=$B1 test` | 0 | 编译 309 个测试二进制（含 `ledger.so`），运行 `python3 scripts/run-tests.py $B1 test`；148 s；`unit 27`、`negative 234`、`adversarial 48`、`failures: 0` | `v111-env-baseline-test.log` |
| 全量测试（重跑） | `make -j8 BUILD=$B1 test` | 0 | 不重编译，35 s；同上 27/234/48、failures: 0；309 条 PASS | `v111-env-baseline-test-rerun.log` |
| 示例 | `make BUILD=$B1 demo` | 0 | `C generation=1 result=7` / `Python generation=2 result=14` / `C generation=3 result=21`；重跑一致 | `v111-env-baseline-demo.log` |
| 独立探针 | 见 §2.2 | 0 / 0 | `value_contract` 与 `outbox_crash` 均 PASS | `v111-env-baseline-probes.log` |

### 2.1 测试口径与数量

- 测试清单来自 `tests/unit/*.c`（27）、`tests/negative/neg_*.c`（234）、`tests/adversarial/adv_*.c`（48）；`tests/negative/expected.json` 恰有 234 个键，`run-tests.py` 会校验键集合与负例源文件集合完全一致。
- 负例判定：进程正常退出且退出码为 1、合并输出与 `expected.json` 文本**逐字相等**且非空；超时、OSError、信号退出均记为 ERROR。正例/对抗仅以退出码 0 为通过。
- 首跑与重跑均 **309 PASS / 0 ERROR / failures: 0**；B1 下生成 309 个可执行测试二进制。
- **局限**：`expected.json` 由实现侧生成，不是异源 oracle；309 项是旧切片测试，不覆盖 D13 v1.11；**无 outbox 专门单测**（`tests/` 下无 outbox 测试文件）。`audit/verification/outbox_crash.c` 是独立探针，但只覆盖“发送后、回执前进程退出”一个切面。

### 2.2 独立探针与增量行为

~~~sh
gcc -std=c17 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -Isrc \
    audit/verification/value_contract.c $B1/liblvmps.a -pthread \
    $(python3-config --embed --ldflags) -o $B1/value_contract_probe
$B1/value_contract_probe   # PASS: independent consumer: authority, isolation, rejection, rollback
gcc ... audit/verification/outbox_crash.c ... -o $B1/outbox_crash_probe
$B1/outbox_crash_probe <新空目录>
# PASS: crash after external send; one byte observed, no replay, receipt conflict refused
~~~

- 两次编译退出 0、两次运行退出 0。
- 无改动增量：再次 `make -j2 BUILD=$B1 lib-only` 退出 0，`liblvmps.a` 的 mtime 前后一致（未重编），仅打印 `[ok]`。

---

## 3. 可复现性

### 3.1 独立构建对比

| 产物 | B1 `/var/tmp/lv-mps-audit-env-PYRezd` | B2 `/var/tmp/lv-mps-audit-env-6AzCFq` | B3 `/var/tmp/lv-mps-audit-env-RSYgnA` | 结论 |
|---|---|---|---|---|
| `liblvmps.a` SHA-256 | `6b531f6b514102371ac1bc4972aa12789e094a4245e6e39cccb2888e0014fb88` | 同左 | 同左（在持锁期间直接 `lib-only` 构建） | 一致 |
| 27 个 `.o` 聚合哈希 | `bd86e5bf7bb9feefdcd1ab3c95487539773006c1edbd08d9da9d291a82829a00` | 同左 | — | 一致 |
| `ar p liblvmps.a` 串联哈希 | `523dc31bd8179bafa702394b714a830945e5e393d8158d3ef98dcb7045bb3dee` | 同左 | — | 一致 |
| `ledger.so` SHA-256 | `ceb7baf4a79269e426b8636edcc5198a3ad358f2cfb9c82b10e8da9c148e08d0` | 同左 | — | 一致 |
| `run_ledger` SHA-256 | `78a818e219e6694bb6f172a56ccec72dc6b56b62550d005ea3a421e9a1d990b1` | 同左 | — | 一致 |

- 与 `audit/verification/wsl-baseline.md` “外发增量复验”记录的库 SHA-256（`6b531f6b...`）一致；B2 构建期间存在其他负载，耗时 14 s（B1 为 5 s），不影响哈希。
- 未使用 `__DATE__` / `__TIME__` / `__TIMESTAMP__`；GNU `ar` 默认确定性归档。结论：**同一输入、同一工具链、不同构建目录下静态库、示例共享库与示例可执行文件可复现**。
- B1 为 `-j8`、B3 为 `-j2`，归档成员顺序仍一致（`LIB_OBJ` 由 wildcard 排序生成）。

### 3.2 可复现性边界

- **测试二进制路径依赖**：`Makefile` 用 `-DLV_LEDGER_SO='"$(abspath $(BUILD)/ledger.so)"'` 等把构建绝对路径嵌入 `test_runtime` / `test_protocols` / `test_cold_start`；实测这些二进制含 `/var/tmp/lv-mps-audit-env-PYRezd/ledger.so` 字符串，换构建目录必须重编测试（`make test` 会因目标依赖重新链接）。这对“构建产物可复现”是路径相关例外；目标架构应改为运行期通过插件目录/清单解析，而不是编译期绝对路径。
- 旧 `build/` 为 Windows 产物（见 §7），不能与 Linux 结果互比；B1/B2/B3 均为全新 Linux 构建目录。
- 未测试：干净 clone/独立 worktree 上重建（当前源码树无未跟踪源码依赖，测试读取 `tests/fixtures` 与 `examples/`）；未测试不同 GCC/glibc 版本间的 bit 级复现；未测试 ASan/UBSan 或 valgrind。

---

## 4. 构建锁与并发

设计意图（Makefile 注释与 I1）：**任何触碰 `build/`（`BUILD`）的入口都必须先取锁**，锁位于仓库根 `.buildlock`（在 `build/` 外，避免 `clean` 删除）；实现为 `mkdir` 原子目录锁 + pid 文件 + stale 检测。

### 4.1 实测

| 场景 | 结果 | 证据 |
|---|---|---|
| 初始状态/空闲 | `make lock-check` 输出 `[lock] free`，退出 0 | lock 日志 |
| 持锁时 `make test` | `timeout 5 make -s BUILD=$B3 test` 退出 **124**（5 s 超时），输出 `[lock] waiting`；B3 下 0 个文件；锁仍由持有者 PID 持有 | lock 日志 §6 |
| 持锁时直接 `make lib-only` | **不等待**，6 s 内构建成功（退出 0），生成库哈希 `6b531f6b...`；锁仍由原持有者持有 | lock 日志 §7 |
| `scripts/test-lock.sh` | **退出 1**；4 次 `set: Illegal option -o pipefail`；`[lock-test] FAIL`；A end 晚于 B start | lock 日志 §2 |
| 手动 `bash scripts/build-lock.sh acquire`（不传 PID） | 锁文件写 `$`；立即 `lock-check` 显示 `held by pid $`；下一次 acquire 报 `stale lock (bad owner '$')` 并接管 | lock 日志 §8 |
| 自定义 `BUILD` 的 clean | `make BUILD=$B3 clean` 退出 2（Makefile:106 的 `test` 失败），B3 保留，随后 `lock-check` 为 free（trap 生效） | lock 日志 §5 |
| 默认 `make test` / `demo` / `all` / `clean` | 这些目标第一行先取锁，并对 EXIT 设 trap；`all`、`clean` 另含 INT TERM，`test`、`demo` 仅 EXIT | Makefile 逐行审阅 |

### 4.2 锁问题清单（按影响排序）

1. **P1：`lib-only` 绕过 I1**。`all` 取锁后递归调用 `lib-only`，但直接 `make lib-only`（README 与实施记录都鼓励直接构建库）或直接调用任意 `$(BUILD)/...` 目标不取锁。多写者并发时，库/对象与 `ar` 归档可被同时改写；这是 I1 的实际反例。
2. **P1：`scripts/test-lock.sh` 以 `sh` 调 bash 脚本**。`build-lock.sh` 第一行是 bash shebang，但 test-lock 用 `sh scripts/build-lock.sh`；Ubuntu 的 `/bin/sh` 是 dash，不支持 `set -o pipefail`，锁脚本在 acquire/release 处直接失败，导致测试既不能证明互斥，还产生 4 条报错。Makefile 自身用 `bash scripts/build-lock.sh`，所以正常构建路径的锁是生效的（test 等待、lock-check 正常）——**机制可用，测试脚本坏**。
3. **P2：锁 owner 默认值错误 + 用法未说明**。`OWNER_PID="${2:-$}"` 在 bash 中不传 `$2` 时取到字面量 `$`（不是脚本 PID，更不是调用方 PID）；文档头只写 `acquire|release|status`。结果：不传 PID 的 acquire 立即失效；stale 检测将其当坏 owner 接管。
4. **P2：`release` 不校验 owner**，任何进程执行 release 都会 `rm -rf .buildlock`；`test-lock.sh` 第 9 行更直接 `rm -rf .buildlock`，若与真实构建并发会破坏互斥。另 `kill -0` 只查 PID 存活，存在 PID 复用窗口。
5. **P2：自定义 BUILD 的 clean 不可用**。`clean` 仅在 `BUILD=build/linux` 时执行 `rm -rf build/linux`；README 推荐 `BUILD=/var/tmp/lv-mps-local` 却未说明清理需手工，`make clean` 在自定义目录下退出 2 且不清理。
6. **P3：trap 覆盖不一致**。`test` / `demo` 仅 `EXIT`；SIGINT 通常仍会触发 bash EXIT trap，但 SIGTERM/强杀不保证；stale 检测可兜底（存在 PID 复用风险）。`all` / `clean` 含 `INT TERM`。
7. **P3：锁粒度**。锁在仓库根、不区分 `BUILD`：不同构建目录也全局串行（利于避免并发写源码树，但牺牲并行）；`LOCK_SECS=180` 为等待超时，不是租约。
8. **P3：路径假设**。锁目录位置由 `scripts/build-lock.sh` 的脚本位置推导（`ROOT="$(cd "$(dirname "$0")/.." && pwd)"`）；复制脚本或从其他目录执行会操作错误位置。

### 4.3 建议（重写时直接采纳，不做补丁式修补也可）

- 由**单一构建驱动**负责锁：所有入口（含库、单测、demo、clean、插件构建、CIC 构建）都经同一 acquire；或把锁入口下移到 `$(LIB)` / 每个产物规则。禁止裸 `make lib-only` / 裸目标绕过。
- 使用 `flock`（Linux-only 正合适）或带 owner 校验的锁；release 仅允许 owner；stale 处理记录证据；测试脚手架用 `bash` 或直接 `flock` 自测，避免 `rm -rf` 抢锁。
- 每个 `BUILD` 至少支持 `clean`；或锁按 `BUILD` 分区 + 源码只读检查。
- 目标架构的构建驱动应显式列出“源码只读/产物写区/临时区”，并与 WSL 的 ext4 构建目录配合。

---

## 5. 脚本与路径假设

| 脚本/文件 | 实测 | 问题与建议 |
|---|---|---|
| `scripts/check-ascii.sh` | 退出 0，`OK ascii: .../Makefile` | 只查 Makefile；当前 Makefile 为纯 ASCII/LF，可保留；目标构建脚本若含中文注释需扩展或明确不适用 |
| `scripts/check-ownership.sh` | 退出 0；报告 “改动 14 个文件”（含本任务日志与其他代理报告） | 仅信息性：用 `git status --porcelain` 的 `$2` 解析，遇重命名/空格路径不可靠；无法判定真正越界；共享文件名单需随目标架构更新 |
| `scripts/check-doc.sh` | **退出 2**；MISS `docs/spec/LV-MPS-ENG-SPEC-001.md`；唯一编号 0；随后 grep 缺文件报错 | 仍按旧布局检查已归档规格；第 14 行 `grep -rhо` 的西里尔 `о` 使编号统计恒为 0；未接入 make。重写文档校验或删除/归档该脚本 |
| `scripts/run-tests.py` | 从仓库根正常；从 `/tmp` 运行退出 1，`FileNotFoundError: 'tests/negative/expected.json'` | 强依赖当前工作目录为仓库根；目标测试运行器应接受显式根路径/清单，或以脚本位置解析；另其 oracle 为实现侧 expected.json |
| `Makefile` `clean` | 自定义 `BUILD` 退出 2；B3 保留；锁随后释放 | 见 §4.2；README 未提该限制 |
| `Makefile` 源码发现 | `LIB_SRC := $(wildcard src/*.c) $(wildcard src/*/*.c)` | 仅两层；目标若增加更深目录或按插件分目录，需显式清单/新构建系统 |
| `Makefile` `demo` | 依赖 `$(BUILD)/ledger.so` 与 `examples/run_ledger.c`；用 `$(abspath ...)` | 仅在仓库根可跑；目标架构应改为构建产物+清单驱动，不把示例路径写死 |
| 测试临时目录 | 多处硬编码 `/tmp/`（`test_cold_start`、`test_store_fs`、`neg_storefs_*`） | 在 WSL 中 `/tmp` 位于 ext4，行为正常；若把 `/tmp` 指到 drvfs 或 Windows，文件语义/性能/权限会变；新测试应使用可配置 `TMPDIR` 并在 Linux 原生 fs 上运行 |
| `README.md` 运行说明 | `make -j8 test`、`make demo`、`BUILD=/var/tmp/lv-mps-local` | 与 Makefile 基本一致；缺 clean 限制、缺锁并发行为、缺 CIC 外部构建；旧“阶段实现”声明正确，但应在新架构落地后更新 |
| `Makefile` 工具变量 | `CC := cc`、`PY_CONFIG ?= python3-config`、`SHELL := sh` | 命令行 `CC=...` 可覆盖；环境变量因 `:=` 不自动生效；`SHELL := sh` 只影响 Makefile 自带 shell，但 `test-lock.sh` 误用 `sh` 暴露了 dash 兼容性风险；新脚本统一 bash 或 POSIX 严格检查 |

---

## 6. CIC external 在 Linux 的构建与基线

### 6.1 外部仓库事实

| 项 | 值 |
|---|---|
| 路径/性质 | `external/level-cic-kernel`；独立嵌套 git 仓库，HEAD `3f81a322b1881086e651fc4f9873e602d112b9a3`（`docs: 更正...`）；被本仓库 `.gitignore` 忽略（`external/`）；本仓库 `git ls-files external` = 0 |
| 规模 | `src` 20 个 .c、24 个 .h；`tests` 132 个 .c；`tools/run_all_c.py` 为唯一构建/运行器；Makefile 仅薄封装 |
| 平台性 | 源/测试中未发现 `_WIN32` / `windows.h` / `__declspec` / `#pragma comment` / MSVC 依赖；但工作树为 **CRLF**（Windows 检出） |
| 既有 build | `external/level-cic-kernel/build/` 有 135 个 `.exe`（Windows PE）与 `BENCH-RESULTS.md`；属既有 Windows 产物，未作为 Linux 证据 |
| 与本项目构建关系 | 本仓库 Makefile/源码未引用 CIC 构建；`src` 只有注释中的 LZ2 常量对齐；CIC 与 lv-MPS 尚未集成，CIC 前端/适配层在 lv-MPS 侧尚未出现 |

### 6.2 只读/临时输出实测

- 将 `src tests tools Makefile README.md` 复制到 `/var/tmp/lv-mps-cic-par-nYwEUU`（不复制旧 `build/`），复制前后内容聚合哈希一致：`ef1ea4481d6f0840b7587be662d7c0f635d329cd8e9892e18b36b7403966914f`；external 目录内容哈希前后一致、Windows git status clean。
- **官方串行路径**：`make -C <temp> check`（即 `python3 tools/run_all_c.py`）于 12:40:49 启动；受串行编译与多代理负载影响，至 12:53:44 已产出 49/132 个测试二进制，未等完即停止；stdout 块缓冲未读出逐项结果（日志保留启动与 Hangup）。
- **全量等价并行路径**：同一编译参数（`gcc -std=c11 -O2 -pedantic -Wall -Wextra -Isrc -Itests -DLZ2_TEST_BUILD`）、同一源码/测试清单、同一可执行运行与退出码判定，仅以 8 并发调度（脚本在 temp 内，不改 external）；12:48:21–12:53:31，309.3 s：
  - **131 passed / 1 failed (of 132)**；
  - 失败：`test_obj_locate_scale_class.c` 编译错误 — `tests/test_obj_locate_scale_class.c:68:25: error: 'CLOCK_MONOTONIC' undeclared`（另有 `clock_gettime` 隐式声明警告）；退出码 1；
  - 用官方原命令可复现编译失败（退出 1）；补 `-D_POSIX_C_SOURCE=200809L` 后编译退出 0、运行退出 0、输出 `PASS 14/14`。
- 132 项中有 7 项以退出码 0 结束但输出无 `PASS` 行（`probe_constants_cfg`、`test_a13_case_conv`、`test_cic_positivity`、`test_construct_residual`、`test_indexed`、`test_x19`、`test_x79`）；官方运行器按退出码 0 计通过并打印 `(no PASS line)`，此处沿用该口径并披露。
- 结论：**CIC 内核在 Linux 上可编译并运行绝大多数准则；当前唯一阻塞是测试代码的 POSIX 特性宏/构建参数，而不是 CIC 内核源错误**。加宏后整套 132 项未重跑，属未覆盖。

### 6.3 给所有者的 CIC 需求/提案点（不修改 external）

1. **构建标志**：请 CIC 在 `tools/run_all_c.py` 的 `CFLAGS` 增加 `-D_POSIX_C_SOURCE=200809L`（或给 `test_obj_locate_scale_class.c` 等使用 `clock_gettime` 的测试加特性宏/条件编译）；否则该准则在 glibc/Linux 严格 C11 下不可编译。这是本轮唯一必需的 CIC 侧改动请求。
2. **换行/分发**：CIC 工作树为 CRLF。建议 CIC 仓库增加 `.gitattributes`（或发布 LF 源码包），避免 Linux 构建/打补丁/diff 噪声；在 CIC 侧改前，lv-MPS 构建应复制到临时目录并从副本构建（或复制时转 LF），**不得在 WSL 对 external 执行 git 写操作或就地改文件**。
3. **版本与内容固定**：lv-MPS 侧记录 CIC 提交 `3f81a32` + 内容哈希 `ef1ea448...`（或后续固定值）作为程序映像/构建输入；本轮不需要 CIC 新 API（本次仅做构建/基线，未做接口适配），若后续类型/CIC 适配需要新接口，按所有者要求另出提案。
4. **CI 性能**：CIC 官方串行全量在本机负载下预计 >20 分钟（132 × 约 12 s 编译）；lv-MPS CI 可使用“并行调度 + 同一 flags/清单”的包装器，或预编译公共对象再链接（需 CIC 同意并保持语义），并保留官方串行路径作定期校验。

---

## 7. Windows 与 WSL 边界

### 7.1 事实

| 项 | Windows 侧 | WSL 侧 |
|---|---|---|
| 仓库访问 | `C:\Users\xingg\Desktop\lv-MPS` | `/mnt/c/Users/xingg/Desktop/lv-MPS`（9p） |
| 构建产物 | 既有 `build/`：307 个文件，其中 306 个 `.exe`；`build/kernel/arena.o` 为 Intel amd64 **COFF**，`build/test_arena.exe` 为 **PE32+**；`build/liblvmps.a` 为 COFF 成员 ar 归档；**无 `build/linux`** | B1/B2/B3 全新 ext4 目录；ELF 产物；source 在 9p 只读参与编译 |
| 工具 | 有 MSYS2 `gcc`、`python3-config`、`ar`；PATH 中无 `make`；系统 git `core.autocrlf=true` | 有 gcc/cc/make/python3-config/ar/git 等；无 `core.autocrlf`；`/bin/sh` 为 dash |
| 主仓库状态 | clean（复核开始前） | clean（复核开始前） |
| CIC external | `git status` = 0 条（clean）；文件实际为 CRLF | `git status` = 190 条 M（全部为 CRLF 对 LF 索引的行尾差异；`git diff --stat` 显示 190 files、77360 插入/77360 删除、内容成对相同）；内容哈希不变 |
| 构建/测试 | 未用 Windows 结果做 Linux 验收；旧 `build/` 不可用于 Linux | 本报告全部构建/测试/探针结果均来自 WSL Ubuntu |

### 7.2 结论与纪律

1. **验收只在 WSL Linux**：旧 `build/` 的 COFF/PE 产物是历史 Windows 产物（被 gitignore），不能作为 Linux 构建/测试证据；Windows 侧无 make 且 MSYS2 工具链与 Linux ABI 不同。本报告未在 Windows 运行 `make`。
2. **跨 OS 行尾是真实边界**：CIC external 在 WSL 显示全部 modified 并非内容改动，而是 CRLF/autocrlf 差异；同一现象也可能出现在未来从 Windows 检出的文件中。纪律：**不在 WSL 对 external 或任何 CRLF 工作树做 git add/commit/reset/clean**；不把 WSL 的 `git status` 当作 external 被篡改的证据；以 Windows git 或内容哈希为准。
3. **构建目录与源码目录分离**：源码在 9p、构建在 ext4 可行且已验证；不要在 `/mnt/c` 内做高并发构建/测试（9p 性能、权限、执行位与 inode 语义不同），也不要把测试临时目录指到 Windows 盘。所有构建脚本应显式接受独立 `BUILD` 与临时目录，并拒绝把源码树当产物区。
4. **工具调用的 harness 边界**：从 PowerShell 直接内联 `wsl.exe ... bash -lc '...$VAR...'` 时观察到变量/反引号被外层提前展开/改写；本审计改用“脚本文件写入 Windows 临时目录 + `wsl.exe bash <script>`”执行，避免引号/变量歧义（脚本位于 `C:\Users\xingg\AppData\Local\Temp\lv-mps-audit\`，非仓库写区）。另：带 `2>$null` 的后台 pwsh 任务，包装器即使内部命令退出 0 也可能显示 exit code 1（已用 `wsl.exe bash -c 'exit 0'` 复现）；本报告退出码一律取 WSL 脚本/日志内记录的实际值。后续自动化建议用脚本文件 + 记录 `$?`，不要依赖后台包装器退出码。
5. **WSL 环境限制**：无 Lean/CUDA 工具链；若 M8/后续要验证 Lean/CUDA，需要先准备工具链并固定版本；本环境只对 C17 + CPython 3.10.12 嵌入负责。Windows 侧虽有 `elan/lean` 与 `external/bench-lean` 的 `.olean`，但不是 WSL Linux 验证环境，不能替代。
6. **WSL 警告**：每次 `wsl.exe` 的 localhost 代理警告为环境配置提示，不影响命令；已在日志中抑制，不视为失败。

---

## 8. 基线文档一致性

1. **`audit/implementation/progress-20261213.md` 的停点已被后续基线超越**：progress（mtime 12/13 12:34）称“最后增量仅编译，尚未运行”，outbox 增量后未重链 309 项；而 `audit/verification/wsl-baseline.md`（mtime 12/13 12:38）记录“外发增量复验”已重建并跑出 27/234/48、失败 0、库哈希 `6b531f6b...`，并跑通 `outbox_crash.c`。本次当前 HEAD 的全新构建得到同一库哈希、309 项 0 失败、两个探针（含 `outbox_crash`）通过。**判定：progress 的停点描述已过期；当前工作树/提交的实际内容与 wsl-baseline 的外发增量结论一致，无功能失败证据**。但 progress 与 baseline 均为实现方材料，不构成独立验收。
2. **旧基线 7bfddfb 的构建失败已被当前代码解决**：wsl-baseline 记录基准提交 `7bfddfb` 的 `store_fs.c` 含 Windows 专用头、`python_bridge.c` 用本机 Python 不提供的整数原生字节接口，两个翻译单元 `-fsyntax-only` 返回 1；当前 HEAD 完整 `lib-only` / `test` / `demo` 成功（含 `store_fs.c`、`python_bridge.c`），说明该两项已修复。旧结论不应继续作为当前阻塞引用。
3. **旧 309 项不是 v1.11 证据**：`AGENTS.md` §3/§8 与 `README.md` 均声明当前是早期受信值转换阶段；`wsl-baseline.md` 的索引仅 MPS-01–27（v1.2 目标，且“待复核”）；v1.11 有 MPS-01–54。当前 `tests/` 未覆盖 v1.11 的机制内核/内核插件边界、CIC 类型、自举、模式、故障事实等；不能以 309 项通过宣称任何 MPS 通过。
4. **文档/脚本残留**：`audit/verification/wsl-baseline.md` 仍引用旧 `7bfddfb` 与旧 `docs/spec/LV-MPS-ENG-SPEC-001.md`（已归档到 `archive/pre-d13-design/`）；`scripts/check-doc.sh` 仍检查旧路径（§5）。重写阶段应同步更新或明确“历史文档仅追溯”，避免新代理误用旧基线。
5. **`docs/spec/README.md` 指向 archive**，但 `scripts/check-doc.sh` 未同步；`audit/implementation/` 下新旧报告并存（progress、regression 日志、本报告及并行代理的 v111 方案），lead 汇总时需区分“历史实现记录”与“v1.11 规划/环境事实”。

---

## 9. 机制内核边界与内核插件清单（环境/构建视角）

> 设计权威为 D13 v1.11 §18.1、§5.3、§19；本报告与并行产出的 `audit/implementation/v111-architecture-plan.md` §3.4、`audit/implementation/v111-verification-plan.md` §3.0 对齐。下列清单用于明确“环境/构建基线应支撑什么”，不替代 T3 的最终拆分；如有差异以 T3 + lead 汇总为准。

### 9.1 机制内核（MK）边界

- **机制固定点（不可插件化、不可撤销，不列入插件清单）**：arena（内存/作业区）、句柄表（身份与代际）、判定器（类型/约束判定）、通道/调用门（受治理入口与通信）。
- **底层固定依赖**：标准 git（程序版本/提交/回滚/历史只增；经系统 git CLI 封装，后续可换 libgit2）。
- **固定供给原语（不承载策略）**：C 插件装载（标准 .so、ABI/符号/元数据校验、实例入口）、标准 git 访问、初始引导入口（从受信 commit/tag 启动并装载首个核心插件）。
- **最小执行核心（MK 内）**：CellCore（身份/父系/状态守卫/控制代/模式标签/准入与在途计数/实例映像引用）、门提交与一次性票据、最小故障事实落盘与默认阻断、时钟/原子/最小调度、可关闭观测钩子、Stage-0 宿主引导/监督（见 T3 §3.4.2）。
- **明确不属于 MK（必须成为内核插件或用户插件）**：类型注册/CIC 适配/检查插件、基础类型/基础检查插件、内核默认授权与用户授权、约束服务、协议系统/元协议/装配、生命周期编排、槽位/交接、依赖视图、效果/贡献/处置、outbox、故障处置、存储/恢复/归档、工作线程调度、Python 桥、诊断/审计、发布/程序映像管理（git 访问原语除外）。

> 边界判据（T3 §3.4.1）：撤销它则无人能执行撤销、装载/治理首个插件的前提、不可绕过的边界本身、无策略且必须中立的机制 → 进 MK；其余能在 MK 之上装载、受类型/所有权/授权/调用门约束、失败可默认失败关闭且缺失不使加载/撤销/强制边界失效 → 内核插件或用户插件。

### 9.2 内核插件清单（环境/构建需逐一支撑）

**初始材料（自举根核心，受信映像首批装载，用户不可直接替换）**：

| 插件 ID | 职责 | 构建/环境要点 |
|---|---|---|
| `kplug.meta_loader` | 元协议 A–G、装载编排、装配九阶段、域表/提交、清单校验 | C .so + 元数据；启动链首个；需清单/程序映像格式 |
| `kplug.kernel_auth` | 内核默认授权（P/T/B/L、多来源、撤销、到期）、授权宿主/绑定、模式授予、决策计划编译 | 内核组件统一归属；缺/坏失败关闭 |
| `kplug.type_system` | 类型注册表/快照、**CIC 前端/适配**、检查插件宿主、基础类型编译、判定实例池、所有权描述派生 | CIC external 只读；构建副本 + POSIX 宏；CIC commit/hash 入清单 |
| `kplug.base_types` | 基础资源/所有权类型（内存、CPU、GPU、路径/文件、句柄、额度、效果、所有权、服务、外部 I/O 等） | 目录与 D13 对齐；GPU 在本环境无 CUDA 工具链需声明 |
| `kplug.base_checkers` | 基础检查插件（有界、无堆/无阻塞/无系统调用） | 需热路径预算测试；与基础类型构成/版本绑定 |
| `kplug.constraint` | 约束服务：P/T 合成、B 绑定、允许集/区间/额度编译视图安装与更新 | 默认授权使用；编译视图与门配合 |

**其余内核 C 插件（随内核映像装载、由内核授权插件管理）**：`kplug.boot_update`（内核更新/自举 A0–A3、候选暂存、回滚）、`kplug.protocol_system`（协议定义/实例/系统、模块组、发布/撤回/换代）、`kplug.lifecycle`（生命周期编排、任务/子 Cell、停止/移交/END）、`kplug.slots_handover`（槽位/稳定代理/绑定代/交接 fence/commit/abort/retire）、`kplug.resource`（资源/所有权记录、额度/池、转移/回收）、`kplug.deps`（依赖边/解析绑定/视图、增量刷新、身份敏感）、`kplug.effects`（贡献记录、效果域、处置模板/记录、逆/补偿、撤销报告）、`kplug.outbox`（outbox 状态/发送/查询/待定/对账；不增固定点，用户不可替换）、`kplug.faults`（故障事实、默认处置、处置插件宿主、报告/审计）、`kplug.store`（对象存储、分段日志、缓存、归档、原子发布/同步）、`kplug.recovery`（恢复编排、旧写者隔离、绑定重建、扫描/对账、外部回填）、`kplug.scheduler`（工作线程/池、慢路径队列、定时/期限、有界重试）、`kplug.bridge`（语言桥核心；C 为恒等桥，一语言一桥）、`kplug.bridge_python`（CPython 嵌入/解释器所有权/GIL/对象/异常/回调）、`kplug.diag`（三态报告/错误/诊断版本/追踪/观察面）、`kplug.control`（控制代、跨进程远程面孔、元进程重建/接管、旧控制代拒绝）、`kplug.verify_hooks`（可选：故障注入/确定性交错/采样/独立验证接口，仅测试/验证部署）。

**用户插件（lv-MPS 内实现或用户提供，可按域绑定自己的授权/检查/处置）**：业务插件实例、任务、协议实例、用户类型/检查插件、用户授权插件、用户处置插件、外发/查询/补偿适配、用户元协议/元内容、业务模块组等。权限来自机制/授权/委托/控制代/流程，不来自“元/内置/用户”身份；用户类型/检查链以基础类型/基础检查插件为根。

**CIC 边界**：CIC 内核（`external/level-cic-kernel`）是用户维护的外部依赖，不修改；lv-MPS 的 CIC 前端/适配层（包括类型注册、CIC 模型制品、检查插件绑定）属于 lv-MPS，按内核插件/受信初始材料纳入；本次构建复核发现 CIC 在 Linux 的 1 项构建参数问题与 CRLF，作为提案点交所有者（§6.3）。当前仓库尚无 CIC 适配层，需在 M2 规划中落地。

### 9.3 当前仓库与目标边界的差距（环境/构建视角）

1. **当前是整块静态库 + 示例 .so，不是内核插件架构**：`Makefile` 把所有 `src/` 编进 `liblvmps.a`；除 `examples/ledger.c` 生成 `ledger.so` 外，没有内核插件 `.so` 目标、ABI/符号/元数据校验、插件清单、装载记录、Stage-0 宿主或程序映像（`commit + artifactDigests + ABI/codec/type-schema`）。当前目录（`kernel/`、`plugin/`、`meta/`、`runtime/`、`bridge/`、`manifest/`）按功能分文件，不构成 §9.1 的固定点/插件边界；`outbox.c` 已被编译进库，但只是普通源文件且无专门单测。
2. **因此当前无法为 MPS-30/45/49 提供证据**：没有可枚举的内核插件装载清单、固定点未被插件替换的检查、内核身份不豁免条件的运行证据；旧 309 项不涉及这些。
3. **环境可支撑目标（C/Python 范围）**：C17 编译器、CPython 嵌入、make/ar/git、独立 ext4 构建目录已验证；需新增的是构建系统能力（逐插件 .so、确定性 + digest、清单/映像、Stage-0、装载/ABI 单测、CIC 适配构建）。
4. **环境短板**：无 Lean/CUDA（需补工具链或明确排除在本轮外）；无 sanitizer/性能基准设施（gdb/valgrind/strace 有，但本次未跑）；CIC 串行全量耗时高；CI 尚无（仓库无 `.github/` 等配置）。

### 9.4 对目标构建/验证设施的要求（建议）

- **构建**：采用单一驱动（建议新的构建入口，不保留旧锁的缺陷）：显式输入（源码清单/CIC 固定副本/工具链指纹）+ 独立 `BUILD` + 临时区；逐内核插件产出确定性 `.so` 与 digest；清单记录插件 ID/版本/ABI/依赖/内容哈希；CIC 以固定 commit/内容哈希构建到临时区，构建参数含 `-D_POSIX_C_SOURCE=200809L`；构建前后校验源码/外部目录只读；测试二进制不得嵌入构建绝对路径（运行期按清单/目录解析）。
- **可复现**：保留 `-O2 -g -Werror` 开发口径；发布口径另行固定（无日期/路径/随机；记录 GCC、glibc、CPython、ar 版本）；发布签名与开发无签名按 D13 §18.3 分开；本报告的库哈希对比方法可直接复用。
- **测试/验证**：旧 `run-tests.py` 与 `expected.json` 不应成为 v1.11 oracle；按 T5 的独立验收方案建立验证入口（正例/负例/反例/故障注入/观察面/证据目录）；机制内核先用合成内核插件夹具验证固定点与边界（T3 M0）；outbox 需专门故障切面测试（进程退出、并发同号、回填冲突、责任移交等），不能只靠 `outbox_crash` 单探针。
- **CI/锁**：单驱动持锁（或 flock），所有入口含 lib/插件/测试/demo/clean/CIC 包装；修复 `test-lock.sh`（bash/flock）；自定义 BUILD 可 clean；构建日志记录命令、退出码、哈希、耗时、环境指纹。
- **边界纪律**：Linux 验收只在 WSL；external CIC 只读；Windows 侧不作为验收；CRLF 文件不跨 OS 做 git 写操作；构建/测试临时目录在 ext4；工具链缺失（Lean/CUDA）在计划中显式列为未覆盖/前置条件。

---

## 10. 对 P-013+/APR 与实施计划的输入

**P0（阻塞目标架构/验证）**

1. 机制内核与内核插件清单按 T3 §3.4 定稿并经 P-013 钉住；当前 `src/` 与 `Makefile` 不满足“内核 C 插件化”，不能以旧 309 项作为 M0–M9 门槛。
2. 新构建/锁/test 入口从零设计（不修补旧锁）：所有入口持锁、可自定义 BUILD 清理、测试不依赖 cwd/嵌入绝对路径、插件 .so + 清单 + digest + Stage-0。
3. CIC 侧请求：`run_all_c.py` 补 `-D_POSIX_C_SOURCE=200809L`（或测试特性宏）；CIC 仓库补 LF/`.gitattributes`；lv-MPS 固定 CIC commit `3f81a32` + 内容哈希 `ef1ea448...`（以最新为准），构建时复制到临时区。
4. 把 CIC 前端/适配层作为 lv-MPS 内核插件（`kplug.type_system`）设计；不修改 external；CIC 新接口需求另出提案。

**P1（下一个里程碑前应处理）**

5. 清理/归档失效脚本与过期基线：`check-doc.sh`（旧路径+西里尔字母）、`test-lock.sh`（dash）、`progress-20261213.md` 停点、`wsl-baseline.md` 旧 7bfddfb 引用；或明确标记“历史，仅追溯”，避免新代理误用。
6. 工具链前置：确认 Lean/CUDA 是否进入本轮验收；若进入，先准备 WSL 工具链并固定版本；否则在 P-013/计划中显式排除。
7. 建立 CI/可复跑基线：固定环境指纹（本次：Ubuntu 22.04.5、GCC 11.4.0、CPython 3.10.12、glibc 2.35、git 2.34.1、GNU Make 4.3、ar 2.38）、独立 `BUILD`、记录命令/退出码/哈希/日志；CIC 用并行包装器 + 定期官方串行校验。

**P2（建议）**

8. 平台/WSL 操作纪律写入 AGENTS/README 或操作手册：不在 WSL 对 CRLF/external 做 git 写操作；不使用 `/mnt/c` 做构建/测试临时区；后台 WSL 命令用脚本文件记录 `$?`；Windows 产物不作 Linux 证据。
9. 数据/路径卫生：测试临时目录可用 `TMPDIR`；构建产物、源码、外部依赖三者分离并校验只读。
10. 验证基础设施：故障注入、观察钩子、ASan/UBSan/valgrind 至少抽样；CIC 准则按 132 项清单在 CI 固化；outbox 专门切面测试。

---

## 11. 未覆盖与残余风险

- **CIC**：官方串行 `make check` 未跑完（49/132 后停止）；全量 132 项在补 POSIX 宏后未整套重跑；并行镜像虽同 flags/清单，但不是 CIC 官方串行运行器；7 项无 `PASS` 行仅按退出码 0 计通过（沿用官方口径）；未验证 `tools/check_shared_cases.py` 等附带工具。
- **测试**：309 项为旧切片、实现侧预期表；未覆盖 D13 v1.11 MPS-01–54；outbox 无专门单测；未跑 ASan/UBSan/valgrind/TSan；未做长时间/高频/多进程/断电/故障注入；未验证 CIC 与 lv-MPS 集成的类型/检查路径。
- **环境**：无 Lean/CUDA；未测试不同 GCC/glibc/CPython 版本；未测试干净 clone/独立 worktree（当前源码无未跟踪源码依赖，但 `tests/` 依赖 fixtures/examples 相对路径）；未测试默认 `BUILD=build/linux`（为遵守写区约束，全部用独立 `BUILD`）；未测试 Windows 侧构建（仅确认 Windows 旧产物与工具现状）。
- **并发/计时**：复核期间其他代理同时运行（load average 一度约 20，另有 CIC 构建）；B2 构建 14 s、CIC 310 s 等耗时受负载影响，只作观测；所有功能结论来自独立目录与唯一内容哈希。
- **CIC CRLF**：external 为 CRLF；本审计未修改 external，但无法排除 Windows 侧其他操作/代理对它的后续影响；复核结束时 Windows git status clean、内容哈希与开始一致。
- **锁**：除已记录缺陷外，未对 `flock`、PID 复用、SIGKILL 等做压力测试；`test-lock.sh` 失败本身已足以说明现有锁验证不成立。
- **文档**：本报告不修改任何生效设计；对机制内核/插件边界的列表以 T3 §3.4 为准；若 T3 后续调整，本报告 §9 仅作环境/构建约束参考。

---

## 附录 A：证据文件与临时目录

| 文件/目录 | 内容 |
|---|---|
| `audit/implementation/v111-env-baseline.md` | 本报告 |
| `audit/implementation/v111-env-baseline-meta.log` | 环境、提交、工具、测试数、指纹、outbox 提交关系 |
| `audit/implementation/v111-env-baseline-build.log` | B1 `lib-only` 全量编译/ar、库哈希、成员数 |
| `audit/implementation/v111-env-baseline-test.log` | 309 项首跑（27/234/48，0 失败） |
| `audit/implementation/v111-env-baseline-test-rerun.log` | 同 B1 增量重跑（309，0 失败） |
| `audit/implementation/v111-env-baseline-demo.log` | demo 及重跑 7/14/21、产物哈希 |
| `audit/implementation/v111-env-baseline-repro.log` | B2 独立构建、库/对象/归档哈希对比、指纹不变 |
| `audit/implementation/v111-env-baseline-lock.log` | 锁互斥、持锁 test 等待、lib-only 绕过、clean 自定义 BUILD、手动 acquire |
| `audit/implementation/v111-env-baseline-scripts.log` | check-ascii/ownership/doc、脚本语法、Makefile 目标/clean、cwd 假设 |
| `audit/implementation/v111-env-baseline-probes.log` | value_contract、outbox_crash、无改动增量、run-tests cwd |
| `audit/implementation/v111-env-baseline-cic.log` | CIC 官方串行 `make check` 启动与停止说明 |
| `audit/implementation/v111-env-baseline-cic-parallel.log` | CIC 132 项并行等价运行（131/132，1 编译失败） |
| `audit/implementation/v111-env-baseline-cic-fail.log` | 失败项精确复现、POSIX 宏修复验证、CIC 未变检查 |
| `/var/tmp/lv-mps-audit-env-PYRezd`（B1） | 主构建/测试目录（保留供复核） |
| `/var/tmp/lv-mps-audit-env-6AzCFq`（B2） | 独立复现构建目录 |
| `/var/tmp/lv-mps-audit-env-RSYgnA`（B3） | 持锁 lib-only 绕过测试目录 |
| `/var/tmp/lv-mps-cic-par-nYwEUU` | CIC 临时副本（含 132 项构建产物与并行脚本） |
| `/var/tmp/lv-mps-cic-audit-qpr96f` | CIC 官方串行临时副本（停止时 49 个二进制） |

## 附录 B：最小复跑命令

~~~sh
# 在 WSL Ubuntu 内，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；B 为全新 /var/tmp 目录
B=$(mktemp -d /var/tmp/lv-mps-audit-env-XXXXXX)
make -j8 BUILD=$B lib-only
make -j8 BUILD=$B test
make BUILD=$B demo
# 独立探针
gcc -std=c17 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -Isrc \
    audit/verification/value_contract.c $B/liblvmps.a -pthread \
    $(python3-config --embed --ldflags) -o $B/value_contract_probe && $B/value_contract_probe
gcc -std=c17 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -Isrc \
    audit/verification/outbox_crash.c $B/liblvmps.a -pthread \
    $(python3-config --embed --ldflags) -o $B/outbox_crash_probe
d=$(mktemp -d /tmp/lv-outbox-XXXXXX); $B/outbox_crash_probe "$d"; rm -rf "$d"
# CIC（只读复制；不修改 external）
T=$(mktemp -d /var/tmp/lv-mps-cic-XXXXXX)
cp -a external/level-cic-kernel/src external/level-cic-kernel/tests \
      external/level-cic-kernel/tools external/level-cic-kernel/Makefile \
      external/level-cic-kernel/README.md "$T/"
make -C "$T" check   # 官方串行（耗时较长；当前预计 test_obj_locate_scale_class 编译失败）
# 单独验证失败项（加 POSIX 宏）：
cd "$T" && gcc -std=c11 -O2 -D_POSIX_C_SOURCE=200809L -pedantic -Wall -Wextra \
  -Isrc -Itests -DLZ2_TEST_BUILD -o build/test_obj_locate_scale_class_posix \
  tests/test_obj_locate_scale_class.c $(find src -name '*.c' | sort) && \
  ./build/test_obj_locate_scale_class_posix
~~~

> 本报告所有命令退出码、哈希与关键输出均见对应日志；报告与日志均在 `audit/implementation/` 下，未提交、未推送。
