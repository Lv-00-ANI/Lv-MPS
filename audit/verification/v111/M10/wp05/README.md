# WP-05 — MPS-16 诊断/证据完整性独立专探针 + 统一 runner

任务：task-76（m10-wp05-verifier）；写区：`tests/v111/independent/m10/wp05/**`、`audit/verification/v111/M10/wp05/**`。

## 目录

- `acceptance-plan.md`：验收计划（预冻结稿）。
- `oracle.md`：独立 oracle（D13 §13、T5 MPS-16、公共头；不含实现预期表）。
- `precheck-report.md`：预检历程、缺口与真实缺陷（历史预检，已被 `signoff.md` 取代）。
- `signoff.md`：**M10 final6 冻结树正式 signoff**（55/55 pass；freeze 25/25 SHA 匹配；run `20261220-wp05-signoff-final6-01`）。
- `runner-integration.md`：共享 runner 库与 WP-19 统一迁移说明。
- `runs/<run-id>/`：append-only 证据（`result.json`、`summary.md`、`env.md`、`raw/*.log`）。
- `tests/v111/independent/m10/wp05/runner/wp05_runner.py`：共享计数信封/分类库。
- `tests/v111/independent/m10/wp05/runner/wp05_selftest.py`：T5 MPS-16 七个证据名 + 补充对照。
- `tests/v111/independent/m10/wp05/probes/`：公共 ABI 独立探针（diag / fault / effect）与进程分类子夹具。
- `tests/v111/independent/m10/wp05/scripts/run_all.py`：统一 runner（全新 BUILD、编译、运行、封套校验、落盘）。
- `tests/v111/independent/m10/wp05/scripts/run_selftest.py`：不建库的 selftest 开发冒烟工具。

## 复跑（WSL Ubuntu）

```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp05/scripts/run_all.py --backend real-abi
```

- 默认在新目录 `/var/tmp/lv-mps-m10-wp05/<run-id>` 构建（`make BUILD=... v111-build`），不改仓库内产物；证据写入 `audit/verification/v111/M10/wp05/runs/<run-id>/`。
- `run-id` 已存在时拒绝覆盖（append-only）。
- 退出码：0=suite pass、1=suite fail、2=suite blocked（unknown/not executed）。

## MPS-16 证据名（T5）

`pos_legal_empty`、`pos_count_formula`、`ctrl_expected_positive_checked_zero`、`neg_empty_pass`、`neg_overflow`、`neg_crash_as_reject`、`fault_checker_missing` 均在 runner selftest 中以同名 case 出现，并登记在 `result.json.evidence_map`。

## 状态口径

正式 signoff 已完成（见 `signoff.md`，run `20261220-wp05-signoff-final6-01`，final6 冻结清单 25/25 匹配）。WP-05 切片通过；不关闭 G5 或 MPS-16 整项（整项仍受 U1/U10 等外部输入约束），不宣称生产可用。
