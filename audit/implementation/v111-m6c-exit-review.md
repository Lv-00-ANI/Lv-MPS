# M6c 出口评审（内核更新/元进程重建/跨进程/信任隔离，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 范围 | M6c：boot_update/A0–A3/A2 契约/禁止自证/旧代保留/rollback、Stage-0 监督/控制代唯一/重启先 fence、worker/isolated spawn、跨进程通道/SCM_RIGHTS/shm/远程四态/最小授权证明/控制代交接/元进程重建、信任锚/隔离部署两轴 |
| 结论 | **M6c 通过已实现切片（M6c 条件通过）；P06/U-A1/U-UNKNOWN 未关闭；不关闭任何 MPS 整项或 G 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + M6c 冻结评审（`v111-m6c-contract-review.md`） |
| 证据边界 | 旧 309 不计；P06 recovery 集成 rebuild publish 门 blocked；U-A1 候选真实执行、U-UNKNOWN commit 故障注入未实跑；真实隔离/性能归 M8/M9 |

## 1 交付物

- 契约：M6c 4 头（`kernel/{update,process,host,trust}.h`，52 头总）；L0-16 登记。
- 实现：`src/v111/kernel/update/**`（16 ops + `lvmps_update_service_ops_v1`、`kplug_boot_update`）、`src/v111/host/{trust,host}.c`、`src/v111/kernel/process/{xproc,control_core,control_steps,control_remote,control_ops}.c`、`internal/{update,process}/**`、`kplug_control`（`lvmps_control_ops_v1`、`lvmps_xproc_*`、`lvmps_host_*`）。
- 测试：`v111-test` 364 项（含 M6c update/host/process 测试）；M6c 独立 8 探针/191 case + P06 blocked。
- 报告：`audit/implementation/v111-m6c-{contract,update,host}-report.md`、`v111-m6c-integration-report.md`；独立验证 `audit/verification/v111/M6c/**`；本文件。

## 2 Lead 最终冻结复跑（VM1 / lead-final3）

- `/var/tmp/lead-final3.log`：`v111-test` **364/364**、`v111-harness` 31/31、`v111-plugins` 13 kplug+8 examples、`v111-check` 172/52、ascii 184、doc、lock；legacy 首次 1 transient，重跑 failures=0。
- SHA：`liblvmps_v111.a=79bc5d5b…345d`、`libcic.a=360eb27c…aa83`、13 kplug 已记录（boot_update 427abb3f…、control 99bb44c8…）。

## 3 独立验证 signoff（m6c-verifier）

- **Signoff run**：`audit/verification/v111/M6c/runs/20261219-m6cv-vm1-signoff-02/`（全新 BUILD `/var/tmp/lv-mps-m6cv-vm2`；tree_hash `96947486546522e5`（status||diff 口径）；commit e1f1a39 dirty）。
- **P01–P05/P07/P08 191/191 checked pass**：P01 22、P02 27、P03 51、P04 22、P05 49、P07 10、P08 10；无 fail/error/timeout/signal；`legacy_309_counted=false`、`closes_any_mps_or_gate=false`。
- **P06 显式 blocked**：recovery 集成 rebuild publish 门（U-REBUILD-FULL，源未实现；1 expected/0 checked，不计通过）。
- **EU**：EU1/2/3/5/6/7/8/9/10 pass；**EU4 blocked**（含 P06）。
- **MPS 切片**：MPS-19/31/49/51 pass；**MPS-12/48 blocked**（其 M6c 切片含 P06）。
- **SHA 核对**：freeze 清单 `audit/verification/v111/M6c/freeze-sha-vm1.txt` 15/15 逐项一致（`result.json.freeze.all_match=true`；lib `79bc5d5b…`/libcic `360eb27c…`/13 kplug）。同门较早 run-01（tree 8959d277…）保留。
- 独立 oracle O1–O7、独立模型 FNV/SHA-256/A2 hash/takeover digest、真实 fork/SCM_RIGHTS/store/recovery/git 夹具；不复用实现预期表/旧 309。

## 4 缺陷/口径闭环

- **V-M6c-01**（实现）：xproc connect/accept 登记竞态（accept 可能先于 peer 文件写入返回 E_OUT_OF_SCOPE）→ m6c-host 改为 tmp+O_EXCL+rename 原子发布、accept 2000ms/2ms 有界重试、/proc 消失 fallback 扫描；独立探针删除 signal 排序后 P02 27/27 稳定通过，已关闭。
- O-M6c-02：host 对 CONTROL 要求 control_fd>=0、endpoint_id!=0（restart control gen=0 也需非零 endpoint）按实现 fail-closed 接受登记。
- O-M6c-03：release_old 缺 evidence 返回 E_INTERNAL/update.args（原期望 NOT_READY/update.old_release_blocked）按 fail-closed 接受登记。
- V-M6a-01/02、M6c update 负例 reason 格式等跨 lane 修复已在最终冻结复跑中验证。

## 5 已知限制与未覆盖（M6c）

- **P06 blocked / U-REBUILD-FULL**：recovery 集成 rebuild→publish 的 ISOLATED/INCOMPLETE/BLOCKED/ALLOW_BLOCKED_AFFECTED/pending 不重放/finish 释放旧引用未经独立探针执行；MPS-12/48 不通过。
- **U-A1**：A1 仅 staged 结构自检/预算计量，未真实启动候选进程/加载候选插件；不宣称 MPS-19 全满足（M6c 切片仅已有证据）。
- **U-UNKNOWN**：commit 未知故障注入/双写者并发未实跑；release 证据来自请求必填字段。
- O/S 隔离声明：READ_ONLY_ROOT/USER+PID ns/未知 seccomp profile 不声称强制（admission REFUSE）；cgroup 仅 cgroup.procs；真实隔离/性能/Tsan 归 M8。
- 不关闭 MPS 整项/G 门；不宣称生产可用。

## 6 结论与下一步

- **M6c 通过已实现切片（条件通过）**；P06/U-A1/U-UNKNOWN 明确保留为未关闭，不计入通过。
- 下一步：M8（真实隔离/性能/N-10N/热路径测量）、M9（MPS-01–54 全量证据矩阵、补齐 P06 等待关闭项、最终审核/统一重构）。
- 本文件与全部 M6c 证据未提交；最终统一审核/重构与批准后提交。
