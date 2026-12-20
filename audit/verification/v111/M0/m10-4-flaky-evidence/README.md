# M10.4 M0 final6 正式重签未完成：构建锁尝试与 flaky 测试证据

| 项 | 内容 |
|---|---|
| 任务/状态 | task-74（M10.4）；**M0 正式重签暂停，task-74 保持 in_progress**（lead 裁定：保留 flaky 证据，由实现/测试 lane 修复后新冻结再重跑） |
| 冻结清单 | `audit/verification/v111/M10/freeze-sha-final6.txt`（25 项：liblvmps_v111.a `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`、libcic `360eb27c…`、23 kplug） |
| HEAD / tree | `4963737ba9fff1c252fcb73857815bbb903683f6`；提交后仍为 dirty（既有未提交实现与验证写区）；各 run 记录 `target.lib_sha256=85f461b0…18a3`、`freeze.all_match=true`、checked=25/expected=25 |

## 1. 正式 M0 两次尝试（均不计签收）

### attempt 01：`audit/verification/v111/M0/runs/20261220-m10-4-final6-real-abi-01/`

- BUILD：`/var/tmp/lv-mps-m10-4-m0-final6`（新）；命令：`python3 tests/v111/independent/m0/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m10-4-m0-final6 --run-id 20261220-m10-4-final6-real-abi-01 --freeze-sha /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt`
- 结果：freeze **25/25**；P01–P05/P07–P16 全部 pass（P05 blocked，P07 8/8，P10 6/6）；**P06 blocked**（B1 idle 90s：并发验证构建持锁 `root … _v111_plugins`），EC4 阻断，其余 EC 通过；`result.json.exit_criteria['EC4 构建锁与树隔离']='阻断'`。
- 处置：build_lock_probe 增加 `--idle-wait`（默认 900s，可配置）；run_all P06 总预算 600→3600→5400s、每目标 900s、LOCK_SECS 600s；保留此 run 为并发放锁阻断证据。

### attempt 02：`audit/verification/v111/M0/runs/20261220-m10-4-final6-real-abi-02/`

- BUILD：`/var/tmp/lv-mps-m10-4-m0-final6-02`（新）；相同命令，仅 `--build-root /var/tmp/lv-mps-m10-4-m0-final6-02 --run-id 20261220-m10-4-final6-real-abi-02`。
- 结果：freeze **25/25**；P01–P05/P07–P16 全部 pass（P05 blocked，P07 8/8，P10 6/6）；**P06 37/39 fail**：`B2c_complete_v111-adversarial` rc=2 elapsed=157.2s、`B2c_complete_v111-test` rc=2 elapsed=494.0s；EC4 失败，其余 EC 通过；`result.json.exit_criteria['EC4']='失败'`。全量 raw 见 `runs/...-02/raw/M0-P06.log`。
- 其他 completed 目标耗时（P06 原始日志）：v111-build 72.5s、v111 91.8s、v111-check 105.5s、v111-cic 9.9s、v111-plugins 16.1s、v111-examples 3.7s、v111-harness 225.9s、v111-unit 238.0s、v111-negative 244.8s、v111-adversarial 157.2s(fail)、v111-test 494.0s(fail)。

## 2. 隔离复跑与 flaky 证据（均在 attempt02 同一 BUILD；产物 lib SHA=85f461b0…，未重建变化）

证据日志目录：`audit/verification/v111/M0/m10-4-flaky-evidence/`（从 `/var/tmp/m10-4-*.log` 原样复制）。

| 复跑 | 命令 | 结果 | 日志 |
|---|---|---|---|
| 1 | `make -C /mnt/c/Users/xingg/Desktop/lv-MPS BUILD=/var/tmp/lv-mps-m10-4-m0-final6-02/real/build v111-test`（10:45–10:56） | **421/423 fail**：`unit/m10_a1_unknown_test` terminated by signal 6（crash）；`adv_m2_type_view_race` `race_outcomes_only_ok_or_stale: success=0 stale=60` | `isolated-v111-test-make-attempt02-build.log`（512KB 完整 make 输出） |
| 2 | `python3 scripts/run-v111-tests.py --suite adversarial --build /var/tmp/lv-mps-m10-4-m0-final6-02/real/build/v111 --timeout 60`（10:44 首次） | 67/67 pass | `isolated-adversarial-first-pass.log` |
| 3 | 同上再跑一次（10:57） | **66/67 fail**：`adv_m2_type_snapshot_atomicity` `concurrent_exports_consistent_and_valid: valid=0 seen=1 errors=0 exports=60` | `isolated-adversarial-snapshot-atomicity-fail.log` |
| 4 | 同上重复 5 次（10:59–11:00） | RUN1 **67/67 pass**；RUN2 **66/67 fail**：`adv_m10_gate_fault_concurrency`（第178行 `all workers observed expected results (1 errors)`；第184行 `blocks/unknowns exactly once (257/255 want 256)`；第190行 `no torn/invalid fact ever observed (1)`）；RUN3–RUN5 67/67 pass | `isolated-adversarial-repeat-run{1..5}-*.log` |
| 5 | `python3 scripts/run-v111-tests.py --suite unit --build /var/tmp/lv-mps-m10-4-m0-final6-02/real/build/v111 --timeout 60`（10:57） | 132/132 pass | `isolated-unit-pass.log` |
| 6 | `python3 scripts/run-v111-tests.py --suite all --build /var/tmp/lv-mps-m10-4-m0-final6-02/real/build/v111 --timeout 60`（11:02，后台循环第1轮） | **421/423 fail**：`unit/m10_a1_unknown_test` signal 6；`adv_m1_constraint_concurrent_reinstall` `allowed_never_under_deny_and_denied_observed: ok=119 denied=0 stale=481 writes=1551` | `isolated-all-suite-repeat-run1-fail.log`；第2轮因工具 120s 等待超时中断，`isolated-all-suite-repeat-run2-aborted-empty.log` 为空，不构成判定 |

说明：`run-v111-tests.py` 的 `--build` 参数应为 `$(BUILD)/v111`（V111_BUILD），fixtures/kplug 在 `$B/tests/fixtures`、`$B/kplug`；上表命令已设 `LVMPS_V111_KPLUG_DIR`/`LVMPS_V111_FIXTURE_DIR`/`LVMPS_V111_BUILD_DIR` 指向 `$B` 对应目录。

## 3. 判断

- final6 产物 SHA 25/25（含 lib 85f461b0…18a3）与 M9/lead final6 一致，**不是构建漂移或 M0 探针断言错误**；M0 探针只执行标准 `make … v111-test/v111-adversarial`。
- 同一构建上 adversarial 重复出现不同并发测试的间歇失败（view_race、snapshot_atomicity、gate_fault_concurrency、constraint_concurrent_reinstall）且也有多次 67/67 pass；unit 也出现间歇 `m10_a1_unknown_test` signal 6 与单独复跑 132/132 pass；对照 lead `/var/tmp/lead-final6.log` 09:51 记录为 423/423 pass。属实现/测试并发非确定性，需实现/测试 lane 修复后在新冻结重跑。
- **M0 正式签收未完成**；M1 正式签收已完成（见 M1 `report.md` §10，run `20261220-m10-4-final6-real-abi-01`，202/202，freeze 25/25）。task-74 保持 in_progress 等 lead 新冻结。
