# O8 — 无假通过、静态面与证据诚实 independent oracle

- 条款：AGENTS §8/§9/§10/§11；D13 附录 C.2（审计独立性/对照/变异）；T5 §1.2–1.5、§2；P-013 D9；lead M1 验收口径第 3 条。
- 观察面：静态文件（公共头/探针源码/构建脚本/证据 JSON/报告）、编译与构建日志、run 目录只增性、探针 summary 计数、失败分类、旧树/旧 expected 引用。

判定清单（P10）：
1. **仅公共面**：M1 探针仅 include `include/lvmps/**` 与 `tests/v111/independent/m1/**` 本地头；不得 include `src/v111/internal/**`、实现私有头或旧 `src/runtime/**` 头。静态扫描 + 编译命令核对。
2. **不引用实现预期表**：探针/运行器/脚本不得读取 `tests/negative/expected.json`、旧 `tests/unit|negative|adversarial` 结果或实现方测试断言作为 oracle；证据 result.json 显式 `legacy_309_counted=false` 并说明旧 309 不计。
3. **M1 产物与范围诚实**：探针源码与报告不得宣称 M1 已覆盖 M2–M8、非受限、用户授权、跨进程等；报告未执行项/未覆盖项显式；结论带证据范围。
4. **真实构建与隔离**：独立 `BUILD`；v111 库仅由 `src/v111/**` 构建；不混编旧树；构建日志/库 SHA-256 入证；探针二进制 SHA-256 入证。
5. **探针自洽与活性**：
   - summary 满足 `expected == checked + blocked`、`checked == passes + failures`、`expected > 0`、`checked > 0`（仅 blocked 时按 blocked 判定）。
   - 每个探针至少一个合法正例通过（证明非恒拒），并对关键判据至少一个对照/变异使结果改变（证明非空转）。
   - 负例“通过”须同时满足 T5 §1.4：非超时、非信号、非启动/编译失败；返回码匹配契约；具名原因；零效果/零回调/零预留（按 case）。任何“仅非零退出”判失败。
   - 零判据、空循环、把 expected 设为 0、把 blocked 计作 pass→判 fail。
6. **证据只增不改**：run-id 已存在→拒绝覆盖；本次 run 目录新建失败→退出非零；raw 日志与 result.json 对应；报告只引用存在 run。
7. **运行器自检**：构造合成记录（合法通过/具名拒绝/超时/信号/启动失败/空计数/计数不平/blocked-only/旧 309 引用）验证判定函数分类正确；变异（把某判据错误实现）必须被检出。
8. **独立性声明**：oracle 来源/异源；不读取实现内部状态；探针自身错误修正留痕；缺陷归因分类。

不变量/判据：任何静态扫描命中、自洽性失败、分类错误、覆盖已有 run、旧 309 计数、空计数通过→P10 fail。

未覆盖：实现方测试是否同样独立（不在验证方职责）；第三方审计；性能/热路径可达图（MPS-17，M8）。

## 公共契约对齐（2026-12-18 M1 冻结）

- 探针/脚本：`tests/v111/independent/m1/{probes,fixtures,scripts,config}`；公共头 25 个；`scripts/static_surface_probe.py`（M1-P10：S1–S9）、`scripts/runner_selftest.py`（M1-P11：R1–R7）、`scripts/run_all.py`（真实 ABI / planning）。
- 证据：`audit/verification/v111/M1/runs/<run-id>/{env.md,result.json,summary.md,raw/*.log}`；只增不改；`legacy_309_counted=false`。
- planning 自检：`20261218-e1f1a39dc7b5-dirty-4a8f5a0d-planning-01`（P10 9/9、P11 7/7；非验收）。
- 真实 ABI run 待 M1 实现落盘后以新 run-id 产出。
