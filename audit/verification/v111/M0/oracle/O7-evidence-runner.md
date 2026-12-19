# O7 — 证据与运行器诚实性独立 oracle

- 条款：D13 §13、I-R1/I-R2、C.2；T5 §1.4/§2.7；MPS-16 的 M0 基础。
- 对象：`scripts/run_all.py`、`scripts/runner_selftest.py`、`result.json` 与 `summary.md` 生成逻辑。运行器不是实现方测试框架，不读取实现内部状态或旧 expected.json。

规则：
1. 结果分类：pass / fail / blocked / not-run / harness-error；超时、信号、exec 失败、断言失败必须单独分类，**不得**计为"负例通过"。
2. 计数：每个探针汇总 `expected, checked, passes, failures, blocked, unknowns`；必须满足 `checked = passes + failures + unknowns`；`expected > 0 且 checked = 0` → fail（防空转通过）；`expected = 0` 且无独立证据证明期望集合为空 → 不算通过。
3. 负例通过五条件：正常启动未崩溃/超时；退出码为约定业务拒绝值；输出/记录含具名原因；目标副作用为零；前后状态核对一致。缺一即失败。
4. 汇总口径：`backend` 必须显式（model-selftest / real-abi / known-bad-legacy）；只有 real-abi 的运行可进入 M0 验收矩阵；变异对照只记 selfcheck，不计入验收通过。
5. 证据：run-id 唯一；每次 run 写 env（commit/工作树指纹/工具链/库 SHA-256）、result.json、summary.md、raw 日志；不覆盖旧 run；未执行项显式列出。
6. 反空转：每个核心探针至少一个变异对照，且变异运行必须被检出（退出码 1 且对应 case 失败）；若变异未被检出，探针正确性自检失败，该探针的通过结论无效。

自检 R1–R5 以合成子进程（正常退出、业务拒绝、超时、SIGKILL、exec 失败）与伪造 result 行验证运行器/汇总逻辑；不得只测"正常路径"。
