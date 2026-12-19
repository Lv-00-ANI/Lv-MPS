# M0 机制内核独立验收计划（M0.V / task-10）

| 项 | 内容 |
|---|---|
| 任务 | task-10：M0.V 独立验证——机制内核验收探针与黑盒计划 |
| 作者 | m0-verifier（独立验证子代理） |
| 日期 | 2026-12-18 |
| 状态 | 计划与可执行探针/脚本已落盘；**骨架（公共头/构建锁/Stage-0/装载入口）尚未就绪，真实实现验收未执行**；已执行的是探针模型自检、变异对照与旧 Makefile 已知缺陷对照（见 §9） |
| 依据 | D13 v1.11（§14、§16、§17–19、附录 B/C）、P-013（D1–D4、D9、D10）、`audit/implementation/v111-architecture-plan.md` §3.4/§18/§19、`v111-verification-plan.md`（G0/G1、MPS-16/17/18/21/28/30/35/44/50/52）、`v111-code-audit.md` F1–F9、`v111-env-baseline.md` §4/§5/§9 |
| 写区 | 仅 `audit/verification/v111/M0/**` 与 `tests/v111/independent/**`；不改实现/Makefile/公共头/D13/external；不提交、不推送 |
| 独立性 | 不读取实现内部状态表、不使用 `tests/negative/expected.json`、不以旧 309 项或实现方测试断言作判据；oracle 仅由 D13/P-013/公开契约与独立参考模型导出 |

## 0. 摘要

1. M0 的验收对象是**机制内核（MK）**：固定点（arena、句柄/身份表、判定器接口/证据、通道/调用门、故障最小落盘）、供给原语（C 插件装载、git、引导/制品定位）与最小执行核心（CellCore、门提交/票据、时钟/原子/最小调度、观测钩子），以及 `include/lvmps` 公共 ABI 与修复后的构建/锁入口。按 P-013 D9，过渡树为 `include/lvmps/` + `src/v111/` + `tests/v111/`，旧 `src/` 与旧 309 项测试只读、不混编、不计入 v1.11。
2. 本计划把 M0 出口拆成 7 个可判定验收单元（§2），对应 10 组独立探针（§4）：C 语义探针（arena、句柄代际/ABA/模式/容量、调用门、故障事实、合成内核插件装载/清理）与外部进程/构建脚本探针（构建锁、旧树不混编、旧 309 排除、公共面/固定点清单、运行器证据自检）。
3. **独立性设计**：C 探针只经 `tests/v111/independent/port/lvmps_probe_port.h` 的语义端口访问目标；真实公共 ABI 就绪后由 `port/real_adapter.c` 映射（待对接点 §3）。端口另有独立参考模型 `port/probe_model.c`，**仅用于（a）探针逻辑自检、（b）变异对照证明探针非空转**，其通过绝不记为 v1.11 验收证据。
4. 构建锁/旧树探针是真正的黑盒外部观察：以文档化的锁 CLI 与 root Makefile 入口为对象，检查全部入口取锁、owner/PID 记录、非 owner 释放被拒、stale 接管、自定义 BUILD 清理、dash 兼容、旧树目标不进入 v111 构建与运行。当前旧 Makefile 上运行应命中原 T4 缺陷，作为探针“检查是活的”的已知坏对照。
5. 判定语汇只使用：通过 / 失败 / 阻断 / 未执行 / 需外部证据 / 不适用。负例必须同时满足：正常启动不崩溃、约定业务退出码、具名原因、目标零副作用、前后状态核对；超时/信号/启动失败/断言失败单独分类，不算“成功拒绝”。
6. 证据落盘 `audit/verification/v111/M0/runs/<run-id>/`（env、raw 日志、result.json、summary.md），每次记录 commit/工作树指纹、库/二进制 SHA-256、命令与判定；未执行项在 `README.md` 状态矩阵中标“未执行/阻断”，不计通过。

## 1. 范围、权威与边界

### 1.1 M0 验收对象（P-013 D1、架构 §3.4）

- **固定点**：arena；句柄/身份表（代际/类型/模式/父链/跨进程校验）；判定器接口/三态信封；通道/调用门；git（底层固定供给）；C 插件装载/初始引导/制品定位（供给原语，不承载策略）；Stage-0 宿主。
- **最小执行核心**：CellCore 身份/父子/状态守卫/控制代/模式标签/准入与在途计数；门提交/票据（版本复核、配额/在途预留、一次性票据、结算、短临界区、不持锁回调、检查+占用同一提交）；最小故障落盘/默认阻断（有界不可删、预留槽位、满时失败关闭）；时钟/原子/最小调度；可关闭观测钩子。
- **构建/契约骨架**：`include/lvmps` 公共头与 ABI 版本；显式 v111 构建目标与修复的构建锁（T4 五项：lib-only 取锁、`test-lock.sh` dash/pipefail、锁 owner/PID、release 权限、自定义 BUILD clean、`check-doc.sh` 过时路径）；旧树只读不混编。
- **合成内核插件夹具与合成插件**：用于验证装载→建 Cell→过门→拒绝/失败关闭→故障事实，以及装载失败清理。M0 不要求完整初始材料（meta_loader/kernel_auth/type_system 等属 M1+）；M0 的合成夹具只证明装载与失败清理机制，不冒充 M1 的默认禁止/类型/授权闭环。
- **不在 M0 验收范围**（列入未覆盖）：M1+ 初始材料/类型/CIC/授权/模式授予/协议/槽位交接/效果/outbox/存储恢复/Python 桥/多进程与元进程重建/A0–A3 自举/发布与签名/性能目标值。M0 只覆盖 `v111-verification-plan.md` §3 中 G1 主项（MPS-21/28/30 的骨架部分）与 MPS-16/17/18/29/35/44/50/52 的 M0 基础观察；不因 M0 通过而宣称这些 MPS 整项通过。

### 1.2 设计条款 → 独立 oracle 来源

| 条款 | 独立判据来源 |
|---|---|
| 固定点有界 arena、容量不足显式失败、不回退堆 | 架构 §3.4.2、§4.1、§4.4、§14.4；P-013 D1；MPS-17/30 基础 |
| 句柄代际/ABA/模式/类型/跨表失效、失效不访问目标 | 架构 §3.4.2、§4.4；D13 I2（§16）；P-013 D1/D4；MPS-35/51 基础 |
| 调用门唯一入口、拒绝先于效果、拒绝零回调、检查+占用同一原子边界、票据一次性、无锁回调 | P-013 D1/D3；架构 §3.4.2、§8.1、§14.1–14.3；D13 §6.3、§16 I-C1；MPS-44/50 |
| 故障事实内核生成、不可删/不可抑制、满时失败关闭、默认阻断独立于处置插件 | P-013 D3/D7；架构 §3.4.2、§10.3；D13 §12.5、I-S2；MPS-52 |
| 内核插件边界、装载失败清理/旧代保留、Stage-0 只信受信制品 | 架构 §3.4.3–3.4.4、§5.1–5.3；P-013 D1/D5；MPS-30/49 基础 |
| 构建锁覆盖所有入口、owner/PID、自定义 BUILD、旧树不混编、旧 309 不计 | P-013 D9；架构 §18.3、§19.1；T4 §4/§5；T5 §1.2/§1.3；M0 出口条件 |
| 诊断与证据不掩盖缺失（expected/checked、退出码、崩溃/超时分类） | D13 §13、I-R1/I-R2；T5 §1.4/§2.7；MPS-16 |

**禁止作为 oracle**：`tests/negative/expected.json`、旧 unit/adversarial 断言、实现内部状态表/私有结构布局、实现方测试预期、旧审计“全绿”结论、旧 309 项结果。探针只使用公开头/公开记录/外部进程与文件事实。

### 1.3 独立性与分离纪律

- 验证方不修改实现、Makefile、公共头、D13、external；发现缺陷记录到本目录并交 lead/实现方修复后以新 run-id 复跑。
- 探针只包含公开头与独立探针源码；不 include `src/v111` 私有头。构建使用独立 BUILD 目录（默认 `/var/tmp/lv-mps-m0v-<run-id>`），不复用实现方 `build/`。
- 每项探针独立可执行、自行输出结构化结果；运行器只采集退出码/信号/超时/stdout/stderr 与外部文件，不解释实现内部状态。
- 模型后端的运行标注 `backend=model-selftest`，只证明探针/判据有效；真实验收必须 `backend=real-abi`（公共头 + 真实库/Stage-0）。

## 2. M0 出口条件与验收单元

| 单元 | 出口条件（来自 P-013 D9/实施计划 M0 与架构 §18.3） | 主探针 | 独立判据（通过条件） |
|---|---|---|---|
| **M0-EC1 固定点** | arena 有界、容量失败显式、不静默回退；句柄代际/ABA/模式/容量/类型/跨表失效正确，失效不访问目标 | P01、P02、P10 | 全部正例/边界/性质/并发用例通过；单点变异对照被检出；公共头中固定点符号存在且非插件可替换 |
| **M0-EC2 调用门** | 拒绝/未判定零回调零效果；检查与占用同一提交（无超卖）；票据一次性；回调期间不持门锁；失败关闭 | P03 | 拒绝零回调、配额=1 并发恰一赢家、无锁回调探针不超时、重复提交/结算被拒；变异对照被检出 |
| **M0-EC3 故障事实** | 故障事实由门/内核生成、不可删不可抑制、容量满时失败关闭；记录字段完整、可持久化重读 | P04、P03 | 满时后续 emit 拒绝且旧记录不变；重开后记录一致；故障满时门拒绝且零效果；无删除/抑制公开入口（静态+运行时） |
| **M0-EC4 构建锁与树隔离** | 所有触碰 BUILD 的入口取锁；锁记录 owner/PID；非 owner 不得释放；stale 按规则接管；自定义 BUILD 可 clean；dash 兼容；v111 目标不混编旧树；旧 309 不计 | P06、P07、P08 | 全部入口在持锁时等待/不完成、释放后完成；owner/PID 可观察；非 owner release 拒绝；自定义 BUILD clean 成功；旧树对象/测试不在 v111 构建/运行集合 |
| **M0-EC5 合成内核插件装载** | 合成内核插件可装载并记录身份/Cell/状态；失败/ABI 不符/元数据缺失/重复 ID 失败封闭且清理无残留；替换失败保留旧代 | P05、P10 | 正例装载清单一致；失败清理后计数与清单无残留；失败替换旧代仍在；变异对照被检出 |
| **M0-EC6 旧 309 不计** | 旧 `tests/unit|negative|adversarial` 与旧 `src/` 不进入 v111 构建/运行/证据；`tests/negative/expected.json` 不作 oracle | P08、P09 | v111 测试入口集合不含旧测试；构建产物无旧树目标；证据计数只含 v111 探针；旧 309 明确标“排除” |
| **M0-EC7 诊断/证据自检** | 零判据/expected>0 而 checked=0/超时/信号/启动失败不冒充通过；负例需具名原因+零效果；证据记录完整可复跑 | P09、P06/P07 运行器 | 运行器自检全部通过；每次 run 产出 env/result/summary 与 SHA-256；未执行项显式标未执行 |

**M0 总判定**：EC1–EC7 全部“通过”且真实 ABI 探针（`backend=real-abi`）+ 外部构建探针均通过，方可判 M0 通过。任一“失败”即 M0 失败；任一“阻断/未执行”即 M0 未完成（不得以模型自检或旧测试替代）。M0 通过不等于 M1+ 或 MPS 整项通过。

## 3. 待对接点（骨架未就绪；冻结公共契约后替换/补全）

当前 `include/lvmps/`、`src/v111/`、`tests/v111/harness/`、新 Makefile 与构建锁均不存在（2026-12-18 检查；m0-contract 仍在进行）。以下为探针与真实实现之间的契约接口；对接不改判据语义，只把端口映射到公开 ABI：

| 编号 | 待对接项 | 探针侧位置 | 需要的公开契约（请 m0-contract/lead 确认） | 对接后动作 |
|---|---|---|---|---|
| **I1** | 公共头路径与构建/链接方式 | `tests/v111/independent/Makefile`、`port/real_adapter.c` | `include/lvmps/` 头清单；库名/位置（如 `$(BUILD)/liblvmps.a`）；CFLAGS/链接参数；头仅为公开 ABI，不暴露内核内部地址/写入口 | 以真实头替换 `real_adapter.template.c` 的 TODO 映射；探针只 include 公共头；`make backend=real` 构建 |
| **I2** | 构建锁公开 CLI 与入口 | `scripts/build_lock_probe.py`、`config/entrypoints.conf` | `scripts/build-lock.sh acquire|release|status` 的参数/owner/PID 约定（或 flock 等价 CLI）；新 Makefile 所有触碰 BUILD 的目标（lib-only/all/test/v111-*/demo/clean 等）；自定义 `BUILD` 与 `LOCK_SECS` 语义 | 更新 `entrypoints.conf` 与锁命令默认值；保持黑盒运行 |
| **I3** | 故障事实公开入口 | `probes/fault_probe.c`、`port/real_adapter.c` | 最小故障记录写入/查询/容量/flush/重开入口（或 Stage-0/诊断公开记录文件规范）；非法路径/满容量错误语义；公开头无删除/抑制入口 | 映射 `fault_*` 操作；记录路径与持久格式以公开契约为准 |
| **I4** | 调用门公开 ABI | `probes/gate_probe.c` | 准入/票据/提交/结算/中止的公开语义（或等价 API）；判定器三态签名；回调时机与锁约束；配额/在途观察；错误码（拒绝/未判定/配额/票据失效/故障满） | 映射 `gate_*`；若真实 API 为单函数式 `invoke`，适配器需保留“拒绝零回调/一次性票据/无锁回调”的可观察性，否则记为可验证性缺口 |
| **I5** | 合成内核插件 ABI 与装载入口 | `probes/loader_probe.c`、`fixtures/` | C 插件元数据/ABI/入口符号；装载/枚举/卸载公开入口或 Stage-0 命令；失败清理与替换语义；合成插件夹具应支持成功、init 失败、ABI 不符、缺元数据、重复 ID 变体 | 生成真实合成 `.so` 夹具并由 `real_adapter` 调真实装载器；需要 conftest/环境变量时写入 `config/` |
| **I6** | 旧树/旧测试排除的可观察面 | `scripts/tree_isolation_probe.py`、`scripts/legacy_exclusion_probe.py` | v111 构建目标的源码清单/目标名；v111 测试入口；是否保留 legacy 目标（保留须显式且不进入 v111） | 更新 `config/entrypoints.conf` 与源码扫描规则；检查构建产物对象与测试运行集合 |
| **I7** | 模式/句柄编码 | `port/real_adapter.c` | 句柄 token 位宽/编码不透明（探针只当不透明 64 位 token）；模式标签查询/期望模式检查入口；跨表（realm/instance）失效错误分类 | 映射 `handle_*`；若模式标签只在门内检查，探针按公开观察面调整（仍要求“非受限能力不得传入受限域”） |

**未对接前的效力**：模型后端运行结果只写入 `backend=model-selftest`；不得在状态矩阵中记为“通过”。构建锁/旧树探针在旧 Makefile 上的失败是**已知坏对照**，证明探针能检出 T4 缺陷，不等于对 M0 新实现的判定。

## 4. 探针与用例清单

所有 C 探针位于 `tests/v111/independent/probes/`，共享 `probe_common.[ch]` 结果框架；所有探针输出 JSONL（逐 case + 汇总），退出码：0=全部通过、1=有失败、2=阻断/未绑定、3=探针自身错误。每个探针支持 `--mutation <name>`（仅模型后端），用于证明检查非空转。

### M0-P01 arena 固定点（`probes/arena_probe.c`）

| Case | 类型 | 独立预期 | 变异对照 |
|---|---|---|---|
| A1 create/used/capacity | 等价 | 创建成功；初始 used=0、capacity 等于请求值 | — |
| A2 alloc 对齐与边界 | 等价/边界 | 各对齐（1/8/16/64）返回对齐地址；used 反映占用 | — |
| A3 精确填满 | 边界 | 填满 capacity 成功；再分配 1 字节失败且 used/capacity 不变 | — |
| A4 超限不回退 | 性质 | 超过 capacity 的分配（含 SIZE_MAX/2）返回容量错误；**绝不成功**；既有分配内容不变 | `arena_heap_fallback` |
| A5 零长度安全 | 边界 | 零长度分配不破坏 used/capacity；不崩溃；后续分配仍正常（具体错误码按公共契约，仅判安全不变量） | — |
| A6 reset 复用 | 性质 | reset 后 used=0；可再次填满同容量；新分配不重叠旧容量之外区域 | `arena_reset_leak` |
| A7 非法参数 | 边界 | NULL out/非法对齐（0、非 2 幂）返回 EINVAL，不写越界 | — |
| A8 多实例隔离 | 性质 | 两个 arena 独立计数；一个耗尽不影响另一个 | — |
| A9 地址稳定性 | 性质 | 同一 arena 内多次分配返回互不重叠区间（按 size 对齐）；在 cap 内不移动既有块 | `arena_overlap` |

### M0-P02 句柄/身份表（`probes/handle_probe.c`）

| Case | 类型 | 独立预期 | 变异对照 |
|---|---|---|---|
| H1 创建/解析 | 等价 | create 返回非零 token；resolve(kind,mode) 返回原 target | — |
| H2 容量失败 | 边界 | capacity=1 时第二次 create 失败（容量类错误）；首个句柄仍有效；`live_count` 不超容量 | `handle_capacity_over` |
| H3 释放后失效 | 负例 | release 后 resolve 旧句柄失败（失效类错误），且 **`out_target` 不被写入**（调用前哨兵值保持不变） | `handle_stale_access` |
| H4 ABA/槽复用 | 核心性质 | capacity=1：create A→release→create B 必成功且 token 与 A 不同；A 永久失效、B 有效；槽复用后旧代不命中 | `handle_aba` |
| H5 代际循环 | 性质 | 单槽 64 轮 create/release；所有旧 token 均失效，当前 token 有效 | `handle_aba` |
| H6 类型标签 | 负例 | 期望 kind 不匹配 → 类型类错误；不写入 out、不访问 target | `handle_kind_ignore` |
| H7 模式标签 | 负例 | 以受限创建的句柄按非受限期望解析 → 模式类错误；反之亦然；非受限不自动降级/升级 | `handle_mode_ignore` |
| H8 跨表隔离 | 负例 | 表 2 解析表 1 token 失败；不得命中表 2 同槽对象 | `handle_cross_table` |
| H9 非法 token | 边界 | 0、全 1、篡改位 token 被拒，不访问 target | — |
| H10 重复释放 | 边界 | 二次 release 失败；不影响其他有效句柄 | — |
| H11 并发 ABA（可选，若公共 API 声明线程安全） | 并发 | 多线程槽 churn：旧代 token 永不命中新对象（记录实际交错数）；若不声明线程安全则标“不适用/待契约” | — |

### M0-P03 调用门（`probes/gate_probe.c`）

| Case | 类型 | 独立预期 | 变异对照 |
|---|---|---|---|
| G1 允许路径 | 等价 | decider=ALLOW 且配额足：begin 成功、commit 恰回调 1 次、effect 计数=1、settle 后在途=0 | `gate_deny_callback` |
| G2 拒绝零回调 | 核心负例 | decider=DENY：begin 失败（具名拒绝类）；回调计数=0、effect=0、在途=0；无 ticket 可提交 | `gate_deny_callback` |
| G3 未判定零回调 | 核心负例 | decider=UNKNOWN：begin 失败且原因与 DENY 可区分；回调=0、effect=0 | `gate_unknown_allow` |
| G4 判定器失效关闭 | 故障 | decider 返回错误/不可用（端口以 DENY/UNKNOWN 或 NULL decider 表达）：零回调零效果；不默认放行 | `gate_deny_callback` |
| G5 配额耗尽 | 边界 | quota=2、两次 cost=2：仅一次成功；第二次额度类错误；无超卖（reserved≤quota） | `gate_double_reserve` |
| G6 检查+占用同提交（并发） | 并发核心 | quota=1，两线程经屏障同时进入 decider（均 ALLOW）后竞争 begin：**恰一个**成功，另一个额度类失败；回调总数≤1；在途≤1；记录实际到达交错次数 | `gate_double_reserve` |
| G7 无锁回调 | 性质 | 第一次 commit 的回调阻塞等待；辅助线程在回调期间执行另一次 begin/settle（quota≥2）并在有界时间内完成 → 证明门未持锁回调；超时=失败。回调内直接重入 begin 亦须不超时 | `gate_lock_in_callback` |
| G8 票据一次性 | 负例 | 同一 ticket commit 两次：第二次拒绝且回调仍=1；abort 后 commit 拒绝；commit 后 abort 拒绝；settle 两次第二次拒绝 | `gate_ticket_reuse` |
| G9 结算/在途守恒 | 性质 | 多轮 begin/commit/settle：每轮后在途回 0、可用=quota；异常回调失败仍可在 settle 释放；不发生负在途/双释放 | `gate_settle_leak` |
| G10 拒绝先于效果 | 核心负例 | 门拒绝时回调与外部效果计数（探针自身计数器）均为 0；仅允许路径 +1；用独立外部文件写入次数复核 effect=0 | — |
| G11 故障事实联动 | 集成 | DENY/UNKNOWN 触发 1 条故障事实（阶段为生效前、effective=0）；允许路径不产生故障；故障记录字段与原因可读 | `gate_fault_missing` |
| G12 故障满失败关闭 | 核心负例 | 故障存储填满后，本应被拒的请求使 begin 返回故障满/失败关闭类错误（不得 ALLOW）；回调=0、effect=0；旧故障记录不变 | `gate_fault_full_allow` |

### M0-P04 故障事实（`probes/fault_probe.c`）

| Case | 类型 | 独立预期 | 变异对照 |
|---|---|---|---|
| F1 生成与字段 | 等价 | emit 成功；count=1；id 非零；mode/effective/kind/phase/evidence/disposed 原样可读 | — |
| F2 满时失败 | 边界 | 填满 capacity；再 emit 返回满类错误；count 仍=capacity；既有记录不被覆盖/截断 | `fault_full_overwrite` |
| F3 不可删/不可抑制（运行时） | 性质 | 满后重复 emit 旧/新记录均被拒；记录数不减少；重新读取逐字段不变；不存在“清空/覆盖最旧”行为 | `fault_full_overwrite`、`fault_reopen_lose` |
| F4 不可删（公开面） | 静态 | 公开头不得声明 fault delete/remove/clear/purge/suppress/drop 类写入口；库符号表无此类公开写函数（P10 复核） | — |
| F5 持久化与重开 | 性质 | 指定路径 flush 后 destroy，新实例 reopen：count 与逐条记录一致；追加新记录保持前缀不变（只追加） | `fault_reopen_lose` |
| F6 容量预留/满失败关闭 | 边界 | 容量=0 或极小：emit 拒绝且不崩溃；flush 空存储安全；不静默丢弃已成功记录 | — |
| F7 无效输入 | 边界 | NULL store/record、超长字段：拒绝或安全截断且不越界、不崩溃；不产生半条记录 | — |
| F8 多实例隔离 | 性质 | 两个故障存储计数/记录独立 | `fault_shared_state` |
| F9 追加顺序 | 性质 | 连续 emit 的 id/顺序稳定；重开后顺序保持 | — |

### M0-P05 合成内核插件装载/失败清理（`probes/loader_probe.c`）

| Case | 类型 | 独立预期 | 变异对照 |
|---|---|---|---|
| L1 正例装载 | 等价 | 合成插件 load 成功；count=1；state=active；id/version/abi 与清单一致；Cell 世代非零 | — |
| L2 多插件与清单一致 | 等价 | 连续装载 2 个：count=2，按装载顺序枚举，身份一致 | `loader_list_drop` |
| L3 init 失败清理 | 故障核心 | init 失败：load 返回失败；count 不变；按 id 查询为 not-found；无半注册/残留；随后合法插件可装载 | `loader_fail_no_cleanup` |
| L4 ABI 不符拒绝 | 负例 | ABI 不符：拒绝（ABI 类错误）；count 不变；不执行 init；既有插件不受影响 | `loader_abi_ignore` |
| L5 元数据缺失拒绝 | 负例 | 缺 id/version/ABI：拒绝；无残留 | `loader_meta_ignore` |
| L6 重复 ID | 负例 | 同 id 再次装载（非替换）：拒绝；原插件仍 active | `loader_dup_overwrite` |
| L7 卸载 | 等价/边界 | unload 成功：count 减一、查询 not-found；卸载不存在 id 返回 not-found；不影响其他插件 | — |
| L8 卸载后重装 | 性质 | 卸载后可再次装载同 id；状态正常；无旧代残留 | `loader_fail_no_cleanup` |
| L9 替换失败保留旧代 | 故障核心 | 已装载 X v1；装载 X v2 且 init 失败：失败返回；X 仍为 v1 active（旧代保留）；再装载 v2 成功则新版生效且旧代不再 active | `loader_failed_replace_drops_old` |
| L10 装载失败后 Cell 清理 | 故障 | init 失败不留下活跃 Cell/准入计数；后续装载/运行正常（以序号/计数观察） | `loader_fail_no_cleanup` |

> 注：L1–L10 当前由模型后端验证探针逻辑；真实 `.so` 夹具与 Stage-0/装载器映射见 §3 I5。M0 不要求完整装配九阶段。

### M0-P06 构建锁（`scripts/build_lock_probe.py`，外部进程观察）

| Case | 类型 | 独立预期 |
|---|---|---|
| B1 空闲状态 | 等价 | 默认无锁时 status 报告 free；未残留锁目录/进程 |
| B2 全部入口取锁 | 核心性质 | 持锁者存在时，对 `config/entrypoints.conf` 中每个触碰 BUILD 的入口启动运行（短超时），观察其等待/未完成、不写产物；释放后同一入口可完成（对耗时入口使用独立 BUILD 或锁等待超时参数，避免误判） |
| B3 owner/PID | 核心 | acquire 由调用方传入/记录自身 PID；status 显示该 PID（或 owner 信息含调用方 PID）；与持锁进程 PID 一致 |
| B4 非 owner release 拒绝 | 负例 | 另一进程执行 release：返回非零且锁仍由原 owner 持有；owner 的 release 成功 |
| B5 stale 接管 | 故障 | 持锁进程被 SIGKILL 后，新 acquire 检测 stale 并接管（记录日志），不永久死锁；接管后 owner 为新 PID |
| B6 自定义 BUILD clean | 边界 | `make BUILD=/var/tmp/... clean` 成功清理该 BUILD 且不删除其他目录；退出码 0 |
| B7 锁等待超时 | 边界 | `LOCK_SECS` 很小且锁被持有时，入口以超时非零退出；不破坏他人锁/产物；释放后可运行 |
| B8 脚本 dash 兼容 | 性质 | 以 `sh scripts/build-lock.sh`（若脚本为 bash 则契约须声明；M0 要求测试脚本不用 sh 调 bash 或脚本 POSIX 化）执行无 pipefail 错误；锁测试脚本在 dash 下通过 |
| B9 不依赖 cwd/路径假设 | 性质 | 从仓库根与外部 cwd 调用文档化命令均正确（由脚本位置解析根）；不误删仓库外路径 |
| B10 源码只读/不污染 | 性质 | 持锁测试前后 `git status`（排除证据/临时文件）无意外源码变更；锁位于 BUILD 之外，clean 不删锁 |

> 入口清单见 `tests/v111/independent/config/entrypoints.conf`；当前为旧 Makefile 缺省清单（all/lib-only/test/demo/clean），待 I2 冻结后更新。由 `--assume-known-bad` 仅在对照运行中允许失败并记录为“已知坏对照”；正式验收不加此开关。

### M0-P07 旧树不混编（`scripts/tree_isolation_probe.py`）

| Case | 类型 | 独立预期 |
|---|---|---|
| T1 v111 目标存在 | 等价 | root Makefile 含独立 v111 构建目标（`v111-lib`/`v111-test` 等，按配置），且不依赖旧 `liblvmps.a` |
| T2 源码清单显式 | 性质 | 构建日志/`make -n` 显示 v111 目标只编译 `src/v111/**`（+ 配置的 `include/lvmps`），不含旧 `src/*.c`/`src/*/*.c`（`src/runtime`、`src/meta`、`src/kernel` 旧树等） |
| T3 产物对象隔离 | 外部观察 | 独立 BUILD 构建后 `ar t` 成员全部来自 v111 对象；无旧对象名（`bridge/`、`meta/`、`runtime/`、`manifest/`、`plugin/`、`kernel/` 旧路径） |
| T4 符号隔离 | 外部观察 | 新库不导出旧 ABI 符号（如旧 `lv_cell_*`/`lv_slots_*`/`lv_protocols_*`/`lv_boot_*`；以旧树符号清单对照）；允许新 API 同名不同前缀须登记 |
| T5 旧测试不计入 | 核心 | v111 测试入口只运行 `tests/v111/**`（含 independent/harness/unit 等）或显式清单；不调用 `scripts/run-tests.py`（旧 expected.json 运行器）作为判定；旧 309 数不出现在 v111 结果计数 |
| T6 旧树只读 | 性质 | v111 构建前后旧 `src/`、`tests/`、`examples/` 无改动；旧 legacy 目标如保留须显式且不进入 v111 |
| T7 公共头唯一声明 | 静态 | 公共 ABI 只在 `include/lvmps/` 声明；探针不 include `src/`；实现私有头不进入安装/公开 include 路径 |

### M0-P08 旧 309 排除与证据计数（`scripts/legacy_exclusion_probe.py`）

| Case | 类型 | 独立预期 |
|---|---|---|
| E1 旧基线标注 | 文档/证据 | M0 状态矩阵与 evidence 明确：旧 309（27 unit/234 negative/48 adversarial）仅旧 v1.2 切片，不计入 v1.11、不计入 M0 |
| E2 预期表未作 oracle | 静态 | 独立探针目录无任何对 `tests/negative/expected.json`、旧 `tests/unit|adversarial` 断言的读取/引用；模型后端与 oracle 文档独立 |
| E3 v111 结果计数来源 | 证据 | run 的 result.json 计数只来自本次 v111 探针；不含旧测试结果；旧测试如运行仅标“legacy 对照，不计” |
| E4 旧测试目标不混入 | 构建 | `v111-test`（或配置的新测试入口）不调用旧 unit/negative/adversarial 运行器；不编译旧测试 |
| E5 证据元数据完备 | 证据 | 每个 run 含 commit/工作树指纹、环境、命令、退出码、SHA-256、判定、未覆盖 |
| E6 缺失即未执行 | 证据 | 无真实 ABI 运行时，状态矩阵不得出现“通过”；模型/旧对照标“自检/已知坏对照” |

### M0-P09 运行器/诊断诚实性自检（`scripts/runner_selftest.py`）

| Case | 类型 | 独立预期 |
|---|---|---|
| R1 零判据 | 负例 | expected=0 且无独立证据 → 不算通过；expected>0 而 checked=0 → 失败 |
| R2 超时/信号/启动失败 | 负例 | 子进程超时、被信号杀、exec 失败分别分类；均不计“成功拒绝”；退出码与分类字段正确 |
| R3 负例合格条件 | 负例 | 仅当“正常启动+约定业务码+具名原因+零副作用+前后状态”全满足才判负例通过；缺一即失败 |
| R4 计数公式 | 性质 | checked=passes+failures+unknowns；expected>0 且 checked=0 判失败；溢出/不一致标 harness error |
| R5 证据只增不改 | 证据 | 重跑使用新 run-id；旧 run 文件不被覆盖（如存在） |

### M0-P10 公共面/固定点清单/静态约束（`scripts/static_surface_probe.py`）

| Case | 类型 | 独立预期 |
|---|---|---|
| C1 公共头存在且自包含 | 编译 | 每个 `include/lvmps/*.h` 可单独以 C17 `-Wall -Wextra -Werror` 编译（空 TU） |
| C2 公共 ABI 版本/错误码 | 静态 | 公开头含 ABI/版本标识与具名错误码；无内部地址/写入口（不出现内核私有结构布局/裸指针写穿入口） |
| C3 固定点符号与抽象 | 静态/观察 | arena/handle/gate/fault 入口声明存在；固定点不被插件替换（无公开“替换 arena/句柄表/门”入口）；待真实头确认 |
| C4 故障不可删公开面 | 静态 | 公共头无 fault delete/remove/clear/purge/suppress/drop 写入口；库导出符号无此类公开函数（配合 P04） |
| C5 内核插件清单 vs 实际装载 | 观察 | 若 Stage-0/装载器提供清单查询：实际装载集合与声明清单一致；无未列入清单的插件；M0 合成夹具阶段只核验合成插件记录，不冒充完整清单 |

## 5. 构建锁验收矩阵（B2 入口全集）

| 入口 | 触碰 BUILD？ | 期望行为（持锁时） | 备注 |
|---|---|---|---|
| `v111-lib`/`v111-all`（新目标，待 I2 命名） | 是 | 等待/不完成；释放后完成 | M0 新增；必须取锁（T4 P1 的反例） |
| `lib-only`（若保留） | 是 | 等待/不完成 | T4 P1 曾绕过 |
| `all` | 是 | 等待/不完成 | |
| `test`/`v111-test` | 是 | 等待/不完成 | 运行入口也取锁 |
| `demo`（如保留） | 是 | 等待/不完成 | |
| `clean` | 是 | 等待/不完成；支持自定义 `BUILD` | T4 P2 自定义 BUILD clean |
| `lock-check`/`status` | 只读状态 | 不取写锁（允许查看） | 契约确认 |
| 裸 `make $(BUILD)/...` 目标 | 是 | 若文档化允许直接目标，也必须取锁；否则不应作为入口 | 需 I2 明确 |

**验收命令（骨架就绪后）**：

```sh
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 tests/v111/independent/scripts/run_all.py --backend real-abi --run-id 20261218-real --build-root /var/tmp/lv-mps-m0v'
```

`run_all.py` 依次：环境/指纹采集 → 构建探针（模型自检 / 真实 ABI）→ 运行 C 探针 → 运行构建锁/树隔离/旧树排除/静态面/运行器自检 → 写 `runs/<run-id>/{env.md,result.json,summary.md,raw/*.log}`。

## 6. 证据目录、run-id 与判定

```text
audit/verification/v111/M0/
  README.md                  索引、状态矩阵、当前结论（不含未执行“通过”）
  acceptance-plan.md         本文件
  oracle/O1-arena.md ... O7.md  独立 oracle（条款→观察→预期→变异/反例）
  evidence-template.md       每次 run 的 evidence 记录模板
  runs/<run-id>/             运行产物（只增不改）
    env.md  result.json  summary.md  raw/<probe>.log
  known-bad/                 旧 Makefile 已知坏对照（仅证明探针有效）
```

- run-id：`<YYYYMMDD>-<commit12>[-dirty-<treehash8>]-<backend>-<libsha8|nolip>-<seq>`。
- `result.json`：`{run_id, backend, target:{commit,tree_hash,lib_sha256}, probes:[{id, verdict, expected, checked, passes, failures, blocked, mutation, exit_code, signal, timed_out, duration_ms, cases:[...]}], environment, uncovered}`。
- 判定：探针退出码 0 且 expected>0、checked=expected、failures=0、blocked=0 → pass；退出码 1/2 或计数不满足 → fail/blocked；超时/信号/启动失败 → harness error（不得算负例通过）。模型自检与变异对照单独计入 `selfcheck`，不计入验收矩阵。
- 证据只增不改：每次复跑新 run-id；修正判据保留旧记录并说明。

## 7. 未覆盖与不外推

1. **真实实现验收未执行**：公共头/新 Makefile/Stage-0/装载器/故障落盘接口未落盘；M0 所有 EC 当前状态为“阻断（待 I1–I7）”，没有 M0“通过”证据。
2. **模型后端不是实现证据**：`backend=model-selftest` 只证明探针/判据/变异对照逻辑；不能用于 M0 或 MPS 任何“通过”。
3. **未覆盖的 M0 面**：真实并发压力/TSan/ASan；句柄代际位宽回绕；故障事实断电耐久（仅进程重开/文件重读）；故障事实风暴/限流/预留槽位策略；门与 Cell/授权/类型/检查/配额/模式的完整集成（属 M1+）；Stage-0 监督/重启/多进程；git 供给原语；程序映像/产物定位；内核插件 ABI 兼容矩阵；固定点最小性五问的完整架构评审（只做结构反例检查）。
4. **MPS 覆盖边界**：P01–P05 为 MPS-16/17/29/30/35/44/50/51/52 的 M0 基础观察；不构成这些 MPS 整项通过；MPS-21/28/30 的 G1 完整验收还依赖 Cell/角色/装配/内核插件清单等后续切片。
5. **环境边界**：本地 WSL Ubuntu 22.04/GCC 11.4；不外推任意 Linux/硬件；无断电注入、无独立主机；Windows 侧不作为验收。
6. **构建锁探针依赖 I2 的公开 CLI**：若新锁采用 `flock` 或不同 CLI，需更新 `config/entrypoints.conf` 与锁命令；探针不会解析私有锁文件（status 输出解析除外，按公开契约）。
7. **旧树符号清单**：T4 需以 M0 冻结时旧树导出符号为准（本次用旧库 `nm` 生成对照清单，存入 `known-bad/`）。

## 8. 复跑方式

```sh
# 1) 模型自检 + 变异对照 + 运行器自检（无需骨架）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 tests/v111/independent/scripts/run_all.py --backend model-selftest --build-root /var/tmp/lv-mps-m0v'

# 2) 旧 Makefile 已知坏对照（证明构建锁/旧树探针能检出 T4 缺陷；不作为 M0 判定）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 tests/v111/independent/scripts/run_all.py --backend known-bad-legacy --build-root /var/tmp/lv-mps-m0v'

# 3) 骨架就绪后真实验收（待 I1–I7 对接）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && python3 tests/v111/independent/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m0v'
```

模型/真实 C 探针也可单跑：`make -C tests/v111/independent model`，再执行 `$(BUILD)/probes/arena_probe` 等（`--mutation` 见 §4）。

## 9. 本次执行记录（截至落盘）

- 已执行：模型自检（P01–P05）、变异对照、运行器自检（P09）、旧 Makefile 已知坏对照（P06/P07/P08）。结果见 `README.md` 与 `known-bad/`、`runs/`。
- 未执行：真实 ABI 的 P01–P10 验收（I1–I7 未就绪）→ 状态矩阵全部“阻断/未执行”，不得宣称 M0 通过。
- 交付物：本计划、oracle O1–O7、证据模板、独立探针与脚本、模型自检/已知坏对照证据、待对接点清单（§3）。


## 10. 骨架落盘后的契约对齐与变更记录（2026-12-18 14:10）

M0.1 公共契约/构建骨架（`include/lvmps` 19 头、`src/v111/abi/contract.c`、显式 `V111_SRC`、flock 锁、`v111-build/check/harness`、合成 loader/Stage-0 头）已由 m0-contract 落盘并跑通。本节记录本计划/探针相对 §3–§8 的**实际对齐与变更**；与本节冲突处以本节为准。

### 10.1 已对接（探针已按真实契约适配并执行）

| 项 | 实际落盘 | 探针调整 |
|---|---|---|
| I1 公共头/构建 | `include/lvmps/{common,abi,control,bridge}.h`、`kernel/*.h`、`plugin/*.h`；库 `$(BUILD)/v111/liblvmps_v111.a`；`make v111-build/v111-check/v111-harness` | P10 静态逐头编译；P11 链接真实库测 contract helper（`port/contract_backend.c`）；P07 构建树检查 |
| I2 构建锁 | flock：`build-lock.sh run -- cmd` / `status` / `check`；元数据 owner/pid/started/cmd；`.buildlock/lock` 常驻；`LOCK_SECS`；嵌套重入 | P06 按 flock 语义重写：B4=release 子命令被拒且锁保持；B5=SIGKILL 后 flock 自动释放、新持有者成功；B10=锁持久+构建源文件哈希不变（并发其他代理新建 root 文件仅记录）。9 个公共入口见 `config/entrypoints.conf` |
| I6 旧树/旧测试 | 显式 `LEGACY_SRC`/显式 `V111_SRC`；v111 目标不调 `run-tests.py`；`help` 明确 legacy 非 v1.11 证据；`v111-check` 只跑 contract/header | P07 按显式清单/归档对象/编译命令/符号前缀/v111 检查链/旧树哈希验证；P08 按旧 oracle 读取与 runner 调用验证 |
| 公共 ABI helper | `src/v111/abi/contract.c` 实现 names/tri_and/ID/FNV/time/ABI/runtime_info/diag/mechanism_has | 新增 M0-P11 真实 ABI 探针（9 组独立 oracle） |

### 10.2 机制实现待对接（P01–P05、P10.C5 当前阻断）

| 端口/探针 | 真实公共 ABI（已冻结） | 待写适配/增补用例 |
|---|---|---|
| P01 arena | `lvmps_arena_create(caller_mem,size,&a)`（64B 对齐、≥256B）、`alloc`（align 1..64 2 的幂，0 字节返回有效对齐指针不消耗）、`mark/rewind`、`used/capacity`；`E_INTERNAL`/`E_ARENA_FULL` | `real_adapter.c`：调用方内存分配、rewind(0)、零长度改为真实契约断言、mark/rewind 用例；模型 A5 的 EINVAL 仅抽象自检 |
| P02 句柄 | `lvmps_handle_{table_create,issue,derive,resolve,require,retire}`；`lv_handle` 48B 全字段校验；owner/type/mode；父链级联；表线性化 | 增补 derive（受限父不得派生非受限）、父退役级联、owner mismatch、字段篡改、跨域/epoch、多线程 churn；模型仅 ABA/模式/类型/容量/跨表 |
| P03 调用门 | `lvmps_gate_{create,add_hook,set_versions,admit,invoke,finish,stats}`；hooks CHECK/AUTH/DISPOSAL fast/slow；versions；CellCore；fault log；finish 幂等/冲突；UNKNOWN；strict-hot；`max_tickets` | 真实探针改用 admit/invoke/finish+hook：增补版本复核（hook 内 set_versions→提交点 `E_CONSTRAINT_CHANGED`）、hook 无锁、finish 幂等/冲突、UNKNOWN 写故障、strict-hot、故障满 `FAULT_UNRECORDED`+stats、祖先 DRAINING 拒绝；端口模型覆盖其子集 |
| P04 故障 | `lvmps_fault_log_{create,emit,count,get,find}`（arena 内存日志）；capacity+reserved；CRITICAL 槽；evidence≤256B；无删除 API；满 `E_ARENA_FULL`/FAULT_LOG_FULL；越界 `E_OUT_OF_SCOPE`；缺 id `E_STALE_HANDLE` | 原 F5“flush/reopen 持久化”移出 M0（属 M6a）；增补 reserved 槽分配、evidence 边界、非法字段、两日志隔离 |
| P05 装载 | `lvmps_plugin_loader_{create,load,unload,get,count}`；入口 `lvmps_kernel_plugin_v1`；load_id；FAILED 记录（含失败尝试）；init 失败调 fini；Cell FAILED→DESTROYED；fini 失败可重试；M0 无替换入口 | 真实 P05R：合成 `.so` 夹具（ok/init-fail/bad-abi/missing-meta/duplicate/fini-fail/缺机制）；断言无 ACTIVE/LOADING 残留、FAILED 记录、Cell 销毁；`unload(load_id)`；替换失败保旧代（原 L9）移出 M0（M3/M6c）；模型 L1–L10 仅自检 |
| P10.C5 清单 | Stage-0 `lvmps_boot_*` + loader 记录 | 待 A lane 与合成夹具后，经公开装载记录/启动轨迹比对“声明清单 vs 实际装载” |

### 10.3 探针/运行器变更与自检纠正

- 新增 P10（静态面）、P11（契约 helper）；P06 从 legacy mkdir 锁改为 flock；P07/P08 按新 Makefile；P09 增补计数覆盖公式 `expected=checked+blocked` 与负例五条件；run_all 增加 model/real 两后端、append-only run 目录、`legacy_309_counted=false`。
- 模型自检覆盖 5 组正常 + 28 个单点变异（arena 4、handle 6、gate 9、fault 3、loader 6）= 33 checks；真实 run 的 EC1/EC2/EC3/EC5 不因模型通过而改变（仍阻断）。
- 已纠正的探针错误（非实现缺陷）：C9 误用 `~0ULL` 期望全部能力（实现正确地对未定义位 fail-closed）；B10 把并发代理新建 root 文件归因本探针；P08 把 docstring/禁止列表字面量当读取；B8 子串匹配误伤 "bash scripts/..."。详见 `report.md` §4。
- 原 §8 的 `known-bad-legacy` 模式不再使用（旧 Makefile 已被替换，T4 基线日志保留为历史已知坏对照）；探针有效性由模型变异对照与构建锁 held-phase 判据承担。`run_all.py` 退出码 0/1/2 经 `wsl.exe` 包装可能统一显示 1，判定以 `result.json`/`summary.md` 为准。

### 10.4 本次真实/模型运行结果

- real-abi：P06 25/25、P07 7/7、P08 5/5、P09 5/5、P10 5/6（C5 阻断）、P11 9/9；P01–P05 阻断 → EC4/EC6/EC7 通过，EC1/EC2/EC3/EC5 阻断 → **M0 未完成（阻断）**。
- model-selftest：P01 5/5、P02 7/7、P03 10/10、P04 4/4、P05 7/7、P09 5/5（自检+变异，非验收）。

证据：`runs/20261218-e1f1a39dc7b5-dirty-2c31f82f-real-abi-01/`、`runs/20261218-e1f1a39dc7b5-dirty-2c31f82f-model-selftest-01/`；详见 `README.md` 与 `report.md`。
## 11. task-15 真实 ABI 接入更新（2026-12-18 16:05）

A lane 真实实现（fp/cell/fault/gate/loader/boot）落盘、lead 集成 v111-test 35/36（仅 boot_stage0 待修）后，按 lead task-15 完成真实 ABI 接入：

### 11.1 新增/更新文件

| 文件 | 作用 |
|---|---|
| `tests/v111/independent/port/real_adapter.c` | 抽象端口 → 冻结公共 ABI 的真实适配器（arena/handle/fault/gate/loader）；`make -C tests/v111/independent real REAL_LIB=<lib>` 构建 P01–P05 |
| `tests/v111/independent/probes/real_fp_probe.c` (M0-P12) | 直接公共头：arena + handle/identity 真实行为 18 项 |
| `tests/v111/independent/probes/real_fault_probe.c` (M0-P13) | 直接公共头：故障日志（reserved 槽、evidence 256B、满失败、无删除）8 项 |
| `tests/v111/independent/probes/real_gate_probe.c` (M0-P14) | 直接公共头：admit/invoke/finish、hook、版本提交点复核、并发 quota、无锁回调、幂等/冲突、UNKNOWN、故障满 unrecorded、过期 deadline 12 项 |
| `tests/v111/independent/probes/real_loader_probe.c` (M0-P15) | 直接公共头 + 合成 `.so` 夹具：装载记录/Cell、init 失败清理+fini、bad ABI/缺入口/重复 id、unload、USER/expected-id、记录容量 10 项 |
| `tests/v111/independent/scripts/run_real_adapter_probes.sh` | 构建并运行真实适配器 P01–P05 的独立脚本 |
| `tests/v111/independent/config/entrypoints.conf` | 加入 v111-unit/negative/adversarial/test（complete=no，仍做持锁等待检查） |
| `tree_isolation_probe.py` | 适配 task-11：`find src/v111` 自动发现（无 broad wildcard）、T5 用 `run-v111-tests.py`、T8 新测试入口持锁 |
| `static_surface_probe.py` | C5 改为 loader+boot 符号观察（实际装载/清理由 P15 直接验证）；`--lib` 复用独立构建库 |
| `fault_probe.c` / `loader_probe.c` / `arena_probe.c` / `probe_common.c` | 抽象端口按真实契约分支（F5 持久化仅模型、cap0 真实 create 失败、zero-length 真实成功、loader 抽象 real 分支 blocked、blocked-only 判定修正、容量≥256） |
| `run_all.py` | real-abi 路径：构建 + P12–P15 直接探针（夹具经 `v111-negative` 公开目标构建）+ P01–P05 适配器交叉验证 + P06–P11；EC1=P12、EC2=P14、EC3=P13+P14、EC4=P06–P08、EC5=P15+P10、EC6=P08+P09、EC7=P09 |

### 11.2 实跑结果（真实 run `20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-01`）

- P12 18/18、P13 8/8、P14 12/12、P15 10/10；P10 6/6、P11 9/9。
- 适配器交叉验证：P01 9/9、P02 10/10、P03 12/12、P04 7/7；**P05 blocked**（抽象 loader 语义与真实不同：load_id/FAILED 墓碑/无 M0 替换；真实由 P15 覆盖，替换属 M3/M6c）。
- P06 29/29（新增 4 个 v111 测试入口持锁；在并发代理构建下做 B6 180s / 等锁空闲 / holder 启动放宽）、P07 8/8、P08 5/5、P09 5/5。
- **EC1–EC7 全部通过**；`run_all` 因 P05 交叉验证 blocked 返回 2（WSL 包装可能显示 1），判定以 `result.json` 的 `exit_criteria` 为准。
- **未发现实现缺陷**；探针自纠 10 项见 `report.md` §4（含 C9 `~0ULL`、G5 quota、G8 diag 覆盖、loader children 历史计数、P06 并发等）。

### 11.3 未覆盖/后续

- **Stage-0 boot A0 未独立执行**（m0-boot boot_stage0 待修）：P10 仅确认 `lvmps_boot_*` 符号；待修复后补 P16（select/verify_image/load_initial/commit/abort/status，A0 与 dev-unsigned/release-signed 规则）并重跑。
- 模型自检 run `20261218-e1f1a39dc7b5-dirty-467bc26d-model-selftest-01`：33/33 + P09 5/5（非验收）。
- L0-01（`lvmps_git_read_file` 指针化）不涉及现有探针；后续 git 探针按新签名。
- 旧 309 仍被显式排除；证据只增不改，最终保留 real/model 两 run。
## 12. task-16 Stage-0 boot A0 独立验证更新（2026-12-18 16:30）

按 lead task-16 增补 P16，覆盖 Stage-0 boot A0（select/verify_image/load_initial/commit/abort），使用真实 loader 夹具，不改实现/公共头/Makefile/旧树/external：

### 12.1 新增与更新

- 新增 `tests/v111/independent/probes/real_boot_probe.c`（**M0-P16**，12 项）：create/SELECTED 与非法配置；dev select+verify A0-only（`checks_passed==LV_BOOT_CHECK_A0`，A1–A3 清零）；错阶段 verify 与空初始 commit 失败关闭；dev 全流程 commit→ACTIVE、post-commit abort `E_NOT_READY`、已提交插件保持 ACTIVE；不可信 commit `E_OUT_OF_SCOPE`→REJECTED；dev 带签名/release 无或空签名/双 flag/无 flag/保留位拒绝、release 带引用接受（仅引用一致性、不验签名）；select 期（格式/ABI major/codec/schema）与 verify 期（空 artifact/零 digest/错误 digest 算法/路径逃逸）逐项拒绝且不置 A0；初始装载失败清理已装载初始插件（alt 卸载+fini、Cell 销毁、FAILED、init_fail 的 fini 被调）；USER 角色拒绝；pre-commit abort 卸载初始材料、重复 abort 安全、abort 后 commit 拒绝；release-signed 全流程；NULL/参数错误。
- `run_all.py`：direct 列表加入 P16；EC5 = P15+P16+P10；未覆盖更新（A1–A3/旧代/回滚属 M6c）。
- `config/entrypoints.conf`：按 lead 确认，`v111-unit/v111-negative/v111-adversarial/v111-test` 置 `complete=yes`（P06 全部完成复跑成功）；P06 预算 600s。
- `legacy_exclusion_probe.py` E1：由“必须未完成”改为“显式 M0 总判定（通过/未完成均可）+ 旧 309 排除 + EC 矩阵”。
- `oracle/O5`：补 P16 实跑结果、A0 与 A1–A3 边界。

### 12.2 实跑结果（最终真实 run `20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03`）

- P16 12/12；P15 10/10；P12 18/18、P13 8/8、P14 12/12；P10 6/6、P11 9/9；P01 9/9、P02 10/10、P03 12/12、P04 7/7、P05 blocked（抽象 loader 语义不适用，真实由 P15/P16 覆盖）。
- P06 **33/33**（13 入口持锁；4 个 v111 测试目标 complete=yes 完成复跑：v111-unit/negative/adversarial/test 均 rc=0）；P07 8/8、P08 5/5、P09 5/5。
- **EC1–EC7 全部通过**；未发现实现缺陷。P16 探针自纠 2 项（zero_digest 误清 algorithm；alt 夹具 trace 串）与 P08 E1/P06 预算见 `report.md` §4。
- 最终保留证据：`runs/…-real-abi-03`（task-16 最终）、`runs/…-real-abi-01`（task-15 历史）、`runs/…-model-selftest-01`（模型自检）；开发期失败/不完整 run 已清理。

### 12.3 仍属未覆盖

- Stage-0 A1–A3 候选检查、旧代保留/回滚/前滚、元进程重建（M6c）；真实多进程 Stage-0 监督；断电耐久（M6a）；M0 外全部能力；MPS-16/17/29/30/35/44/50/51/52 整项。
- P16 不校验签名（D13 明确底层不校验；信任锚/签名验证属部署/操作者/用户策略）；release 仅验证 flag/signature_ref 一致。
