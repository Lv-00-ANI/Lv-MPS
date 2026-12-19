# M9 MPS-01–54 逐项证据明细

**REV 1.0 — 2026-12-19**：M8 signoff 已并入；final4 统一复跑（M9/reruns）已并入。状态为**整项状态**：最终 **0 项 pass**。

状态图例：pass=全部范围有证据且无缺口（本次评测无一项满足）；partial=有切片证据但整项未覆盖；blocked=必需切片/探针显式 blocked；uncovered=无任何已落盘切片级证据。

> 证据路径约定：`audit/verification/v111/M9/reruns/<M>/<run-id>/result.json` 为 final4 统一复跑（lib 280ec15c…）；`audit/verification/v111/M8/runs/...` 为 M8 signoff；`audit/verification/v111/<M>/runs/...` 为原 milestone signoff（过程证据，尤其 M0/M1 原树；final4 重跑另有漂移，见备注）。`Mx-Pyy` 为对应 run 的探针编号。

## MPS-01

**要求（摘要）**：任务与固化插件共享契约。同一计划动态展开与固化运行比较约定观察面；旧授权不得随模板复制。

**主门**：G2　**当前状态**：`partial`

**已有切片证据与路径**：
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P06,P09；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**备注**：M3 report/result 将 MPS-01 列为 M3 切片通过；acceptance-plan 明确固化模板属 M1/M4/M5，不在 M3。

**已验证范围（切片实际覆盖）**：M3 切片：任务子 Cell/TaskPlan/plan 版本/增量修订/activate/stop/END；任务生命周期与独立边界可观察。

**未覆盖/局限**：固化模板注册/实例化、动态 vs 固化观察面对照、旧授权/额度/私有地址不继承、模板未授权/崩溃重启未验证；M3 已通过观察面仅任务侧。

**缺口与责任**：lead 指派补验（M3 协议/生命周期 + M4 授权 + M6b 持久化）；M3 需在最终统一树复跑。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-02

**要求（摘要）**：元系统不承载逐任务业务判定。固定拓扑/V/F 下增加业务请求 N，逐请求元域必经事件增量为零；边界事件对照非零。

**主门**：G2　**当前状态**：`partial`

**已有切片证据与路径**：
- **M8**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/result.json`（P03,P04；M8 mps_slice 对应项见备注；M8 报告/exit review：`audit/implementation/v111-m8-exit-review.md`）。

**备注**：M8 result mps_slice: MPS-02 pass（仅 M8 切片）；不关闭 G2。

**已验证范围（切片实际覆盖）**：M8 切片（P03/P04，mps_slice pass）：固定拓扑/V 下 N→10N 元域计数增量 0（独立拦截 socket/connect 等 + 内部 meta 计数；N/10N admits 2500/25000、meta/task 0/0）；边界变更/慢 hook 控制 note_meta/task/slow 非零；gate fast path 无元域/任务记录；真实 type/auth fast path 有观测；EU4 通过。

**未覆盖/局限**：M8 acceptance-plan/exit review 明示 U-META-FULL：无元进程暂停/租约到期/恢复后重验的完整 MPS-02 场景，不宣称全量；M8-P03 有 2 fail（V-M8-01 strict-hot：逐 op mutex+clock）、P06 有 1 fail（静态可达）——热路径严格上界不成立（详见 MPS-17）；M8 无 U9 预算；仍 partial。

**缺口与责任**：m8-verifier（M8 已完成，slice pass）；剩余 U-META-FULL/严格热路径修复由 lead 裁决；U1/U9 由用户提供。

**外部证据**：U1,U9

---

## MPS-03

**要求（摘要）**：服务解析保持域隔离。甲域更新同名实现，乙域绑定/提供者代/效果/生命周期不变；跨域解析被拒。

**主门**：G2　**当前状态**：`partial`

**已有切片证据与路径**：
- **M5（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M5/m9-final4-real-abi-01/result.json`（P01,P02；311/311 pass；9/9 探针；mps_slice=MPS-03/09/10/36/37/38）。原 signoff：`audit/verification/v111/M5/runs/20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02/result.json`（保留为过程证据）。

**备注**：M5 探针本体 P01/P02 与报告/acceptance-plan 一致（声明 MPS-03/09/10/36/37/38）；缺陷是 runner 元数据。

**已验证范围（切片实际覆盖）**：M5 切片：realm 必填无裸名；甲乙域不合并；同名异协议冲突；乙域缺提供者显式 UNSATISFIED；更新甲域不改变乙域绑定；父子视图隔离；状态区分。

**未覆盖/局限**：重启后域身份/绑定保持与域映射迁移中断未验证（M5 将持久/崩溃归 M6b，M6b mps_slice 未列 MPS-03）；M5 元数据错配已闭环：m5-verifier 重出 signoff run-02 的 mps_slice 正确，final4 重跑 311/311。

**缺口与责任**：M6b（重启持久化）或 lead 指派；M5 final4 已重跑通过其切片。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-04

**要求（摘要）**：协议先于实现，配置可追溯。交换装配输入次序不改变结果；缺协议与作用域矛盾不能发布；四段来源/内容地址可查。

**主门**：G2　**当前状态**：`partial`

**已有切片证据与路径**：
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P01,P02,P03,P09；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M3 切片：装配九阶段、四段来源、排列不变、内容变化可观察、缺协议不发布、作用域矛盾拒绝、逆序撤回、旧服务保留、无半发布。

**未覆盖/局限**：装配各阶段崩溃/重启后无部分可见服务、存储写失败时旧版本保留未验证（M3 将崩溃切面归 M6b；M6b mps_slice 未列 MPS-04）；M3 未在最终统一树复跑。

**缺口与责任**：M3（协议/装配）+ M6b（崩溃/存储失败）或 lead 指派

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-05

**要求（摘要）**：生效前校验授权包含。有效范围内恰执行一次；明确越界与未覆盖原因可区分且均零效果；缺键/空集/过期/版本不符不执行。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。

**备注**： M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M1 切片（result.json.mps_slice）：授权包含校验先于效果；越界与未覆盖原因区分；缺键/空集/版本不符零效果；回调次数/占用账；授权不可用时失败关闭（M1 最小内核默认授权）。

**未覆盖/局限**：用户授权插件绑定/多来源独立授权/跨对象路径（M4 有单独 MPS-33/39/40 切片但未登记为 MPS-05）与授权记录损坏注入未覆盖；重启后短期授权不复活归 M6b（M6b 未列 MPS-05）；M1 仅受限最小默认授权。

**缺口与责任**：M4（用户授权宿主/多来源）+ M6b（持久化/不复活）+ lead 指派

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-06

**要求（摘要）**：额度不得重复消费。并发最后一份争用恰一赢家；转交消息重复去重；任一时点与恢复后 Σ(u_i+p_i) ≤ Σq_i ≤ Q。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。

**备注**： M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M1 切片：配额/在途预留；并发最后一份争用（屏障）；重复转移标识去重；并发/顺序正例；M1-P01–P11 覆盖结算与拒绝零效果。

**未覆盖/局限**：冻结后接收前崩溃、预留后崩溃与恢复后额度守恒（式 3）未验证（M6b mps_slice 未列 MPS-06）；实际到达关键交错次数/真实多进程竞争未记录（M8）。

**缺口与责任**：M1 + M6b（崩溃/恢复额度）+ M8（并发/交错计数）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-07

**要求（摘要）**：撤权语义与失联模式一致。三类生效点分别可观察；到期后新准入为零；强撤权须以资源入口隔离为前提，未隔离不得报成功。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6a（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6a/m9-final4-real-abi-01/result.json`（P01,P02,P04；242/242 pass；7/7 探针）。原 signoff：`audit/verification/v111/M6a/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/result.json`（保留为过程证据）。
- **M8**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/result.json`（P01,P02；M8 mps_slice 对应项见备注；M8 报告/exit review：`audit/implementation/v111-m8-exit-review.md`）。

**备注**：M8 result mps_slice: MPS-07 pass（仅隔离栅栏切片）；M6a 切片见其 result；不关闭整项。

**已验证范围（切片实际覆盖）**：M6a 切片：操作仅在当前责任人/执行代/责任方下可处置；移交后旧方失权；期限过期拒绝新调用/新发送；outbox 单发送权与期限拒绝。 M8 切片（P01/P02，mps_slice pass）：真实 OS 隔离实际强制（UNTRUSTED ISOLATED RUNNING；/proc 核对 NoNewPrivs=1、Seccomp=2、Cap*=0、Uid/Gid=65534、4 ns inode、RLIMIT、cgroup 成员；helper socket=-1/EPERM、setuid(0) 拒、open(/etc/shadow) 拒；RO root 真实施加 EROFS；USER/PID ns 真实施加；未知 seccomp/缺 cgroup/OTHER/observed_only 等 REFUSE 无 RUNNING）——作为资源入口栅栏的支撑证据。

**未覆盖/局限**：权威发布/本地安装/资源入口栅栏三类生效点、资源侧旧能力隔离、断联租约时钟、到期边界（不依赖定时器唤醒）、强撤权未隔离不得报成功、重启后撤权世代均未验证；M4/M5 仅有撤销/到期基础机制碎片，未登记为 MPS-07 切片。 M8 acceptance-plan 仅以 P01/P02 验证实际 OS 强制作为资源入口栅栏的支撑证据，明确 U-REVOKE（三类生效点/撤权语义不在 M8），不单独判定 MPS-07。 M8 acceptance-plan 明示 U-REVOKE（三类生效点/撤权语义不在 M8；不单独判定 MPS-07）；M8 仅 WSL2 root 本机能力，不证明任意内核/非 root 部署；仍 partial。

**缺口与责任**：M4（撤销/到期）+ M5（视图/排空）+ M6c/M8（跨进程资源入口栅栏）；lead 指派专探针；U3/U6 外部。

**外部证据**：U3,U6

---

## MPS-08

**要求（摘要）**：先登记处置，后发生效果。无先登记处置即无真实效果；删除插件私有状态后仍可取得并执行处置；影子阶段真实写入为零；失败/拒绝零效果且记录不丢。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6a（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6a/m9-final4-real-abi-01/result.json`（P01,P02；242/242 pass；7/7 探针）。原 signoff：`audit/verification/v111/M6a/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M6a 切片：处置模板+逐操作记录先持久化再 apply；影子九步真实写入=0；失败/拒绝零真实效果；逆/补偿可独立调用；处置宿主仅在记录事实与默认 containment 后调用。

**未覆盖/局限**：进程崩溃切面（意图前/记录后执行前/效果后回执前/提交后退役前/回收后确认前）与重读未由独立探针执行；删除真实 .so 私有状态后独立取得处置未联调（用 fake provider）；断电耐久 U3 未覆盖。

**缺口与责任**：M6a + M6b（持久化/恢复）+ M9 集成联调（真实用户 .so）；U3 外部。

**外部证据**：U3

---

## MPS-09

**要求（摘要）**：只撤销指定贡献。插入 A、B、C 后只撤 B，A/C 不变；顺序等价；重叠写拒绝或隔离；四栏报告逐项可核。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- **M5（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M5/m9-final4-real-abi-01/result.json`（P04,P05,P08,P09；311/311 pass；9/9 探针；mps_slice=MPS-03/09/10/36/37/38）。原 signoff：`audit/verification/v111/M5/runs/20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M5 切片：独立性证据充分性、默认 DENY、共享写/别名 REFUSE/隔离、跨域仅补偿、依赖顺序/暂停/环、四栏报告、未知不完成、按值/无证据 skip 拒绝、export-resume。

**未覆盖/局限**：贡献记录字段/稳定 ID/逆本体由 M6a P01/P02 承担但未联调真实 M3/M6a 服务；撤销中途崩溃/失败进度保留、已移交贡献不重复撤销未验证；真实取消初始化未覆盖。

**缺口与责任**：M5 + M6a + M6b（崩溃切面）；M8 并发

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-10

**要求（摘要）**：依赖视图在退出期间可追溯。消费者持有旧代；退出期清理/释放使用原代；迟到回调不得发布到新代；已终止任务不复活。

**主门**：G6　**当前状态**：`partial`

**已有切片证据与路径**：
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P04,P05,P06,P07；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。
- **M5（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M5/m9-final4-real-abi-01/result.json`（P02,P05；311/311 pass；9/9 探针；mps_slice=MPS-03/09/10/36/37/38）。原 signoff：`audit/verification/v111/M5/runs/20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M3 切片：旧 binding_gen/lease 归原代、abort 恢复新代、协议实例 WITHDRAWN attestation、生命周期排空/END 旧代不复活、retire 引用保护；M5 切片：旧 committed 保留至 publish、retiring 保留旧 provider/gen、actual_refs 含 retiring、release 需证据、迟到旧 provider_gen 拒绝、不复活已终结视图。

**未覆盖/局限**：提供者退出期间真实并发/迟到初始化覆盖（I-T5）与崩溃恢复未验证；M3/M5 原证据分属不同树，final4 统一复跑分别 540/540、311/311 通过其切片；真实多进程/TSan 归 M8。

**缺口与责任**：M3 + M5 + M8（并发交错）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-11

**要求（摘要）**：交接只有一个有效准入代。任何观察点不存在两代同时签发新的有效票据；单次发布点线性化；旧代 fence 后零新准入；abort 仅提交前。

**主门**：G6　**当前状态**：`partial`

**已有切片证据与路径**：
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P04,P05；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M3 切片：槽位单活跃绑定、binding_gen 单调、prepare 关旧准入、fence 唯一发布、commit 重验、abort 仅提交前新代恢复、retire 旧代清理；单线程黑盒+交错探针。

**未覆盖/局限**：真实并发线性化（drain/fence/abort/commit 交错）、各阶段崩溃/恢复、已准入归原代在并发下的不变量未验证；M3 仅单进程确定性交错，并发压力/TSan 归 M8

**缺口与责任**：M3 + M8（并发压力/TSan）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-12

**要求（摘要）**：控制进程与实例可分离。重建上级控制进程后旧控制指令被拒；存活业务不重复执行；唯一控制代；仅实际丢失 Cell 重授权；绑定缺失阻断。

**主门**：G6　**当前状态**：`blocked`

**已有切片证据与路径**：
- **M6b（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6b/m9-final4-real-abi-01/result.json`（P07,P09；442/442 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。
- **M6c（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6c/m9-final4-real-abi-01/result.json`（P04,P05,P06(blocked),P09；191 checked pass / 192 expected；7/8 探针 pass；P06 blocked(checked=0)；EU4 blocked；MPS-12/48 blocked；freeze 15/15 all_match=true）。原 signoff：`audit/verification/v111/M6c/runs/20261219-m6cv-vm1-signoff-02/result.json`（保留为过程证据）。
- **M8**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/result.json`（P05；M8 mps_slice 对应项见备注；M8 报告/exit review：`audit/implementation/v111-m8-exit-review.md`）。

**备注**：M8 result mps_slice: MPS-12 pass（仅 M8 切片）；M6c mps: blocked；整项 blocked。

**已验证范围（切片实际覆盖）**：M6b 恢复侧：旧写者隔离/控制代更大先决、ALIVE/LOST/UNVERIFIABLE 分类、ALIVE 不重启/不重发独占权、LOST 仅从快照+登记重建且须经正常门重新授权、UNVERIFIABLE 不发独占权、登记/映像/制品核验；M6c：控制代唯一/单调、handover 6 步单发布点、rebuild 先 fence、旧控制指令拒绝、真实进程级 start/fence/restart（/bin/sleep 控制子进程）。 M8 切片（P05，mps_slice pass）：真实控制进程与隔离 worker 分离；SIGKILL 控制后 worker 存活/RUNNING、control_running=0；restart_control 新 pid+gen>旧、worker pid 不变、old_control_isolated=1、kernel_bindings_changed=0；M8 明示仍 partial。

**未覆盖/局限**：M6c-P06 显式 blocked（U-REBUILD-FULL）：rebuild_recover→publish 的 recovery 报告门（ISOLATED 拒绝发布、INCOMPLETE/BLOCKED 仅 ALLOW_BLOCKED_AFFECTED、pending 只读不重放、finish 释放旧引用、LOST 才可 reauth 且不复活旧任务授权）未由独立探针执行；M8 真实多进程控制/worker 分离切片通过（P05 11/11，M8 mps_slice=pass），但 M8 exit review/acceptance-plan 明确 MPS-12 仍 partial、不关闭整项；仍 blocked。

**缺口与责任**：m6c-host（补 P06 recovery 集成 rebuild→publish，未关闭）；m8-verifier（M8 多进程切片已完成）；lead 裁决。

**外部证据**：U3,U6

---

## MPS-13

**要求（摘要）**：真实跨语言实例可替换。C 与 Python 双向替换，分别执行提交、撤回与异常退出；业务输出/引用余额/解释器持有者一致；失败零未记录效果。

**主门**：G6　**当前状态**：`partial`

**已有切片证据与路径**：
- **M7（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M7/m9-final4-real-abi-01/result.json`（P01–P09；363/363 pass；11/11 探针；EU1–EU10 通过）。原 signoff：`audit/verification/v111/M7/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M7 切片：真实 CPython 3.10.12 + 真实 C .so/Python 插件；唯一解释器生命周期/属主；GIL/引用/异常/清理；值 0..7 与完整 48B 句柄身份；写回不足/EFFECT_UNKNOWN；C↔Python 桥级提交/撤回/异常/retire；失败零未记录效果；fork 崩溃边界。

**未覆盖/局限**：未完成 M3 槽位/服务代/生命周期完整业务网关、M4 授权宿主、M6a 处置宿主/效果结算、M6b 持久化恢复的端到端替换联调；同进程 CPython 崩溃不恢复（仅 fork 边界）；trace 不能抢占 C 阻塞；未覆盖不可信 Python 独立进程/OS 权限（M8）。

**缺口与责任**：M3/M4/M6a/M6b/M8 集成联调

**外部证据**：U6（不可信 Python 隔离）

---

## MPS-14

**要求（摘要）**：恢复依据独立于缓存。同一缺缓存输入：正常迁移撤回、崩溃恢复重建、不复活短期授权；缓存不作权威；缺权威输入阻断。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6b（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6b/m9-final4-real-abi-01/result.json`（P07,P09；442/442 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M6b 切片：快照+登记为权威；缓存非权威（崩溃重建缺缓存可重建、记录未比较；缓存损坏/不一致隔离+首差异）；正常迁移缓存必需、缺失撤回不现场重算；短期授权不复活；缺权威输入阻断；同一权威输入重建规范字节一致。

**未覆盖/局限**：「快照导入重导出首差异正例」公共 ABI 无法构造第二合法 registry 状态，未覆盖；断电/介质耐久 U3 不在 WSL 证明范围；M6b 未在最终统一树复跑。

**缺口与责任**：M6b（可验证性缺口登记）+ lead 裁决；U3 外部

**外部证据**：U3

---

## MPS-15

**要求（摘要）**：未确认外发不得盲目重放。外发后中断，重启核对；非幂等且不可查者仍在待定清单；未知不报完成；同号重试不重发；冲突隔离。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6a（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6a/m9-final4-real-abi-01/result.json`（P02,P04；242/242 pass；7/7 探针）。原 signoff：`audit/verification/v111/M6a/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/result.json`（保留为过程证据）。
- **M6b（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6b/m9-final4-real-abi-01/result.json`（P07,P08,P09；442/442 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M6a：outbox 意图/武装/发送/确认/未知/待定/已解决/NOT_SENT/WITHDRAWN；未知不完成、非幂等不可查无盲重试、查询证据裁决、回填/冲突、责任移交；效果侧 pending/resolve/export。M6b：待定账本/2x2 表/只读探测/外部回填（一致幂等、冲突隔离、ROLLED_BACK 语义）/跳过≠完成/未知不报完成/责任可移交。

**未覆盖/局限**：真实外发/外部服务/收据/查询/补偿由脚本化适配器驱动，不构成真实网络/外部服务证据（U2/U4/U8）；真实进程崩溃五切面/断电耐久（U3）未独立执行；M6a/M6b 未在最终统一树联调。

**缺口与责任**：M6a + M6b + 真实外部集成（用户提供 U8）；U2,U3,U4,U8

**外部证据**：U2,U3,U4,U8

---

## MPS-16

**要求（摘要）**：诊断不得掩盖证据缺失。零判据、异常退出与合法空集分别判定；计数公式与溢出标志；具名原因；证据缺失不被掩盖；退出码语义严格。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验 P10,P11）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。

**备注**：M0 exit review 的 EC7 只证明诊断/证据自检通过，不等于 MPS-16 全量通过。 M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。

**已验证范围（切片实际覆盖）**：M0 预验：P10（6/6）、P11（9/9）诊断/证据自检；各独立 runner 的计数信封（expected/checked/passes/failures/blocked/count_formula_ok/verdict）与 P0x 运行器自检在各自切片内被检查；exit_criteria 采用结构化结果。

**未覆盖/局限**：没有以 MPS-16 为主门的切片：合法空集 expected=0 对照、expected>0 且 checked=0 的失败判定、unknowns 计数、计数溢出、缺失检查器注入、异常退出/超时/信号与业务拒绝严格区分等未形成完整独立证据；M0 P10/P11 只是诊断自检预验。 M8 acceptance-plan 未列 MPS-16。

**缺口与责任**：lead 指派专探针/归并到 M9 或新验证任务；各 suite 扩充 MPS-16 用例；不能以 M0 预验关闭。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-17

**要求（摘要）**：高频机制路径有可核查的上界。禁入符号不可达；热路径运行轨迹满足声明预算；分位统计条件完整；无预算声明时只报观测值且不得判通过。

**主门**：G7　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。
- **M7（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M7/m9-final4-real-abi-01/result.json`（P04,P09,P10；363/363 pass；11/11 探针；EU1–EU10 通过）。原 signoff：`audit/verification/v111/M7/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。
- **M8**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/result.json`（P03,P04,P06；M8 mps_slice 对应项见备注；M8 报告/exit review：`audit/implementation/v111-m8-exit-review.md`）。

**备注**：M8 result mps_slice: MPS-17 observations_only (budget undeclared: U9; not pass)。**不得标 pass**。 M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。

**已验证范围（切片实际覆盖）**：M0 预验（热路径/分配相关骨架）；M7 切片：C 恒等桥 FAST 无 CPython/无分配（静态+运行）、Python 明确 SLOW、strict-hot 拒绝慢 hook 且 Python 调用=0、拒绝路径不触达 Python 目标。 M8 观测（P03/P04/P06）：fast path 堆分配 0、socket/connect 0；strace 0/2000/20000 ops 总 syscall 238/238/238（增量 0，clock 经 vDSO）；真实 type/auth latency n=60 p50 1207.5ns/p95 1532.4ns；gate+FAST hook 有界 64 票 n=10000 p50 411.9/p99 736.4/p99.9 11523.2 ns；无拦截器 n=10000 p50 350.2ns；慢 hook p50 184287ns；STRICT_HOT+SLOW 拒绝且 hook 零调用；SLOW checker 注册拒；N/10N meta/task 0/0；可观测性默认零分配/可关闭/有界/不改判决。

**未覆盖/局限**：**M8 EU3/EU7 fail；V-M8-01：严格热路径不成立**——稳态 gate.invoke 逐 op pthread_mutex_lock/unlock（bounded-ticket 10/op，真实 type/auth 14/op）+ clock_gettime 2/op；静态可达 clock_gettime@clock.o、pthread_mutex@cell_core.o/fault_log.o；零目标 B0 下违例位 24（LOCKS+CLOCKS）；仅分配/syscall/meta 为 0 的项成立。**U9 未声明**（budget_declared=false, mps17_pass=false）→ 按 T5 只报观测值、不判通过。gate ticket 墓碑不回收：max_tickets 是单实例生命周期总准入上限，扫描随已用槽位线性增长（设计评估项）。未做多线程/暂停元域消费者/期限过期/Tsan 全量；M8 仅 WSL2 虚拟化共享 CPU，非目标硬件。

**缺口与责任**：m8-perf/m8-verifier（已观测，V-M8-01 未修复）；gate/type/auth 热路径去锁去时钟需 lead 决定（当前 final4 冻结，未改）；U9 预算/目标硬件由用户提供。

**外部证据**：U9,U1

---

## MPS-18

**要求（摘要）**：外部依赖必须有出处。实际引用 ⊆ 登记集合；每项假设有出处与失效后果；移除关键前提后关联结论失效；CIC 工作树脏/未固定不得称已固定。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6b（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6b/m9-final4-real-abi-01/result.json`（P08,P09,dependency-registry.md；442/442 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M6b 切片：实际引用集合登记（git/fsync/rename/文件系统/WSL/制品区/签名/断电）；前提移除（git 不可用）显式失败且相关结论失效；未登记依赖静态检测；U2/U3/U4 显式未覆盖；dependency-registry 维护。

**未覆盖/局限**：登记只覆盖 M6b 自身引用集合，需在每次门评审/全系统重扫（M0–M7 其他组件、CPython、CIC、GPU/Lean、外部服务等）；U1–U10 均未由用户提供或书面裁剪；CIC 当前外部仓库版本/摘要未被所有者批准（U5），不能称已固定；前提移除仅验证 git。 M8 EU9 补充了 M8 自身依赖登记/前提移除，但不改变 U1–U10 未提供与全系统重扫要求。

**缺口与责任**：lead 汇总全系统依赖登记并每门重扫；用户提供 U1–U10/U5；M9 复核。

**外部证据**：U1–U10（尤其 U5,U6,U7）

---

## MPS-19

**要求（摘要）**：自举须经旧规则检验；候选内核授权/基础类型/基础检查插件不得自证自批。分别核对 A0–A3；逐字节复制不得通过；候选新规则不得在安装前验证/批准自身；旧/当前规则与内核授权检验；失败保留旧代；初始根/信任锚声明。

**主门**：G7　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6c（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6c/m9-final4-real-abi-01/result.json`（P03,P09；191 checked pass / 192 expected；7/8 探针 pass；P06 blocked(checked=0)；EU4 blocked；MPS-12/48 blocked；freeze 15/15 all_match=true）。原 signoff：`audit/verification/v111/M6c/runs/20261219-m6cv-vm1-signoff-02/result.json`（保留为过程证据）。

**备注**：M6c exit review 明确：U-A1/U-UNKNOWN 未关闭，不计 MPS-19 全量满足。

**已验证范围（切片实际覆盖）**：M6c 切片：旧/当前规则与内核授权在 stage 前捕获；候选 new_rules 仅输入；A2 旧契约篡改→self_approval；A0–A3 candidate_rules_active 恒 0；提交后生效；失败/abort 保留旧代；A3 拒逐字节复制/仅版本；初始根由 operator anchor + active_rules 声明。

**未覆盖/局限**：U-A1：A1 仅 staged 结构自检/预算计量，冻结 update.h 无 loader/CellCore/隔离执行器参数，未真实启动候选进程/加载候选插件；U-UNKNOWN：commit 未知故障注入/双写者并发未实跑；U4 初始根/信任锚声明未由用户提供；真实多版本候选制品/历史发布版未见；U2/U5 未提供。

**缺口与责任**：m6c-update（A1 真实执行/commit 未知注入）+ lead/用户（U4 信任锚、U2/U5 制品）；M9 记未关闭。

**外部证据**：U2,U4,U5

---

## MPS-20

**要求（摘要）**：子系统权利受父级限制。委托授权逐层包含；孙域越权在授权检查阻断；引用环在结构检查报告链；独立授权可超父且不可借用。

**主门**：G4　**当前状态**：`uncovered`

**已有切片证据与路径**：
- 无任何切片级证据（M0–M7 出口评审/result.json 未登记本项；M8 规划/result mps_slice 未列本项；lead 2026-12-19 裁定不扩 M8/新实现范围）。

**备注**：G4 关闭必需项；当前无切片负责。

**已验证范围（切片实际覆盖）**：无任何已落盘切片证据（M0–M7 出口评审/result.json 均未列 MPS-20；M4 的 MPS-33/40 只覆盖部分授权规则，未登记为本项）。

**未覆盖/局限**：逐层委托包含（E_i ⊆ E_{i-1}∩D_i∩C_i∩T_i）、孙域越权、引用环具体链、父级/兄弟借用独立授权、递归展开无界、父级变更/撤销故障注入均无独立探针。 M8 acceptance-plan 未列 MPS-20。

**缺口与责任**：lead 指派补验（M4 授权模型 + M3 结构环检查可复用）；不能以 MPS-33/40 代替。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-21

**要求（摘要）**：原子性与引用深度分别计算。只读参数依赖使层号变化而原子角色不变；原子无内部根编排；只引用公开面孔；层号不作优先级。

**主门**：G1　**当前状态**：`partial`

**已有切片证据与路径**：
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P08,P09；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M3 切片：单元结构分析服务覆盖 单元/原子/根编排/公开面孔/直接引用/层号/可达集/环；层号变原子不变；层号不作优先级；对照增加真实编排改变构成。

**未覆盖/局限**：内部递归终止未证明（仅声明限制）；深层引用/多面孔/私有面孔变异/移除根编排的边界覆盖有限；M3 未在最终统一树复跑；无跨进程/大规模结构证据。

**缺口与责任**：M3 + lead（后续结构边界/内部终止证明）；M3 final4 已重跑 540/540 通过其切片。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-22

**要求（摘要）**：模块组不持有成员生命周期。同一实现同时满足两组，仅退出其中一组，不销毁另一组仍在用的实例；成员资格与生命周期分开。

**主门**：G2　**当前状态**：`uncovered`

**已有切片证据与路径**：
- 无任何切片级证据（M0–M7 出口评审/result.json 未登记本项；M8 规划/result mps_slice 未列本项；lead 2026-12-19 裁定不扩 M8/新实现范围）。

**备注**：G2 关闭必需项；当前无切片负责。

**已验证范围（切片实际覆盖）**：无任何已落盘切片证据（M0–M7 出口评审/result.json 均未列 MPS-22；M3 报告只覆盖模块组谓词/分类，不含双组共享实例退出语义）。

**未覆盖/局限**：同一实例被两组共用、G1 退出不影响 G2、最后使用者释放才退役、组退出并发/崩溃/重启、候选索引残留检测均未独立验证。 M8 acceptance-plan 未列 MPS-22。

**缺口与责任**：lead 指派补验（M3 协议系统/模块组 holder）；M8 并发可选。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-23

**要求（摘要）**：服务匹配不能代替运行授权。同一已绑定实现对读写任务与只读任务的写请求产生不同结果；匹配/类型/存在不足以放行。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。

**备注**： M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M1 切片：同一绑定按任务授权产生不同结果；J 写成功且恰一次、K 写被拒具名原因零效果、K 读成功；匹配/类型/存在不足；拒绝零效果；读合法。

**未覆盖/局限**：M1 仅内核默认授权最小闭环，未接入 M4 用户授权插件/多来源；服务替换后的绑定代与授权组合（M5 域解析）未联调；在途撤权、过期 K 授权、旁路调用门等故障注入未登记在本项

**缺口与责任**：M4（用户授权）+ M5（服务解析）+ M1 集成

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-24

**要求（摘要）**：同签名不推出行为可替换。同签名只给类型层可替换性；行为相容须后置、取消、占用证据；以入队替代已发布、以永久占用替代取消归还均不能判相容。

**主门**：G6　**当前状态**：`uncovered`

**已有切片证据与路径**：
- 无任何切片级证据（M0–M7 出口评审/result.json 未登记本项；M8 规划/result mps_slice 未列本项；lead 2026-12-19 裁定不扩 M8/新实现范围）。

**备注**：G6 关闭必需项；当前无切片负责。

**已验证范围（切片实际覆盖）**：无任何已落盘切片证据（M0–M7 出口评审/result.json 均未列 MPS-24；M7 仅证明同签名/桥级替换的机制，不判定行为相容）。

**未覆盖/局限**：行为相容实现 A′ 的后置/取消/占用正例对照、A（入队）/C（永久占用）反例、真实消费者替换差异、取消竞态/成功后发布前崩溃、共同观察依据均未验证。 M8 acceptance-plan 未列 MPS-24。

**缺口与责任**：lead 指派补验（M3 槽位/交接 + M6a 效果/取消/占用 + M7 跨语言可复用）；不可声称已由类型层通过覆盖。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-25

**要求（摘要）**：协议实例可独立组合和替换。同一定义在甲乙两域分别实例化；替换甲域实例，乙域有效引用/处置记录不变；定义必需面变化须重新分类。

**主门**：G2　**当前状态**：`partial`

**已有切片证据与路径**：
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P01,P02,P04,P05；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M3 切片：定义内容寻址不可变；甲乙域各自实例互不影响；替换乙域可观察；替换甲不改乙；必需面变化须重新分类；稳定代理 backend_gen 与 binding_gen 分离；abort 保留旧者；旧实例固定旧版本。

**未覆盖/局限**：跨域服务解析/绑定属 M5；甲替换并发/崩溃切面未验证；乙清理引用丢失/定义换版后跨切片重分类未完整执行

**缺口与责任**：M3 + M5（跨域解析）+ M6b（持久化/崩溃）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-26

**要求（摘要）**：协议系统与模块组职责分离。有定义无实例、有实例无提供者、已选提供者但无授权三种输入均不得产生未经授权调用；职责边界可观察。

**主门**：G2　**当前状态**：`partial`

**已有切片证据与路径**：
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P01,P02,P04；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M3 切片：协议系统管理定义/实例/发布/治理；模块组仅成员/分类；三条件（定义/实例/提供者）与运行授权分离；未发布不可解析；无定义不得实现/实例；get_domain 仅 realm；无半可见。

**未覆盖/局限**：「已选提供者但无授权」依赖 M4 真实授权服务的联调未完成（M3 用合成/最小约束面）；运行中移除定义/实例/提供者/授权与重启未验证

**缺口与责任**：M3 + M4 集成 + M8 故障并发

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-27

**要求（摘要）**：元协议作用于协议本身。替换管理者后拒绝旧控制命令；候选元协议不能凭自己的新规则获得发布权；变更记录可审计；无隐式元权限。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P02,P09；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M3 切片：install_meta control_gen/controller/rules_control_gen/候选≠验证者/checks_failed；旧控制命令拒绝；control_gen 递增；审计；元操作只作用协议对象；元声明无隐式权限。

**未覆盖/局限**：候选元协议真实发布路径与 boot_update 的 A0–A3 联合检验（M6c）未与 M3 联调；管理者死亡/交接中断/双根/切换期间旧命令等故障注入未完整执行

**缺口与责任**：M3 + M6c 集成

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-28

**要求（摘要）**：统一执行域与角色可组合。同一实现承担不同角色；任务内联后仍有独立授权/效果/停止边界；协议定义为声明而非执行域；角色标签不自动授予能力。

**主门**：G1　**当前状态**：`uncovered`

**已有切片证据与路径**：
- 无任何切片级证据（M0–M7 出口评审/result.json 未登记本项；M8 规划/result mps_slice 未列本项；lead 2026-12-19 裁定不扩 M8/新实现范围）。

**备注**：G1 关闭必需项；当前无切片负责。

**已验证范围（切片实际覆盖）**：无任何已落盘切片证据（M0–M7 出口评审/result.json 均未列 MPS-28；M0 的 CellCore/门/状态机测试未登记为 MPS-28 切片，且未验证角色可组合/任务内联独立边界）。

**未覆盖/局限**：统一 Cell 身份/代际/角色/上下文/效果域、任务内联独立授权与停止边界、协议定义非执行域、角色不隐式授权、任务停止不误伤父级/兄弟、父级退出/交接等全部未独立验证。 M8 acceptance-plan（2026-12-19）未列 MPS-28；M8 不补此项。

**缺口与责任**：lead 指派补验（M0 CellCore + M3 协议/任务 + M4 授权，M8 跨进程角色）；这是 G1 关闭必需项。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-29

**要求（摘要）**：类型（及其派生的所有权与约束）为唯一普遍约束、能力完整且安全。任意类型允许的能力可声明；越权/未判定不执行；不可信代码无隔离时拒绝；非受限≠可信/已隔离；失败不静默降级。

**主门**：G3　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。
- **M7（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M7/m9-final4-real-abi-01/result.json`（P04,P05,P07,P09；363/363 pass；11/11 探针；EU1–EU10 通过）。原 signoff：`audit/verification/v111/M7/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。
- **M8**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/result.json`（M8 signoff；M8 mps_slice 对应项见备注；M8 报告/exit review：`audit/implementation/v111-m8-exit-review.md`）。

**备注**： M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。 M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M1 切片（受限最小闭环）：类型/派生所有权/约束唯一普遍约束、默认禁止、越权/未判定不执行、检查+占用同边界；M7 切片：完整 48B 句柄身份/模式不匹配拒绝/语言角色不授权/角色失败关闭/公共头无 Python 内部指针/lv_mps.Handle 只读；M6c 信任/隔离两轴（P01）作交叉。 M8 P01/P02 补充真实 OS 隔离/不可信准入证据（交叉支持；M8 mps_slice 未登记 MPS-29）。

**未覆盖/局限**：能力类别完整性（值/状态、资源、外部 I/O、执行、网络、设备、跨语言、存储恢复）未逐类声明走通；GPU/设备 U7 未提供；M8 已提供 WSL2 root 本机真实 OS 强制/不可绕过证据（P01/P02：seccomp/ns/cgroup/RO root、不可信 REFUSE 无 RUNNING），但仅本机 WSL2、非生产部署；U6 目标部署隔离证据、GPU/Lean U7、能力类别完整性仍缺；mode≠trust 的实际隔离仅本机证据；行为残余仅测试不证明。 M8 acceptance-plan 计划 P01/P02 真实隔离/不可信准入证据；仍无 signoff run。

**缺口与责任**：m8-verifier（M8 已完成本机隔离/准入切片）；U6/U7/U1 由用户提供；M1/M7/M8 交叉证据。

**外部证据**：U1,U6,U7

---

## MPS-30

**要求（摘要）**：除底层固定点外内核由 C 插件组成。内核组件作为插件装载并按同一 Cell/类型/所有权规则运行；固定点未被插件替换；清单=实际装载。

**主门**：G1　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验 P15,P16）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P03,P09；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**备注**：不得把 M3 服务装载外推为全部内核组件均为插件。 M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。

**已验证范围（切片实际覆盖）**：M0 预验：合成内核插件装载/失败清理/Stage-0 A0（P15/P16）；M3 切片：protocol_system/slots_handover/lifecycle 等为内核 C 插件 ops（.so 装载），不新增固定点，Stage-0 仅信提交/可信根，固定点不变。

**未覆盖/局限**：并非所有非固定点内核组件都登记为 .so 内核插件：M6a 明确 kplug.effects/kplug.outbox 包装器未加（直接库符号，由 host/M6c 接线）；effects/outbox/constraint/faults 等完整清单=实际装载未全量枚举；内核授权/基础类型/基础检查插件由用户替换拒绝仅部分 final4 统一复跑 M3 540/540 通过（P03/P09 对应切片），但 effects/outbox 直接库符号未变；仍 partial。

**缺口与责任**：lead/M6a/M6c 负责人：核对 D1 内核插件清单与最终装载集合；补 kplug 包装或提供等价装载记录；M9 记录缺口。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-31

**要求（摘要）**：任意兼容版本自举。跳版本兼容可引导；不兼容或依赖新底层机制时拒绝/迁移；不能仅凭版本号判定；A0–A3 适用。

**主门**：G7　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6c（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6c/m9-final4-real-abi-01/result.json`（P03,P09；191 checked pass / 192 expected；7/8 探针 pass；P06 blocked(checked=0)；EU4 blocked；MPS-12/48 blocked；freeze 15/15 all_match=true）。原 signoff：`audit/verification/v111/M6c/runs/20261219-m6cv-vm1-signoff-02/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M6c 切片：由实际机制/ABI/codec/format/schema/能力/模式/manifest 决定；跳版本合法通过、仅版本号不符/相近不能决定；不可兼容需显式迁移或拒绝；旧/当前规则参与；回滚/旧代保留。

**未覆盖/局限**：真实多版本/历史构建制品与真实发布版未见（U2/U5）；U-A1 候选真实执行未覆盖；U-UNKNOWN commit 未知未执行；CIC 版本轮转/真实 CIC 批准版本（U5）未解决

**缺口与责任**：m6c-update + lead/用户（U2/U5）

**外部证据**：U2,U5

---

## MPS-32

**要求（摘要）**：git 程序版本与发布/开发规则。常规仓库与多仓库可用；核心入 git、状态不入；发布可复现且签名、开发强制无签名；底层不校验签名；开发不使用程序内 git。

**主门**：G7　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6b（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6b/m9-final4-real-abi-01/result.json`（P05,P06,P08,P09；442/442 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M6b 切片：标准 git 与系统 git 互操作、≥2 常规仓库；核心入 git、状态（任务/租约/临时授权/日志/缓存/outbox）不入 git；commit/CAS/tag/回滚新提交/历史只增；段归档/Continues-From/段链；ProgramImage=commit+digests+版本；dev 强制无签名、release 可复现且签名引用；底层不验签；篡改 digest 拒绝；不加载未提交工作树。

**未覆盖/局限**：真实 GitHub Releases/独立制品区/发布流程（U2）、签名形式/密钥/信任锚与真实验签（U4）未提供；本地 gpg/本地发布目录仅验证机制；断电 U3；发布产物签名责任未定稿。

**缺口与责任**：lead/用户提供 U2、U4；M6b 

**外部证据**：U2,U3,U4

---

## MPS-33

**要求（摘要）**：每项授权不越签发者权限、子域独立授权与内核边界。每项授权不超过签发者/所有者可转移范围与目标 Cp；子域独立授权可超父级且父级/兄弟不得借用；内核组件由内核授权插件管理、无隐式特权。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- **M4（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M4/m9-final4-real-abi-01/result.json`（P01,P02,P06,P07,P11；460/460 pass；13/13 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M4 切片：签发边界/Ct⊆Cp/父委托上限/独立可超父/父与兄弟不可借用/内核组件仅内核默认与内核路径/无隐式特权/失败关闭；用自建用户授权 provider 夹具。

**未覆盖/局限**：真实用户授权 .so 装载与 M3 集成未完成（探针用自建 provider 夹具）；跨进程/持久化授权未覆盖；M4 未在最终统一树复跑。

**缺口与责任**：M4 + M3（用户插件 loader）+ M8（跨进程）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-34

**要求（摘要）**：所有权有主、转移无双主。各维度可分离；转移须双方确认并结清/移交义务；旧所有者不再持有，无竞争双主；未知效果保留责任。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- **M4（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M4/m9-final4-real-abi-01/result.json`（P04,P11；460/460 pass；13/13 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**备注**：G4 关闭必需项；主体范围无切片负责。

**已验证范围（切片实际覆盖）**：M4 仅授权连续性切片：同代移交独立 T 延续/父委托不延续/新代重签/撤销不因移交恢复。

**未覆盖/局限**：五类所有权记录（资源/效果/生命周期/定义/域）、转移双确认与义务结清、未知效果责任保留、无竞争双主均未由任何已落盘切片独立验证；M4 报告明确这些归 M3/M5/M6b，但三者结果均未登记 MPS-34 的主体部分。 M8 acceptance-plan 未列 MPS-34。

**缺口与责任**：lead 指派补验（M3 生命周期/定义所有权 + M5 效果贡献 + M6b 持久化）；不能以授权连续性切片关闭整项。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-35

**要求（摘要）**：类型及派生所有权完整且本地强制。无授权/无所有权/缺键不执行；显式空集与缺键可区分；约束服务不可用不放行；完整能力路径有记录。

**主门**：G3　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。

**备注**： M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。 M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M0 预验（类型/所有权/约束基础）；M1 切片：类型/派生所有权/约束本地强制、默认禁止、缺键/越界/未判定不执行、检查与占用同一原子边界、失败不静默降级（受限最小闭环）。

**未覆盖/局限**：完整能力路径与效果记录、所有权五维、约束服务不可用（真实用户插件失效）不放行、显式空集 vs 缺键的完整区分、跨对象/非受限路径未证实；M2 完整所有权描述未被登记为 MPS-35 切片

**缺口与责任**：M1 + M2 + M4

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-36

**要求（摘要）**：执行域视图/epoch 与子域视图隔离。committed 在 epoch 内冻结；两次解析不混合；子域自有视图不被父域静默覆盖；状态区分完整。

**主门**：G2　**当前状态**：`partial`

**已有切片证据与路径**：
- **M5（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M5/m9-final4-real-abi-01/result.json`（P01,P02；311/311 pass；9/9 探针；mps_slice=MPS-03/09/10/36/37/38）。原 signoff：`audit/verification/v111/M5/runs/20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M5 切片：每 Cell 独立 epoch/desired/committed/retiring；committed 冻结；仅 publish 原子切换；无混轮；父子隔离（父域变化不静默覆盖子域）；状态完整；retiring 保留。

**未覆盖/局限**：持久/崩溃后视图与 epoch 恢复未验证（M6b 未列 MPS-36）；真实并发交错/跨进程视图隔离归 M8；M5 元数据缺陷需重出 signoff

**缺口与责任**：M5 + M6b（持久化）+ M8（并发）；M5 final4 已重跑通过其切片。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-37

**要求（摘要）**：增量依赖刷新与身份敏感解析。受影响闭包增量刷新、合并去重；业务调用不扫图/不访问元系统；协议换版/提供者换代/身份敏感按声明处理。

**主门**：G2　**当前状态**：`partial`

**已有切片证据与路径**：
- **M5（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M5/m9-final4-real-abi-01/result.json`（P01,P02；311/311 pass；9/9 探针；mps_slice=MPS-03/09/10/36/37/38）。原 signoff：`audit/verification/v111/M5/runs/20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M5 切片：5 类变化键去重；候选索引（等待者）+实际引用索引（committed+retiring）种子；沿 provider→consumer 传播闭包；未受影响 Cell 不变；稳定代理隐藏后端保持 binding；身份敏感/隐藏后端/PIN_BACKEND；环链具体化且不无限重试；deps API 仅显式 refresh。

**未覆盖/局限**：「业务调用不扫图」仅由接口面承认，未以插桩/调用轨迹独立观察；真实并发刷新/跨进程/性能归 M8；M5 元数据缺陷需重出 signoff

**缺口与责任**：M5 + M8（运行时轨迹/并发）；M5 final4 已重跑通过其切片。

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-38

**要求（摘要）**：贡献记录与选择性撤销。贡献标识跨重试/交接保持；独立贡献选择性撤销/共享写拒绝或隔离；未知外发待定不报完成；残余报告可核对。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- **M5（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M5/m9-final4-real-abi-01/result.json`（P04,P05,P08,P09；311/311 pass；9/9 探针；mps_slice=MPS-03/09/10/36/37/38）。原 signoff：`audit/verification/v111/M5/runs/20261219-e1f1a39dc7b5-dirty-4b411115892d1382-real-abi-02/result.json`（保留为过程证据）。
- **M6a（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6a/m9-final4-real-abi-01/result.json`（P01,P02；242/242 pass；7/7 探针）。原 signoff：`audit/verification/v111/M6a/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M5：独立性/共享写/跨域补偿/排序/四栏/未知/export-resume、四栏报告与选择性撤销策略；M6a：贡献/处置记录全字段与稳定 ID、跨重复 begin/移交保持不变；共享写/别名无排他恢复权拒绝；独立性证据充分性；pending/export/移交。

**未覆盖/局限**：M5 与 M6a 的贡献记录/逆本体/撤销编排真实联调未做；撤销中途崩溃/失败进度保留、已移交贡献不重复撤销未验证；真实外部待定（U8）/断电（U3）未覆盖；M5 元数据需重出

**缺口与责任**：M5 + M6a（联调）+ M6b（崩溃）+ U3/U8；M5/M6a final4 已重跑通过其切片。

**外部证据**：U3,U8

---

## MPS-39

**要求（摘要）**：授权插件绑定与内核授权边界。用户域/组件可绑定不同授权插件且未指定用内核默认；内核组件始终由内核授权插件管理；用户不能直接替换内核授权插件；内核授权插件更新经内核路径并过门。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- **M4（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M4/m9-final4-real-abi-01/result.json`（P05,P06,P07；460/460 pass；13/13 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M4 切片：多套用户绑定/显式默认 vs 缺失/失败关闭不回退/用户不可替换内核/自绑拒绝/恢复同绑定/慢路径；AuthBinding 移除/替换后旧 ModeGrant 收敛（P08）。

**未覆盖/局限**：真实用户授权 .so 装载与 M3 用户插件路径未联调；内核授权插件真实经内核路径更新（M6c boot_update）未与本项联合验证；持久恢复/损坏注入（公开 ABI 无可注入面）

**缺口与责任**：M4 + M3 + M6c

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-40

**要求（摘要）**：多来源独立授权与跨对象修改。子域独立授权可超父级且父级/兄弟不得借用；任意插件（含用户元插件）经授权+流程可在约束内修改其他对象；无名称/来源隐式权限。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- **M4（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M4/m9-final4-real-abi-01/result.json`（P01,P02,P03,P04,P11；460/460 pass；13/13 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M4 切片：多来源逐项生效/撤回；独立可超父；无借用；父撤回不影响独立；跨对象须授权+流程；无元身份特权；无「仅所有者」硬限制。

**未覆盖/局限**：真实用户元插件/用户授权 .so 与 M3 元协议/跨对象流程的端到端联调未完成；跨进程/持久化多来源授权未覆盖

**缺口与责任**：M4 + M3 集成 + M8

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-41

**要求（摘要）**：类型注册绑定 CIC 模型 + 检查插件。基础类型面向资源与所有权（内存/CPU/GPU 等）及可访问范围，其他类型用户按需添加；缺失/不可用模型或检查插件→阻断且无默认通过；满足继续；不满足/未判定进入处理；类型/检查插件链以基础为根、无自证/互证环；缺失阻断。

**主门**：G3　**当前状态**：`partial`

**已有切片证据与路径**：
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。
- **M2（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M2/m9-final4-compat-real-abi-01/result.json`（P01,P02,P03,P06,P10；287/287 pass；11/11 探针）。原 signoff：`audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/result.json`（保留为过程证据）。

**备注**： M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M1 切片：基础类型/基础检查器根与无自证；类型注册 + CIC 最小绑定；缺失/失败关闭。M2 切片：基础目录 11/必需 4；用户 checker 根到 base、两级链、type 绑定/root depth；构成-依赖不对应/缺依赖/版本不满足/哈希不符/自依赖拒绝；SLOW 注册拒绝；seal 后 base 不可替换；11 项基础目录与 ownership 扩展可读；类型/检查链根/无环。

**未覆盖/局限**：GPU 基础类型/真实设备 U7 未提供（仅声明/CPU-only 未获书面裁剪）；CIC 批准版本/接口 U5 未提供（external 脏树）；真实用户检查 .so（C 直接）与 Python checker 仅 M7 慢路径片段；装配/发布前深层绑定核验受冻结 ABI 限制

**缺口与责任**：M2 + M7 + M8（性能）+ 用户 U5/U7

**外部证据**：U5,U7

---

## MPS-42

**要求（摘要）**：类型模型/检查插件/构成/依赖版本化与恢复。任一变更→新类型版本，旧实例不变；快照/恢复同绑定；模型范围/近似边界可追溯。

**主门**：G3　**当前状态**：`partial`

**已有切片证据与路径**：
- **M2（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M2/m9-final4-compat-real-abi-01/result.json`（P02,P04,P05,P07,P09；287/287 pass；11/11 探针）。原 signoff：`audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M2 切片：同内容幂等/同版本异内容拒绝；checker v1/v2 并存；type v2 supersede、旧版 SUPERSEDED 保持；TypePin 精确旧绑定；快照导出/导入/恢复同绑定（独立按 type.h 布局与哈希复算）；VERIFY_ONLY；重导入幂等；冲突/篡改/坏哈希拒绝；缓存失效/重验/view_epoch/旧 pin 固定。

**未覆盖/局限**：持久化 git 快照仓/分段/锚点与崩溃恢复编排（M6b 覆盖快照容器字节/恢复导入，但未登记 MPS-42 整项）；CIC 用户类型注册依赖内部前端、快照导入重导出首差异正例不可构造；CIC 外部批准版本 U5

**缺口与责任**：M2 + M6b（持久化/恢复）；U5 用户

**外部证据**：U5

---

## MPS-43

**要求（摘要）**：检查插件半内核拦截、最小资源与依赖对应。内核自带类型满足最小 CPU/内存（预计算/有界、无堆分配/阻塞/系统调用）；超预算/缺失/不可用不通过；依赖与构成对应/闭合/无环/装载顺序，缺失阻断；装配/发布前核验类型/授权/处置/模式绑定，未完成不发布/不产生效果。

**主门**：G3　**当前状态**：`partial`

**已有切片证据与路径**：
- **M2（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M2/m9-final4-compat-real-abi-01/result.json`（P03,P06,P07,P10；287/287 pass；11/11 探针）。原 signoff：`audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M2 切片：零 steps/bytes/depth 预算注册拒绝；合法 fast checker 执行一次结算、query 携带声明预算/类型/模式；PROBLEM→E_OUT_OF_SCOPE、UNDECIDABLE→E_UNJUDGED、checker error→E_INTERNAL、非法 verdict→E_UNJUDGED、预算→E_UNJUDGED/BUDGET_EXHAUSTED、未知 type_version→E_UNJUDGED/MISSING_COVERAGE，全部零回调/零预留/BLOCKED 事实；gate 版本元组不符→E_CONSTRAINT_CHANGED；SLOW 注册拒绝/预算暴露；依赖与构成对应/闭合/无环/根。

**未覆盖/局限**：内核自带 checker 的堆分配/系统调用/真实 CPU 内存预算未以插桩/性能测量验证（M8）；装配 stage 8/9 深层 type/auth/disposal 绑定核验受冻结 ABI 限制，实际缺失在 gate 期拒绝（M3）

**缺口与责任**：M2 + M8（插桩/性能）+ M3

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-44

**要求（摘要）**：约束执行独立于类型、内核默认终止 + 报告异常、可替换行为。默认终止违规执行并报告异常且不进入后续业务效果；用户插件替换行为不得豁免/放行强制约束；检查插件不执行处置；行为残余由运行时/H1/测试承担。

**主门**：G3　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。

**备注**： M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。 M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M0 预验：调用门拒绝先于效果、故障事实；M1 切片：约束执行与类型层分离、默认阻断/默认禁止、检查+占用同边界、异常/失败关闭零效果、检查插件不执行处置（M1 最小受限闭环）。

**未覆盖/局限**：「内核默认终止违规执行并报告异常」的完整行为（含违规后不进入后续业务效果）与「用户处置插件可替换行为但不得豁免/放行」未由任何切片同时验证（替换处置插件后仍阻断属 M6a/M5，但未登记为 M44 切片）；行为残余/H1 仅测试不证明

**缺口与责任**：M1 + M6a（处置替换）+ M8（行为/对抗）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-45

**要求（摘要）**：统一生命周期与内核/半内核角色。内核组件/授权/检查插件共用状态机；检查插件被引用时不可静默卸载/替换；内核 auth/基础类型/基础检查插件不可由用户替代，更新只经内核路径。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- **M2（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M2/m9-final4-compat-real-abi-01/result.json`（P02,P08；287/287 pass；11/11 探针）。原 signoff：`audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/result.json`（保留为过程证据）。
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P06,P07,P09；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M2：检查器版本固定/引用保护/多版本并存/基础不可替换/生命周期记录可观察；M3：共用 CellCore 八态、retire guard 引用保护、checker/type tombstone、被绑定/引用拒绝卸载、base/kernel 材料不可用户 retire、多版本并存、未引用可卸载。

**未覆盖/局限**：内核更新崩溃/回滚/持久 tombstone（M6c/M6b）；内核 auth/基础类型/基础检查插件由内核路径更新的真实端到端（M6c boot_update 与 M2/M3 联调）未完成；用户插件 .so 真实加载/卸载与引用保护未完全联调

**缺口与责任**：M2 + M3 + M6c

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-46

**要求（摘要）**：生命周期所有权与独立授权。父级停止不转移独立授权、不借用；保持身份/代际则独立授权延续受签发者约束，新代际/映像重授权；父级委托不随移交延续；无双主；终止不误报外部效果撤回。

**主门**：G4　**当前状态**：`partial`

**已有切片证据与路径**：
- **M4（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M4/m9-final4-real-abi-01/result.json`（P02,P03,P11；460/460 pass；13/13 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M4 切片：父停止零权利/不借用/独立账保留/同代移交独立延续/父委托不延续/新代重签/终止不撤销独立账。

**未覆盖/局限**：M3 完整生命周期/交接编排（stop/drain/END/移交）与 M4 授权连续性的真实联调未完成；M4 仅进程内授权语义；外部效果撤回误报与终止结清未验证

**缺口与责任**：M4 + M3（生命周期）+ M6a（效果）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-47

**要求（摘要）**：交接中的类型/检查/授权兼容。类型/检查/授权实质变化不得普通交接静默跨版本；检查失败/约束违规按处理或撤回；无双准入；服务权≠生命周期所有权。

**主门**：G6　**当前状态**：`partial`

**已有切片证据与路径**：
- **M2（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M2/m9-final4-compat-real-abi-01/result.json`（P02,P05,P09；287/287 pass；11/11 探针）。原 signoff：`audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/result.json`（保留为过程证据）。
- **M3（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M3/m9-final4-real-abi-01/result.json`（P05,P07；540/540 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M3/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M2：旧 pin 固定旧版本、新版本/重验/epoch 与 gate 版本拒绝、候选兼容检查最小可观察切片；M3：普通交接 pin/auth/constraint/disposal/mode/content/interface 一致；受控更新经 op+证据+重验；interface 变化一律拒；fence/commit 重验；服务权≠生命周期所有权；abort 恢复旧者；旧实例保持旧 pin。

**未覆盖/局限**：交接中的真实 type/checker/auth 服务注入未联调（M3 以配置化 public revalidate hook 验证 fail-closed；M2 的 pin/重验与 M4 auth 没有在同一交接中同时接线）；真实并发双准入/崩溃切面未覆盖（M8）

**缺口与责任**：M2 + M3 + M4 联调 + M8

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-48

**要求（摘要）**：元进程重建与恢复绑定。存活任务不重启/不重复；旧控制代拒绝；类型/检查/授权绑定缺失阻断且不默认放行；仅丢失 Cell 重授权；未决不重放；不改变内核绑定。

**主门**：G6　**当前状态**：`blocked`

**已有切片证据与路径**：
- **M6b（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6b/m9-final4-real-abi-01/result.json`（P07,P09；442/442 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。
- **M6c（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6c/m9-final4-real-abi-01/result.json`（P05,P06(blocked),P09；191 checked pass / 192 expected；7/8 探针 pass；P06 blocked(checked=0)；EU4 blocked；MPS-12/48 blocked；freeze 15/15 all_match=true）。原 signoff：`audit/verification/v111/M6c/runs/20261219-m6cv-vm1-signoff-02/result.json`（保留为过程证据）。
- **M8**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/result.json`（not_executed；M8 mps_slice 对应项见备注；M8 报告/exit review：`audit/implementation/v111-m8-exit-review.md`）。

**备注**：M8 result mps_slice: MPS-48 not_executed；M6c blocked；整项 blocked。

**已验证范围（切片实际覆盖）**：M6b 恢复侧：ALIVE/LOST/UNVERIFIABLE 分类与不重发独占权、LOST 仅快照+登记重建、绑定/锚点/实例/待定/对账；M6c：rebuild fence/classify ALIVE/LOST/UNVERIFIABLE；ALIVE 不重启不重发；LOST 才记录 reauthorized（经正常门，不复活旧任务授权）；UNVERIFIABLE 不发独占权、blocked；takeover list 完整性；pending 只读对账不重放；缺失绑定阻断不默认放行；kernel_bindings_changed=0。

**未覆盖/局限**：M6c-P06 显式 blocked（U-REBUILD-FULL）：recovery 集成 rebuild→publish 的 ISOLATED/INCOMPLETE/BLOCKED/ALLOW_BLOCKED_AFFECTED/pending 不重放/finish 释放旧引用/LOST 才可 reauth 且不复活旧任务授权未由独立探针执行；M8 真实多进程/元进程重建/跨进程恢复绑定未完成；无真实 SIGKILL 控制进程端到端 M8 acceptance-plan 明确不新增证据（沿用 M6c P05 结构切片与 P06 blocked），partial/blocked 不通过；无 signoff run。 M8 result mps_slice: MPS-48 not_executed（M8 明示沿用 M6c P05 结构切片与 P06 blocked，M8 不新增证据）；仍 blocked。

**缺口与责任**：m6c-host（补齐 recovery 集成 rebuild→publish）+ m8-verifier（真实多进程重建/绑定恢复）；M9 记 blocked。

**外部证据**：U3,U6

---

## MPS-49

**要求（摘要）**：启动顺序、故障默认处理与插件替换。启动顺序与受信材料明确；默认处置由内核提供，用户处置插件可替换、失效退回默认；不豁免/放行强制边界；用户授权插件失效失败关闭不进默认授权；不得谎报完成。

**主门**：G7　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6c（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6c/m9-final4-real-abi-01/result.json`（P01,P04,P09；191 checked pass / 192 expected；7/8 探针 pass；P06 blocked(checked=0)；EU4 blocked；MPS-12/48 blocked；freeze 15/15 all_match=true）。原 signoff：`audit/verification/v111/M6c/runs/20261219-m6cv-vm1-signoff-02/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M6c：host 监督 Stage-0 与控制进程分离；控制代唯一/先 fence；控制失败重启不复活旧临时授权不重跑存活；worker/isolated spawn 拒绝与无静默降级；trust 两轴不推断；M1 初始材料启动顺序/根（M1 EU1）/M5-M6a 处置/授权失效片段作交叉。

**未覆盖/局限**：用户授权插件失效不进默认授权、用户处置插件替换/失效退回默认并记事实等完整跨模块联调未登记为 MPS-49 切片（由 M4/M3/M6a 接口交叉引用）；真实不可信工作进程隔离/最小 OS 权限：M8 已完成本机 WSL2 root 隔离切片（P01/P02）但非生产部署证据，U6 仍未提供；启动顺序

**缺口与责任**：M6a + M4 + M8（隔离部署）+ M6c；U6 由用户提供。

**外部证据**：U6

---

## MPS-50

**要求（摘要）**：默认禁止与「无法做出」基线。受限域内不在允许集合/缺失/版本不符/无法判定→不执行、不产生效果；检查与占用同一原子边界，越界阻断先于效果；越界/旁路尝试默认终止+报告；处置插件不得放行/删除故障事实，失效退回默认。

**主门**：G3　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。

**备注**： M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。 M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M0 预验：门拒绝零效果、故障事实；M1 切片：受限默认禁止；不在允许集合/缺失/版本不符/未判定零效果；检查与占用同一提交/原子边界；越界阻断先于效果；拒绝事件/故障事实可观察（M1 最小）。

**未覆盖/局限**：「越界/旁路尝试默认终止+报告」「处置插件不得放行/删除故障事实、失效退回默认」未由本项切片完整验证（M6a 有处置宿主/故障事实证据但未登记为 MPS-50）；完整编译检查视图/允许集合（M2）与约束服务不可用不放行未联调

**缺口与责任**：M1 + M2 + M6a + M8（旁路对抗）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-51

**要求（摘要）**：受限/非受限两模式与显式授予。默认受限；非受限须显式声明授权（内核路径/域所有者或其授权插件）；受限父域不能自动产生非受限子域；检查/类型插件不能自行声明；非受限不绕类型/所有权；非受限能力不得传入受限域；模式与授予恢复一致、变更不静默。

**主门**：G3　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。
- **M4（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M4/m9-final4-real-abi-01/result.json`（P08,P09,P10；460/460 pass；13/13 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。
- **M6c（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6c/m9-final4-real-abi-01/result.json`（P01,P04,P09；191 checked pass / 192 expected；7/8 探针 pass；P06 blocked(checked=0)；EU4 blocked；MPS-12/48 blocked；freeze 15/15 all_match=true）。原 signoff：`audit/verification/v111/M6c/runs/20261219-m6cv-vm1-signoff-02/result.json`（保留为过程证据）。
- **M8**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/result.json`（P01,P02；M8 mps_slice 对应项见备注；M8 报告/exit review：`audit/implementation/v111-m8-exit-review.md`）。

**备注**：M8 result mps_slice: MPS-51 pass（仅 M8 切片）；不关闭整项。 M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。 M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M1：受限最小闭环；M4：默认受限/显式授予权威/禁自授/受限父不自动/独立授予/跨模式与洗白/非受限不绕类型/恢复同模式/模式≠信任；M6c：模式轴与信任/隔离轴独立（非受限≠可信/已隔离；受限≠已隔离）、信任不因 mode/语言/来源/签名成立、untrusted 必独立进程+最小 OS 权限+实际 enforced 资源入口、未达到拒绝装载、模式不因隔离部署自动升级。 M8 切片（P01/P02，mps_slice pass）：信任/隔离/模式两轴独立；UNTRUSTED SAME/MANAGED 拒绝；UNRESTRICTED 不能顶替隔离（mode_trust_conflation）；READ_ONLY_ROOT/USER/PID ns/未知 seccomp/不存在 cgroup/kind=OTHER 等无法实际强制→REFUSE 且无 RUNNING、子进程死亡；可信对照路径仍可运行；真实隔离实际强制、不可绕过、无静默降级。

**未覆盖/局限**：M8 切片 pass 但 M8 不关闭整项（M4 模式/授予全量另计）；U6 目标部署隔离证据仍未提供；M8 真实隔离仅 WSL2 root 本机能力，不证明任意内核/非 root/目标硬件；跨进程传播非受限能力阻止需 M8/M9 进一步证据；仍 partial。

**缺口与责任**：m8-isolation/m8-verifier（M8 切片已完成）；U6 由用户提供；M4+M6b 联调。

**外部证据**：U6

---

## MPS-52

**要求（摘要）**：故障事实与处置。故障事实由内核生成且不可删/不可抑制；含模式/阶段/证据/是否生效/处置插件；处置插件只作阻断后处置，失效退回默认并记录；受治理效果已产生后才报违规按旁路事件；报告/上报不谎报。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- M0（预验，原 signoff）：`audit/verification/v111/M0/runs/20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03/result.json`（预验）；final4 重跑：`audit/verification/v111/M9/reruns/M0/m9-final4-real-abi-01/result.json`（128 pass / 3 fail / 1 error / 1 blocked（132 expected, 131 checked）；P06 timeout(600s)、P07 6/8 fail、P10 5/6 fail）→ 未重签，不计切片通过。
- M1（原 signoff）：`audit/verification/v111/M1/runs/20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01/result.json`（P01–P11）；final4 重跑：`audit/verification/v111/M9/reruns/M1/m9-final4-compat-real-abi-01/result.json`（199 pass / 2 fail（201 expected, 201 checked）；P01 26/28 fail（旧探针 count_so_files==7 vs 最终树 13 kplug），其余 10 探针全过）→ 未重签，不计切片通过。
- **M6a（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6a/m9-final4-real-abi-01/result.json`（P03,P05；242/242 pass；7/7 探针）。原 signoff：`audit/verification/v111/M6a/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/result.json`（保留为过程证据）。

**备注**： M0：128 pass/3 fail/1 error(P06 timeout)/1 blocked(P05 模型)；P07/P10 旧探针漂移——M0 切片未重签，不计通过。 M1（M9 兼容 runner 仅链接修复）：199/201，P01 26/28（count_so_files==7 vs 13 旧探针漂移）；未重签，不计通过。

**已验证范围（切片实际覆盖）**：M0 预验：最小故障日志 append-only/保留/不可删（P13）；M1：故障事实/默认处置/无假通过最小记录；M6a：v2 全字段/阶段（阻断/生效/未知/旁路）/默认动作表/append-only 无删除/审计/报告不谎报；处置宿主顺序、绑定解析、provider 校验、有界重试、期限、回退追加关联事实、不得放行。

**未覆盖/局限**：D-3：M0 gate 保持最小 lv_fault_log，M6a 路径 emit 全字段，但 gate-origin 全字段 observer 未落地；gate-origin 事实仅经 ingest_minimal 有损投影（MINIMAL_PROJECTION），MPS-52 全字段不能声称覆盖所有来源；真实用户 .so 处置插件未联调

**缺口与责任**：M6a + m0-gate（补 gate-origin 全字段 observer）

**外部证据**：无直接外部证据项（但整项关闭仍受 U10 最终签收与 U1 部署范围约束）

---

## MPS-53

**要求（摘要）**：outbox 外部动作语义。outbox 为内核 C 插件、不增固定点、用户不可直接替换；at-least-once、不承诺 exactly-once；未知不报完成、不盲重试；责任随待定/恢复账移交；被阻断尝试不入 outbox；失败/插件失效退回待定，不静默丢弃。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- **M6a（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6a/m9-final4-real-abi-01/result.json`（P04；242/242 pass；7/7 探针）。原 signoff：`audit/verification/v111/M6a/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M6a 切片：outbox 意图/武装/发送/确认/未知/待定/已解决/NOT_SENT/WITHDRAWN；被阻断不入；at-least-once 声明（接口不允许 exactly-once）；单发送权；持久意图/SENT 先行；适配失效不完成；查询证据裁决；回填冲突隔离；责任移交；M6b 待定/对账/移交与 M6a 交叉。

**未覆盖/局限**：真实网络外发/外部服务/收据/查询/补偿（U8）与真实进程崩溃五切面/断电（U3）未独立执行；kplug.outbox 包装器未加（直接库符号；由 host/M6c 接线，弱化「内核 C 插件」的装载证据）；用户不可直接替换未由真实 .so 替换尝试验证

**缺口与责任**：M6a + M6c（kplug 接线）+ 用户 U8/U3

**外部证据**：U3,U8

---

## MPS-54

**要求（摘要）**：关键绑定持久化与存储降级。显式默认与缺失区分：授权绑定缺失/损坏→失败关闭、不默认授权；处置缺失→默认处置并记录；恢复同绑定、不自动升级模式/授权；存储能力不足/不可用时拒绝相应耐久操作，非持久不冒充完成/恢复。

**主门**：G5　**当前状态**：`partial`

**已有切片证据与路径**：
- **M4（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M4/m9-final4-real-abi-01/result.json`（P05,P06；460/460 pass；13/13 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。
- **M6a（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6a/m9-final4-real-abi-01/result.json`（P02,P03,P05；242/242 pass；7/7 探针）。原 signoff：`audit/verification/v111/M6a/runs/20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01/result.json`（保留为过程证据）。
- **M6b（final4 统一复跑，signoff-of-record）**：`audit/verification/v111/M9/reruns/M6b/m9-final4-real-abi-01/result.json`（P01,P02,P04,P07,P08,P09；442/442 pass；10/10 探针；EU1–EU9 通过）。原 signoff：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/result.json`（保留为过程证据）。

**已验证范围（切片实际覆盖）**：M4：规范字节、显式默认 vs 缺失、损坏/过期/撤销、只增代际、同绑定恢复、TypeBinding 精确 pin；M6a：处置绑定 ABSENT/EXPLICIT_DEFAULT/EXPIRED/REVOKED/PLUGIN 区分与回退记录；存储缺失时故障事实 UNRECORDED/flush NOT_READY/persisted=0；begin 在耐久不足/无 store 时失败关闭；M6b：AT0–AT4/能力/显式降级/写结果不变量；AUTH 缺/损失败关闭；DISPOSAL 缺→默认+记录；MODE 不升级；TYPE_BINDING 缺/不符阻断；恢复同绑定；耐久不足拒绝；非持久不计完成/恢复；写失败/同步失败/未知不报成功；撕裂尾/中段损坏/重开。

**未覆盖/局限**：断电/介质耐久（U3）不在 WSL 证明范围（实现声明 POWERLOSS_UNVERIFIED）；binding CORRUPT 与 store-unavailable 未通过公共 ABI 黑盒注入（由 validate/实现测试覆盖）；M4/M6a/M6b 未在最终统一树联调复跑。

**缺口与责任**：M6b + M4 + M6a 联调；U3 由用户提供

**外部证据**：U3

---
