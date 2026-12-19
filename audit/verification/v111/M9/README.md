# M9 独立验证证据矩阵与最终验收（lv-MPS / D13 v1.11）

| 项 | 内容 |
|---|---|
| 状态 | **REV 1.0（最终评估版本，2026-12-19）**：已并入 M8 signoff（all_pass=false）、final4 冻结（lib `280ec15c…`）与 M9 统一复跑（`M9/reruns/**`）。仍待用户 U1–U10/最终签收，**当前不可签收** |
| 任务 | task-70 M9.V（owner: m9-verifier） |
| 写区 | 仅 `audit/verification/v111/M9/**`；未改实现/公共头/Makefile/scripts/旧树/external/D13/M0–M8 写区；未提交/未推送 |
| 权威 | 用户当前指示 > D13 v1.11（MPS-01–54，附录 C）> P-013 > T5 验证计划 > 各 milestone 出口评审/冻结论证 > 代码与历史证据 |
| 旧 309 | 不计入任何 v1.11 证据（所有 signoff/rerun legacy_309_counted=false）；lead final4 首跑 legacy 1 负载瞬时失败（test_integration_handover:712），同 BUILD 重跑 failures=0；已记录，不进入 v1.11 证据 |

## 1 最终结论（REV 1.0）

- **MPS-01–54 整项：`pass` 0 / `partial` 48 / `blocked` 2 / `uncovered` 4**（合计 54）。`blocked`=MPS-12、MPS-48；`uncovered`=MPS-20、MPS-22、MPS-24、MPS-28。整项仅在全部要求范围均有同树独立证据且无缺口时才可标 `pass`；**当前无一项达到**。
- **没有验收门关闭**：G1–G7 未关闭；G8 未进入；G0 无正式门报告；无书面豁免。
- **不可宣称生产可用 / 全量完成**；不得把任何切片“通过”读作整项通过。
- **final4 统一复跑**（lib `280ec15c…`）：M2 287/287、M3 540/540、M4 460/460、M5 311/311、M6a 242/242、M6b 442/442、M6c 191 pass+P06 blocked、M7 363/363 通过其声明切片；**M0 128 pass/3 fail/1 timeout error/1 blocked（旧探针漂移/超时，未重签；P06 补充直跑 35/39、4 个逐目标 120s 超时）**、**M1 兼容重跑 199/201（P01 2 fail 旧探针漂移，未重签）**。
- **M8 signoff**：113 checks/110 pass/3 fail/0 blocked，all_pass=false；**V-M8-01 严格热路径不成立**（逐 op mutex+clock、静态可达禁入符号）；**MPS-17 不通过**（另加 U9 budget 未声明）；**MPS-48 not_executed/blocked**；MPS-02/07/12/51 slice pass；EU3/EU7 fail；不关闭任何整项/门。
- **无切片 owner 的未覆盖项**：MPS-28（G1 必需）、MPS-22（G2 必需）、MPS-20（G4 必需）、MPS-24（G6 必需）；**MPS-34 主体**、**MPS-16**（仅 M0 预验）无完整切片。lead 2026-12-19 裁定不临时扩 M8/新实现范围，建议用户裁定为后续工作项或书面豁免。
- **其他显式未覆盖/缺口**：M6c P06/U-REBUILD-FULL（MPS-12/48 blocked）；U-A1、U-UNKNOWN（MPS-19）；D-3 gate-origin 全字段（MPS-52）；effects/outbox 直接库符号（MPS-30）；MPS-14 快照首差异；M3 装配深层绑定核验；MPS-07 U-REVOKE；MPS-44/50 完整行为。
- **U1–U10 均未提供**，也无书面范围裁剪/豁免；U9 未声明使 MPS-17 只报观测、不判通过。

## 2 文档索引

| 文件 | 内容 |
|---|---|
| [final-acceptance-report.md](final-acceptance-report.md) | **最终验收报告 REV 1.0**：结论、证据基础、未关闭门/无切片 owner、final4 复跑异常、验收/审核/重构建议、用户提供项 |
| [mps-evidence-matrix.md](mps-evidence-matrix.md) | MPS-01–54 汇总表（要求ID/主门/状态/切片证据/主要缺口/责任/外部） |
| [mps-evidence-detail.md](mps-evidence-detail.md) | MPS-01–54 逐项明细（final4 rerun/M8/原 signoff 证据路径、已验证范围、未覆盖与局限、责任） |
| [evidence-matrix.json](evidence-matrix.json) / [evidence-matrix.csv](evidence-matrix.csv) | 机器可读矩阵（脚本校验输入；v2 schema） |
| [evidence-index.md](evidence-index.md) | 原 signoff runs、final4 统一复跑、M8 signoff 索引与交叉核验发现 |
| [gate-status.md](gate-status.md) | G0–G8 状态、逐门缺口与阻塞项 |
| [external-evidence-and-user-inputs.md](external-evidence-and-user-inputs.md) | U1–U10 未提供状态、P06/V-M8-01/U-A1/U-UNKNOWN/D-3/旧探针漂移/legacy 瞬时失败等待办、仍需用户提供项 |
| [verification-log.md](verification-log.md) | M9 自身核对/复跑记录（命令、结果、异常、待并入项） |
| [freeze-sha-final4.txt](freeze-sha-final4.txt) | final4 冻结 15 项产物 SHA（lead 2026-12-19 提供） |
| [crosscheck-output.txt](crosscheck-output.txt) | `crosscheck_evidence.py` REV1 输出（RC=0） |
| [scripts/crosscheck_evidence.py](scripts/crosscheck_evidence.py) | 只读交叉核验脚本（WSL Python 3）：矩阵/原 signoff/final4 rerun/M8/冻结 SHA/门 |
| [scripts/prepare_rerun_runners.py](scripts/prepare_rerun_runners.py) | 生成 M5/M6a/M6c 输出目录兼容副本 + M1/M2 仅链接修复副本（原 runner 不改；写 /var/tmp） |
| [reruns/](reruns/) | final4 统一复跑结果（每个 suite 的 result.json/env.md/summary.md/raw/；含失败/兼容/原 runner blocked 历史） |

## 3 关键发现（REV 1.0 定稿）

1. **同树复跑结果**：M2–M7 及 M8 声明切片在 final4 上重复通过/保持 blocked；M0/M1 重跑出现旧探针漂移/超时（M0 P06 600s timeout、P07 T1/T2 listed=105/disk=118、P10 C4 M6a 合法符号命中旧 forbidden 表；M1 P01 count_so_files==7 vs 13），未重签，不计通过、不算实现失败。
2. **M8 V-M8-01**：稳态 gate.invoke 逐 op pthread_mutex_lock/unlock（bounded-ticket 10/op，真实 type/auth 14/op）+ clock_gettime 2/op；静态可达 clock_gettime@clock.o、pthread_mutex@cell_core.o/fault_log.o；零目标 B0 违例位 24（LOCKS+CLOCKS）；仅分配/syscall/meta 为 0 项成立。gate ticket 墓碑不回收（max_tickets 为单实例生命周期总准入上限，扫描随已用线性增长，设计评估项）。M8 EU3/EU7 fail、MPS-17 observations_only（U9）、MPS-48 not_executed；all_pass=false。
3. **M6c P06 blocked**：U-REBUILD-FULL；原 signoff 与 final4 重跑均 P06 blocked(checked=0)、EU4 blocked、MPS-12/48 blocked；M8 真实多进程切片给 MPS-12 slice pass，仍不关闭整项。
4. **M5 元数据已闭环**：signoff-of-record=`20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02`（311/311；mps_slice=MPS-03/09/10/36/37/38；15/15 SHA=VM1）；原 957223e4 real-abi-03 元数据错位作废为历史；final4 重跑 311/311。
5. **M4 README 陈旧**（仍指 run-06；exit review §8 指 897efd74 run-01）；M9 采用 exit review + final4 重跑（460/460）。
6. **legacy final4 瞬时失败**：首跑 `test_integration_handover:712 err_draining>=1`，同 BUILD 重跑 RC=0 failures=0，standalone failures=0；记录保留，不进入 v1.11 证据。
7. **流程物**：无顶层 v111 README 状态矩阵（本 M9 提供基线）、无 gate-reports/G0..G8.md；无书面豁免；无最终签收。

## 4 复跑（M9 只读核验）

```sh
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 audit/verification/v111/M9/scripts/crosscheck_evidence.py'
```

脚本只读 `evidence-matrix.json` 及原 signoff/final4 rerun/M8 的 `result.json`，校验：54 行/状态计数（0/48/2/4）/状态词表、全部证据路径存在、原 10 个 signoff run 与 final4 10 个 rerun 的计数/探针/tree/lib、M8 113/110/3 与 freeze 15/15、M5 重出 run 元数据、M6c-P06 blocked、M4 README 陈旧、freeze-sha-final4 15 项、门映射。最近一次输出见 [crosscheck-output.txt](crosscheck-output.txt)（RC=0）。

复跑方法（已执行；重建用 `BUILD=/var/tmp/lv-mps-m9-*`，输出经 `/var/tmp/lv-mps-m9-runs/<M>` 后复制 M9/reruns）：

- M0/M2/M3/M4/M6b/M7：原 runner `--runs-dir`；M2 追加 M9 兼容 runner 仅 CPython embed 链接（原 runner 在 final4 上 linking bridge_python.o 失败）。
- M5/M6a/M6c：`prepare_rerun_runners.py` 生成 `/var/tmp/lv-mps-m9-tools/<m>/run_all.py`（仅 SCRIPT_DIR/RUNS_DIR 重定向）；M6c 另传 `--freeze-sha M9/freeze-sha-final4.txt`。
- 详细命令与计数见 [verification-log.md](verification-log.md) §5–§6。

## 5 修订记录

- **REV 0.1（2026-12-19，已取代）**：初始化 M9；原 M0–M7 signoff 矩阵（0 pass/47 partial/2 blocked/5 uncovered）；M8 未冻结、同树复跑未执行。
- **REV 1.0（2026-12-19，当前）**：M8 signoff（all_pass=false、V-M8-01、MPS-17 不通过、MPS-48 blocked）并入；MPS-02 因 M8 slice pass 从 uncovered→partial（现 0/48/2/4）；final4 统一复跑结果并入（M2–M7 通过切片；M0/M1 旧探针漂移/超时未重签）；lead 缺口裁定§3.1、legacy 瞬时失败、U1–U10 未提供、P06/U-A1/U-UNKNOWN 全部列明；交叉核验 RC=0。
