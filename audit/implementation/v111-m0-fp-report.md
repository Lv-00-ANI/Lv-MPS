# lv-MPS M0.A1 固定点实现报告（arena / 句柄表 / 时钟 / 判定器接口 / 本地通道）

| 项 | 内容 |
|---|---|
| 任务 | task-12：M0.A1 固定点实现（固定点写区 m0-fp） |
| 执行者 | m0-fp |
| 日期 | 2026-12-18 |
| 状态 | 实现 + 实现侧测试完成，**待 lead 复核与独立验证**；未提交、未推送 |
| 依据 | AGENTS.md；P-013；D13 v1.11 §13/§14/§17/§18 与附录 B；架构报告 §3.4/§4/§6/§15/§18/§19；冻结公共头 `include/lvmps/kernel/{fixed_point,judge,channel}.h`、`common.h`、`abi.h`；`v111-m0-contract-report.md`/`-review.md`、`v111-implementation-plan.md` |
| 写区 | `src/v111/fp/**`、`src/v111/internal/fp/**`、`tests/v111/unit/{fp_*,judge_*,channel_*}`、`tests/v111/negative/neg_fp_*`、`tests/v111/adversarial/adv_fp_*`、`audit/implementation/v111-m0-fp-report.md`（负例/对抗测试为 lead 追加要求；临时脚本在 gitignore 的 `.tmp/`，不交付） |
| 未改动 | `include/lvmps/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、旧 `src/tests/examples`、`external/`、D13/提案正文；未执行 git commit/push/reset/checkout |

## 0 结论摘要

1. 固定点 5 个机制已按冻结公共头真实实现，无桩函数、无静默降级、无堆分配（`src/v111/fp/*.c` 未引用 malloc/calloc/realloc/free；arena/句柄表/判定器/通道的元数据与存储全部来自调用方存储或 arena）。
2. 已落盘测试：5 个单元测试（971 项断言）、7 个负例（LVMPS-NEG 协议）、4 个对抗测试（模型模糊/穷举篡改/对抗判定器/并发压力）。WSL 实跑：单元 5/5 PASS、负例 7/7 PASS、对抗 4/4 PASS；`make v111-check` PASS；ASan+UBSan 构建下 5 单测 + 4 对抗 + 7 负例全部干净（无 sanitizer 报告）。
3. 并发/失败契约：句柄表、判定器、通道均用内部互斥实现线性化，**锁内不调用任何插件/回调**（判定器回调在锁外；已用回调内重入 bind/unbind/decide 与“回调自旋等待 unbind 完成”两个测试证明）；arena 为单属主、无锁；时钟无锁、无分配。
4. 契约头/错误映射的歧义点均按“最保守 + 可追溯”解释并逐条登记于 §3，供 lead 裁定；未改任何公共头，未发现必须修改冻结契约才能实现的阻塞。
5. 本报告不构成 MPS/G1 或 M0 出口通过证据；独立验证由 m0-verifier 另行给出。最近一次全量 `make v111-test`（全新 BUILD `/var/tmp/lv-mps-fp4`）为 36/37：unit 16/17、negative 13/13、adversarial 7/7；唯一失败 `unit/git_readonly` 属 m0-boot/F lane（git 测试仓库 `rev-parse HEAD` 失败），不在本任务范围；本 lane 全部测试 PASS。

## 1 交付文件

| 文件 | 说明 |
|---|---|
| `src/v111/internal/fp/fp_internal.h` | 仅 fp 实现使用的内部头：组件 id/版本、`fp_diag_fail()`、`fp_slice_valid()`、`fp_cell_id_equal()`；不被公共头包含 |
| `src/v111/fp/arena.c` | 有界 arena：控制块置于调用方存储起始（64B 对齐块），base=memory+64；无堆；强失败；对齐；0 长度；mark/rewind；magic 损坏 fail-closed |
| `src/v111/fp/clock.c` | 单调/墙钟 + 进程 boot generation（realtime+monotonic+pid+地址 FNV-1a，非 0；exec 重启变化；fork 子进程继承同一时钟依据） |
| `src/v111/fp/handle.c` | 48B 句柄表：全字段 token 校验、表序+槽位索引、代际/ABA、槽位复用新 resource_id、父派生与传递级联、模式升级拒绝、类型/所有者校验、容量具名失败、pthread_mutex 线性化 |
| `src/v111/fp/judge.c` | 判定器绑定/解绑/求值：三态信封、缺失/错误/非法 verdict fail-closed、预算不升级、诊断保留、锁外回调、并发安全 |
| `src/v111/fp/channel.c` | 本地有界 FIFO：帧校验、payload 拷贝/上界、message_id 分配、hold 缓冲（帧在下次 receive 前有效）、满/空/超限具名失败、通道锁线性化 |
| `tests/v111/unit/fp_test_util.h` | 测试公共断言/看门狗/统计辅助（仅测试用） |
| `tests/v111/unit/fp_arena_test.c` | 231 checks：创建/对齐/精确填满/强失败/0 长度/mark-rewind/双实例/guard canary/损坏控制块 fail-closed |
| `tests/v111/unit/fp_clock_test.c` | 49 checks：boot gen 非 0/稳定/单调/墙钟形状/失败不变/8 线程并发读/exec 重启变化 |
| `tests/v111/unit/fp_handle_test.c` | 437 checks：配置校验、capacity/ABA 32 轮、48B 篡改、派生/级联（含 101 层链）、跨表同 cfg 隔离、require 优先级与 diag、并发 churn、级联-解析竞态、槽位复用 |
| `tests/v111/unit/judge_decide_test.c` | 127 checks：bind/unbind 校验、缺失/LEGAL/PROBLEM/预算/裸 UNDECIDABLE、7 类错误与非法 verdict fail-closed、请求校验与透传、回调重入、锁外回调证明、并发 bind/decide |
| `tests/v111/unit/channel_test.c` | 127 checks：创建、FIFO/全字段、payload 拷贝与 hold 生命期、上界/满/空、帧校验（版本/codec/保留/target/deadline/payload_kind）、4 生产者×300 并发保序 |
| `tests/v111/negative/neg_fp_arena_overflow.c` | E_ARENA_FULL：精确填满后 +1 字节与巨量请求拒绝、零副作用 |
| `tests/v111/negative/neg_fp_handle_tamper.c` | E_STALE_HANDLE：篡改代际 token 的 resolve/require/retire 全拒、live 不受影响 |
| `tests/v111/negative/neg_fp_handle_mode.c` | E_OUT_OF_SCOPE：受限能力当非受限用、受限父派生非受限子均拒、无子句柄 |
| `tests/v111/negative/neg_fp_judge_missing.c` | CHECKER_UNAVAILABLE：缺 decider 不回调、UNDECIDABLE、E_UNJUDGED |
| `tests/v111/negative/neg_fp_judge_legal_on_error.c` | E_INTERNAL：decider 错误却写 LEGAL，强制 UNDECIDABLE 并保留诊断 |
| `tests/v111/negative/neg_fp_channel_full.c` | E_POOL_FULL：满队列拒绝、id 不变、已入队帧完整 |
| `tests/v111/negative/neg_fp_channel_deadline.c` | E_LEASE_EXPIRED：deadline boot 代不符/为 0 拒绝、不增长队列；恢复后同帧被接受 |
| `tests/v111/adversarial/adv_fp_arena_guard.c` | 12000 步 LCG 模型模糊 + 前后 64B guard canary + 每 500 步精确填充探针 + 256B 最小存储边界 |
| `tests/v111/adversarial/adv_fp_handle_tamper.c` | 384 次单比特篡改（48B×8bit）、200 轮 ABA、201 节点链中间级联、同 cfg 跨表 |
| `tests/v111/adversarial/adv_fp_judge_failclosed.c` | 6 verdict×4 status×3 rc 全组合、无填充 decider、200 个畸形请求、重入、6 线程×800 决策 vs 反复 bind/unbind |
| `tests/v111/adversarial/adv_fp_channel_stress.c` | 6000 步 FIFO/hold/拷贝模型模糊 + 6 生产者×150 与消费者并发（无丢失/无重复/源缓冲改写隔离） |

## 2 实现语义与不变量

### 2.1 arena（`kernel/fixed_point.h` 的 arena 部分）

- **布局**：`lv_arena` 控制块位于调用方 `memory` 起始 64B 对齐块（48B，静态断言 ≤64）；分配基址 `base=memory+64`，`capacity()=size-64`（可用分配字节）。**不**把控制块计入容量：精确填满时 `used==capacity`。
- **创建**：`out==NULL`/`memory==NULL`/未 64 对齐 → `E_INTERNAL`；`size<256` → `E_ARENA_FULL`；失败不改 `*out`。成功 `used=0`。
- **分配**：`align` 必须为 2 的幂且 1..64，否则 `E_INTERNAL`；`arena/out` 无效 → `E_INTERNAL`。`size>0`：`offset=align_up(used,align)`，`size>capacity-offset` → `E_ARENA_FULL`，**不改 `*out`、不改 used**（强失败保证）；成功 `used=offset+size`。`size==0`：返回对齐且位于 `[base, base+capacity)` 内的有效指针，不改 used；若游标对齐后越过容量则回退到 `base`（避免返回 one-past-end）。
- **mark/rewind**：`mark()` 返回当前 used；`mark(NULL)`/`arena` 损坏返回 `SIZE_MAX`（`rewind` 对 `SIZE_MAX` 必失败，避免误复位为 0）；`rewind` 仅接受 `mark<=used`，否则 `E_INTERNAL` 且不改状态；`rewind(used)` 幂等；`used/capacity(NULL/损坏)` 返回 0。
- **无堆/边界**：源文件不含动态分配调用；adversarial 以 guard canary + 精确填充验证不越界。控制块被清零（magic 损坏）时所有带错误码操作 `E_INTERNAL`、只读查询返回 0/`SIZE_MAX`（fail-closed）。
- **并发**：单属主、无内部锁（符合头注释）。

### 2.2 句柄表

**Token 与槽位**

- 表由 `arena` 分配：`lv_handle_table` + `capacity` 个槽位 + 2 的幂桶索引（`>=2*capacity`，链式、无 tombstone）；创建失败回滚 arena mark，不留泄漏。
- `resource_id = (table_serial << 32) | issue_ordinal`（`table_serial` 为进程内单调原子序号 1..2^32-1；`issue_ordinal` 每表从 1 递增、永不重复）。因此**同配置的两张表 token 也不碰撞**；同表每次 issue/槽位复用都得到新 `resource_id`。
- 槽位 `generation` 从 1 起每次复用严格 +1；达到 `UINT32_MAX` 的槽位退役时**永久隔离**（不回绕、不再入空闲表），issue 找不到可用槽位 → `E_ARENA_FULL`。`issue_ordinal` 超过 2^32-1 同样 `E_ARENA_FULL`。
- 槽位记录：exact token、owner、`parent_slot`、`depth`（根 0，派生 +1）、`live`、`last_generation`；空闲表 LIFO，索引按 `resource_id` 定位。
- 48B `lv_handle` 全部 8 个字段参与校验（`token_equal` 逐字段比较 + 索引查找前先核对 domain/boot/pool/serial）；任何字段被改、跨表、已退役、被级联 → `E_STALE_HANDLE` 且 `*out`/`*out_info` 不变。

**操作与错误映射**

| 操作 | 成功 | 具名失败 |
|---|---|---|
| `handle_table_create` | 填 `*out` | 参数/boot 不符/domain=0/capacity=0/reserved≠0 → `E_INTERNAL`；capacity>2^30 或 arena 不足 → `E_ARENA_FULL` |
| `handle_issue` | 新根 token（flags=0） | 参数/owner 非有效 cell id/type=0/mode 非法/flags≠0/reserved≠0 → `E_INTERNAL`；表满/序号耗尽 → `E_ARENA_FULL`；失败不改 `*out` |
| `handle_derive` | 子 token（flags=DERIVED，parent 记录，depth+1，owner/type 取 spec） | 参数/无效 spec → `E_INTERNAL`；父 token stale → `E_STALE_HANDLE`；受限父派生非受限子 → `E_OUT_OF_SCOPE`；表满 → `E_ARENA_FULL`；失败不改 `*out` |
| `handle_resolve` | 填 `lv_obj_info`（根 depth=0/has_parent=0/parent 全零） | 参数 → `E_INTERNAL`；stale/篡改/跨表 → `E_STALE_HANDLE`；失败不改 `*out` |
| `handle_require` | 填 info，diag 清零 | 参数/非法 expected_mode/out_info=NULL → `E_INTERNAL`；stale → `E_STALE_HANDLE`/HANDLE_STALE；type 不符 → `E_TYPE_MISMATCH`/TYPE_MISMATCH；mode 不符（含双向）→ `E_OUT_OF_SCOPE`/MODE_VIOLATION；actor 非 owner → `E_OWNER_MISMATCH`/OWNER_MISMATCH；失败不改 `*out_info`，diag 填 status/reason/component=`lvmps.fp.handle` |
| `handle_retire` | 目标及全部后代传递失效；槽位释放/隔离 | 参数 → `E_INTERNAL`；已 stale/篡改/跨表 → `E_STALE_HANDLE` 且**不改变任何状态**（篡改 token 不会误退役 live 句柄） |

- 校验顺序：token 有效性 → expected_type（0 跳过）→ expected_mode（`LVMPS_MODE_ANY` 跳过）→ actor（NULL 跳过）。
- `derive` 只限制 mode 不得由 restricted 升为 unrestricted；owner/type 取 `spec`（父可为子 Cell 派生；跨 owner 由调用方/门授权决定），depth 由表维护。
- 级联：retire 先在索引移除目标并置 dead，再线性扫描所有 live 槽位沿 `parent_slot` 链（链在释放后保留到复用）判定后代并标记/释放；中间节点退役只影响其子树，祖先/兄弟/无关节点存活；一次调用覆盖任意深度（201 节点链已测）。
- **并发**：所有公开操作经表内 `pthread_mutex_t` 线性化；临界区内仅指针/索引/整型操作，无回调、无系统调用、无分配。resolve/require 在锁内拷贝 info 后解锁再写调用方内存。
- **owner 存在性**：表不持 CellCore 引用，只做结构校验（`lvmps_cell_id_valid`）；“owner 必须标识存在执行域”由门/CellCore 集成层在 issue 前校验（§3 Q2）。

### 2.3 时钟

- `lvmps_clock_mono`：`clock_gettime(CLOCK_MONOTONIC)` → `ns=sec*1e9+nsec`（溢出检查），`boot_generation=lvmps_boot_generation()`；失败（NULL 指针/系统调用失败/异常 ns/溢出）返回 `E_INTERNAL` 且**先算后写**，输出不变。无锁、无分配、可并发。
- `lvmps_clock_wall`：`CLOCK_REALTIME` → `{seconds,nanos,reserved=0}`；失败语义同上。
- `lvmps_boot_generation`：`_Atomic uint64_t` + CAS 初始化；候选值为 `fnv1a64(realtime 秒/纳秒, monotonic 秒/纳秒, pid, 本变量地址)`，为 0 时置 1；非 0、进程内恒定、成功 `clock_mono` 的 `boot_generation` 恒等于它；exec 重启因 realtime/monotonic/pid 变化而得到新值（`fp_clock_test` 用 fork+exec 两次实测不同）；fork 子进程继承同一值（共享同一单调时钟依据）。

### 2.4 判定器接口（`kernel/judge.h`）

- `judge_create` 在 arena 分配 `lv_judge`（2 个 kind 槽位 + 1 个互斥锁）；失败回滚 arena mark。
- `judge_bind`：校验 judge/decider 非空、magic、`judge_kind` ∈ {TYPE, CONSTRAINT}（否则 `E_INTERNAL`）、`api_version==LVMPS_DECIDER_API_VERSION`（否则 `E_TYPE_MISMATCH`+ABI_INCOMPATIBLE）、`id` 非空（否则 `E_INTERNAL`）、`id_hash==fnv1a64(id)`（否则 `E_TYPE_MISMATCH`+TYPE_MISMATCH）、`decide!=NULL`（否则 `E_INTERNAL`）、同 kind 重复绑定 → `E_TYPE_MISMATCH`+TYPE_MISMATCH。成功后**复制** `lv_decider` 结构（id 仍借用，按头注释 static/borrowed）。
- `judge_unbind`：未绑定 → `E_STALE_HANDLE`+BINDING_STALE；非法 kind/参数 → `E_INTERNAL`；成功清空槽位。
- `judge_decide`（始终初始化 `*out` 与 `*out_diag`（若非 NULL）；`*out` 默认 fail-closed：verdict=UNDECIDABLE、status=E_UNJUDGED、reason=NONE、evidence 空、diag 中性）：

| 情形 | 返回 | out.verdict | out.status | reason/diag |
|---|---|---|---|---|
| judge/request/out 无效、kind/mode 非法、reserved≠0、NULL 字节切片且 len>0 | `E_INTERNAL` | UNDECIDABLE | `E_INTERNAL` | INTERNAL；不回调 |
| 该 kind 无 decider | `E_UNJUDGED` | UNDECIDABLE | `E_UNJUDGED` | CHECKER_UNAVAILABLE；不回调 |
| decider 返回码非 0 | 传播返回码 | **强制 UNDECIDABLE** | 返回码 | 保留 decider 诊断；reason 空则按错误类别回退 |
| 返回 0 但 `out->status` 非 0 | 传播 `out->status` | **强制 UNDECIDABLE** | 该 status | 保留 decider 诊断 |
| 返回 0、status OK、verdict 非枚举值 | `E_UNJUDGED` | UNDECIDABLE | `E_UNJUDGED` | 保留 diag；reason 空则 CHECKER_FAILED |
| 返回 0、status OK、合法非 LEGAL（PROBLEM/UNDECIDABLE） | `LV_OK` | 原样 | OK | 原样（预算耗尽 UNDECIDABLE+BUDGET_EXHAUSTED 不升级）；证据/诊断透传 |
| 返回 0、status OK、LEGAL | `LV_OK` | LEGAL | OK | 原样透传（证据/诊断/request 字段不变） |

  错误回退 reason：`E_UNJUDGED`→UNDECIDABLE；`E_OUT_OF_SCOPE`→OUT_OF_SCOPE；其他→CHECKER_FAILED。decider 已设置的非 NONE reason 与 component/detail 一律保留；缺 component 时补 `lvmps.fp.judge`。
- **回调不在锁内**：decide 在锁内仅快照绑定（`lv_decider` 结构拷贝）后解锁再调用；回调可重入 bind/unbind/decide（测试证明回调内 unbind 自身成功、递归 decide 按缺失 decider fail-closed、回调阻塞时另一线程 unbind 完成不死锁）。bind/unbind 在锁上线性化；快照后的 decide 即使遇 unbind 仍以快照完成。
- 请求校验：`flags` 不拒绝并原样透传给 decider；`view_codec/facts_codec/budget/op/subject/flags` 不解释、不改写，仅 `reserved` 必须为 0。

### 2.5 本地通道（`kernel/channel.h` M0 本地剖面）

- 结构：`channel` 控制块 + `capacity` 个槽（帧 + 槽私有 payload 区）+ 1 个 hold 区（帧 + payload）；全部来自 arena，无堆。`capacity>=1`、`max_payload` 任意（0 仅空负载）；乘法溢出 → `E_ARENA_FULL`；容量/参数非法 → `E_INTERNAL`。
- **send 校验顺序与错误映射**（均在入队前；失败不改 `*out_message_id`、不增队列、diag 填 reason/component=`lvmps.fp.channel`）：
  1. 参数 NULL/损坏 → `E_INTERNAL`+`INTERNAL`
  2. `frame_version≠1` 或 `codec_version≠LVMPS_CODEC_VERSION` → `E_TYPE_MISMATCH`+`VERSION_MISMATCH`
  3. `reserved≠0` → `E_INTERNAL`
  4. `target` 非有效 cell id 或 `target_generation==0` → `E_INTERNAL`
  5. `deadline.boot_generation≠lvmps_boot_generation()` → `E_LEASE_EXPIRED`+`LEASE_EXPIRED`
  6. `payload_kind>LV_VALUE_MAP` → `E_INTERNAL`
  7. `payload.ptr==NULL && len>0` → `E_INTERNAL`
  8. `payload.len>max_payload` → `E_ARENA_FULL`+`CAPACITY`
  9. 队列满 → `E_POOL_FULL`+`CAPACITY`
- 入队：忽略输入 `message_id`，分配每通道递增、非 0 的 `message_id`；`payload` 拷贝到槽私有区（空负载收到时 `ptr=NULL,len=0`）；`LV_OK` 仅表示“本地入队成功”，不表示执行，M0 本地通道不产生远程结果。
- **receive**：空队列 → `E_NOT_READY`+`NOT_READY`，`*out_frame` 不变；成功时把队首帧与 payload 拷贝到 **hold 区**，返回 `&channel->hold_frame`：在**下一次 receive 之前**，后续 send（含环回覆盖队列槽）不会破坏已借出帧；下一次 receive 复用同一 hold 指针。因此一个通道按**单接收者**语义使用；多线程并发 receive 会互相覆盖返回帧（调用方须外部串行化或收到后立即拷贝）——见 §3 Q12。
- **pending**：返回线性化快照；NULL 参数 `E_INTERNAL`。
- 并发：send/receive/pending 经通道互斥锁线性化，锁内无回调；adversarial 以 6 生产者单消费者验证 FIFO/无丢失/无重复/源缓冲改写隔离/消息 id 严格递增。
- 四态词汇：`lv_delivery_state`（NOT_DELIVERED/ACCEPTED/EXECUTED/UNKNOWN）在公共头冻结并由静态断言锁定取值；M0 本地通道不返回远程结果，未实现跨进程帧/SCM_RIGHTS/UNKNOWN 语义（属 M6c/M8）。

## 3 契约解释、裁定请求与实现边界（供 lead 复核）

以下为冻结头未逐字规定、实现按保守一致原则选定的点；多数已与 m0-gate 对齐、已告知 m0-verifier。若 lead 裁定不同，仅需局部改动，不涉公共头。

| # | 点 | 实现选择 | 理由/影响 |
|---|---|---|---|
| Q1 | `lvmps_arena_capacity` 是否含控制块 | 不含：`capacity=size-64`；需 capacity=C 时传入 64 对齐、size=C+64 的存储 | 控制块必须在调用方存储内且无堆；若报 size 则精确填满/上界语义失真（独立验证 adapter 需据此换算） |
| Q2 | 句柄 owner“存在执行域” | 表只校验 `lvmps_cell_id_valid(owner)`，不查 CellCore | 表不持 CellCore 引用；issue 前由门/CellCore 校验存在性（架构 §6.5 准入链路）。若要在表内校验需公共头加 CellCore 依赖 → 走契约变更 |
| Q3 | 句柄表容量满的错误码 | `LV_E_ARENA_FULL`（非 `E_POOL_FULL`） | fixed_point.h 错误映射“capacity exhausted or caller storage too small -> E_ARENA_FULL”；m0-contract 报告 §8.4 亦记“表容量=E_ARENA_FULL” |
| Q4 | 表/序号耗尽与 generation 回绕 | generation 将回绕的槽位退役时永久隔离；局部序号超 2^32-1 → `E_ARENA_FULL` | “代际回绕前退役”（架构 §4.1）；不回绕、不静默复用旧代 |
| Q5 | derive 的 owner/type 约束 | 仅限制 mode 升级；child owner/type 取 `spec`，depth=父+1，flags=DERIVED | 头注释只规定 mode 约束；父为子 Cell 派生、跨 owner 由授权层决定。derive 不校验“父 owner==子 owner” |
| Q6 | require 校验顺序/必填项 | stale→type→mode→owner；`out_info` 必填，`out_diag` 可选；非法 expected_mode → `E_INTERNAL` | 与 m0-gate 约定；公共头只标注 out_diag 可选；common.h“NULL required pointers → E_INTERNAL” |
| Q7 | require 错误码/原因 | mode 不符（双向，含 restricted 当 unrestricted）→ `E_OUT_OF_SCOPE`+MODE_VIOLATION；type→`E_TYPE_MISMATCH`+TYPE_MISMATCH；owner→`E_OWNER_MISMATCH`+OWNER_MISMATCH；stale→`E_STALE_HANDLE`+HANDLE_STALE | fixed_point.h 错误映射；与独立 probe H6/H7 期望一致 |
| Q8 | judge bind 的 id/kind 校验错误码 | 空/NULL id、缺 decide、非法 kind → `E_INTERNAL`；API 版本不符 → `E_TYPE_MISMATCH`+ABI_INCOMPATIBLE；id_hash 不符/重复 kind → `E_TYPE_MISMATCH`+TYPE_MISMATCH | 对齐 gate.h 对 hook“ABI/id 不匹配 → E_TYPE_MISMATCH；无效字段 → E_INTERNAL”的同一作者先例 |
| Q9 | judge 错误归一化与原因回退 | 返回码错误优先于 out->status；任何错误路径强制 UNDECIDABLE；非 NONE 的 decider reason/component/detail 保留；空 reason 按 E_UNJUDGED→UNDECIDABLE、E_OUT_OF_SCOPE→OUT_OF_SCOPE、其余（含非法 verdict）→CHECKER_FAILED | 头注释“错误传播 + 永不 LEGAL + 保留诊断”；非法 verdict 视为 checker 失败 |
| Q10 | judge 请求校验范围 | `reserved` 必须 0（→E_INTERNAL）；`flags`、codec、budget、op、subject 不校验且原样透传；`view/facts` 的 NULL+len>0 → `E_INTERNAL` | 头注释未规定 reserved 语义，按公共契约“非零 reserved → E_INTERNAL”与 gate 先例；flags 作为请求字段透传给 decider（不擅自拒绝） |
| Q11 | channel 各校验错误码 | frame/codec 版本 → `E_TYPE_MISMATCH`+VERSION_MISMATCH；reserved/target/异常 payload_kind/NULL 指针 → `E_INTERNAL`；deadline boot 不符 → `E_LEASE_EXPIRED`+LEASE_EXPIRED；payload 超限 → `E_ARENA_FULL`+CAPACITY；满 → `E_POOL_FULL`+CAPACITY；空→`E_NOT_READY`+NOT_READY | channel.h 明列前四类映射；deadline boot 不符按 common.h“不同 boot 代 → E_LEASE_EXPIRED（时钟依据失效）”处理；已在 §5 未覆盖/裁定中提示 |
| Q12 | channel 的 target_generation/deadline/单接收者 | `target_generation` 仅要求非 0（不要求 == target.generation）；deadline 只校验 boot 代，过去时刻允许入队（由接收方/门按期限拒绝）；hold 缓冲每通道一个 → 单接收者语义 | 头注释只列“target identity / deadline boot generation”；避免把过期判断错误地前移；out_message_id 为必填（公共头未标注可选） |
| Q13 | 时钟 fork 语义 | fork 子进程继承父 boot generation（exec 重启变化） | fork 共享同一单调时钟与地址空间；跨进程/重启判定以 exec/新进程为界 |
| Q14 | 判定器/通道内部并发 | 头仅对句柄表/时钟声明并发安全；判定器按“回调不在 judge 锁内 + 外部同步非线程安全 decider”实现为锁内快照；通道也加内部锁，但 hold 缓冲天然限制单接收者 | 保守加锁、锁内无回调；不改变错误语义 |

## 4 验证记录（WSL 实跑）

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0 (Ubuntu 11.4.0-1ubuntu1~22.04.3)；GNU Make 4.3；Python 3.10.12；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；HEAD `e1f1a39`（工作树未提交）。构建目录 `/var/tmp/lv-mps-fp2`（ext4，独立 BUILD）。

| # | 命令（WSL，仓库根） | 退出码 | 关键结果 | 日志 |
|---|---|---:|---|---|
| 1 | `make check-ascii` | 0 | `OK ascii: 45 files ...`（含 `src/v111/**/*.c`） | 命令输出 |
| 2 | `make BUILD=/var/tmp/lv-mps-fp2 v111-check` | 0 | contract 80 checks + 19 头自包含 PASS | `/var/tmp/lv-mps-fp-evidence.log` |
| 3 | `make BUILD=/var/tmp/lv-mps-fp2 v111-adversarial` | 0 | `adversarial:7/7`；其中 `adv_fp_arena_guard`、`adv_fp_channel_stress`、`adv_fp_handle_tamper`、`adv_fp_judge_failclosed` PASS（另 3 项为 m0-gate/boot 的） | 同上 |
| 4 | `make BUILD=/var/tmp/lv-mps-fp2 v111-negative` | 0 | `negative:13/13`；7 个 `neg_fp_*` 全部按声明退出码/原因/零副作用 PASS | 同上 |
| 5 | `make BUILD=/var/tmp/lv-mps-fp2 v111-unit` | 2（make） | `unit:15/16`；我的 5 项 `fp_arena/fp_clock/fp_handle/judge_decide/channel` 均 PASS（231+49+437+127+127=971 checks）；当时唯一失败 `unit/boot_stage0` 属 m0-boot 写区（随后已由该 lane 修复） | 同上 |
| 5b | `make BUILD=/var/tmp/lv-mps-fp4 v111-test`（全新 BUILD） | 2（make；runner 汇总 36/37） | `unit:16/17, negative:13/13, adversarial:7/7`；本 lane 全部 PASS；唯一失败 `unit/git_readonly` 属 m0-boot/F lane（git 测试仓库 `rev-parse HEAD` 失败） | `/var/tmp/lv-mps-fp-v111test.log` |
| 6 | 独立直编（不经 Makefile）：`bash .tmp/fp-unit.sh <5 个单测>` | 0 | 5/5 PASS，严格 flags 与 Makefile 一致 | 命令输出 |
| 7 | `bash .tmp/fp-adv.sh <4 个对抗>` | 0 | 4/4 PASS（修复测试自身断言后） | 命令输出 |
| 8 | `bash .tmp/fp-asan.sh`（ASan+UBSan，`-O1 -fsanitize=address,undefined`） | 0 | 5 单测 + 4 对抗 rc=0 且无 sanitizer 报告；7 负例按声明 rc=1、无 sanitizer 报告 | 命令输出 / `/var/tmp/fp-asan/*` |
| 9 | `python3 tests/v111/harness/runner-selftest.py`（由 m0-contract 运行器自检） | — | 运行器协议自检由 L0 负责；本报告仅引用其 `make` 入口结果 | — |

**说明**：负例的 `side_effect=0` 由测试内部断言“拒绝后原句柄仍可解析、队列未增、无子句柄/无队列变化、输出缓冲未写”等零副作用条件；独立验证仍需以黑盒另行核对。全量 `v111-test` 最近一次为 36/37，唯一失败 `unit/git_readonly`（m0-boot/F lane），与本 lane 无关；待该 lane 修复后可直接复跑。

## 5 未完成项、未覆盖范围与残余风险（显式保留）

1. **未实现（按里程碑属 M6c/M8）**：通道的跨进程 Unix socket/SCM_RIGHTS/共享内存、四态远程结果（NOT_DELIVERED/ACCEPTED/EXECUTED/UNKNOWN）的返回与对账；M0 仅本地入队（`LV_OK`≠已执行），不声称远程语义。
2. **未覆盖测试路径**：
   - generation 回绕（2^32 次复用）的“永久隔离”分支已在代码中实现，但无法在测试时长内实跑；仅代码审查覆盖（同逻辑的 `last_generation` 递增/不复用已测）。`issue_ordinal` 2^32-1 耗尽同理。
   - `clock_gettime` 失败、`pthread_mutex_init/lock` 失败等系统级错误路径无法在常规测试注入；NULL 参数失败路径已测，系统调用失败按“返回 E_INTERNAL 且输出不变/回滚”实现并审查。
   - “无堆回退”以源码静态检查（无 malloc/free 调用）+ guard canary + 精确填充/巨量请求拒绝作为证据，未做链接期 `--wrap=malloc` 的零调用计数（可供独立验证补强）。
   - 性能/热路径数值（每操作延迟、锁等待、分配/系统调用计数）未测量；本 lane 未宣称严格热路径性能。
   - 跨进程/多实例下的句柄跨域传递（M6c/M8）未验证；表序仅在进程内唯一。
3. **与 m0-gate 集成**：m0-gate 已获取本 lane 语义并链接 true fp 源文件；其门/故障测试（`gate_*`、`fault_log_test`、`cell_core_test`）在当前树已 PASS（见 §4 第 5 行），但端到端“门+固定点”独立验证仍由 m0-verifier 完成；`lvmps_handle_table` 的 owner 存在性由门/CellCore 校验（Q2），若门未校验则存在契约空隙，需 lead/集成确认。
4. **全量 v111-test 未绿**：最近一次 36/37，唯一失败 `unit/git_readonly`（m0-boot/F lane，git 测试仓库 `rev-parse HEAD` 环境/实现问题），属他人写区；本 lane 未修改、未掩盖；报告不声称 `v111-test` 通过。此前失败的 `unit/boot_stage0` 已由 m0-boot 修复并于本次复跑 PASS。
5. **独立验证/契约冻结**：尚未由 m0-verifier 独立复跑/黑盒核对；公共头未改；报告不等同 MPS/G1 证据。
6. **未提交**：按规则无 commit/push；提交前需 lead 复核并形成 APR。
7. **临时脚本**：`.tmp/fp-*.sh` 为 gitignore 下的临时证据脚本（不交付）；无仓库内临时文件遗留。

## 6 协作记录

- m0-gate（task-13）：已回复并确认落盘文件、arena capacity 语义、handle require diag/错误映射/owner 仅结构校验、时钟 boot gen 一致；并修复 `handle.c` 的 `-Wtype-limits` 与 `fp_internal.h` 的嵌套注释（`-Werror=comment`）；m0-gate 已链接并实跑门/故障测试 PASS。
- m0-contract（task-11）：已按构建约定修复嵌套注释、编写 `tests/v111/{unit,negative,adversarial}` 并验证自动发现/负例协议/空套件严格模式；修复后 7/7 负例、4/4 对抗、5/5 本 lane 单测 PASS；全量 `v111-test` 仅剩他人写区失败。
- m0-verifier（task-10）：已发送适配器对接要点（arena capacity 换算、handle owner/target 映射与错误码、单接收者语义、Q1/Q2/Q5/Q11/Q12 解释点）。
- lead：本报告按追加要求补齐 negative/adversarial；Q1–Q14 待裁定，默认按实现执行。

## 7 复跑命令

```sh
# WSL Ubuntu；仓库根；独立 BUILD
make check-ascii
make BUILD=/var/tmp/lv-mps-fp2 v111-check
make BUILD=/var/tmp/lv-mps-fp2 v111-adversarial
make BUILD=/var/tmp/lv-mps-fp2 v111-negative
make BUILD=/var/tmp/lv-mps-fp2 v111-unit          # 全量；他人写区失败项见 §5
make BUILD=/var/tmp/lv-mps-fp2 v111-test          # 全量；最近一次 36/37（唯一失败 unit/git_readonly，非本 lane）

# 仅本 lane 的 5 单测（Makefile 构建后直接运行二进制）
/var/tmp/lv-mps-fp2/v111/tests/unit/fp_arena_test
/var/tmp/lv-mps-fp2/v111/tests/unit/fp_clock_test
/var/tmp/lv-mps-fp2/v111/tests/unit/fp_handle_test
/var/tmp/lv-mps-fp2/v111/tests/unit/judge_decide_test
/var/tmp/lv-mps-fp2/v111/tests/unit/channel_test
```

```text
# 2026-12-18 实跑摘要（/var/tmp/lv-mps-fp-evidence.log）
v111-check rc=0
adversarial:7/7 total=7 passed=7 failed=0
negative:13/13 total=13 passed=13 failed=0
unit:15/16 total=16 passed=15 failed=1   # 该次唯一失败 unit/boot_stage0（随后已由 m0-boot 修复）
v111-test（/var/tmp/lv-mps-fp4，最新）: unit:16/17 negative:13/13 adversarial:7/7 total=37 passed=36 failed=1  # 唯一失败 unit/git_readonly（m0-boot/F lane）
```
