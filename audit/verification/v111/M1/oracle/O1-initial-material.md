# O1 — 初始材料与启动根独立 oracle

- 条款：D13 §5.3、§10.6、§18.2、附录 C MPS-29/35/49（M1 部分）；P-013 D1（初始材料清单）、D9；架构 §3.4.2/§3.4.3、§5.2；lead M1 验收口径第 3 条。
- 观察面：通过 M1 公共 ABI/启动记录可观察的（a）初始材料身份、依赖声明与装载顺序；（b）装载/初始化结果；（c）失败后 ACTIVE/就绪材料集合、fini 调用计数、Cell 状态与装载记录；（d）是否产生业务效果。不读实现私有链表/内部表。
- 独立状态模型：每个初始材料状态 ∈ {ABSENT, LOADING, READY, FAILED, CLEANED}；启动尝试 ∈ {INIT, LOADING, READY, REJECTED}。依赖边 u→v 表示 u 须在 v 之前 READY。初始材料集合（逻辑清单）：meta_loader、kernel_auth、type_system、decider_cic、base_types、base_checkers、constraint、boot_update；实际名称/拆分以冻结契约为准，但依赖偏序与“内核材料由内核路径装载”不变。

不变量（任一时点）：
1. 启动返回 READY 前，所有**必需**初始材料均为 READY；缺任一必需材料→启动不得 READY。
2. 装载顺序满足依赖偏序（被依赖者先于依赖者）；不存在“依赖未 READY 即装载依赖者”的成功路径。
3. 初始化/装载失败→启动失败关闭：不产生业务效果、不进入 READY、不保留可被误用为 ACTIVE 的半成品；失败材料记录 FAILED（或契约等价失败态）。
4. 失败清理可达：已成功 init 的材料在失败路径上收到 fini（或等价的逆序清理）且 Cell/记录被清理；清理失败不得谎报成功（保留可重试/失败记录）。
5. 用户角色材料不能顶替/混入初始材料；初始材料仅从受信映像/内核路径装载，候选/用户不得自批。
6. 重复启动/重复 commit 不得重复创建材料或双重初始化；abort/失败后再 commit 不得绕过已失败状态。

正例与对照：
- 正例：完整初始材料依赖图按拓扑装载→READY；观察到的顺序满足每一依赖边；就绪集合=必需集合。
- 对照 A（输入改变）：交换一个依赖顺序或移除一个必需材料→启动失败（证明顺序/完整性检查是活的）。
- 对照 B（非空转）：在合法材料集合中人为使最后一个材料 init 失败→必须观察到前面已装载材料的清理；若观察不到清理，判失败。

负例（定向违规）：
- 缺必需初始材料（如缺 type_system 或 base_checkers）→启动拒绝、无业务效果。
- 材料依赖未就绪即被装载（如 base_types 先于 type_system）→拒绝。
- 以用户角色/未登记材料充当初始材料→拒绝；用户自装/替换内核初始材料→拒绝（M1 至少验证装载入口不接受）。
- 重复 id/重复装载→拒绝或幂等且不双重初始化（按契约；不得出现两份 ACTIVE 同 id）。
- 失败后仍宣称 READY、或失败材料被当作可用→失败。

对抗/故障注入：
- 恰好一个必需材料 init 返回错误；恰好一个材料缺依赖声明/依赖不存在；装载记录容量满；fini 失败（记录 FINI_FAILED/可重试，不谎报成功）；故障注入使启动中断于中间阶段（契约可观察范围内）。

变异对照（用于验证探针有效）：
- 顺序检查器变异为接受乱序→探针应检出；缺失检查变异为放行→检出；清理计数检查变异为跳过→检出。

未覆盖（M1）：
- A1–A3/旧代保留/回滚/前滚/候选自证检验（M6c）；真实多进程 Stage-0 监督；持久化启动记录/断电耐久（M6a/M6b）；内核更新替换（M6c）。
- 若 M1 契约未提供初始材料顺序/清理的公共观察面，登记“可观察性缺口”，不改为读内部结构。

## 公共契约对齐（2026-12-18 M1 冻结）

- 接口：`lvmps_initial_catalog`、`lvmps_initial_plan_validate(plan,image,diag)`、`lvmps_boot_load_initial_group(boot,plan,&services,records,cap,&count,diag)`（`kernel/initial.h`）；7 项必需为 `LV_INIT_META_LOADER..LV_INIT_CONSTRAINT`，`LV_INIT_BOOT_UPDATE` available=0（M1 plan 出现即拒）。
- 可观察面：`out_records[0..count-1]` 顺序/plugin_id/state（ACTIVE/UNLOADED/FAILED）、`lvmps_plugin_loader_count`、`lvmps_boot_status`（STAGING/ACTIVE/FAILED、checks=A0）、`lv_initial_services` 指针、`type_system->stats`；损坏/缺失后序 `.so` 的故障注入用复制夹具（不动构建产物）。
- 错误映射：plan 缺项/乱序/重复/BOOT_UPDATE/artifact 不在 image→`E_OUT_OF_SCOPE`；非法参数→`E_INTERNAL`；装载失败返回 loader 错误、已装载逆序清理、boot FAILED、services 清零、`out_count`=失败前已装载数。
- 探针：M1-P01。
