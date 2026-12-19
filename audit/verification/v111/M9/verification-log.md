# M9 核对与复跑日志（verification-log）— REV 1.0

## 1 已执行操作（截至 2026-12-19 14:10 CST）

- 已读：AGENTS.md；P-013；D13 v1.11 附录 C（MPS-01–54）；T5 验证计划；实施计划；架构报告 §18；M0–M8 出口评审；各 report/README/acceptance-plan 的 MPS 映射；全部原 signoff 与 final4 复跑的 result.json；M8 result/exit review/impl 报告。
- 只读交叉核验：`crosscheck_evidence.py`（WSL python3）→ 全部 PASS，RC=0；输出 `crosscheck-output.txt`。
- final4 统一复跑（M9，lead 授权）：M0–M7 可执行套件；BUILD `/var/tmp/lv-mps-m9-*`；输出先写 `/var/tmp/lv-mps-m9-runs/<M>`，全部完成后复制到 `audit/verification/v111/M9/reruns/<M>/`（避免运行期间写 M9 导致 tree_hash 漂移）；未改其他写区。
- M0-P06 补充直跑（lead 批准）：`build_lock_probe.py` 直接用 >600s 超时（`timeout 1500`）后台运行，输出 `reruns/M0/supplemental-M0-P06-direct.log`（完成后补记结果；原 600s timeout 仍如实记、不计通过）。
- 未改实现/公共头/Makefile/scripts/旧树/external/D13/M0–M8 写区；未提交/未推送；未删除/改写历史证据。

## 2 时间线与树/lib（REV 1.0）

| 阶段 | 里程碑 | signoff/rerun | tree_hash | lib 前缀 | 结果摘要 |
|---|---|---|---|---|---|
| 原 M0 | 467bc26dbbf91fe7 | 58c18feb | …-467bc26d-real-abi-03 | 16 probes；164 pass+1 blocked(M0-P05 model)；EC1–EC7 pass |
| 原 M1 | 5a999bc3694c3f6b | 11f33324 | …-5a999bc3-real-abi-01 | 202/202；EU1–EU8 |
| 原 M2 | a24f7af6d50eb26e | 3dbe5aeb | …-a24f7af6-real-abi-02 | 287/287；EU1–EU8 |
| 原 M3 | fe7403436d15efb7 | 973bc310 | …-fe740343-real-abi-01 | 540/540；EU1–EU9 |
| 原 M4/M6b/M7 | 897efd7422287c78 | 88cdd725 | …-897efd74-real-abi-01 | 460/460；442/442；363/363 |
| 原 M5 | 4b411115892d1382 | 79bc5d5b | …-4b411115892d1382-real-abi-02（重出） | 311/311；mps_slice=MPS-03/09/10/36/37/38；15/15 SHA=VM1；原 real-abi-03 元数据作废 |
| 原 M6a | 957223e4ae8e1c79 | 79bc5d5b | …-957223e4ae8e1c79-real-abi-01 | 242/242；15/15 SHA=VM1 |
| 原 M6c | 96947486546522e5 | 79bc5d5b | 20261219-m6cv-vm1-signoff-02 | 191 pass + P06 blocked；freeze 15/15；MPS-12/48 blocked |
| M8 signoff | bcb3b96f20d716dc | 280ec15c | 20261219-m8v-vm1-signoff-02 | 113 checks/110 pass/3 fail/0 blocked；all_pass=false；V-M8-01；MPS-17 不通过；MPS-48 not_executed；freeze 15/15 |
| final4 rerun M0 | 1ac09a9f2c867f6a | 280ec15c | m9-final4-real-abi-01 | 128 pass/3 fail/1 error(P06 timeout)/1 blocked；EC4/EC5 fail |
| final4 rerun M1 | 1ac09a9f2c867f6a | 280ec15c | m9-final4-compat-real-abi-01 | 199/201；P01 26/28（旧探针 7 vs 13）；EU1 fail；未重签 |
| final4 rerun M2 | 1ac09a9f2c867f6a | 280ec15c | m9-final4-compat-real-abi-01 | 287/287；11/11 探针 |
| final4 rerun M3 | 4ef41b76e1659600 | 280ec15c | m9-final4-real-abi-01 | 540/540；10/10 探针 |
| final4 rerun M4 | 4ef41b76e1659600 | 280ec15c | m9-final4-real-abi-01 | 460/460；13/13 探针 |
| final4 rerun M5 | 1ac09a9f2c867f6a | 280ec15c | m9-final4-real-abi-01 | 311/311；9/9 探针 |
| final4 rerun M6a | 1ac09a9f2c867f6a | 280ec15c | m9-final4-real-abi-01 | 242/242；7/7 探针 |
| final4 rerun M6b | 4ef41b76e1659600 | 280ec15c | m9-final4-real-abi-01 | 442/442；10/10 探针 |
| final4 rerun M6c | 2a5c0c93a5459d67 | 280ec15c | m9-final4-real-abi-01 | 191 pass + P06 blocked；freeze 15/15 all_match |
| final4 rerun M7 | 1ac09a9f2c867f6a | 280ec15c | m9-final4-real-abi-01 | 363/363；11/11 探针 |

说明：final4 复跑 tree_hash 分批（1ac09a9f / 4ef41b76 / 2a5c0c93）系运行期间验证文档（未跟踪 audit 文件）增加；source/tests 已由 lead 冻结，全部复跑 lib=280ec15c，tree 差异不代表源码变化。M6c 的 tree_hash 口径含验证文档快照。

## 3 final4 复跑命令（关键；均在 WSL Ubuntu、repo=/mnt/c/Users/xingg/Desktop/lv-MPS）

```sh
# M0（原 runner；--runs-dir /var/tmp）
python3 tests/v111/independent/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m0 --runs-dir /var/tmp/lv-mps-m9-runs/M0 --run-id m9-final4-real-abi-01
# M3/M4/M5/M6a/M6b/M6c/M7 同类；M1/M2 原始 runner blocked 后使用 M9 兼容副本：
python3 audit/verification/v111/M9/scripts/prepare_rerun_runners.py   # 只写 /var/tmp/lv-mps-m9-tools/
LVMPS_M9_SRC_SCRIPTS=<orig m1 scripts> python3 /var/tmp/lv-mps-m9-tools/m1/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m1-compat --runs-dir /var/tmp/lv-mps-m9-runs/M1 --run-id m9-final4-compat-real-abi-01
LVMPS_M9_SRC_SCRIPTS=<orig m2 scripts> python3 /var/tmp/lv-mps-m9-tools/m2/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m2-compat --runs-dir /var/tmp/lv-mps-m9-runs/M2 --run-id m9-final4-compat-real-abi-01
# M5/M6a/M6c（兼容副本仅改 SCRIPT_DIR/RUNS_DIR）：
LVMPS_M9_SRC_SCRIPTS=<orig m5 scripts> LVMPS_M9_RUNS_DIR=/var/tmp/lv-mps-m9-runs/M5 python3 /var/tmp/lv-mps-m9-tools/m5/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m5 --run-id m9-final4-real-abi-01
LVMPS_M9_SRC_SCRIPTS=<orig m6c scripts> LVMPS_M9_RUNS_DIR=/var/tmp/lv-mps-m9-runs/M6c python3 /var/tmp/lv-mps-m9-tools/m6c/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m6c --run-id m9-final4-real-abi-01 --freeze-sha /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M9/freeze-sha-final4.txt
```

- M1/M2 兼容副本仅把链接行追加 `python3-config --embed --ldflags`（lead 批准；探针/断言/oracle/原文件未改）。原 M1/M2 runner 在 final4 上因 bridge_python.o 未链接 CPython embed 库而 P01–P09 blocked，重跑保留在 `reruns/M1/m9-final4-real-abi-01`、`reruns/M2/m9-final4-orig-real-abi-01`。
- M5/M6a/M6c 原 runner 硬编码各自 audit runs 目录；兼容副本只把 `SCRIPT_DIR` 指向原脚本目录（保持 import/探针/config 路径）并把 `RUNS_DIR` 指向 `/var/tmp` 输出目录。
- `freeze-sha-final4.txt` 由 lead 2026-12-19 消息中的 15 项 SHA 生成（lib 280ec15c…、libcic 360eb27c…、13 kplug）；M6c rerun freeze all_match=true checked=15；M8 signoff 亦 15/15 一致。

## 4 交叉核验结果（REV1 crosscheck_evidence.py）

- 退出码 0；`crosscheck-output.txt` 全部 PASS。
- 矩阵：54 行；状态计数 {pass:0, partial:48, blocked:2, uncovered:4}；uncovered={MPS-20,22,24,28}；blocked={MPS-12,48}；无 pass。
- 原 10 个 signoff run：3 文件/目录齐全；tree/lib/计数/探针 verdict 一致；非 pass 仅 M0-P05、M6c-P06；总通过 case=3202；历史 M5 run-03 mps_slice 错配已记录，重出 run 正确。
- final4 10 个 rerun：全部 lib=280ec15c；计数与探针逐项匹配 RERUN_EXPECT；M6c freeze 15/15；M0 P06=error、P07/P10=fail；M1 P01=fail 且 mps_slice 与 EU1 fail 不一致（记录，不用作 pass）；M2 全过。
- M8：113/113/110/0/3；freeze 15/15；all_pass=false、mps17_pass=false、budget_declared=false；EU3/EU7 fail；MPS-02/07/12/51 pass；MPS-17 observations_only；MPS-48 not_executed。
- 证据路径全部存在；freeze-sha-final4 15 项含 lib 280ec15c；G1–G7 每组均无 pass。

## 5 M0-P06 补充直跑（lead 批准）

- 命令：`USER=m0v-probe-owner LOCK_SECS=180 timeout 1500 python3 tests/v111/independent/scripts/build_lock_probe.py --repo-root ... --config tests/v111/independent/config/entrypoints.conf --build-root /var/tmp/lv-mps-m9-m0-supp/locktmp --backend external-process`（输出 `reruns/M0/supplemental-M0-P06-direct.log`）。
- 结果（已完成，RC=0）：**expected=39 / checked=39 / passes=35 / failures=4**；4 个 fail 为 `B2c_complete_v111-harness`、`B2c_complete_v111-unit`、`B2c_complete_v111-negative`、`B2c_complete_v111-test`，均为 120s 单目标超时（`rc=None timed_out=True elapsed=120.0s`；部分日志显示 `[lock] waiting: held by pid … owner=m0v-probe-owner`——前一目标的 make 仍持锁）。其余锁行为用例（B1/B1b/B3/B4/B2/B2z/B2c clean/v111-build/v111/v111-check/v111-cic/v111-plugins/v111-examples/v111-adversarial、B5 stale after SIGKILL、B6 custom BUILD、B7 wait timeout、B8 lock-test、B9 cwd、B10 sources unmodified）通过。**结论：原 600s runner timeout 仍如实记；补充直跑也未达全过（4 个逐目标 120s 超时），不计通过；这是探针超时上限，不是锁失败证据，也不算实现失败。** 日志已复制到 `M9/reruns/M0/supplemental-M0-P06-direct.log`。

## 6 未计入/未执行/残余

- planning/dry/model-selftest/pre-freeze/失败重出 run 不计验收；旧 309/旧 expected/实现自测预期表不计。
- M9 未独立复算各 suite oracle/未重建 oracle；仅核对已落盘证据与 final4 复跑结果；未修改实现修复 V-M8-01/旧探针。
- U1–U10 未提供；无书面豁免；M6c P06/U-A1/U-UNKNOWN 未关闭；MPS-20/22/24/28 无切片；MPS-34 主体/MPS-16 无完整切片。
- lead final4 首次 legacy 1 项负载瞬时失败（test_integration_handover:712），同 BUILD 重跑 failures=0；记录保留、不进入 v1.11 证据。

## 7 写区与证据只增

- 仅新增/更新 `audit/verification/v111/M9/**` 与原 M9 rerun 输出（`M9/reruns/**`）；未修改既有 M0–M8 文件；未提交/未推送。
- 原 run、失败重出 run、原 runner blocked 重跑、M0/M1 漂移重跑均保留，不删除/不改写。
