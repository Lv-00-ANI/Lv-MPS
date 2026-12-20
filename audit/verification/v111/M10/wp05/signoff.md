# WP-05 MPS-16 正式 signoff（M10 final6 冻结树）

- 任务：task-76（m10-wp05-verifier）；工作包：WP-05（MPS-16 诊断/证据完整性独立专探针 + runner 统一）。
- 日期：2026-12-20（Asia/Shanghai）。
- 结论：**WP-05 切片在 M10 final6 冻结树上通过：55/55 case pass，suite verdict=pass，exit_code=0；freeze 清单 25/25 项 SHA 在全新 BUILD 与 lead final6 产物上均匹配。**
- 范围声明：本 signoff 只覆盖 WP-05 的 MPS-16 验证侧切片证据；不关闭 G5、不关闭 MPS-16 整项/其他 MPS；整项签收仍受 U1/U10 等外部输入约束。不宣称生产可用；不豁免任何项。

## 1 冻结目标与产物校验

- 冻结清单：`audit/verification/v111/M10/freeze-sha-final6.txt`（sha256 `35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e`，25 项：liblvmps_v111.a、libcic.a、23 个 kplug）。
- 源码：commit `4963737ba9fff1c252fcb73857815bbb903683f6`，dirty=true（M10 未提交工作树），tree_hash `9f4a6ea065556fd8`（valid）。
- 全新 BUILD：`/var/tmp/lv-mps-m10-wp05/20261220-wp05-signoff-final6-01`（模式 `fresh-in-private-build`；targets: v111-build v111-cic v111-plugins；build ok=true，compile_ok=true）。
- 全新 BUILD liblvmps_v111.a sha256：`85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`，与冻结清单及 lead final6 产物一致。
- 冻结校验结果：`freeze.checked=25`，`expected=25`，`all_match=true`，`lead_artifacts_all_match=true`，mismatches=0。
- 校验明细：`runs/20261220-wp05-signoff-final6-01/raw/freeze-verify.json`；构建日志：`raw/build-v111.log`。

### 1.1 25 项冻结产物（fresh BUILD 逐项 SHA-256）

| 产物 | 冻结清单 SHA-256 | fresh SHA-256 | 结果 |
|---|---|---|---|
| `liblvmps_v111.a` | `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3` | `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3` | match |
| `libcic.a` | `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83` | `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83` | match |
| `kplug/kplug_artifact.so` | `448ea3afa6bb511a26b769c68d47e203585878785e11219222d9b4fea1b3302f` | `448ea3afa6bb511a26b769c68d47e203585878785e11219222d9b4fea1b3302f` | match |
| `kplug/kplug_base_checkers.so` | `560c24b6679e3f094c2c0e6ae095e9b54c3525c85ff47c8832c0a7ada669ba08` | `560c24b6679e3f094c2c0e6ae095e9b54c3525c85ff47c8832c0a7ada669ba08` | match |
| `kplug/kplug_base_types.so` | `7ca48f46713e4f5037c0f412751b6396c378672f8175f3037941ffee338df32b` | `7ca48f46713e4f5037c0f412751b6396c378672f8175f3037941ffee338df32b` | match |
| `kplug/kplug_boot_update.so` | `de0ef508f40f67289b126a1d6891076a4c1ee8c8d91d8d02257320205fc378eb` | `de0ef508f40f67289b126a1d6891076a4c1ee8c8d91d8d02257320205fc378eb` | match |
| `kplug/kplug_bridge.so` | `d2bd4fb912460de9850dff1cc226687ef86f1b776ba362fe6327c4b7d28e5ad8` | `d2bd4fb912460de9850dff1cc226687ef86f1b776ba362fe6327c4b7d28e5ad8` | match |
| `kplug/kplug_bridge_python.so` | `62c14889330cb40c3c576781cd5cafaf6ca01f67c7b227cac53b49e442d92230` | `62c14889330cb40c3c576781cd5cafaf6ca01f67c7b227cac53b49e442d92230` | match |
| `kplug/kplug_constraint.so` | `aa981cc1d95a4e19b5208c0bafb602344d25ab19930cc7bb0b0535d5776d1720` | `aa981cc1d95a4e19b5208c0bafb602344d25ab19930cc7bb0b0535d5776d1720` | match |
| `kplug/kplug_control.so` | `8940828cb9c9d619a10a25dc140c5b9d6645913c5a1c64ac9c542d9c535df7b9` | `8940828cb9c9d619a10a25dc140c5b9d6645913c5a1c64ac9c542d9c535df7b9` | match |
| `kplug/kplug_decider_cic.so` | `07893aad95f67d7b32809a2a63ddfbbf125116b705131418846150947e15a4ad` | `07893aad95f67d7b32809a2a63ddfbbf125116b705131418846150947e15a4ad` | match |
| `kplug/kplug_deps.so` | `3feac04e4d2e905dda41c194ae04caa78ae06603636fda59326a271c233100b1` | `3feac04e4d2e905dda41c194ae04caa78ae06603636fda59326a271c233100b1` | match |
| `kplug/kplug_diag.so` | `26acfd2baa3d05f8d22535c8fab3ee3c91097942533528871020f0d49dd88fc9` | `26acfd2baa3d05f8d22535c8fab3ee3c91097942533528871020f0d49dd88fc9` | match |
| `kplug/kplug_effects.so` | `fb186b2293a49a80bc2558c52cae8729ea467ba1acff144b2087732b9ab1e335` | `fb186b2293a49a80bc2558c52cae8729ea467ba1acff144b2087732b9ab1e335` | match |
| `kplug/kplug_faults.so` | `43d6c8dceeee34954e7fd4195b4ed41c52faef9dc7fcb879abcc3fa40b9be1e8` | `43d6c8dceeee34954e7fd4195b4ed41c52faef9dc7fcb879abcc3fa40b9be1e8` | match |
| `kplug/kplug_kernel_auth.so` | `549d1927c31db1247ec65e06826a3a488aa7b48a35f0ceeb8e76418c51506dcc` | `549d1927c31db1247ec65e06826a3a488aa7b48a35f0ceeb8e76418c51506dcc` | match |
| `kplug/kplug_lifecycle.so` | `f9ee69a361151339e0d807729f05be2788f6da519ce9c2592888a0040246499a` | `f9ee69a361151339e0d807729f05be2788f6da519ce9c2592888a0040246499a` | match |
| `kplug/kplug_meta_loader.so` | `47d72213e5fd1c14318a3f6dec19800032728fdaec5d56038d71c993e14cbc99` | `47d72213e5fd1c14318a3f6dec19800032728fdaec5d56038d71c993e14cbc99` | match |
| `kplug/kplug_outbox.so` | `bfa5ce1e0e292cc5165de5397e3b1a23e8c4548459f7c7e9d8559a0cb9274ab0` | `bfa5ce1e0e292cc5165de5397e3b1a23e8c4548459f7c7e9d8559a0cb9274ab0` | match |
| `kplug/kplug_protocol_system.so` | `61b854ed743207e00c41cb6fe7063fbff02fa548e0428b83ac4af03db9db624a` | `61b854ed743207e00c41cb6fe7063fbff02fa548e0428b83ac4af03db9db624a` | match |
| `kplug/kplug_recovery.so` | `0d732eb29b77628eb76db474f83bc5f27a87ebd4f89d0e89026245b0de28a4b4` | `0d732eb29b77628eb76db474f83bc5f27a87ebd4f89d0e89026245b0de28a4b4` | match |
| `kplug/kplug_resource.so` | `4df7a075b43f7163ff3ad4978f7aea897ec78b59dcdc41f72257489bf46d532c` | `4df7a075b43f7163ff3ad4978f7aea897ec78b59dcdc41f72257489bf46d532c` | match |
| `kplug/kplug_slots_handover.so` | `7483afa9b46cd6758fa69af135b68971652f64efac023eca076e1172b3277fbd` | `7483afa9b46cd6758fa69af135b68971652f64efac023eca076e1172b3277fbd` | match |
| `kplug/kplug_store.so` | `cbb9ac074fcac9bf28c128158232d8b2299abc465001925c07643eddf53b127d` | `cbb9ac074fcac9bf28c128158232d8b2299abc465001925c07643eddf53b127d` | match |
| `kplug/kplug_type_system.so` | `f447207b1d75426a8604d6c97453c8aa0c9734fc6d09cc42958a8c99b90015fe` | `f447207b1d75426a8604d6c97453c8aa0c9734fc6d09cc42958a8c99b90015fe` | match |

## 2 正式 run 结果

- run-id：`20261220-wp05-signoff-final6-01`；evidence 目录：`audit/verification/v111/M10/wp05/runs/20261220-wp05-signoff-final6-01/`。
- 命令：`python3 tests/v111/independent/m10/wp05/scripts/run_all.py --backend real-abi --run-id 20261220-wp05-signoff-final6-01 --freeze-sha /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt`。
- 环境：Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64；GCC gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0；Python 3.10.12。
- 顶层 suite：expected=55 checked=55 passes=55 failures=0 unknowns=0 blocked=0 warnings=0。
- 计数公式：`checked == passes + failures + unknowns; expected == checked + blocked`；count_formula_ok=true；overflow=false；overflow_fields=[]；verdict=pass；exit_code=0；reasons=[]。
- 探针分解：`wp05-diag` 10/10、`wp05-fault` 17/17、`wp05-effect` 12/12、`wp05-runner-selftest` 16/16（均为 pass）。
- `result.json` 写后回读通过 `validate_result_document`（公式/溢出/unknowns/退出码/字段完整性）。
- `evidence_map` T5 七证据名（pos_legal_empty、pos_count_formula、ctrl_expected_positive_checked_zero、neg_empty_pass、neg_overflow、neg_crash_as_reject、fault_checker_missing）均 status=pass。
- controls：legal_empty_proven=true、expected_positive_checked_zero_rejected=true、crash_timeout_not_negative_pass=true。

## 3 预检历程（append-only 保留）

| run-id | 结果 | 说明 |
|---|---|---|
| `20261220-4963737ba9ff-real-abi-01` | suite=fail（4 cannot_start） | `gate.c` 被其他 lane WIP 截断导致 fresh build 失败；如实保留，未伪通过。 |
| `20261220-4963737ba9ff-real-abi-prebuilt-snapshot-01` | 54/55，1 fail | prebuilt 快照库（非冻结）；仅 F1 `effect.conflict_reason_matches_header` 失败，用于 runner 端到端校验。 |
| `20261220-4963737-wp05-precheck-02` | 55/55 pass | gate 恢复 + F1 修复后预检。 |
| `20261220-4963737-wp05-precheck-03` | 55/55 pass | WP06 落盘后预检（lib sha e3645281…）。 |
| **`20261220-wp05-signoff-final6-01`** | **55/55 pass；freeze 25/25 match** | **本 signoff run（final6 冻结树，全新 BUILD）。** |

- F1（已关闭）：effect 同 op 异内容 reason 与 `effect.h:274` 不一致 → 已报 lead、task-85 修复为 TYPE_MISMATCH；预检 02/03 与 signoff run 中 `effect.conflict_reason_matches_header` 均通过。

## 4 未覆盖 / 残余（不得冒充通过）

- 本 WP 不关闭 G5 或 MPS-16 整项；仅提供 WP-05 验证侧切片。整项签收仍受 U1/U10 等外部输入约束。
- D-3 gate-origin 全字段故障 observer 属 WP-06；WP-05 仅覆盖 M0 minimal→M6a `MINIMAL_PROJECTION` 有损投影显式标记（本 signoff 也验证了 WP06 落盘后 `wp05-fault` 17/17 无回归）。
- 既有 M0–M9 runner 的 `expected==0` 硬失败及缺 unknowns/overflow 字段属共享工具缺口；迁移说明见 `runner-integration.md`（WP-19 集成）；本任务不改旧 runner/旧证据。
- 断电/介质耐久 U3、真实外部服务 U8、并发压力/性能不在本 WP。

## 5 产物索引

- `result.json` / `summary.md` / `env.md` / `raw/*.log` / `raw/freeze-verify.json`：`runs/20261220-wp05-signoff-final6-01/`
- oracle：`oracle.md`；计划：`acceptance-plan.md`；预检：`precheck-report.md`；证据名对照：`evidence-map.md`；runner 迁移：`runner-integration.md`。
- 代码：`tests/v111/independent/m10/wp05/{runner,probes,scripts}/`。

签署：m10-wp05-verifier（独立验证方）；待 lead 复核并入 WP-19 证据矩阵。
