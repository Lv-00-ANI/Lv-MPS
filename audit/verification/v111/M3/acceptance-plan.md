# M3 独立验证验收计划（M3.V / task-41）

| 项 | 内容 |
|---|---|
| 验证代理 | m3-verifier（独立于 m3-contract / m3-protocol / m3-slots / m3-lifecycle 实现 lane） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M3 切片：协议定义/实例/系统/模块组/域表/元协议治理；装配九阶段/四段来源/逆序撤回；槽位五态/lease/稳定代理/身份敏感；交接全程/fence/commit 重验/普通 vs 受控；生命周期 stop/drain/END/移交；retire tombstone/引用拒绝/base 不可用户 retire/不复活；MPS-21 单元/原子/根编排/直接引用/层号/可达集/环/层号不作优先级。MPS-01/04/10/11/21/25/26/27/30/45/47 的 M3 切片。 |
| 权威 | 用户当前指示；D13 v1.11 §3.2/§5.1–5.4/§6.1/§8.2/§9.1–9.5/§10.2–10.5/§17.4/§18.2、附录 A.4/B/C；P-013（D1/D3/D6/D8/D9）；T5 MPS-01/04/10/11/21/25/26/27/30/45/47；冻结的 M3 公共头 10 个（protocol.h、kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit}.h、plugin/{protocol,meta}.h）+ M1/M2 冻结头；v111-m3-contract-review.md 裁定；架构报告 §3.4/§5.4/§6/§9/§15/§18/§20。 |
| 写区 | `audit/verification/v111/M3/**`、`tests/v111/independent/m3/**`。不改实现/公共头/Makefile/旧树/external/D13；不提交。 |
| 独立性 | 探针只 include `include/lvmps/**` 公共头与探针本地头；不 include `src/v111/internal/**`、实现测试或旧 `src/runtime/` 头；不读实现预期表/旧 `tests/negative/expected.json`/旧 309 结果；oracle 由 D13/头/独立模型推导；hash/层号/可达集用探针侧独立实现复算。 |
| 实现状态 | 当前（2026-12-19 01:xx）M3 实现 lane 已启动但尚未落盘（src/v111/kernel/{protocol,assembly,unit,slots,handover,lifecycle} 仅既有 meta_loader/README）。本计划与 oracle 先落盘，探针随冻结头实现，真实 ABI signoff 等 lane 停写 + lead 冻结快照通知后执行；未执行不计通过。 |

## 1 判定语汇与失败分类

- 正例通过：返回 `LV_OK` 且公开可观察结果（记录字段、状态、代数、回调次数、gate 版本、约束/槽位状态、事件序列、零副作用）满足 oracle。
- 负例通过：必须同时满足（a）返回非 `LV_OK` 且 `status` 精确等于 oracle 期望；（b）`reason` 精确等于 oracle（`lv_reason` 闭集）；`diag.detail` 按各头错误表精确匹配（允许 oracle 列出的等价 token）；（c）无副作用（状态/代数/记录/回调计数/外部效果与调用前一致）；（d）非超时/信号/启动失败/编译失败。超时、信号、无法启动、编译失败不得计为成功拒绝。
- 阻断：实现未落盘/服务符号缺失/依赖服务（如 constraint 接线）未就绪时，探针输出 `blocked`（expected=1, checked=0）；blocked 永不等于 pass。
- 失败：oracle 不符、错误原因不符、副作用残留、计数公式不平、零判据、空检查、回调被错误调用、假通过（如把无法判定当通过）。
- 运行器后置校验：`expected>0`、`checked>0`、`checked==passes+failures`、`expected==checked+blocked`、无超时/信号/启动错误，否则强制 fail。
- 来源独立性：静态面探针检查探针源只引用公共头；不引用实现内部头/实现测试/旧 expected.json；oracle 文档逐项给出 D13/头依据与反例。

## 2 验收单元（EU）与 MPS 切片

| EU | 内容 | 探针 |
|---|---|---|
| EU1 协议定义/内容身份/兼容性 | canonical interface/content/group hash 独立复算；不可变/幂等/冲突；七项语义；能力；compare SAME/CAPABILITY_ADDED/SUPERSET/INCOMPATIBLE_SEMANTICS/HANDOVER/UNDECIDABLE；模块组 MEMBER/NOT_MEMBER/UNDECIDABLE/CONFLICT；协议实例四态与 attestation；实现声明协议先于实现；域表按 realm；元协议治理 control_gen/controller/候选不自证/审计 | P01、P02、P09 |
| EU2 协议实例/系统/域表/元协议治理 | 实例 CONSTRUCTED→PUBLISHED→WITHDRAWN→RETIRED；未发布不可解析；跨域隔离；定义跨域共享；模块组不持有生命周期；install_meta INITIAL_ROOT/REPLACE 规则；旧控制器命令拒绝；selfcheck/stats | P02 |
| EU3 装配九阶段/来源/逆序撤回 | 九阶段顺序与越级拒绝；四段配置合并与逐键来源（ENTRY→MODULE_GROUP→RUN_GROUP→PLUGIN，后段覆盖，重复 key/自报 scope 冲突拒绝，段序不可换）；输入集合排列不变；声明字段变化可观察；缺协议定义/缺组/缺准入拒绝；stage 失败逆序撤回、旧服务保留、无半发布、不可续跑；abort 与 COMPLETED 后拒绝；残留/ISOLATED 诚信 | P03 |
| EU4 槽位五态/lease/稳定代理/身份敏感 | EMPTY/BOUND/DRAINING/DRAINED/UNBOUND；bind 单调 binding_gen、epoch 复用；acquire/release 一次性、旧 binding_gen 拒绝、lease 计数；unbind 有 live lease 拒绝；resolve 只按 (realm, service_key)；broker backend_gen 推进不改 binding_gen；identity-sensitive acquire 固定 backend/backend_gen；移除被固定 backend 拒绝；陈旧 expected_binding_gen 拒绝 | P04 |
| EU5 交接全程/fence/commit 重验/旧引用/残留/普通 vs 受控 | prepare→drain→fence→commit→retire；drain 未清（lease/probe）不 DRAINED；fence 唯一发布点、TRIAL_ONLY、binding_gen+1、旧代零新准入；commit 重验非 LEGAL 失败关闭；abort 仅 commit 前且旧者以新 binding_gen 恢复；恢复失败 ISOLATED；commit 后 abort/retire 前置拒绝；old lease 归原代、retire 需旧代零引用；普通交接 pin/auth/constraint/disposal/mode/content/interface 一致；CONTROLLED_UPDATE 允许类型/授权变化但 interface 变化一律拒；DEFINITION_ADDITIVE；REINIT_ONLY STATE_LOSS_ACK；SERIALIZABLE state_export/restore；残留/retire_pending 不谎报 | P05 |
| EU6 生命周期 stop/drain/END 两阶段/未终态不 TERMINAL/END≠释放/移交 | create_task/plan_version/revise_plan 增量/activate；request_stop 四事实独立且 work_stopped 恒 0；drain 三类+子域+END+refs+CellCore in_flight 全零才 DRAINED，未清返回 LV_OK+DRAINING+reasons；fail 保留责任；destroy 仅 DRAINED 或 FAILED+证据、DESTROYED 吸收；同代 transfer 双方确认/有 pending 须显式转移/无双主/服务权与生命周期分离；END begin 冻结不执行、唯一动作/唯一 item/op、冲突先拒；end_finish 需 DRAINED、逐项终态、未全终态不 TERMINAL（FINALIZING/FAILED 保留责任）、重复幂等/冲突拒绝、END TERMINAL 后仍可 destroy、END 未终态 destroy 拒绝；observe 不改变判定 | P06 |
| EU7 retire tombstone/引用拒绝/base 不可用户 retire/不复活 | guard hold/release/query；hold 残留阻止 retire/unload；retire_type 当前 REGISTERED 拒绝、live refs 拒绝、无 guard 拒绝、tombstone 成功；retire_checker 被未退休 type 绑定拒绝、base/kernel 材料拒绝、live refs 拒绝；已 tombstone 幂等 ALREADY_RETIRED；tombstone 后不得再注册/pin/编译视图（retire.retired）；多版本并存；unload_checked 有 hold 拒绝且保持 ACTIVE；未引用 checker 插件 retire_checker→unload_checked 成功；get_hook_ops/resolve_symbol；base 不可用户 retire；M2 未退休路径不变 | P07 |
| EU8 MPS-21 单元/原子/根编排/直接引用/层号/可达集/环/层号不作优先级 | A.4 工作示例：H/Check/W/L/P layer 0 atomic；F root 编排 H,Check,W + REFERENCES L → layer 1 non-atomic；H 增 REFERENCES P 新版本 → H layer 1 仍 atomic、F layer 2 仍 non-atomic；移除后恢复 H=0/F=1；content_hash/reachable_hash 独立复算；根唯一/叶无根/空根/根绑 DOMAIN/原子缺多/私有面引用/CONTROL 引用/rule 重复/自引用/跨单元环/深度>64；目标未注册/realm/content pin 不符；不可变重复冲突；analyze limitations flags；层号不作优先级（结构：无 API 消费 layer 作调度/版本/域；行为：改变 layer 不改变根步骤/工作序/角色；order 独立于 layer）；面孔无选择表/根不内联领域规则（结构观察）；内部递归另验声明 | P08、P09 |
| EU9 静态面/独立性/无假通过/运行器自检 | 探针只 include 公共头；不读实现内部/实现预期表/旧 309；oracle 来源与版本；MPS/EU 映射诚实；runner 计数公式/blocked/fail 规则自检 | P09、P10 |

MPS 切片映射（仅 M3 切片；不关闭任何 MPS 整项或 G 门）：

| MPS | M3 切片 | 探针 |
|---|---|---|
| MPS-01（任务与固化插件共享契约） | 任务子 Cell/TaskPlan/plan 版本/增量修订/activate/stop/END；固化模板注册/实例化与旧授权不继承属 M1/M4/M5，不在 M3 | P06、P09 |
| MPS-04（协议先于实现、配置可追溯） | 九阶段/四段来源/排列不变/内容变化/缺协议不发布/逆序撤回/旧服务保留/无半发布；崩溃切面/存储写失败属 M6b | P01、P02、P03、P09 |
| MPS-10（依赖视图退出期间可追溯） | 旧 binding_gen/lease 归原代；abort 新代恢复；协议实例 WITHDRAWN attestation；生命周期排空/END 旧代不复活；retire 引用保护；D/R/V 视图与增量刷新属 M5 | P04、P05、P06、P07 |
| MPS-11（交接只有一个有效准入代） | 槽位单活跃绑定；binding_gen 单调；prepare 关旧准入；fence 唯一发布；commit 重验；abort 仅提交前新代恢复；retire 旧代清理；无并发线性化/崩溃切面（单线程黑盒+交错探针；真实并发压力属 M8） | P04、P05 |
| MPS-21（原子性与引用深度分别计算） | 单元/原子/根编排/公开面孔/直接引用/层号/可达集/环/层号变原子不变/层号不作优先级（结构+行为观察）；内部递归终止另验（声明限制） | P08、P09 |
| MPS-25（协议实例可独立组合和替换） | 定义内容寻址不可变；甲/乙域各自实例互不影响；替换乙可观察/甲替换不改乙；定义必需面变化须重新分类；稳定代理 backend_gen 与 binding_gen 分离；abort 保留旧者；跨域服务解析属 M5 | P01、P02、P04、P05 |
| MPS-26（协议系统与模块组职责分离） | 协议系统管理定义/实例/发布/治理；模块组仅成员/分类；三条件（定义/实例/提供者）与运行授权分离；未发布不可解析；无定义不得实现/实例；get_domain 仅 realm；无半可见 | P01、P02、P04 |
| MPS-27（元协议作用于协议本身） | install_meta control_gen/controller/rules_control_gen/候选≠验证者/checks_failed；旧控制命令拒绝；control_gen 递增；审计；元操作只作用协议对象；元声明无隐式权限 | P02、P09 |
| MPS-30（除固定点外内核由 C 插件组成） | M3 服务均为内核 C 插件 ops（protocol_system/slots_handover/lifecycle + 可选扩展），不新增固定点；实现是否以 .so 装载、清单=实际装载可观察 | P03、P09 |
| MPS-45（统一生命周期与内核/半内核角色） | 共用 CellCore 八态；retire guard 引用保护；checker/type tombstone；被绑定/引用拒绝卸载；base/kernel 材料不可用户 retire；多版本并存；未引用可卸载；内核更新崩溃/回滚/持久 tombstone 属 M6b/M6c | P06、P07、P09 |
| MPS-47（交接中的类型/检查/授权兼容） | 普通交接 pin/auth/constraint/disposal/mode/content/interface 一致；受控更新经 op+证据+重验；interface 变化一律拒；fence/commit 重验；服务权≠生命周期所有权；abort 恢复旧者；旧实例保持旧 pin；真实 type/checker/auth 服务注入属 M2/M4 联调 | P05、P07 |

## 3 探针清单（real ABI，C + py）

| 探针 | 源 | oracle | 说明 |
|---|---|---|---|
| M3-P01 | probes/m3_p01_protocol.c | O1 | 协议定义/规范哈希/七项语义/兼容性 compare/实现声明/模块组谓词与分类 |
| M3-P02 | probes/m3_p02_governance.c | O1/O2 | 实例四态/attestation/复合成员/跨域/域表/元协议 install_meta/控制代/审计/selfcheck |
| M3-P03 | probes/m3_p03_assembly.c | O3 | 九阶段/四段来源/排列不变/失败逆序撤回/旧服务保留/无半发布/abort/残留 |
| M3-P04 | probes/m3_p04_slots.c | O4 | 槽位五态/lease/epoch/binding_gen/resolve/broker backend_gen/identity-sensitive/旧代拒绝 |
| M3-P05 | probes/m3_p05_handover.c | O5 | 交接六相+fence/commit 重验/abort 恢复/ISOLATED/retire/兼容性/普通 vs 受控/state hooks |
| M3-P06 | probes/m3_p06_lifecycle.c | O6 | 任务计划/stop 四事实/drain/fail/destroy/transfer/END 两阶段/observe |
| M3-P07 | probes/m3_p07_retire.c | O7 | guard/retire_type/retire_checker/tombstone 不可复活/base 拒绝/unload_checked/meta ext |
| M3-P08 | probes/m3_p08_unit.c | O8 | MPS-21 A.4 向量/哈希/结构拒绝/环/深度/可达集/层号不作优先级 |
| M3-P09 | scripts/static_surface_probe.py | O9 | 静态公共面/独立性/范围/旧证据排除/oracle 来源（S1–S12） |
| M3-P10 | scripts/runner_selftest.py | O9 | 运行器/诊断诚信自检（R1–R8） |

探针夹具：`probes/m3_fixture.[ch]`（真实 arena/handle/CellCore/fault/judge/gate/loader/Stage-0/初材 + 加载 M3 kplug + 解析 ops + 公开 configure）、`m3_helpers.[ch]`（定义/组/实例/单元/槽位/任务/回调构造）、`m3_model.[ch]`（独立 FNV-1a/canonical 编码/reachable 模型）、`m3_probe_common.[ch]`（JSON 行/计数）。

## 4 运行与证据

```sh
# 真实 ABI（仅 lane 停写 + lead 冻结快照后；新 run-id，append-only）
make -j8 BUILD=/var/tmp/lv-mps-m3v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m3/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m3v
# 规划/静态自检（不作验收）
python3 tests/v111/independent/m3/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m3v-plan
# 语法/编译自检
bash tests/v111/independent/m3/scripts/syntax_check.sh
bash tests/v111/independent/m3/scripts/compile_check.sh
```

- 证据目录：`audit/verification/v111/M3/runs/<date>-<commit12>[-dirty-<tree8>]-<backend>-NN/`，含 `env.md`、`result.json`、`summary.md`、`raw/*.log`；目录独占创建，不覆盖。`result.json.exit_criteria` 为每次 run 的判定权威。
- 环境：WSL Ubuntu（GCC 11.4.0、CPython 3.10.12、git）；Windows 结果不作 Linux 验收；run 记录 uname/gcc/make/git/tree_hash/lib SHA-256/kplug SHA-256。
- 独立构建：私有 `/var/tmp` BUILD；不修改仓库构建产物；`v111-build` 只编译 `src/v111/**`，不混旧树。
- 真实签收：等 m3-protocol/m3-slots/m3-lifecycle 停写并由 lead 通知冻结快照后，以新 run-id 跑 real-abi；记录 tree_hash/lib SHA/kplug SHA 与 lead 冻结值一致；更新 README/report，并给 lead 最终签收摘要。未执行前不宣称通过。

## 5 未覆盖与外部依赖（显式）

1. 不关闭任何 MPS 整项或 G 门；M3 仅提供上述 M3 切片证据。
2. 崩溃/断电/恢复编排/持久 tombstone/结构层 retirement record（M6b/M6c）、跨进程/隔离/真实并发压力/性能与 TSan（M8）、用户授权插件/多来源/非受限模式（M4）、依赖视图 D/R/V 与增量刷新（M5）、Python 桥（M7）不在 M3 范围；M3 以单进程真实 public-ABI 黑盒 + 交错（非压力）覆盖。
3. 真实 ABI signoff 依赖 M3 实现 lane 落盘/停写与 lead 冻结；实现未落盘时探针只能 planning/静态自检，不得计为验收。
4. assembly stage 8 的 constraint 同键接线与 stage 9 的 slots 同键接线待 lead 裁定/实现确认；若某跨服务接线未实现，相关端到端断言记 blocked 并在报告列为未覆盖/风险，不伪装通过。
5. TRIAL_ONLY 仅作为 slot binding flag 暴露；其对外部效果的强制点归 M6a/调用方；M3 只验证 flag 在 fence 后/commit 前正确置位与清除，不宣称 M6a 效果强制。
6. install_meta 的 A0–A3 实际运行/证据归 M6c；M3 只验证 checks 字段记录、候选不自证、旧/当前 control_gen 规则与审计记录。
7. 内部递归终止不在单元结构分析范围；报告固定限制 flags；仅按声明记录，不宣称证明。
8. 真实 type/checker/授权绑定在交接重验中的语义由 M2/M4 服务提供；M3 验证 handover 在 revalidate 回调返回非 LEGAL/非 OK 时 fail-closed 与状态/证据记录，不替代 M2/M4 的绑定正确性。
9. 旧 309 项、旧 expected.json、实现方测试预期表不计入 M3 证据与计数。
10. 跨语言/GPU/Lean/发布签名/信任锚等外部条件不在 M3。

## 6 对接记录

- 2026-12-19：向 m3-protocol/m3-slots/m3-lifecycle 发送 ops 获取/实例接线/观察判据对齐；m3-protocol 确认（lead 裁定）：kplug.protocol_system.so 仅导出 lvmps_protocol_system_ops_v1；kplug_meta_loader.so 导出 lvmps_meta_loader_ext_ops_v1 + lvmps_unit_ops_v1 + lvmps_assembly_ops_v1；同实例按 (boot_generation, arena, cells, gate) 键控；stage 8 目标真实 constraint compile/install（constraint host 接线待 lead 裁定，未接时 fail-closed E_NOT_READY/assembly.binding），stage 9 真实 publish+slot bind。m3-lifecycle 确认 kplug.lifecycle 导出 lvmps_lifecycle_ops_v1 + lvmps_retire_guard_ops_v1；type retire 由 kplug.type_system 导出；base/kernel 材料按 origin==LV_TYPE_ORIGIN_BASE_ROOT 或 checker_id 前缀 base.checker. 判拒（retire.kernel_material）。m3-slots 确认待回。
