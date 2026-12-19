# M9 签收运行索引与证据交叉核验（M0–M8，REV 1.0）

> 由 M9 独立核对各 milestone 出口评审、report 与 signoff/rerun `result.json` 生成；不替代原 run 的 result.json。M9 不改 M0–M8 写区。版本：2026-12-19 REV 1.0（final4 统一复跑 + M8 signoff 已并入）。

## 1 原 signoff runs（过程证据；M0–M7）

| 里程碑 | run-id | tree_hash | lib SHA-256 前缀 | 探针 | expected | checked | pass | blocked | fail | 出口判定摘要 | 备注 |
|---|---|---|---|---:|---:|---:|---:|---:|---:|---|---|
| M0 | `20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03` | `467bc26dbbf91fe7` | `58c18feb0670dddb…` | 16 | 165 | 164 | 164 | 1 | 0 | EC1–EC7 全部通过（EC5 由 P15/P16 直接公共 ABI 支撑） | M0-P05（抽象端口模型适配器）blocked 属模型自检，不作实现证据；report 说明 EC1–EC7 通过。 |
| M1 | `20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01` | `5a999bc3694c3f6b` | `11f33324b605dab3…` | 11 | 202 | 202 | 202 | 0 | 0 | EU1–EU8 全部通过 | — |
| M2 | `20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02` | `a24f7af6d50eb26e` | `3dbe5aeb82af24dc…` | 11 | 287 | 287 | 287 | 0 | 0 | EU1–EU8 全部通过 | 同树 run-01 因 env 样板沿用 M1 文本，不计最终证据。 |
| M3 | `20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01` | `fe7403436d15efb7` | `973bc31004ac0201…` | 10 | 540 | 540 | 540 | 0 | 0 | EU1–EU9 全部通过 | M3 冻结树早于后续 M5/M6a/M6c；本 M9 需在最终树复跑。 |
| M4 | `20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01` | `897efd7422287c78` | `88cdd725044feffe…` | 13 | 460 | 460 | 460 | 0 | 0 | EU1–EU9 全部通过 | m4 exit review §8 指定本 run 为第二版最终 signoff；M4/README.md 仍指 run-06（fe740343）属文档陈旧，需修正。 |
| M5 | `20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02` | `4b411115892d1382` | `79bc5d5bf89a0cf5…` | 9 | 311 | 311 | 311 | 0 | 0 | exit_criteria.pass=true；P01–P09 pass | m5-verifier 元数据修正后重出的 signoff-of-record：mps_slice 恰为 MPS-03/09/10/36/37/38 六项、eu_map 为 M5 EU1–EU7；build_rc=0/compile_rc=0；311/311 pass；15/15 产物 SHA 与 VM1 冻结清单一致；source/tests 无改动（tree_hash 差异仅新增 exit-review 文档）。原 run 957223e4…-real-abi-03 探针计数有效但元数据错位，作废为历史记录；重出尝试 …-4b411115892d1382-real-abi-01（310/311，P06 因静态禁词 fail）为过程记录，不作 signoff。 |
| M6a | `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01` | `957223e4ae8e1c79` | `79bc5d5bf89a0cf5…` | 7 | 242 | 242 | 242 | 0 | 0 | exit_criteria.pass=true；P01–P07 pass | 15/15 产物 SHA 与 VM1 冻结清单一致。 |
| M6b | `20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01` | `897efd7422287c78` | `88cdd725044feffe…` | 10 | 442 | 442 | 442 | 0 | 0 | EU1–EU9 全部通过 | — |
| M6c | `20261219-m6cv-vm1-signoff-02` | `96947486546522e5` | `79bc5d5bf89a0cf5…` | 8 | 192 | 191 | 191 | 1 | 0 | all_pass=true（exit_criteria）；EU4 blocked；MPS-12/48 blocked；P06 blocked（U-REBUILD-FULL） | freeze.all_match=true，15/15 产物 SHA 一致；tree_hash 与 M5/M6a 不同（同库、不同 tree 快照），P06 不计通过。 |
| M7 | `20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01` | `897efd7422287c78` | `88cdd725044feffe…` | 11 | 363 | 363 | 363 | 0 | 0 | EU1–EU10 全部通过 | m7_bridge_self_independent_reused=false。 |

合计：106 探针；3,202 个通过 case（M0 164 + M1 202 + M2 287 + M3 540 + M4 460 + M5 311 + M6a 242 + M6b 442 + M6c 191 + M7 363）；显式 blocked 2（M0-P05 模型适配器、M6c-P06）；失败 0。**这些是原树上的分片过程证据，不是 final4 同树证据，也不是 MPS 整项通过。**

## 2 final4 统一复跑（M9/reruns；signoff-of-record for slices on final4）

> lead 2026-12-19 冻结 final4（lib 280ec15c…；15 项 SHA 见 `freeze-sha-final4.txt`）。M9 在最终树以独立 BUILD `/var/tmp/lv-mps-m9-*` 复跑 M0–M7；输出先落 `/var/tmp/lv-mps-m9-runs/<M>` 再复制到 `audit/verification/v111/M9/reruns/<M>/`，不改任何 suite 写区。

| 里程碑 | 复跑 run-id | tree_hash | lib 前缀 | probes | exp | chk | pass | blocked | fail | 结果 / 说明 |
|---|---|---|---|---:|---:|---:|---:|---:|---:|---|
| M0 | m9-final4-real-abi-01 | 1ac09a9f2c867f6a | 16 | 132 | 131 | 128 | 1 | 3 | **未重签/异常**：128 pass，3 fail（P07 6/8、P10 5/6），1 error（P06 timeout 600.08s），1 blocked（P05 模型适配器）；EC4/EC5 失败。P07/P10=旧探针漂移；P06=超时（补充直跑另存）。 | undefined |
| M1 | m9-final4-compat-real-abi-01 | 1ac09a9f2c867f6a | 11 | 201 | 201 | 199 | 0 | 2 | **未重签**：M9 兼容 runner（仅加 CPython embed 链接，lead 批准）。199/201；P01 26/28（count_so_files==7 vs 13 旧探针漂移）；EU1 fail；其余 10 探针全过。result mps_slice 仍全标通过→runner 元数据不一致，不据其判 pass。 | undefined |
| M2 | m9-final4-compat-real-abi-01 | 1ac09a9f2c867f6a | 11 | 287 | 287 | 287 | 0 | 0 | **pass**：M9 兼容 runner（仅链接修复）；287/287；11/11 探针；EU1–EU8 通过。 | undefined |
| M3 | m9-final4-real-abi-01 | 4ef41b76e1659600 | 10 | 540 | 540 | 540 | 0 | 0 | **pass**：540/540；10/10 探针；EU1–EU9 通过。 | undefined |
| M4 | m9-final4-real-abi-01 | 4ef41b76e1659600 | 13 | 460 | 460 | 460 | 0 | 0 | **pass**：460/460；13/13 探针；EU1–EU9 通过。 | undefined |
| M5 | m9-final4-real-abi-01 | 1ac09a9f2c867f6a | 9 | 311 | 311 | 311 | 0 | 0 | **pass**：311/311；9/9 探针；mps_slice=MPS-03/09/10/36/37/38。（M9 兼容副本仅改 SCRIPT_DIR/RUNS_DIR） | undefined |
| M6a | m9-final4-real-abi-01 | 1ac09a9f2c867f6a | 7 | 242 | 242 | 242 | 0 | 0 | **pass**：242/242；7/7 探针。（M9 兼容副本仅改 SCRIPT_DIR/RUNS_DIR） | undefined |
| M6b | m9-final4-real-abi-01 | 4ef41b76e1659600 | 10 | 442 | 442 | 442 | 0 | 0 | **pass**：442/442；10/10 探针；EU1–EU9 通过。 | undefined |
| M6c | m9-final4-real-abi-01 | 2a5c0c93a5459d67 | 8 | 192 | 191 | 191 | 1 | 0 | **pass with blocked**：191 checked pass + P06 blocked(checked=0)；EU4 blocked；MPS-12/48 blocked；freeze 15/15 all_match=true。（M9 兼容副本仅改 SCRIPT_DIR/RUNS_DIR） | undefined |
| M7 | m9-final4-real-abi-01 | 1ac09a9f2c867f6a | 11 | 363 | 363 | 363 | 0 | 0 | **pass**：363/363；11/11 探针；EU1–EU10 通过。 | undefined |

说明：
- 所有复跑均链接 lib `280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f`（final4，crosscheck 校验）。
- **tree_hash 分批不同**：1ac09a9f（M0/M1/M2/M5/M6a/M7，约 13:39–13:52）、4ef41b76（M3/M4/M6b，约 13:43–13:46）、2a5c0c93（M6c，约 13:54）。原因：运行期间验证文档（M8 signoff/report、M9 reruns 复制等未跟踪 audit 文件）持续增加；**source/tests 已由 lead 冻结（source/tests 停写），lib SHA 全程一致**；tree_hash 不是同一值，最终证据以 15 项产物 SHA + lib 280ec15c 为锚。
- M1/M2 原始 runner 在 final4 上因链接缺 CPython embed 库而 blocked（见 `M1/m9-final4-real-abi-01`、`M2/m9-final4-orig-real-abi-01`）；经 lead 批准后仅对 M1/M2 的 M9 兼容副本追加 `python3-config --embed --ldflags`（不改探针/断言/oracle/原文件），重跑为上述 compat run。
- M5/M6a/M6c 原 runner 硬编码各自 runs 目录；M9 用 `scripts/prepare_rerun_runners.py` 复制到 `/var/tmp/lv-mps-m9-tools/<m>/`，仅将 `SCRIPT_DIR`/`RUNS_DIR` 指向原脚本目录与 `/var/tmp` 输出目录，原 runner 未改。
- 复跑命令/脚本见 `verification-log.md` §5；所有复跑原始日志在 `M9/reruns/<M>/<run-id>/raw/`。

## 3 M8 signoff（final4；独立 m8-verifier）

| 项 | 值 |
|---|---|
| run-id | `20261219-m8v-vm1-signoff-02`（`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/`） |
| tree_hash / date | `bcb3b96f20d716dc` / 2026-12-19T05:30:53Z |
| 探针 | P01 21/21、P02 24/24、P03 **17/19 fail 2**、P04 14/14、P05 11/11、P06 **9/10 fail 1**、P07 14/14 |
| 计数 | **113 checks / 110 pass / 3 fail / 0 blocked**；all_pass=false；all_executed=true；budget_declared=false；mps17_pass=false；closes_any_mps_or_gate=false |
| 冻结 | 15/15 SHA 与 final4 一致（all_match=true） |
| EU | EU1/2/4/5/6/8/9 pass；**EU3 fail、EU7 fail**（V-M8-01 严格热路径不成立） |
| MPS 切片 | MPS-02 pass、MPS-07 pass（隔离栅栏）、MPS-12 pass、MPS-51 pass；**MPS-17 observations_only（U9 未声明，不通过）**；**MPS-48 not_executed/blocked**；不关闭整项/G 门 |
| 关键发现 | **V-M8-01**：稳态 gate.invoke 逐 op pthread_mutex_lock/unlock（bounded-ticket 10/op，真实 type/auth 14/op）+ clock_gettime 2/op；静态可达 clock_gettime@clock.o、pthread_mutex@cell_core.o/fault_log.o；零目标 B0 违例位 24（LOCKS+CLOCKS）；仅分配/syscall/meta 为 0 项成立。gate ticket 墓碑不回收（设计评估项）。 |
| 证据 | `audit/verification/v111/M8/report.md`、`audit/implementation/v111-m8-exit-review.md`、`audit/implementation/v111-m8-{isolation,perf}-report.md` |

## 4 交叉核验发现（最终）

1. **统一复跑后的同树结论**：M2–M7 及 M8 的声明切片在 final4（lib 280ec15c）上全部重复通过（M6c 同 P06 blocked）；M0/M1 重跑出现旧探针漂移/超时，未重签——不得把原 M0/M1 signoff 当成 final4 同树证据，也不得把漂移算作实现失败或通过。
2. **M0 final4 重跑异常**：P06 build_lock_probe `rc=None timed_out=True elapsed=600.08s`（runner 硬编码 600s；B1–B2/B2c clean/v111-build/v111 等已 pass；补充直跑另见 `reruns/M0/supplemental-M0-P06-direct.log`）；P07 fail 6/8：T2 listed=105/disk=118、T1（lead 已核对 final4 Makefile 用 find 自动发现，host.o/perf_diag.o 已编译 → **旧静态探针过期，非构建漏编**）；P10 fail 5/6：C4 lib 中 `lvmps_fault_action_from_disposition` 命中 forbidden_syms（**M6a 合法公共符号；旧探针漂移**）。lead 裁定：记录为「旧探针漂移/未重签」，不隐去、不当实现失败、不算通过；不改 M0 写区。
3. **M1 final4 兼容重跑异常**：P01 26/28 失败 2 case：`fault_copy_plugin_dir`/`fault_missing_artifact_setup` 期待 `count_so_files(tmpdir)==7`，final4 kplug 为 13 个 .so（新增 protocol_system/lifecycle/slots_handover/deps/boot_update/control 等合法插件）→ 旧探针漂移，未重签；其余 10 探针全部通过（199/201）。另：M1 result.json 的 `mps_slice` 仍无条件标 10 项“通过”而 EU1 失败→runner 元数据不一致，不作为 pass 依据。
4. **M2 兼容重跑**：仅链接修复后 287/287 全过；原 runner blocked 重跑保留（`reruns/M2/m9-final4-orig-real-abi-01`）。
5. **M5 元数据已闭环（重出 signoff run 4b411115…-real-abi-02）**：原 run 957223e4…-real-abi-03 的 result.json mps_slice/eu_map 为 M6a 内容，作废为历史；重出 run mps_slice 恰为 MPS-03/09/10/36/37/38、311/311、15/15 SHA 与 VM1 一致；final4 重跑 311/311 再证。
6. **M4 README 陈旧**：README 仍写 fe740343-real-abi-06；exit review §8 指定 897efd74-real-abi-01 为第二版最终 signoff；M9 采用后者 + final4 重跑 460/460。
7. **M6c P06 blocked / MPS-12、48**：原 signoff 与 final4 重跑均 P06 blocked(checked=0)、EU4 blocked、MPS-12/48 blocked；`all_pass=true` 不改变 blocked 事实。M8 给 MPS-12 真实多进程切片 pass，但不关闭整项。
8. **MPS 整项不得由切片关闭**：所有 milestone report/exit review 一致声明；M9 最终 0 项 pass。
9. **旧 309 项不计**：全部 signoff/rerun `legacy_309_counted=false`。lead final4 首次 legacy 因负载瞬时失败 1 项（test_integration_handover:712 err_draining>=1），同 BUILD 重跑 failures=0、standalone failures=0；该 legacy 瞬时失败记录保留，不进入 v1.11 证据，也不计通过或失败结论。
10. **M8 未关闭**：all_pass=false；V-M8-01 严格热路径不成立；MPS-17 不通过（U9 无预算 + strict-hot fail）；MPS-48 blocked；EU3/EU7 fail；不关闭任何 G 门。
11. **文档/流程缺口**：无顶层 `audit/verification/v111/README.md`（本 M9 提供基线）、无 `gate-reports/G0..G8.md`；无书面豁免。
