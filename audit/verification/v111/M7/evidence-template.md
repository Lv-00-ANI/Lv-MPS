# M7 独立验证证据模板（M7.V / task-51）

> 每个真实 ABI run 由 `tests/v111/independent/m7v/scripts/run_all.py` 在
> `audit/verification/v111/M7/runs/<run-id>/` 下生成 `env.md`、`result.json`、
> `summary.md`、`raw/`；run 目录独占、只增不改。planning run 与 pre-freeze
> 诊断 run 均不是 signoff。

## run 目录结构

```text
runs/<run-id>/
  env.md          环境、命令、目标快照、oracle/独立性声明、build_skipped
  result.json     判定权威：target/probes[]/cases[]/exit_criteria/mps_slice/uncovered
  summary.md      EU1–EU10 与 MPS 切片汇总、未覆盖
  raw/
    build-v111.log               构建日志（若未 skip）
    M7-P01.log ... M7-P11.log    每探针 stdout/stderr + 退出信息
    M7-Pxx.compile.log           编译失败时保留
```

## 判据字段

| 字段 | 含义 |
|---|---|
| `verdict` | pass / fail / error / blocked（由探针 summary + 运行器后置校验决定） |
| `expected/checked/passes/failures/blocked` | 计数公式：`checked == passes + failures`，`expected == checked + blocked`；零判据/空检查 fail |
| `timed_out/signal/start_error/exit_code` | 任一异常均不得为 pass；超时/信号/启动失败不算成功拒绝 |
| `legacy_309_counted` | 恒为 false；旧 309 不计入 v1.11/M7 证据 |
| `build_skipped` | true 仅诊断用途，不可作 signoff |
| `exit_criteria` | EU1–EU10 由探针组合得出；未执行/阻断如实标注 |

## 判定口径

1. 探针 case status ∈ {pass, fail, error, blocked}；拒绝类 case 必须同时满足：精确返回码/具名 reason（契约钉住处）、预期 Python trace 计数（拒绝前=0）、零部分输出（canary 保持）、状态/句柄账符合预期。
2. 构建失败、探针编译失败、探针超时/信号/启动失败 → 该探针 blocked/fail，不得计为通过。
3. signoff 条件：M7-P01–P09 全 pass 且计数公式成立；P10/P11 pass；signoff run 以 lead 冻结快照（tree/lib SHA）与停写通知为准，新 run-id、全新 BUILD。
4. 范围：M7 切片只补充 MPS-13/17/29 的 M7 证据，不关闭整项或 G6/G7/G3；未覆盖见 summary 与报告。
