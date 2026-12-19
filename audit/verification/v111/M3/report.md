# M3 独立验证报告（M3.V / task-41）

| 项 | 内容 |
|---|---|
| 验证代理 | m3-verifier（独立于实现 lane） |
| 日期 | 2026-12-19 |
| 范围 | D13 v1.11 M3 切片：MPS-01/04/10/11/21/25/26/27/30/45/47；协议/装配/槽位/交接/生命周期/retire/MPS-21。**不关闭任何 MPS 整项或 G 门。** |
| 状态 | **M3.V 独立验收在声明范围内通过（M3 切片；signoff run 20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01：10 探针全 pass、540/540、EU1–EU9 全通过、无 fail/error/blocked/timeout/signal；tree_hash fe7403436d15efb7、lib SHA-256 973bc310…8dc50、kplug SHA 与 lead 冻结快照一致）**；不关闭任何 MPS 整项或 G 门。 |
| 写区 | audit/verification/v111/M3/**、tests/v111/independent/m3/**；未改实现/公共头/Makefile/旧树/external/D13；未提交。 |

## 1 结论摘要

- **正式 real-abi signoff（新 run-id，全新私有 BUILD=/var/tmp/lv-mps-m3v-signoff）**：runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/；10 探针全 pass、**540/540 cases**、EU1–EU9 全通过、MPS 切片 11 项全通过、无 fail/error/blocked/timeout/signal、legacy_309_counted=false；result.json.exit_criteria 为判定权威。
- 冻结目标核对：commit e1f1a39dc7b5057e27a200eda804ed88c39ea408、tree_hash fe7403436d15efb7（dirty 未提交）、liblvmps 973bc31004ac0201b2794102c1f46d4edd3bd8ece0dce23d6c543a3a5ad8dc50、libcic fba3893013a37ddfb33756b2e79f3689bb5624442340dac3f372c644531ac0b0、kplug_protocol_system 458a9dfe…、kplug_slots_handover 3ea14745…、kplug_lifecycle b509475b…、kplug_meta_loader 087fb3e2…、kplug_type_system 902c75d8… —— 与 lead 冻结快照 SHA 逐一一致。
- 缺陷闭环：L0-M3-01（merge_config provenance UAF，P03 SIGSEGV）与 L0-M3-02（begin 接受全空 body）均由 m3-protocol 修复并经 P03 复测通过（见 §5）。
- 范围：仅 D13 v1.11 M3 切片（协议/装配/槽位/交接/生命周期/retire/MPS-21；MPS-01/04/10/11/21/25/26/27/30/45/47 的 M3 部分）；**不关闭任何 MPS 整项或 G 门**；不宣称生产可用/全量完成。
- planning-02：M3-P09 12/12、M3-P10 8/8，EU 全为“未执行（仅自检，非验收）”；planning-01 保留作历史（R8 探针断言 bug 已修正）。

## 2 范围、独立性、方法

- 权威：D13 v1.11、P-013、T5、冻结 M3 10 头与 M1/M2 头、v111-m3-contract-review.md 裁定、m3 实现 lane 对齐约定（仅用于明确头未钉死处的观察口径，不替代头）。
- 独立性：探针只 include 公共头与探针本地头；哈希/层号/可达集用探针侧独立模型（m3_proto_model.c、m3_unit_model.c）复算；不读实现内部状态/预期表；静态探针 S1–S12 校验来源与边界。
- 运行器：tests/v111/independent/m3/scripts/run_all.py；证据 append-only；超时/信号/启动/编译失败不计成功拒绝；pass 摘要经后置计数/退出码/超时校验。
- 服务加载：真实内核插件加载器加载 kplug_protocol_system/slots_handover/lifecycle；经公开零参入口函数取 ops；公开 configure 接线（assembly 经同键服务表与 protocol_system/constraint/slots 关联）；不 dlsym 非公开符号。

## 3 开发期预对接（非 signoff，仅记录过程）

- 开发期使用 /var/tmp 独立构建与临时 smoke 脚本迭代探针；期间的失败逐项定位为探针自身问题（helper 未回传 diag、未 memset out/struct_size、worked example major/minor、prepare.handover_class 语义、O6 DRAINED 口径等；均已修正并同步 oracle），不作为实现缺陷。源码快照 dry-run（/var/tmp/m3-snap，独立构建，无 .git）最终 540/540，仅用于验证运行器/探针链路，不计入签收。
- 命中并闭环的 2 个实现缺陷/偏差见 §5；均经 P03 在正式构建上复测通过。

## 4 正式 signoff run

| 项 | 内容 |
|---|---|
| run-id | 20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01 |
| 证据目录 | audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/（env.md、result.json、summary.md、raw/ 12 文件） |
| 命令 | make -j8 BUILD=/var/tmp/lv-mps-m3v-signoff/lib v111-build v111-cic v111-plugins（由 run_all.py 调起）；python3 tests/v111/independent/m3/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m3v-signoff |
| 环境 | WSL2 Ubuntu，GCC 11.4.0，GNU Make 4.3，git 2.34.1，CPython 3.10.12 |
| 目标 | commit e1f1a39d… dirty=true，tree_hash fe7403436d15efb7；liblvmps 973bc310…8dc50；libcic fba38930…ac0b0；kplug_protocol_system 458a9dfe…、kplug_slots_handover 3ea14745…、kplug_lifecycle b509475b…、kplug_meta_loader 087fb3e2…、kplug_type_system 902c75d8…（与 lead 冻结 SHA 一致） |
| 判定 | 10 探针全 pass；540/540；EU1–EU9 通过；MPS 切片 11 项通过；0 fail/error/blocked/timeout/signal；exit 0；legacy_309_counted=false |

逐探针：P01 75、P02 64、P03 45、P04 54、P05 75、P06 82、P07 66、P08 59、P09 12、P10 8（P09/P10 为静态与运行器自检，不单独构成实现验收）。

| EU | 状态 | 探针 |
|---|---|---|
| EU1 协议定义/内容身份/兼容性/模块组谓词 | 通过 | P01、P09 |
| EU2 实例/系统/域表/元协议治理 | 通过 | P02、P09 |
| EU3 装配九阶段/四段来源/逆序撤回 | 通过 | P03、P09 |
| EU4 槽位五态/lease/稳定代理/身份敏感 | 通过 | P04、P09 |
| EU5 交接全程/fence/commit 重验/普通 vs 受控 | 通过 | P05、P09 |
| EU6 生命周期 stop/drain/END/移交/服务权分离 | 通过 | P06、P09 |
| EU7 retire tombstone/引用拒绝/base 不退休/不复活 | 通过 | P07、P09 |
| EU8 MPS-21 单元/原子/层号/可达集/环/层号不作优先级 | 通过 | P08、P09 |
| EU9 静态面/独立性/无假通过/运行器自检 | 通过 | P09、P10 |

MPS 切片（仅 M3 切片；不关闭整项/G 门）：MPS-01/04/10/11/21/25/26/27/30/45/47 均“通过（M3 切片）”，映射见 result.json.mps_slice 与 acceptance-plan.md §2。

## 5 缺陷与闭环

| 编号 | 类型 | 描述 | 状态 |
|---|---|---|---|
| L0-M3-01 | 实现缺陷（assembly） | asm_merge_config_op 返回的 lv_config_provenance 字符串指针指向已 free 的 tmp（use-after-free）；P03 在 merge_config 后读 prov.key 触发 SIGSEGV。已报 m3-protocol；修复为服务自有 merge_buf 持久化（有效期至下次 merge_config/destroy），ASan 63/0。 | **已闭环**：重建后 P03 的 provenance 读取全部通过（A3） |
| L0-M3-02 | 实现偏差（assembly） | begin 接受全空 body（7 类数组全 0、仅合法 config）并创建 READY attempt；与 assembly.h 头注释 “request: ... empty body ... → E_OUT_OF_SCOPE/assembly.scope or E_TYPE_MISMATCH/assembly.request” 不符。P03 case begin_empty_body_rejected 命中（err=0）。已报 m3-protocol；修复为返回 E_TYPE_MISMATCH/TYPE_MISMATCH/detail=assembly.request、不创建 attempt（64 checks/0）。 | **已闭环**：重建后 P03 begin_empty_body_rejected 通过 |
| （探针侧） | 验证工具缺陷（非实现） | P01/P02/P04/P05/P07 等探针早前失败经定位为探针自身问题：helper 未回传 diag、未初始化 out struct_size、worked example major/minor 推导、P05 prepare.handover_class 需为槽位旧 class、O6 规则修正等；均已修正并同步 oracle。未计为实现缺陷。 | 已修正 |

## 5.1 头未钉死处的实现约定（独立验证知悉并已按此断言）

- 装配 config 校验/合并在 begin 阶段完成（早于 stage 1；违例不创建 attempt，fail-closed）；stage 1 记录冻结版本与计数。P03 的 config 负例走 merge_config 与 begin；不要求“先创建 READY attempt 再在 stage 1 拒绝”。
- 槽位：prepare.handover_class 取槽位旧 class，新 class 在 compat.new_handover_class；info.handover_class 为旧 class；同一槽位仅一个未完成交接；ISOLATED 后槽位 DRAINED；abort 失败 detail=handover.abort（重验失败时 last_revalidate 记录非 LEGAL）；retire 残留仅由 probe old_* 与旧代 live lease 判定。
- 生命周期：create_task parent 允许 READY/RUNNING（CREATED 拒绝）；END receiver 需 READY/RUNNING（DRAINING/DRAINED 视为非存活）；drain DRAINED 仅由 in_flight/pending_writes/background 三类决定（见 §2/O6 裁定）；transfer 发 OWNER_TRANSFERRED + REAUTH_REQUIRED(SAME_GENERATION)；子任务直接 owner 为创建者，带 CHILDREN 转移后可为 receiver 或创建者（单一有效 owner）。
- retire：SUPERSEDED 但未 tombstone 的旧 type 仍视为 checker 绑定（先 retire type 再 retire checker）；guard NULL → E_NOT_READY/retire.guard；unload_checked 仅查 guard PLUGIN hold，checker 绑定由 retire_checker 拒绝。
- meta_loader ext：get_hook_ops 对无 hook 族返回 E_OUT_OF_SCOPE；resolve_symbol 缺符号 → E_OUT_OF_SCOPE/MISSING_COVERAGE；unload_checked 有 hold → E_DRAINING/NOT_READY/retire.refs 且保持 ACTIVE。

## 6 未覆盖与风险（显式）

1. 不关闭任何 MPS 整项或 G 门；仅 M3 切片。
2. M6b/M6c 持久 tombstone/retirement record、恢复/崩溃切面；M4 用户授权/多来源/非受限；M5 依赖视图 D/R/V；M7 Python 桥；M8 跨进程/隔离/真实并发压力/性能/TSan；A0–A3 实际运行；TRIAL_ONLY 对外部效果的强制（M6a）；内部递归终止证明；断电/签名/GPU/Lean 等外部项。
3. 真实 type/checker/auth 绑定语义由 M2/M4 服务承担；M3 验证 handover 在 revalidate 回调非 LEGAL/非 OK 时 fail-closed 与证据记录。
4. 单元行为层（根不内联领域规则、面孔不复制选择）仅按公开记录作结构/行为观察，未执行单元实现；内部递归未验（限制 flags 固定置位）。
5. 真实 ABI signoff 依赖 lane 停写与 lead 冻结；WSL 构建锁竞争可能延迟。
6. 旧 309、旧 expected.json、实现预期表不计入证据。
7. 并发/交错：M3 探针为单进程确定性顺序与少量交错（handover 租约/候选未停重试、双组/双域/双实例）覆盖；未做线程压力、TSan/ASan 全量插桩（实现 lane 自测另有 ASan 局部验证）、崩溃恢复或跨进程。
8. 真实 ABI signoff 使用单一冻结快照（M3+M4 共享）与全新私有 BUILD；run-id/tree_hash/lib/kplug SHA 回填后为准。

## 7 复跑

```sh
make -j8 BUILD=/var/tmp/lv-mps-m3v-signoff/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m3/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m3v-signoff
python3 tests/v111/independent/m3/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m3v-plan
```

## 8 签收

- **结论**：M3.V 独立验收在声明范围内通过（M3 切片）；正式 signoff run 20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01，540/540，EU1–EU9 全通过，目标 SHA 与 lead 冻结快照一致。**不关闭任何 MPS 整项或 G 门**；不宣称生产可用/全量完成。
- **残余/未覆盖**：见 §6；M6b/M6c/M4/M5/M7/M8、A0–A3 实际运行、TRIAL_ONLY 强制、内部递归终止证明、崩溃/跨进程/压力/TSan、断电/签名/GPU/Lean 等不在 M3 范围。
- **状态**：M3 实现 lane 已停写；本报告与证据为最终态（未提交；由 lead 按流程审核/提交）。
