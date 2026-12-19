# M0 契约与构建骨架 · Lead 审核冻结记录

- 审核日期：2026-12-18
- 审核对象：`include/lvmps/**`（19 头 + README）、`src/v111/**` 骨架、`Makefile`、`scripts/**`、`tests/v111/harness/**`、`audit/implementation/v111-m0-contract-report.md`
- 实跑：`make check-ascii`、`make check-doc`、`make BUILD=/var/tmp/lv-mps-lead-m0 v111-check`（80 checks + 19 headers）、`v111-harness`（11 checks）、`lock-test`（互斥/owner/PID/lib-only/clean）均通过；旧 `make test` 由 m0-contract 实跑 309 PASS（仅 legacy，不计入 v1.11 证据）。
- 审核结论：**接受并冻结 M0 公共契约与构建骨架**；无假桩；旧树/external 未改。

## 接受的关键裁定

1. 锁 CLI 采用 `run/status/check`（取代 acquire/release），所有触及 BUILD 的公共入口经锁；裸产物/内部目标拒绝；`clean` 用 `build/` 白名单并支持自定义 BUILD；`lock-test` 用 bash+flock；`check-doc` 按 v1.11 布局。
2. 错误码严格采用 D13 附录 B 闭集；版本/预算/检查器/授权/处置等用 `lv_reason` 区分；三态不折叠；`E_OUT_OF_SCOPE`/`E_UNJUDGED` 区分。
3. 句柄 48B 全字段校验、父链级联、模式不可洗白、M0 仅受限 Cell；M0 不声称 A1–A3。
4. 门：检查+占用同一提交边界；hook/目标回调全在锁外；拒绝零回调/零预留；拒绝写故障事实（满则 `FAULT_UNRECORDED` 且不掩盖拒绝）；UNKNOWN 记事实；ticket 一次性/冲突/幂等；STATE/EXTERNAL 效果需 disposal_ref/version/hook；严格热路径拒绝 slow hook。
5. 故障日志 append-only、无删除/清空 API、capacity+reserved、证据有界拷贝；完整审计/持久化在 kplug.faults（M6a）。
6. 内核插件 loader：init 失败仍 fini；清理失败可重试不谎报；Cell 状态/记录一致；用户 ABI 不暴露机制表。
7. 映像开发版强制无签名、发布版需签名引用但底层不验签；不自动加载工作树；M0 仅 A0。

## 附加要求（实施期）

- `V111_SRC` 改为只对 `src/v111/**` 自动发现（或等价机制）：不得把旧 `src/` 编入新库；降低多 lane 并行时 L0 逐文件改 Makefile 的瓶颈。m0-contract 负责落地并更新 harness。
- 新增 v111 测试构建/运行入口（`tests/v111/unit|negative|adversarial`，`v111-unit|negative|adversarial|test`）；不混入旧测试；负例规则由构建 owner 与 m0-verifier 对齐并在 `tests/v111/README.md` 记录。
- 公共头/ABI 变更走 lead 审核；各 lane 不得改 `include/lvmps/**`、`Makefile`、`scripts/**`、旧树、external。
- 空文件 `9`（0 字节，untracked，疑似探针重定向残留）由 lead 清理；`__pycache__` 等临时文件加入 ignore。

## 状态

- M0 契约冻结；下一阶段 M0 实现：固定点（A1）、CellCore/门/故障（A2）、装载/Stage-0/git（B0）；独立验证（m0-verifier）继续。
- 证据边界：本记录不是 MPS/G1 通过证据；M0 出口仍需实现与独立验证。


## 契约变更 L0-01（2026-12-18）

- 问题：`lvmps_git_read_file(..., lv_bytes_out out, ...)` 按值传参，无法按 `common.h` 回写 `len=required`；与冻结契约矛盾（m0-boot 报告）。
- 裁定：选 (b) 显式契约变更；`include/lvmps/kernel/git.h` 改为 `lv_bytes_out *out`（非 NULL），cap 不足零写入、`out->len=required`、返回 `LV_E_ARENA_FULL`。
- 影响：仅 git 只读接口及 m0-boot 实现/测试、m0-verifier 适配；其他公共头不变。由 L0/lead 执行，m0-boot 同步实现/测试。
