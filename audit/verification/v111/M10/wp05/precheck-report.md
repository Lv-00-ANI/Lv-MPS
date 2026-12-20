# WP-05 MPS-16 预检报告（非签收）

- 日期：2026-12-20（Asia/Shanghai）；任务 task-76；执行者 m10-wp05-verifier。
- 状态：**历史预检报告，已被 `signoff.md` 取代**。预检 02/03 全 55 case 通过；正式 signoff 见 `signoff.md`（final6 冻结树、run `20261220-wp05-signoff-final6-01`、55/55 pass、freeze 25/25 SHA 匹配）。
- 写区：仅 `tests/v111/independent/m10/wp05/**` 与 `audit/verification/v111/M10/wp05/**`；未改实现/公共头/Makefile/scripts/旧树/external/D13；未提交。

## 1 Run 记录（全部 append-only 保留）

| run-id | 目标/库 | 结果 | 说明 |
|---|---|---|---|
| `20261220-4963737ba9ff-real-abi-01` | commit 4963737；fresh BUILD 失败 | suite=fail（4 cannot_start） | 构建等待锁约 297s 后，`src/v111/kernel/cell/gate.c` 被 m8-hotpath-fix 的 WIP 截断（EOF 在 `gate_stats_dec_clamped` 调用中）；未执行探针，**未伪通过**。`git_info` 当时返回空 status 的异常已在 runner 加固为重试+显式 `status_error`/`tree_hash_valid`。 |
| `20261220-4963737ba9ff-real-abi-prebuilt-snapshot-01` | 预检快照库 sha256 `99ea7563…f661da`（07:59 构建，prebuilt-snapshot） | 54/55 pass，1 fail（suite=fail） | 仅 `effect.conflict_reason_matches_header` 失败 → 发现 F1；用于 runner 端到端校验，不作当前树/冻结证据。 |
| `20261220-4963737-wp05-precheck-02` | commit 4963737 dirty；tree_hash `12f4421a74209dac`；lib sha256 `889a52ca019d30ec11419a8c93aa6761deaf2958018f639b2ea89c12169957dc`；fresh BUILD `/var/tmp/lv-mps-m10-wp05/20261220-4963737-wp05-precheck-02` | **suite=pass（55/55），exit 0** | gate.c 恢复可编译 + F1 修复后的当前树预检。 |

预检命令（WSL Ubuntu，gcc 11.4.0，Python 3.10.12）：

```sh
python3 tests/v111/independent/m10/wp05/scripts/run_all.py --backend real-abi --run-id 20261220-4963737-wp05-precheck-02
```

## 2 预检 02 明细

- 顶层 `suite`：expected=55 checked=55 passes=55 failures=0 unknowns=0 blocked=0 warnings=0；`count_formula_ok=true`；`overflow=false`；`overflow_fields=[]`；`verdict=pass`；`exit_code=0`。
- 探针：
  - `wp05-diag`：10/10 pass（judge/decider 诊断、缺失检查器、fail closed、预算原因、证据摘要）。
  - `wp05-fault`：17/17 pass（M6a 故障事实/M0 minimal 投影/证据完整性/重复/缺失/篡改/报告投影/观测不变）。
  - `wp05-effect`：12/12 pass（贡献证据登记/摘要归一/blob 篡改拒绝且具名/重复幂等/冲突拒绝且不覆盖/缺失具名/观测不变/effect→fault 交叉）。
  - `wp05-runner-selftest`：16/16 pass（T5 七证据名 + 9 项补充对照）。
- `result.json` 已由 `validate_result_document` 回读校验通过；`evidence_map` 七项均非空且 status=pass；`controls.legal_empty_proven=true`、`expected_positive_checked_zero_rejected=true`、`crash_timeout_not_negative_pass=true`。
- 原始证据：`runs/20261220-4963737-wp05-precheck-02/{result.json,summary.md,env.md,raw/*.log}`。

## 3 预检发现与状态

### F1（真实契约不一致；已修复并在 precheck-02 复验）
- 预检快照：`effect.begin_operation` 同 op 异内容冲突返回 err=`LV_E_TYPE_MISMATCH`(11)、detail=`effect.record_conflict`，但 diag.reason=`LV_REASON_VERSION_MISMATCH`(5)；公共头 `include/lvmps/kernel/effect.h:274` 写 `LV_E_TYPE_MISMATCH / TYPE_MISMATCH (effect.record_conflict)`。
- 已报 lead；lead 派 task-85（m6a-effects）修复：现返回 `TYPE_MISMATCH`；precheck-02 中 `effect.conflict_reason_matches_header`=pass，effect 12/12。

### 共享工具缺口（非本 WP 写区；已登记）
- 既有 M0–M9 runner：`expected==0` 一律 fail（不区分合法空集）、无 unknowns/overflow 字段；迁移步骤见 `runner-integration.md`；本任务不改旧 runner/旧证据。

### 范围边界/未覆盖
- 本 WP 只提供 MPS-16 验证侧切片证据：不关闭 G5、不关闭其他 MPS、不替代 U1/U10。
- D-3：gate-origin 全字段 observer 属 WP-06/C1；本 WP 只验证 M0 minimal→M6a `MINIMAL_PROJECTION` 有损投影显式标记。
- 断电/介质耐久 U3、真实外部服务 U8 未覆盖。
- 并发/多线程压力（MPS-06/37 等）与性能不在本 WP；探针为单进程确定性黑盒。

## 4 等待冻结

正式 signoff 前须：① 全部 M10 停写并由 lead 冻结源码/公共头/15 项 SHA；② 以全新 BUILD、新 run-id 重跑 `run_all.py --backend real-abi`；③ 确认全部 55 case pass、library SHA 与冻结清单一致；④ 写 `signoff.md` 并回报 lead。

## 5 预检 02 之后的树变化（提醒）

- 预检 02 完成于 2026-12-20 08:19 左右；此后其他 lane 继续落盘（包括 WP06/C1 的 `gate.c`/`fault_service.c`/`gate_fault_bridge.c`、WP08 装配、WP09 类型、WP10 所有权、A1 等）。因此预检 02 只代表该时点树状态，**不覆盖**这些后续改动。
- WP-06 报告（task-87）提到 fault_service 新增内部容量预留（facts + 2×audits）与 `internal emit_gate`；WP-05 的 `wp05-fault` 探针将在下一次 fresh BUILD run 中重新验证其无回归（尤其是 capacity-full 与 stats 用例）。
- 正式 signoff 前必须在 lead 冻结后的树上以新 run-id 重跑并核对 15 项冻结清单。

