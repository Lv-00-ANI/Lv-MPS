# M6c 独立验证（M6c.V / task-65）

| 项 | 内容 |
|---|---|
| 验证代理 | m6c-verifier（独立于 m6c-contract / m6c-update / m6c-host） |
| 论域 | D13 v1.11 M6c 切片：内核更新 A0–A3/A2 契约/禁止自证/commit CAS/旧代保留/rollback 新代/retire hold release；Stage-0 监督/控制代唯一/重启先 fence/worker 与 isolated spawn；跨进程通道/SCM_RIGHTS/shm/远程四态/最小授权证明/控制代交接 6 步/元进程重建 6 步；信任/隔离两轴/不验签/实际隔离。MPS-12/19/31/48/49/51 仅 M6c 切片。 |
| 状态 | **正式 real-abi signoff 通过（M6c 切片，VM1 冻结，2026-12-19）**：run `20261219-m6cv-vm1-signoff-02`（官方；全新 BUILD `/var/tmp/lv-mps-m6cv-vm2`；更早 `signoff-01` 同 SHA/同判定保留）；P01–P05/P07/P08 全 pass、P06 显式 blocked（U-REBUILD-FULL）；191/191 checked pass；15/15 产物 SHA 与 lead VM1 冻结值逐项一致；HEAD e1f1a39dc7b505… dirty、tree_hash 96947486546522e5。不关闭任何 MPS 整项或 G 门。 |
| 写区 | `audit/verification/v111/M6c/**`、`tests/v111/independent/m6c/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交。 |

## 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划 | acceptance-plan.md |
| 独立 oracle O1–O7 | oracle/ |
| 证据模板 | evidence-template.md |
| 外部依赖登记 | dependency-registry.md |
| 探针/独立模型/夹具/运行器 | `tests/v111/independent/m6c/` |
| 规划/静态 run（非验收） | runs/<run-id>-planning-XX/ |
| 正式 real-abi signoff run | `runs/20261219-m6cv-vm1-signoff-02/`（及同判定的 `…-signoff-01/`） |
| 冻结 SHA 清单（VM1） | `freeze-sha-vm1.txt` |
| 非验收 runs（planning / dry） | `runs/20261219-…-planning-01/`、`runs/20261219-m6cv-dry-01..05/`（保留未删） |
| 最终报告 | report.md |

## 对接状态

- 2026-12-19：m6c-update（task-61）与 m6c-host（task-62）停写；V-M6c-01（xproc 登记竞态）由 m6c-host 修复，本代理删去 P02 外部排序后复验 27/27 通过（dry-04/05、正式 run）。lead 正式冻结 VM1（lead-final3）后，本代理以全新 BUILD `/var/tmp/lv-mps-m6cv-vm1` + 新 run-id 执行 `run_all.py --backend real-abi --freeze-sha audit/verification/v111/M6c/freeze-sha-vm1.txt`：all_pass=true、build_ok=true、15/15 SHA 一致（`checked=15 all_match=True`），结果见 `runs/20261219-m6cv-vm1-signoff-02/`（及同等 `…-signoff-01/`）。
- 切片结果：EU1/2/3/5/6/7/8/9/10 pass；EU4 与 MPS-12/MPS-48 记 blocked（其切片含 P06 的 recovery 集成 rebuild publish 门，未由独立探针执行）；MPS-19/31/49/51 pass。不关闭整项/G 门。
- 限制/未覆盖继续登记：U-A1（A1 未启动候选真实代码）、U-UNKNOWN（commit unknown 未故障注入实跑）、U-REBUILD-FULL（P06 blocked）、U-ISOLATION-OS、U-SIGNATURE、U-POWER/PERF、U-OTHER-GATES；见 report.md §3。控制初始发布=首次 allocate、takeover digest 由探针独立实现并与服务接受比对一致（P05.T06 通过）。