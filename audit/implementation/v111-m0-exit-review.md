# M0 出口评审（机制内核，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-18 |
| 范围 | M0：固定点、最小执行核心、C 装载/映像/Stage-0 A0/git 只读、构建与测试基础设施 |
| 结论 | **M0 通过（M0 范围内）；未发现实现缺陷**；不宣称 MPS-01–54 整项通过或生产可用 |
| 设计权威 | D13 v1.11 + P-013 + 已批准契约；旧 309 项不计入 |

## 1 交付物

- 契约：`include/lvmps/**`（19 头 + README）；M0 契约冻结；契约变更 L0-01（`lv_bytes_out *out`）已登记。
- 实现：`src/v111/fp/**`（arena/handle/clock/judge/channel）、`src/v111/kernel/cell/**`（CellCore/fault_log/gate）、`src/v111/boot/**`（plugin_loader/image/boot/git_cli）、`src/v111/abi/contract.c`、`src/v111/internal/**`。
- 构建/测试：`Makefile`（显式/自动发现隔离旧树、构建锁、legacy 保留）、`scripts/**`、`tests/v111/{unit,negative,adversarial,harness,fixtures}`、`tests/v111/independent/**`。
- 证据/报告：`audit/implementation/v111-m0-{contract,fp,gate,boot,build}-report.md`、`v111-m0-contract-review.md`、`audit/verification/v111/M0/**`。

## 2 Lead 复跑证据

- Lead 独立 BUILD `/var/tmp/lv-mps-lead-m0-final`：
  - `v111-test` **43/43 PASS**（unit 17/17、negative 17/17、adversarial 9/9），`RC_V111_TEST=0`；
  - `v111-harness` **14/14 PASS**，`RC_V111_HARNESS=0`；
  - `check-ascii`、`check-doc`、`lock-test` 均通过（RC=0）；
  - legacy 309 项仅历史参考，未计入 v1.11 证据；
  - 日志 `/tmp/lead-m0-final.log`（WSL）。
- m0-contract 复核：16:02 同 BUILD 再跑 43/43；源码/测试与最终快照一致。
- 独立验证最终 run：`20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03`（`result.json` EC1–EC7 全部“通过”）。

## 3 独立验证覆盖（m0-verifier）

| 验收单元 | 证据 | 结果 |
|---|---|---|
| EC1 固定点 | P12 18/18（arena/handle/clock）；P01–P02 适配器交叉 | 通过 |
| EC2 调用门 | P14 12/12（拒绝零回调、quota 并发、hook 改版本→提交点拒绝、finish 幂等/冲突、UNKNOWN、故障满、过期） | 通过 |
| EC3 故障事实 | P13 8/8（append-only、reserved、256B、满时旧记录不变、无删除 API、并发） | 通过 |
| EC4 构建/树隔离 | P06 33/33、P07 8/8、P08 5/5、P09 5/5 | 通过 |
| EC5 合成内核插件装载 | P15 10/10、P16 12/12（Stage-0 A0）；P05 显式 blocked（真实 loader 由 P15/P16 覆盖，替换属 M3/M6c） | 通过 |
| EC6 旧 309 不计 | P08 5/5（不读旧 expected、不调旧 runner） | 通过 |
| EC7 诊断/证据自检 | P10 6/6、P11 9/9 | 通过 |
- 模型自检 + 变异 33/33 被检出（探针有效性，非验收证据）。
- 结论：在 M0 声明范围内未发现实现缺陷；独立验证修正的 10 项均为探针自身 oracle/映射/时序问题（详见 `audit/verification/v111/M0/report.md`）。

## 4 冻结与已知裁定

- 冻结：M0 公共头/ABI、机制内核边界、门/故障/Cell/loader/Stage-0 A0 契约；后续变更需 L0/lead 显式契约变更并登记。
- 契约变更 L0-01：`lvmps_git_read_file` 改为 `lv_bytes_out *out`；cap 不足零写入、`out->len=required`、`E_ARENA_FULL`；实现/测试/独立验证已对齐。
- 接受 m0-fp Q1–Q14 与 m0-gate/m0-boot 的实现口径（详见各报告）：arena 控制块不计 capacity；句柄 owner 结构校验/门查 actor；channel hold 单接收者语义（M0）；M0 仅受限 Cell；ticket tombstone 不回收；UNKNOWN=REPORT；gate 拒绝记故障事实（满则 FAULT_UNRECORDED）；boot A0-only、不写 fault log、不验签；loader 失败留 FAILED 记录；USER 角色 M0 拒绝。
- 已知实现约定：测试夹具编译关闭 `-Wmissing-prototypes`/`-Wunused-function`（其余 `-Werror`）；M1 可收敛。

## 5 未覆盖 / 后续里程碑

- M6c/M8：Stage-0 A1–A3、旧代保留/回滚/前滚、元进程重建、真实多进程监督/重启、跨进程通道。
- M1/M2：真实类型注册、CIC 前端/判定池、基础类型/检查器、初始材料/最小受治理闭环。
- M4：真实内核默认授权、用户授权绑定、多来源独立授权、非受限模式授予。
- M6a：持久化故障/处置插件、outbox、待定/对账。
- M6b：git 写入/段归档、制品内容 digest/定位、真实签名校验/信任锚、存储能力/降级。
- 未做 TSan/全面 ASan、断电耐久、高频性能预算、不可信隔离部署；MPS 整项证据在 M9 给出。
- 旧 309 项仅作历史参考，不计入 v1.11 证据。

## 6 结论与下一步

- **M0 出口通过（M0 范围）**；可进入 M1（初始材料/最小受治理闭环）。
- M1 首步：M1 契约（plugin/type/checker/auth/disposal、类型注册记录、基础类型目录、CIC 最小接入、初始材料与启动顺序）+ 实现 + 独立验证；M2/M3/M4/M6b/M7 按 DAG 推进。
- 本文件与全部 M0 证据未提交；待最终统一审核/重构与批准后提交。
