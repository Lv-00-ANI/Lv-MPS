# O6 — 构建锁、旧树不混编、旧 309 排除独立 oracle

- 条款：P-013 D9；架构 §18.3、§19.1；T4 §4/§5/§9；T5 §1.2/§1.3；M0 出口条件。
- 方法：黑盒外部进程观察（不读实现内部状态）；以 root Makefile 目标、文档化锁 CLI、构建产物（`ar t`/`nm`）、进程退出码/信号/耗时、文件系统与 git 状态为事实。

## 构建锁（M0-P06）

锁契约（待 I2 确认，当前按旧脚本与 T4 建议）：acquire 由调用方传入自身 PID 或由锁 CLI 记录调用进程 PID；status 输出可判定 free/held 与 owner PID；release 仅 owner 可执行；stale（owner 进程不存在）可被接管；锁位于 BUILD 外，clean 不删锁；`LOCK_SECS` 为等待超时。

判定：
- B2 对每个"触碰 BUILD"的入口：外部持锁时启动该入口，若其在锁持有期间完成并写入产物 → 失败（入口未取锁）。使用短超时/小 `LOCK_SECS` 区分"等待"与"绕过"；释放后入口应可完成（对 B2 中成功路径，用独立临时 BUILD，避免污染）。
- B3 status 的 owner PID 必须等于实际持锁进程 PID；不接受字面量 `$`/空/错误 PID。
- B4 非 owner release 必须非零退出且锁保持；owner release 后 status=free。
- B5 SIGKILL 持锁进程后，新 acquire 在界内接管并记录 stale；不得永久阻塞。
- B6 自定义 BUILD clean 退出 0 且删除该目录；不删除仓库外无关目录；默认 BUILD 与其他 BUILD 不受影响。
- B8 `sh` 调锁脚本不得出现 `Illegal option -o pipefail` 一类 dash 错误；锁自测脚本须真实通过（非因脚本错误而"失败"）。若锁脚本为 bash，测试脚本必须显式 `bash` 调用，或脚本 POSIX 化。
- B10 运行前后检查 `git status --porcelain`：不得出现意外源码/构建配置改动；证据与临时文件在允许写区。

已知坏对照（旧 Makefile，T4 实测）：lib-only 持锁时不等待且成功（P1 绕过）；`scripts/test-lock.sh` 用 `sh` 调 bash 脚本产生 pipefail 错误并退出 1；手动 acquire 不传 PID 记录 `$`；release 不校验 owner；自定义 BUILD clean 退出 2 且不清理。在旧 Makefile 上运行探针应检出这些缺陷；记录于 `known-bad/`，仅证明探针有效。

## 旧树不混编（M0-P07）

- 判定以新构建目标为对象：源码清单/编译命令（`make -n` 或构建日志）只含 `src/v111/**` 与公共头；产物 `ar t` 无旧对象路径；`nm` 无旧 ABI 符号（对照旧库符号清单）；v111 测试入口不运行旧 `scripts/run-tests.py`/旧 expected.json；旧 `src/``tests/``examples/` 在 v111 构建前后无改动。
- 允许：旧 legacy 目标保留但显式命名（如 `legacy-*`），且不进入 v111 目标依赖/测试入口。
- 兼容：新库与旧库可并存于各自 BUILD，但不得链接混合。

## 旧 309 排除（M0-P08）

- 证据与状态矩阵明确：27 unit / 234 negative / 48 adversarial = 309 属旧 v1.2 受信值转换切片，不计入 v1.11、不计入 M0；旧 `tests/negative/expected.json` 不作为 oracle。
- 独立探针目录不得读取旧 expected.json 或旧测试断言；result.json 计数只来自本次 v111 探针；旧测试运行（如有）不得混入 v111 计数。
- 无真实 ABI 运行时状态矩阵不得出现"通过"。

未覆盖：锁在极端并发/大量入口/SIGKILL 组合下的压力；跨 BUILD 分区锁策略（若新设计按 BUILD 分区，探针按 I2 更新）；git 底层与 Stage-0（M6b）。

## 实际契约对齐（2026-12-18 落盘后）

- 锁 CLI 已改为 `scripts/build-lock.sh run -- <cmd>` / `status` / `check`（flock，无 acquire/release），元数据 `owner/pid/started/cmd`，锁文件 `.buildlock/lock` 常驻，`LOCK_SECS` 等待超时，嵌套经 `LV_MPS_LOCK_HELD=1`+fd 9 重入。
- 与早期假设的差异（以本注记为准）：B4“非 owner release 拒绝”= `release` 子命令不存在（非零退出）且锁仍由原持有者持有；B5“stale”= SIGKILL 持有者后 flock 由内核释放，新持有者立即可得（非 stale 接管）；B10 = 锁文件持久 + 构建源文件哈希不变（并发其他代理新建 root 文件不归因本探针）。
- 入口全集见 `tests/v111/independent/config/entrypoints.conf`（task-11 后为 13 个公共入口，含 `v111-unit/negative/adversarial/test`；新测试入口同样持锁，P07 T8 检查；`v111-test` 严格空套件退出 2 不计通过）。旧 Makefile 的 T4 已知坏对照（lib-only 绕过、test-lock 用 sh 调 bash、release 不校验 owner、自定义 BUILD clean 失败）已由 T4 基线日志记录，不再作为可复跑对象（旧 Makefile 已被替换）；探针敏感度由模型变异对照与“持锁时入口不得完成/产出”判据承担。
- 树隔离判据以显式 `V111_SRC`、归档成员、编译命令、符号前缀、v111 检查链与旧树哈希为准；当前通过。