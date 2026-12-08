# report-B3b · 元协议七块 + 装载链

| 字段 | 值 |
|---|---|
| `package` | B3-b 元协议七块 + 装载链（规格 §4.1 / §4.2 / §1.5.2） |
| `论域版本` | `DOMAIN-1`（audit/domain-registry.md；规格 LV-MPS-ENG-SPEC-001@v1.2） |
| `可写文件` | 实际改动 13 个文件（逐个）：<br>src/meta/blocks.c<br>src/meta/blocks.h<br>tests/unit/test_blocks.c<br>tests/negative/neg_blocks_activation_order.c<br>tests/negative/neg_blocks_duplicate.c<br>tests/negative/neg_blocks_handover.c<br>tests/negative/neg_blocks_i0_no_inverse.c<br>tests/negative/neg_blocks_load_order.c<br>tests/negative/neg_blocks_rollback_foreign.c<br>tests/negative/neg_blocks_schema_gate.c<br>tests/negative/neg_blocks_selfcheck_false_green.c<br>tests/negative/neg_blocks_unload_lifo.c<br>tests/negative/neg_blocks_unload_residual.c<br>audit/report-B3b.md |
| `命令` | 1) `mingw32-make clean test`（工作目录 `C:\Users\xingg\Desktop\lv-MPS`）<br>2) 变异测试（临时库，不入仓，`%TEMP%\b3b-dev`）：对 src/meta/blocks.c 打单点变异 → `cc -std=c17 -O2 -Wno-unused-function ... -Isrc -c src/meta/blocks.c` → `ar rcs libmut.a` → 重跑 tests/unit/test_blocks.c 与配对负例/对照负例 → 用备份还原源码（还原后 sha256=1139B99D…D9E23D） |
| `退出码` | `0`（最后一条命令 `mingw32-make clean test`） |
| `产物证据` | 日志尾部关键行（≤10 行，`%TEMP%\b3b-final.log`）：<br>`[unit] tests/unit/test_blocks.c`<br>`test_blocks PASS (515 checks)`<br>`[negative] tests/negative/neg_blocks_unload_residual.c`<br>`  OK: failed as expected`<br>`[negative] tests/negative/neg_blocks_load_order.c`<br>`  OK: failed as expected`<br>`[negative] tests/negative/neg_blocks_schema_gate.c`<br>`  OK: failed as expected`<br>`[all tests passed]`<br>`mingw32-make clean test exit=0`<br>产物时间戳：src/meta/blocks.c @ 2026-12-09 02:09:56 size=79950；src/meta/blocks.h @ 2026-12-09 02:01:52 size=15537；tests/unit/test_blocks.c @ 2026-12-09 02:02:37 size=66789；build/liblvmps.a @ 2026-12-09 02:16:04 size=531546；build/test_blocks.exe @ 2026-12-09 02:16:06 size=949231 |
| `不变量覆盖` | **I0**（无处置不效果：逆记录先写、写不进则零效果）、**R-1**（无逆不登记：预检逆日志容量后才产生效果）、**R-2**（处置登记在内核：逆日志由 meta 持有，执行入口是内核静态函数 `inv_exec`，不是插件回调；自检第 7 项机械核对「每个在册对象都有 REG_INSERT 逆记录」）、**R-3**（界内逆逐字节可恢复：D 用规范字节+摘要+逐项计数判定，不提供语义等价）、**I-R1**（自检 expected=8、快照 expected=10、schema 检查数透传；空输入判 UNDECIDABLE）、**I-R2**（不存在零判据通过：NULL 上下文 8 项全 unknown）、**I-R3**（checked = passes+failures+unknowns，两处报告均由 report.c 维护并逐用例断言）、**I-D**（交接切换边界恰一个服务者：`lv_boot_start_service` 原子交换 + 自检第 8 项 + `count_serving` 断言）、**I-E 的界内实例**（中止后状态一致：`lv_meta_unwind_to` + 快照差异为空）、§4.1 D（卸载=加载的逆）、§4.2（加载序与激活序正交）、§1.5.1（机制内核固定点不得出现在插件清单）、§13.1（预期基数）。<br>代码位置：src/meta/blocks.c（A: `lv_meta_create/lv_selfcheck`；B/C: `lv_meta_load_doc`；D: `lv_meta_unload/lv_meta_unwind_to/lv_meta_snapshot_equal`；E: `lv_meta_activate/lv_meta_deactivate`；F: `lv_boot_*`；G: `lv_meta_get/lv_meta_at/lv_domain_*`） |
| `违规样例` | 10 个必须失败样例（逐个列出，全部 `mingw32-make test` 报 "OK: failed as expected"），逐条对应：<br>neg_blocks_unload_residual.c — D：卸载后残留/规范字节不等/二次卸载返回 0<br>neg_blocks_load_order.c — §4.2：协议未加载即加载实现、依赖未加载即加载依赖者<br>neg_blocks_schema_gate.c — B/C：PROBLEM 清单被登记、UNDECIDABLE 被降格或放行<br>neg_blocks_selfcheck_false_green.c — A：NULL 上下文/固定点无自检入口/固定点与插件同 id/create 后隐藏分配 被判 LEGAL；固定点重复登记返回 0<br>neg_blocks_activation_order.c — §4.2：激活序受加载序约束、未加载/分类器被激活、重复激活返回 0、激活改加载序<br>neg_blocks_unload_lifo.c — D：非栈顶卸载成功、固定点/协议被卸载、未加载 id 卸载返回 0<br>neg_blocks_i0_no_inverse.c — I0/R-2：逆日志写满后效果仍发生<br>neg_blocks_handover.c — F/I-D：篡改状态 S 被接管、一槽两服务者、切回原服务者失败<br>neg_blocks_rollback_foreign.c — R-3/回滚作用域：回滚撤销外部（旁路）登记<br>neg_blocks_duplicate.c — §11.3：同 id 重复登记/跨清单重复协议/跨域重名/重复插件 |
| `未完成` | 1) **首启装配失败路径（ABORTED、不做逆回滚）未实现**：本包只实现重载路径的逆；§8.9 的 boot_v0/v1 入口与「装配不是效果序列」分离留给入口层（提炼 14）。本包因此**不提供 first_boot 回滚 API**，避免用逆栈假回滚到半启动状态。<br>2) **通道（channel）固定点未实现**（B8 桥层）：A 块自检清单只登记 arena/handletab/judge 三项；`lv_meta_register_fixed_point` 保留给 B8 追加，未登记空壳以免自检假绿。<br>3) **模块组分类器（`lv_mg_classify`）未在本层调用**：登记归属只按清单声明与 id；「与协议集交集」属 B3-a 分类器职责，本层不重复实现（规格 §4.3 成员资格是判定表）。<br>4) **生命周期 RUNNING/FAILED 路径本层不产生**：E 块用服务栅栏表示激活（见降级说明 1），故 selfcheck/快照不覆盖 RUNNING；B4+ 任务层接入后需重审。<br>5) **并发未覆盖**：逆日志与序计数器无锁（线程模型未定，台账开放决策 ③），仅在单线程假设下成立。<br>6) **规格缺口（需协调者在 audit/spec-gaps.md 登记）**：§11.4 允许 id 长 64 字符，而 registry.h 的 `char id[64]` 只能存 63+NUL；本层按 63 拒绝并给 `meta.id_fit`（可判定、原子）。建议登记为 G21 或改接口。<br>7) **未写 audit/debt.md**（协调者写区）：建议条目债 +2（首启装配逆、channel 固定点）。 |
| `降级说明` | 1) **E 块激活不推生命周期态到 RUNNING**，而是「服务栅栏 + 激活序」，state 保持 READY。理由：激活→RUNNING 的映射规格未写（§7.6 未定义），若按 READY→RUNNING，则 E 的逆在闭集内无法回到 READY（DRAINED→READY 非法），D 的逐字节等价判据不可达成。该选择是缺口，请协调者裁决；RUNNING 留给任务层。<br>2) **D 的「恢复加载前快照」= 逐条执行逆后比对差异为空，不提供从快照回写状态的路径**（回写会让校验恒真，§8.11 细节一的同类错误）。快照只用于比对，并记录规范序列化版本 + 摘要算法版本（不符显式失败，不静默重算）。<br>3) **撤销判据双轨**：规范字节 + 摘要为主判据，另有独立计数（arena_used / 逐域登记数 / 逆栈长度 / 序计数器 / 注册表活跃数）；独立计数用于防止「序列化器自证」。<br>4) **卸载严格 LIFO**：只允许逆栈顶完整动作集合；非栈顶返回 E_NOT_READY（原子预检，不先弹一部分）。E 的逆（`lv_meta_deactivate`）同样按逆栈顶执行。理由：越序卸载会撤掉更晚加载/激活的逆；「协议先于实现」加载 + 逆序卸载 ⇒ 实现必先于协议被卸载。<br>5) **序计数器随逆回退**（加载序/激活序/动作组号回到旧值，逆回到旧值而不是删历史）；因此「曾经激活」不保留——规格未要求历史保留，D 判据要求逐字节等价。<br>6) **F 块接管只搬运受治理载荷**（`LV_META_PAYLOAD_MAX`=32B），不搬运身份/生命周期/序号（身份与序属于实例，不属于状态 S）；序列化尾部附 FNV-1a 摘要（算法版本显式记录）。<br>7) **I-D 的「任一时刻」在本层按函数边界判定**：`start_service` 两次写之间无挂起点，外部不可观测中途态；跨进程/多实例不覆盖。<br>8) **装载链收「已解析文档」而不收文本**：内核不解析配置（与提炼 14 一致）；`lv_meta_load_text` 只是便捷入口（调用方 scratch arena），核心路径是 `lv_meta_load_doc`。<br>9) **加载序检查落地**：模块组用 requires_modules（依赖先于依赖者），插件用 implements/requires 引用的协议（协议先于实现）；两者都属 §4.2 硬约束。<br>10) **登记表 type tag 统一 `KIND_META`**，种类细分在 G 域表（`lv_domain`）；不把 B/C 名词塞进 lv_kind 六值槽（规格 §3.7.1 / 台账 B1 裁决 2）。<br>11) **状态 arena 必须由 meta 独占**（契约写在 blocks.h）：自检第 1 项断言 create 后 arena 用量不增长（加载期零分配的可检查判据）；测试用独立 reg/snap arena。 |

## 规则 → 单测 → 违规样例 对照

| 块 | 规则（编号） | 单测函数（tests/unit/test_blocks.c） | 必须失败样例 |
|---|---|---|---|
| A | A1 create 入参/容量上限拒绝；A2 内置固定点清单；A3 固定点登记规则 | test_a_create_rejects_bad_config / test_a_builtin_fixed_points / test_a_register_fixed_point_rules | neg_blocks_selfcheck_false_green（固定点重复登记） |
| A | A4 自检 fresh=LEGAL；A5 NULL=UNDECIDABLE（I-R1/R2/R3） | test_a_selfcheck_fresh_is_legal / test_a_selfcheck_null_input_undecidable | neg_blocks_selfcheck_false_green |
| A | A6 固定点无检查入口=PROBLEM；A7 固定点撞插件=PROBLEM；A8 create 后隐藏分配=PROBLEM；A9 名称表闭集 | test_a_selfcheck_catches_* / test_a_block_name_table | neg_blocks_selfcheck_false_green |
| G | G1 四域容量；G2 名称表；G3 at/get 边界；G4 协议视图字段；G5 协议容量原子拒绝 | test_g_fresh_domains / test_g_domain_names / test_g_at_view_and_bounds / test_g_protocol_view_fields / test_g_protocol_capacity_is_checked_atomically | neg_blocks_schema_gate |
| B | B1 合法加载登记+逆日志条数；B2 schema PROBLEM 拒绝；B3 UNDECIDABLE 不降格；B4 requires 加载序；B5 重复模块 id；B6 跨清单重复协议；B7 无语境合法；B8 解析/输入/种类错误 | test_b_*（8 个） | neg_blocks_load_order / neg_blocks_schema_gate / neg_blocks_duplicate |
| C | C1 合法插件登记；C2 协议先于实现；C3 未知协议 bad_ref；C4 空语境 UNDECIDABLE；C5 requires 加载序；C6 重复/跨域 id；C7 schema 规则透传；C8 id 长度缺口；C9 卸载逆 | test_c_*（9 个） | neg_blocks_load_order / neg_blocks_duplicate / neg_blocks_schema_gate |
| D | D1 全周期逐字节等价；D2 卸载错误码；D3 二次卸载；D4 非栈顶原子；D5 不可达快照；D6 快照 API 边界；D7 重复加载幂等 | test_d_*（7 个） | neg_blocks_unload_residual / neg_blocks_unload_lifo |
| E | E1 激活序正交；E2 激活拒绝；E3 激活的逆还原快照；E4 停服回到旧值；E5 激活 LIFO 冲突 | test_e_*（5 个） | neg_blocks_activation_order |
| F | F1 序列化规则/容量/摘要版本；F2 接管搬运+逆回到旧值；F3 接管拒绝；F4 开始服务/I-D/切回；F5 自举全流程逆 | test_f_*（5 个） | neg_blocks_handover |
| X | X1 三层同构记账；X2 I0 逆日志耗尽零效果；X3 回滚不撤外部登记；X4 零插件最小配置可启动 | test_x_*（4 个） | neg_blocks_i0_no_inverse / neg_blocks_rollback_foreign |

## 变异测试（判别力）

单点变异（临时库重编，源码已还原；还原后 sha256=1139B99D932E7A09651EA16989F464409BD95C323F32623FCADA023618D9E23D）：

| 变异 | 删除的关键检查 | 单测结果（FAIL） | 配对负例（0=VIOLATION 被观察） | 对照负例（必须仍非 0） |
|---|---|---|---|---|
| M1 | `LV_INV_DOM_ADD` 的域槽回收（`dom_clear`） | 515 checks, **36 failed** | neg_blocks_unload_residual **exit 0** | neg_blocks_handover exit 1 |
| M2 | 插件预检的「协议先于实现」（`proto_find` 检查） | 515 checks, **9 failed** | neg_blocks_load_order **exit 0** | neg_blocks_unload_lifo exit 1 |
| M3 | schema 校验门（PROBLEM / UNDECIDABLE 直接进入登记） | 515 checks, **13 failed** | neg_blocks_schema_gate **exit 0** | neg_blocks_load_order exit 1 |
| M4 | 逆执行的 `applied` 守卫（回滚撤销外部登记） | 515 checks, **1 failed** | neg_blocks_rollback_foreign **exit 0** | neg_blocks_duplicate exit 1 |

判读：每条变异都出现「对应单测变红 + 配对负例 exit 0（违规被观察到）」，而对照负例保持 exit 1（失败是定向的，不是把实现整体搞坏）。

## 本设计会破坏的三种情况

| # | 情况 | 破坏机制 | 本设计的边界/为什么 |
|---:|---|---|---|
| 1 | **旁路写入**：调用方绕过装载链直接 `lv_reg_insert` / 直接改域表，或在加载窗口内写同一登记 id | D 的快照比对把外部改动当作「自己的残留」→ 假失败；更糟：把外部状态当作本动作组待撤效果。本设计只用 `applied` 记账防住「回滚撤销别人已存在的登记」，防不住窗口内新写入 | 前提是「状态 arena 与登记表由 meta 独占 + 单线程」；跨模块共享同一登记表时 `lv_meta_unload` 的 LIFO 预检只保证不越过本层动作组，无法识别外部写入 |
| 2 | **首启装配复用逆栈**：把 first_boot 装配当效果序列，失败时调 `lv_meta_unwind_to` 回滚 | 首启没有「加载前状态」，逆只能回到更早的半启动状态（不是合法状态），报告却显示「已回滚」——进程实际已被污染（提炼 14 / 规格 §8.9 的假回滚） | 本设计不提供 first_boot 回滚 API，且逆日志只为「重载路径」的动作组登记；但若入口层错误地把装配纳入同一逆栈，就会踩中 |
| 3 | **并发/多进程**：两个线程同时加载，或把「逆在内核」当作跨进程保证 | 逆日志与序计数器无锁 → 交错写入破坏 LIFO 与快照边界 → 卸载撤掉另一线程的效果；单进程内存态的内核登记不跨进程，进程死亡逆随之消失，R-2 的「插件可以死、逆不会丢」不成立 | 单线程、单进程内核；线程模型未定（台账开放决策 ③）；跨进程需要持久化内核处置登记表（B7 崩溃恢复） |
