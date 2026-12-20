# WP-05 MPS-16 独立验证：验收计划（预冻结稿）

- 任务：task-76（m10-wp05-verifier）；写区：`tests/v111/independent/m10/wp05/**`、`audit/verification/v111/M10/wp05/**`。
- 状态：**预检稿/计划**（2026-12-20，Asia/Shanghai）。不是通过证据，不关闭 MPS-16/G5。正式 signoff 等 lead 冻结通知后，在同一冻结树以新 run-id 重跑。
- 依据：AGENTS.md；D13 v1.11 §13、附录 C MPS-16；P-013 D1/D3/D7；T5 §1.4、§2.8、MPS-16 条目；`audit/implementation/v111-m10-gap-plan.md` §7 WP-05；M9 REV 1.0 `mps-evidence-detail.md` MPS-16 缺口。
- 遵循：不读实现预期表；oracle 只来自 D13/T5/公共头/公开可观察事实；不改实现、公共头、Makefile、scripts、旧树、external、D13；不提交、不推送。

## 1 范围

1. **MPS-16 主门探针（验证工具/信封层）**：T5 证据名 `pos_legal_empty`、`pos_count_formula`、`ctrl_expected_positive_checked_zero`、`neg_empty_pass`、`neg_overflow`、`neg_crash_as_reject`、`fault_checker_missing`。
2. **统一 runner 库**：计数信封（expected/checked/passes/failures/unknowns/warnings/原因/处置/操作号/对象与版本/检查域/expected 独立来源/目标）、`checked == passes + failures + unknowns`、`expected == checked + blocked`、溢出可见与饱和拒绝、未知数独立计数、合法空集需独立证据、退出码 0/1/2 + 结构化信封、进程分类严格分离（正常通过/正常业务拒绝/崩溃信号/超时/无法启动/断言失败/环境错误）。
3. **公共 ABI 独立探针（证据完整性与审计）**：
   - `diag`：缺失检查器/decider 不通过且具名；decider 错误/非法判决 fail closed；预算不可判定保留；证据信封摘要、三态格与原因名。
   - `fault`：M6a 全字段故障事实与 M0 最小日志投影；证据拷贝、摘要服务端计算、篡改拒绝/归一；重复事实不丢失；审计追加不改事实；缺失 id 具名拒绝；无存储报告投影诚实（不谎报持久化）；`MINIMAL_PROJECTION` 标记与有损字段为零；重复 ingest 幂等；观测不改变状态/判决。
   - `effect`：贡献登记证据拷贝与摘要完整性；错误摘要输入拒绝且零副作用；重复 begin 幂等不重复记录；同 op 异内容冲突拒绝且不覆盖原证据；调用方缓冲篡改不影响已存证据；缺失 id/模板具名拒绝；观测不改变记录/计数。
4. **runner 统一接入说明**：新共享库位于 `tests/v111/independent/m10/wp05/runner/wp05_runner.py`，供 WP-19 集成到既有 suite（本任务不改既有 runner）。

## 2 证据落盘与复跑

- 入口：`python3 tests/v111/independent/m10/wp05/scripts/run_all.py --backend real-abi`（WSL Ubuntu）。
- 全新 BUILD：`/var/tmp/lv-mps-m10-wp05/<run-id>`；`make BUILD=<...> v111-build`；编译并链接公共 ABI 探针。
- 新 run-id 目录：`audit/verification/v111/M10/wp05/runs/<run-id>/`，append-only，含 `result.json`、`summary.md`、`env.md`、`raw/*.log`。
- `result.json` 顶层 `suite` 必含 `expected/checked/passes/failures/unknowns/blocked/warnings/count_formula_ok/overflow/overflow_fields/verdict/exit_code/reasons`；runner 写后自校验。
- 判定词只用：通过 / 失败 / 阻断 / 未执行（以及过程分类标签），不用 `partial` 代替。

## 3 验收对照（WP-05 DoD）

| DoD 项 | 本 WP-05 落点 |
|---|---|
| MPS-16 主门探针全部通过 | runner selftest 中 7 个 T5 证据名各一 case；公共 ABI 探针 `diag.*`/`fault.*`/`effect.*` |
| 至少一份新 run 记录合法空集通过与 expected>0/checked=0 判失败 | `pos_legal_empty`、`ctrl_expected_positive_checked_zero` 的 case 与顶层 `suite`/`controls` |
| 崩溃/超时/信号不被计为负例通过 | `neg_crash_as_reject`、子进程夹具真实 SIGSEGV/超时/启动失败 + `negative_acceptance` |
| 所有相关 suite 的 result.json 含公式/溢出/unknowns 字段 | 本 WP-05 run 的 `result.json.suite` 与每个 probe 条目；既有 suite 迁移清单见 `runner-integration.md` |
| 原 M0 预验不再被当作 MPS-16 证据 | `result.json` 的 `evidence_scope` 显式排除 M0 P10/P11 与旧 309；只登记本 run 的 7 名证据 |

## 4 未覆盖/边界（不得冒充通过）

- 本 WP 只提供 MPS-16 验证侧证据；不关闭 G5，不关闭其他 MPS；整项签收仍受 U1/U10 等外部输入约束。
- D-3 gate-origin 全字段 observer 属 WP-06（C1）；本 WP 只验证已有 M0 minimal → M6a `MINIMAL_PROJECTION` 有损投影显式标记，不声称全字段 observer 已存在。
- 既有 M0–M9 runner 的 `expected==0` 硬失败、无 unknowns/overflow 字段属共享工具缺口，由 WP-19 按集成说明迁移；本任务不改旧 runner 也不改旧证据。
- 断电/介质耐久（U3）、真实外部服务（U8）不在本 WP 范围。

## 5 预检→冻结→签收

1. 预检：当前树跑 `real-abi`，记录缺口/真实缺陷，报 lead（不签收）。
2. 等 lead 冻结通知（源码/公共头/库 SHA 固定）。
3. 在冻结树以全新 BUILD、新 run-id 重跑；逐项核对 `evidence-map` 与失败分诊。
4. 写 `signoff.md`（仅冻结后），claim/complete task-76 并回报 lead。
