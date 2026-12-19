# lv-MPS M6b.B 恢复编排/待定/对账/绑定持久化/retirement record 实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-49：M6b.B 恢复编排/待定/对账/绑定持久化/retirement record 实现 |
| 执行者 | m6b-recovery（L0 委托；M6b 实现 lane） |
| 日期 | 2026-12-19 |
| 状态 | **实现/实现侧测试完成；真实 /var/tmp store(git+journal+cache)+type_system+artifact 联调通过；独立验证 P01–P08 420/420 全过（verifier 05:55 构建）；已停写，未提交/未推送** |
| 依据 | AGENTS.md；D13 v1.11 §10.4/§10.6/§11.3/§12.1–12.5；P-013（D4/D5/D7/D9）；M3/M4 出口评审；M6b 契约报告（lead 裁定 D-1–D-12）；T5 MPS-12/14/15/18/32/54；冻结公共头 kernel/{recovery,store,binding,retire,artifact,git,type,image}.h；M2 快照/恢复；M3 retire/tombstone；M4 binding；M6a/M6c 接口面 |
| 写区 | src/v111/kernel/recovery/**、src/v111/internal/recovery/**、tests/v111/{unit,negative,adversarial}/*m6b_recovery*、audit/implementation/v111-m6b-recovery-report.md |
| 未改动 | 公共头 include/lvmps/**；Makefile/scripts/**；旧树 src/runtime 等；external/；D13/提案；其他 lane 写区（store/artifact/git/binding/type 等）；未 commit/push/reset/checkout |

## 0 结论摘要

1. **恢复服务已实现并编译进 liblvmps_v111.a**：`src/v111/kernel/recovery/{recovery_service.c,recovery_codec.c,recovery_retirement.c}`（约 3.6k 行）+ `src/v111/internal/recovery/recovery_internal.h`。导出库内符号 `const lv_recovery_ops *lvmps_recovery_ops_v1(void)` 与 `lvmps_recovery_service_create()`（D-11：模块/服务，不新增初材、不改 plugins/initial；kplug.recovery 包装归 M3/M6c）。公共契约即冻结的 `include/lvmps/kernel/recovery.h`，未改任何公共头。
2. **步骤完整落地**：先决隔离 → 结构历史/前缀/段链（经 git 供给）→ 锚点类型快照显式导入+重导出字节比对（首差异）→ AUTH/DISPOSAL/MODE/TYPE_BINDING 按锚点恢复与规则 → 实例 ALIVE/LOST/UNVERIFIABLE（登记对象按锚点读取+SHA-256；LOST 经真实 artifact 校验）→ 正常迁移强制缓存 vs 崩溃重建仅权威输入 → 待定 2x2（只读 probe；`idempotent:` 约定）→ 回填（整批校验/幂等/冲突隔离）→ 四类对账 → 责任移交 → 报告与 journal 持久化；**未结清/未持久化不报 COMPLETE 且不返回 LV_OK**。
3. **D-4 retirement record**：recovery lane 定义规范编码 LVMPS-RT v1（magic/format/长度/FNV 双哈希）+ 确定性结构路径（`retirement/type/<id:016x>/<ver:016x>`、`retirement/checker/<hash:016x>/<ver:08x>`），经 `lvmps_recovery_retirement_publish` 以 STRUCTURE 对象（AT3）持久化；恢复在快照导入+重导出比对**之后**按锚点读取并先类型后检查器应用 tombstone（真实 type_system retire 扩展）；已 retired 对不可再 pin/重注册/复活；快照与退休记录冲突（如仍 current/缺失/退休拒绝）一律 fail closed（BLOCKED + recovery.type_binding），不静默择一；单测覆盖 superseded 类型/检查器退休不复活与 current 冲突。
4. **ABI 缺口/实现约定已固化并通告 verifier**（详见 §6）：2x2 幂等性由 `disposition_ref` 字面量前缀 `idempotent:<dedup-scope>` 约定；`backfill/transfer` 无/有耐久字段用 AT1/请求值；`list_pending` 返回账本全部条目（含已解决项的 resolution/action 供观察）；`NORMAL_MIGRATION` 要求 `material_count>=1`；LOST 要求至少 1 个固定制品；合并冲突/已移交项计入 residual。
5. **真实联调**：WSL Ubuntu（GCC 11.4.0）上使用 m6b-store 真实 `lvmps_store_ops_v1()`（/var/tmp 结构 git 仓库+分段 journal+cache+bindings+快照+instances/retirement 对象）、真实 sealed type_system（M1/M2 夹具）、真实 artifact provider（dev 区）；故障注入含真实 journal 撕裂尾（向段文件追加残帧）、fsync 故障（LVMPS_STORE_FAULT=fsync_file_fail）与崩溃重开。
6. **实现侧测试全绿**（最终数值见 §7）：unit 77 项检查（run 36 / pending 28 / retire 9 / lost 4）、adversarial 8、negative 11 个（精确退出码/原因/无副作用协议）；全量 `make BUILD=... v111-test` 结果见 §7.4。独立 verifier 05:55 构建 M6b P01–P08 420/420 全过（P06 45/45，R-1/R-2 修复后）；P09/P10 planning 通过。
7. **修复的跨 lane 缺陷**（记录，不计为 recovery 代码）：store `get_type_snapshot` selector 掩码（`~(uint64_t)RESERVED_MASK` 对 uint32 mask 取反后 cast 导致恒 store.args）、快照读路径误用 root join 而非结构仓库读取；recovery 侧自身修复：快照/退休记录哈希覆盖区间（header 前缀||payload 不连续）、ledger record_hash 覆盖 header[0..31]||payload、批次 count 编码在 32 位移位 UB、binding 解码 checker_id 非 NUL 结尾需按 hash 恢复长度、dev 镜像 signature_ref 空串→NULL（verifier R-1）、report.ledger_writer_id 赋值（verifier R-2）。
8. **不宣称**：不关闭 MPS 整项/G 门；跨进程/断电/真实控制面（M6c）与 outbox/effects（M6a）联调、真实 GitHub Releases/签名验签（U2/U4）不在本 lane；不宣称生产可用。

## 1 交付物

| 文件 | 行数（约） | 内容 |
|---|---:|---|
| src/v111/internal/recovery/recovery_internal.h | 400 | 内部契约：常量/限制、ledger/retirement 格式、内存项/发现结构、M2 快照 pair walker、registration fallback（store 头未落盘时）、retirement 编解码/发布原型、共享 helper 原型 |
| src/v111/kernel/recovery/recovery_codec.c | 1330 | 规范编解码：LVMPS-RL ledger 容器、item/finding/run/report payload、LVMPS-RT retirement 记录（encode/decode/validate/path/publish）、M2 snapshot pair walker（严格 canonical 边界/排序/哈希）、first-diff 工具 |
| src/v111/kernel/recovery/recovery_retirement.c | 380 | D-4 应用：按锚点探测 retirement 对象、解码/对路径/冲突判定、两遍（TYPE→CHECKER）tombstone、fail-closed 映射 |
| src/v111/kernel/recovery/recovery_service.c | 3350 | 服务：open/close（账本重放）、run（全步骤/报告/持久化/错误映射）、backfill、transfer、list_pending/list_reconcile、ops 表/导出符号 |
| tests/v111/unit/m6b_recovery_test_util.h | 690 | 真实 /var/tmp store/type/artifact 夹具；快照/绑定/登记/退休/缓存构造；journal 撕裂注入；断言工具 |
| tests/v111/unit/m6b_recovery_run_test.c | 36 checks | 核心 run 路径/状态/隔离/错误 |
| tests/v111/unit/m6b_recovery_pending_test.c | 28 checks | 2x2/probe/回填/冲突/移交/对账/重开 |
| tests/v111/unit/m6b_recovery_retire_test.c | 9 checks | D-4 类型/检查器退休不复活 + current 冲突 |
| tests/v111/unit/m6b_recovery_lost_test.c | 4 checks | LOST 制品校验/缺失/无 artifact 服务/image_commit 不符 |
| tests/v111/adversarial/adv_m6b_recovery_crash_evidence.c | 8 checks | 崩溃重开+证据后到解决；fsync 故障不冒充完成+恢复后完成 |
| tests/v111/negative/neg_m6b_recovery_*.c（11 个） | 11 | 精确负例拒绝（见 §7.3） |
| audit/implementation/v111-m6b-recovery-report.md | — | 本报告 |

## 2 运行数据流（run）

```text
open: 校验 cfg/ops 版本与必需函数 → 分配 handle → 以 writer_id 重放 journal 账本（LVMPS-RL：RUN/ITEM/BACKFILL/TRANSFER/FINDING/REPORT）；撕裂尾置 torn（后续 run/backfill/transfer 失败关闭）；中段损坏 open 失败。
run:
 1 参数校验（struct_size/flags/reserved/枚举/计数上限/字符串/anchor 形状/durability∈{AT1,AT2}）
 2 先决：domain/execution_generation 有效；new_control_generation > old；isolation_ref 或 isolation_evidence 非空 → 否则 recovery.writers_not_isolated（零写）
 3 账本撕裂检查
 4 结构历史：结构 git 仓库（store 内部 helper/回退 info.root_path 探测）• anchor commit 存在（verify_commit）• previous_commit 为祖先（is_ancestor）• segment_anchors 经 verify_segment_chain（tip=anchor）
 5 锚点快照：store.get_type_snapshot（显式 generation/hash，不使用 LATEST）→ 交叉校验记录 generation/hash → type_system import_snapshot(VERIFY_ONLY) → import_snapshot(0) → export_snapshot 与权威字节逐字节比对（首差异→DIFF_SNAPSHOT/ISOLATED）
 6 D-4：解析权威快照全部 (checker/type,id,version) 对 → 对每对按锚点探测 retirement 对象 → 解码/校验 → 两遍 TYPE→CHECKER 打 tombstone；current 冲突/缺失/退休拒绝 → BLOCKED
 7 绑定：按锚点 list_bindings 四类 + binding_validate(now) → AUTH（缺/损/过期/撤销=失败关闭）/DISPOSAL（缺/不可用=默认+记录）/MODE（无=仅受限；损坏=失败关闭；合法 grant 原样恢复、仅同域计数）/TYPE_BINDING（缺/不符/foreign pin=阻断；verify_type_pin+get_checker）
 8 实例：instances/<name> 对象按锚点读取（SHA-256 必须等于 registration_digest；缺失/不符/解码失败阻断）→ 比对 cell/instance_generation/image_commit；ALIVE 不重启不重发；LOST 经真实 artifacts->verify_image_artifacts；UNVERIFIABLE 不发独占权并阻断完成
 9 材料：NORMAL 强制 cache_get 存在且逐字节相等；CRASH 仅比对存在项（缺失计 cache_missing，不伪造“已比较”）；逐字节首差异 → ISOLATED；无权威输入阻断
10 待定：账本 + 调用方输入按 op 合并（相同幂等、冲突隔离保留原项）→ 对未决项执行只读 probes（2x2；见 §6）→ 记录 action/resolution/evidence/next_responsible
11 对账：四类观察（优先级 REF_MISSING > DIGEST_MISMATCH > COMMIT_WITHOUT_RESULT > INTENT_WITHOUT_COMMIT）；OPEN 阻止 COMPLETE；RESOLVED 需证据
12 状态/计数：ISOLATED > BLOCKED > INCOMPLETE > COMPLETE；BLOCKED/ISOLATED 下未决项 action→BLOCKED 计 refused
13 持久化：RUN 标记 → 变更 ITEM/CLOSEOUT 记录（按 op 排序）→ FINDING 记录 → REPORT 记录（均 append_log，required_durability=req）；任一失败/未达耐久→不报 COMPLETE；成功后提交内存账本与 findings；reopen 重放
14 映射错误三元组并返回（仅 COMPLETE 返回 LV_OK）
```

## 3 关键语义与实现决策

### 3.1 状态优先级与计数
- 状态：`ISOLATED`（快照/材料/缓存字节不符；对账 DIGEST_MISMATCH）> `BLOCKED`（先决/历史/耐久/AUTH/损坏 MODE/TYPE_BINDING/登记/制品/UNVERIFIABLE/正常迁移缺缓存/对账 REF_MISSING/持久化失败）> `INCOMPLETE`（未决、跳过、残留、开放 INTENT/COMMIT 对账、合并冲突）> `COMPLETE`。
- 计数：`confirmed`=已关闭项（resolution∈{COMMITTED,ROLLED_BACK} 或 action∈{CONFIRMED,NOT_PERFORMED}）；`pending`=未决项（含 skipped/residual/refused）；`skipped`=未决且 action=SKIP_PENDING；`residual`=未决且 handover_ref≠0/action=HANDOVER + 合并冲突数；`refused`=未决且 action=BLOCKED（BLOCKED/ISOLATED 时未决项由 AWAIT/REPLAY/NONE 归为 BLOCKED）；early-refusal 报告 refused=当前未决数（pending）。
- 报告 flags：恒置 NO_TASK_AUTH_GRANTED；按需 CACHE_CHECKED/SKIPPED_NOT_DONE/DEFAULT_DISPOSITION/MODE_RESTRICTED/AUTH_EXPLICIT_DEFAULT/AUTH_USER_PLUGIN；binding_*_state 为 lv_binding_state 聚合（CORRUPT>REVOKED>EXPIRED>ACTIVE>ABSENT）。
- evidence：report.ledger_sequence=最后写入记录序号；report.evidence={kind NONE, version 1, digest=FNV(REPORT payload), data=handle 内 "LVMPS-RL:<writer>:<seq>", len}（报告/journ 引用）；report.ledger_writer_id=h->writer_id。
- next_responsible 为静态/句柄内字符串（借用到下次调用/close），按状态与主错误给出负责方。

### 3.2 先决/历史/快照
- 先决失败、AT0/AT3+ 耐久、账本撕裂：**零持久化写入**（early report 仅读账本计数），终态 BLOCKED。
- history 任何失败（anchor 不存在/previous 非祖先/段链失败）→ E_TYPE_MISMATCH/VERSION_MISMATCH / recovery.history / BLOCKED。无 git 仓库时：无 previous/segments 则仅依赖锚点读取校验，有 previous/segments 则失败关闭。
- 快照缺失保留 store 错误（E_STALE_HANDLE / store.snapshot_missing / BLOCKED）；import 失败保留 type-system 错误（BLOCKED）；重导出与权威字节不等 → E_TYPE_MISMATCH/TYPE_MISMATCH / recovery.snapshot_mismatch / ISOLATED / first_diff_kind=DIFF_SNAPSHOT + 首差异偏移。
- 导入 options：`expected_generation=0`（避免把重建 registry 当前代当作前置），`expected_snapshot_hash=记录快照哈希`；VERIFY_ONLY 后真导入；比较使用捕获的权威长度（防导出长度覆盖）。

### 3.3 绑定规则（按同一锚点）
- AUTH：无记录→BLOCKED（AUTH_MISSING/recovery.auth_binding）；任何当前记录非 ACTIVE（CORRUPT/EXPIRED/REVOKED）→BLOCKED；显式默认（KERNEL_DEFAULT_EXPLICIT）与 USER_PLUGIN 分别计数并置 flags；缺失不回落默认。
- DISPOSAL：无记录/损坏/过期/撤销→使用内核默认处置并置 DEFAULT_DISPOSITION（binding_disposal_state 记录实际状态）；不单独失败，永不表述为“无故障/已完成”。
- MODE：无记录→仅受限（MODE_RESTRICTED，restored=0）；损坏/无效记录→BLOCKED（MODE_VIOLATION/recovery.mode_invalid）；合法 ACTIVE grant 原样恢复，仅统计适用于恢复域（realm 匹配且 DOMAIN=域 instance；CELL=本 realm；KERNEL_COMPONENT=内核或本 realm）的 grant；过期/撤销→不可用（restored=0 时置 restricted）；不自动升级。
- TYPE_BINDING：无记录→BLOCKED（type_binding）；非 ACTIVE/结构无效→BLOCKED；每个 TYPE_BINDING 记录经 verify_type_pin + 每个 checker pin 经 get_checker 校验 id hash/version/content_hash/path_class；不符/foreign pin→BLOCKED；type_bindings_verified 计数。解码的 checker_id 为借用字节（非 NUL），按记录的 FNV hash 恢复长度并复制为有界 C 串后再调 type system。

### 3.4 实例
- 登记对象：STRUCTURE, namespace="instances", name=registration_name, revision=anchor；read_object 以 expected_digest 校验 SHA-256；缺失→recovery.registration_missing；摘要/损坏/解码失败→recovery.registration_mismatch；均使 blocked_instances++ 且不重建/不 ALIVE。
- 校验 cell/instance_generation；image_commit 必须与登记一致；dev 镜像传 signature_ref=NULL（登记空串归一化），manifest_root/compat/repo 空串归一化 NULL；LOST 用登记 artifacts 组 lv_program_image 调 verify_image_artifacts（失败/缺失→recovery.artifact_mismatch；无 artifact 服务→recovery.artifact_unavailable）；成功后 rebuilt_instances++（不签发授权；NO_TASK_AUTH_GRANTED 恒置）。
- UNVERIFIABLE：仍校验登记摘要，随后 unverifiable_instances++、blocked_instances++、BLOCKED（recovery.pending）且不授予独占权。

### 3.5 缓存/材料
- NORMAL：每个 material 必须 cache_get 成功且字节相等；缺失→cache_missing++ + BLOCKED/recovery.cache_required（不重算冒充原版本）；material_count==0 同样 cache_required。
- CRASH：缓存永不作为权威；cache_get 缺失→cache_missing++（不计 cache_checked/matched，不置 CACHE_CHECKED）；存在则逐字节比对；字节不符→ISOLATED/recovery.material_mismatch（DIFF_MATERIAL+首差异）；NORMAL 字节不符→ISOLATED/recovery.cache_mismatch（DIFF_MATERIAL+首差异）；缓存损坏→cache_mismatched++、ISOLATED/DIFF_CACHE(offset 0)/recovery.cache_mismatch。material_checked 每项计数。
- 重建字节由调用方（type/check-view 重建路径）提供；D-2 的 LVMPS_CACHE_REPRESENTATION_V1 编码与 cache_digest 校验由 M6b.A/stored 侧拥有，本服务只比较字节。

### 3.6 待定/2x2/回填/移交/对账（ABI 缺口约定，verifier 已确认）
见 §6.2–§6.6。

### 3.7 持久化与“不冒充完成”
- 账本/发现/报告写 journal：writer_id=fnv1a64(recovery_id)（空/缺省=0x5245434f56455259 "RECOVERY"），kind 使用 PENDING/CLOSEOUT/RECONCILE/OBSERVATION，载荷为 LVMPS-RL 容器；单条 append 失败/UNKNOWN/未达 requested durability 即失败关闭。
- run：RUN→ITEM/CLOSEOUT→FINDING→REPORT；回填/移交各自以**单条**批量记录提交整批原子可见；成功才提交内存账本；持久化失败且本应 COMPLETE → 报告改 BLOCKED 并返回 store 错误（E_OUT_OF_SCOPE/MISSING_COVERAGE store.durability_insufficient 或 E_NOT_READY/UNKNOWN_OUTCOME store.sync_unknown 等）；未结清/未持久绝不 COMPLETE/LV_OK。
- backfill/transfer 在撕裂账本上失败关闭；required_durability 仅 AT1/AT2（backfill 无字段→AT1；transfer 用请求字段；其余拒绝）。

## 4 规范格式（D-2/D-3/D-4 落地）

### 4.1 待定账本容器 LVMPS-RL（rec_type: 1 ITEM, 2 BACKFILL, 3 FINDING, 4 TRANSFER, 5 REPORT, 6 RUN）
64B 头（小端）：0..7 magic "LVMPS-RL"；8..11 format=1；12..15 type；16..23 payload_len；24..31 payload_hash=FNV1a64(payload)；32..39 record_hash=FNV1a64(header[0..31] || payload)；40..63 预留 0。payload ≤ 900 KiB（< 1 MiB journal 单记录上限）。解码严格校验 magic/format/type/len/双哈希/预留；不修复。
- ITEM payload：op(3×u64)、task(3×u64)、execution_generation u64、block_reason u32、resolution u32、action u32、reserved u32=0、expected_version u64、handover_ref u64、7 个 str（scope/resources/target_ref/disposition_ref/responsible/next_responsible/deadline；u32 len+bytes，无 NUL）、evidence(u32 kind,u32 version,u64 digest,u32 len,bytes)。解码后 closed=resolution∈{COMMITTED,ROLLED_BACK} 或 action∈{CONFIRMED,NOT_PERFORMED}。
- BACKFILL/TRANSFER payload：u64 count + count 个 ITEM payload（整批单记录）。
- FINDING payload：u64 run_id + op + case/disposition/flags u32 + transaction_id/intent_ref/commit_ref/result_ref/write_set_digest/actual_digest/affected_scope/next_responsible + evidence；RUN payload=u64 run_id；REPORT payload=run_id + 报告标量/字符串/证据（审计用，重开不据此恢复状态）。

### 4.2 D-4 Retirement 记录 LVMPS-RT v1
64B 头：0..7 "LVMPS-RT"；8..11 format=1；12..15 kind(1=TYPE,2=CHECKER)；16..19 reserved=0；20..23 flags=0；24..31 payload_len；32..39 payload_hash=FNV(payload)；40..47 record_hash=FNV(header[0..39] || payload)；48..63 预留 0。
payload：u32 kind、u32 reserved=0、u64 generation(≥1)、u64 type_id、u64 type_version、u64 type_content_hash、u64 checker_id_hash、u32 checker_version、u32 checker_path_class、u64 checker_content_hash、str checker_id、u64 retired_at.ns、u64 retired_at.boot_generation、str retired_by(非空)、str reason、str anchor_commit(空或 40/64 小写 hex)、evidence(kind/version/digest/len/bytes)。TYPE 要求 type_* 非零且 checker_* 为零/空；CHECKER 要求 checker_id 非空、hash==FNV(id)、version≠0、content_hash≠0、path_class∈{FAST,SLOW}、type_* 为零。
路径（STORAGE namespace="retirement"）：`type/<type_id:016x>/<type_version:016x>`；`checker/<checker_id_hash:016x>/<checker_version:08x>`。
写入：`lvmps_recovery_retirement_publish(store_ops, store, rec, &wr, &diag)`（publish_object STRUCTURE, AT3；同字节幂等）；恢复只读（按锚点 revision 读取）。公开测试 helper：以上 encode/decode/validate/path/publish 符号（库内导出，内部头声明），report 提供字节布局供黑盒构造。
应用：快照 pair 枚举（M2 canonical 容器解析：checker 段+type 段，含 base/用户/SUPERSEDED 记录）→ 对每对探测退休对象 → 解码并核对 kind/id/version 对 → TYPE 若快照仍 REGISTERED 则 fail closed（E_TYPE_MISMATCH/TYPE_MISMATCH recovery.type_binding，不静默 tombstone）→ 两遍应用（先 TYPE 后 CHECKER，保证绑定检查器在被绑类型退休后可退）→ 使用真实 `lvmps_type_plugin_retire_ops`（内部零 live-ref guard；持久记录是权威，恢复不执行 live retire 请求）；退休扩展缺失/拒绝一律失败关闭（应用失败 E_NOT_READY/MISSING_COVERAGE recovery.type_binding；current 冲突 E_TYPE_MISMATCH/TYPE_MISMATCH recovery.type_binding）。
不复活观察：恢复后 `verify_type_pin(retired pin)` 返回 E_OUT_OF_SCOPE/OUT_OF_SCOPE/retire.retired；同内容重注册类型/检查器被拒 retire.retired；当前版本 pin 仍有效；base 类型退休记录被 retire 扩展以 kernel_material 拒绝→fail closed。注意：退休记录只对“快照中存在的对”探测（M2 快照含全部保留记录）；快照中不存在但结构层有退休记录的 pair 不会被枚举（M2 快照已保留全部记录，当前不构成缺口；若未来 prune 需显式 index，见 §8）。

### 4.3 D-3 实例登记（消费 m6b-store 编码）
字节由 store lane `lvmps_store_registration_encode/decode`（magic "LVMPS-IR"；字符串 u32 len+bytes+NUL；含 cell/instance_generation/registration_generation/registered_at/image flags/format/ABI/codec/type-schema/7 字符串/artifacts(name,sha256,size)）生成；对象位于 STRUCTURE namespace="instances" name=<registration_name>；registration_digest=SHA-256(对象字节)（algorithm=1）。恢复按锚点读取并校验摘要；解码借 bytes，恢复侧保持缓冲至使用结束。LOST 的 lv_program_image 由登记 image_* 与 artifacts 拼装；dev 空 signature_ref 归一化为 NULL。

## 5 错误三元组表（status/reason/detail；均为稳定 detail token）

| 场景 | status / reason / detail | 报告状态 |
|---|---|---|
| 参数/struct_size/flags/reserved/枚举/计数上限 | E_INTERNAL / INTERNAL / recovery.args | BLOCKED |
| 旧写者未隔离/控制代不增/隔离证据空 | E_NOT_READY / NOT_READY / recovery.writers_not_isolated | BLOCKED（零写） |
| 耐久请求非 AT1/AT2（AT0 非持久、AT3+） | E_OUT_OF_SCOPE / MISSING_COVERAGE / store.durability_insufficient | BLOCKED（零写） |
| 账本撕裂尾 | E_NOT_READY / UNKNOWN_OUTCOME / recovery.pending | BLOCKED（不写） |
| 历史/前缀/段链失败 | E_TYPE_MISMATCH / VERSION_MISMATCH / recovery.history | BLOCKED |
| 快照缺失 | store: E_STALE_HANDLE / HANDLE_STALE / store.snapshot_missing | BLOCKED |
| 快照锚点哈希/代不符（store 已挡，防御） | E_TYPE_MISMATCH / VERSION_MISMATCH / snapshot.conflict | BLOCKED |
| 快照导入失败 | 透传 type-system 错误/原因/detail | BLOCKED |
| 重导出与权威字节不等 | E_TYPE_MISMATCH / TYPE_MISMATCH / recovery.snapshot_mismatch（first_diff=DIFF_SNAPSHOT, offset） | ISOLATED |
| 退休 current 冲突/记录不符 | E_TYPE_MISMATCH / TYPE_MISMATCH / recovery.type_binding | BLOCKED |
| 退休应用失败/扩展缺失/对不在快照 | E_NOT_READY / MISSING_COVERAGE / recovery.type_binding | BLOCKED |
| AUTH 缺/损/过期/撤销 | E_NOT_READY / AUTH_MISSING / recovery.auth_binding | BLOCKED |
| DISPOSAL 缺/不可用 | 非错误：默认处置 + DEFAULT_DISPOSITION | 继续 |
| MODE 损坏/无效 | E_NOT_READY / MODE_VIOLATION / recovery.mode_invalid | BLOCKED |
| MODE 缺失/过期/撤销 | 非错误：仅受限 + MODE_RESTRICTED | 继续 |
| TYPE_BINDING 缺/不符/foreign pin | E_NOT_READY / MISSING_COVERAGE / recovery.type_binding | BLOCKED |
| 登记对象缺失 | E_NOT_READY / MISSING_COVERAGE / recovery.registration_missing | BLOCKED |
| 登记摘要/解码/内容不符 | E_TYPE_MISMATCH / TYPE_MISMATCH / recovery.registration_mismatch | BLOCKED |
| 制品服务缺失 | E_NOT_READY / MISSING_COVERAGE / recovery.artifact_unavailable | BLOCKED |
| 制品缺失/摘要不符/zone 不符 | E_TYPE_MISMATCH / TYPE_MISMATCH / recovery.artifact_mismatch | BLOCKED |
| LOST 无法核验（无制品等） | 同上 artifact_mismatch/unavailable | BLOCKED |
| UNVERIFIABLE 实例 | E_NOT_READY / NOT_READY / recovery.pending | BLOCKED |
| NORMAL 缺缓存（含无 materials） | E_NOT_READY / MISSING_COVERAGE / recovery.cache_required | BLOCKED |
| 缓存损坏/正常迁移字节不符 | E_TYPE_MISMATCH / TYPE_MISMATCH / recovery.cache_mismatch（DIFF_CACHE 或 DIFF_MATERIAL+offset） | ISOLATED |
| 崩溃重建字节不符 | E_TYPE_MISMATCH / TYPE_MISMATCH / recovery.material_mismatch（DIFF_MATERIAL+offset） | ISOLATED |
| 开放对账 finding | E_NOT_READY / UNKNOWN_OUTCOME / recovery.reconcile（REF_MISSING→BLOCKED；DIGEST_MISMATCH→ISOLATED；INTENT/COMMIT→INCOMPLETE） | 见左 |
| 未决（pending/skipped/residual 非 blocked） | E_NOT_READY / UNKNOWN_OUTCOME / recovery.pending（全为 skipped→recovery.skipped；仅 residual 且 pending==0→recovery.residual） | INCOMPLETE |
| 合并冲突/仅 residual | 同上（recovery.pending）；residual 计入 | INCOMPLETE |
| 持久化失败（本应 COMPLETE） | store 错误（如 E_NOT_READY/UNKNOWN_OUTCOME/store.sync_unknown；E_OUT_OF_SCOPE/MISSING_COVERAGE/store.durability_insufficient） | BLOCKED |
| backfill 未知 op/target/代/整批校验失败 | E_OUT_OF_SCOPE / MISSING_COVERAGE / recovery.backfill_unknown | 结果零变更 |
| backfill 冲突（已解决且 resolution/证据不同） | E_TYPE_MISMATCH / VERSION_MISMATCH / recovery.backfill_conflict；CONFLICT_ISOLATED；一致项仍应用 | 原项保持 |
| transfer 控制代不增 | E_NOT_READY / NOT_READY / recovery.handover | — |
| transfer 未确认接收 | E_NOT_READY / NOT_READY / recovery.handover_unconfirmed | — |
| transfer 未知/非未决/范围/代不符 op；op_count==0 无未决 | E_OUT_OF_SCOPE / MISSING_COVERAGE / recovery.handover_unknown_op（后者无项时 E_NOT_READY/NOT_READY recovery.handover） | — |
| transfer 耐久非 AT1/AT2 | E_OUT_OF_SCOPE / MISSING_COVERAGE / store.durability_insufficient | — |

## 6 ABI 缺口与实现约定（已通告 verifier；最终以本报告为准）

1. **2x2 属性**：lv_pending_item 输入无 queryable/idempotent 字段且 flags 必须 0。约定：有 probe（≥1）时——probe 返回 COMPLETED→CONFIRMED+resolution=COMMITTED（关闭）；NOT_HAPPENED→NOT_PERFORMED（关闭）；PARTIAL/INDETERMINATE→AWAIT_EVIDENCE（pending）；EVIDENCE_UNAVAILABLE 或全部 `probe.not_handled` 拒答/其他非 OK→AWAIT_EVIDENCE（证据暂缺；**不当作永久不可查**）。无 probe（probe_count==0）→ 视为不可查，按 `disposition_ref` 严格字面量前缀（区分大小写）：`"idempotent:"` 且后缀非空→REPLAY_REAUTH（仅记录新授权后重放，恢复器绝不重放；pending）；否则→SKIP_PENDING（skipped+pending，非完成）。
2. **NORMAL_MIGRATION 强制缓存**：material_count==0 视为缺缓存 → cache_required/BLOCKED（缓存是强制交付物）；CRASH_REBUILD 可 0。
3. **LOST 制品**：登记需 ≥1 个固定制品（verify_image_artifacts 要求非空）；dev 镜像 signature_ref=NULL。
4. **list_pending**：返回账本**全部条目**（含已解决/关闭项，带 resolution/action/evidence/handover_ref），按 op 升序；cap 不足填 cap 并返回 E_ARENA_FULL，*out_count=总数；字符串借用到下次调用/close。这样回填/冲突保留/移交责任可从公共面观察。已解决项不参与 pending 计数；list_reconcile 返回最近一次 run 的 findings（按观察顺序，含 RESOLVED）。
5. **backfill 计数**：accepted=本次新应用数；idempotent=一致重复数；conflicted=冲突数；total=三者之和。未知/不匹配整批零变更；冲突保留原项/原证据；ROLLED_BACK 显式记录为补偿/撤回，绝不表述为“原动作未发生”。
6. **transfer 字段**：transferred=本次移交项数；remaining=同 scope/exec gen 下未移交的未决项数；handover_ref 由 takeover 证据/范围/责任方/控制代/op 集确定性派生（非零）；成功 flags=ACCEPTED|OLD_LOST_WRITE；只改 responsible/next_responsible/handover_ref，不移交任务授权/资源/效果所有权/内核绑定；op_count==0 覆盖该 scope 全部未决项（含此前已移交但仍未决者）。已移交项仍 pending，计入 residual（handover_ref≠0）。
7. **合并冲突**：同 op 身份字段（task/exec gen/block_reason/expected_version/target_ref/scope/disposition_ref）不同，或未决项 evidence/resources/deadline 不同 → 冲突：保留原账本项、不覆盖，合并冲突数计入 residual 并使状态至少 INCOMPLETE；已解决项的陈旧重投（resolution UNKNOWN 且身份一致）不算冲突；移交后重投（responsible 变化）不算冲突。
8. **对账**：一观察一 finding；优先级 REF_MISSING > 两侧摘要不等 > 有提交缺结果 > 有意图无提交；一致观察不产生 finding；RESOLVED 需证据（否则 args）；计数含已解决 findings，reconcile_open 单列；状态影响仅 OPEN 项。
9. **报告/持久化**：AT1/AT2 必需；backfill 用 AT1（结构无耐久字段）；run/transfer 用请求值；报告 evidence 的 digest 覆盖 REPORT payload（嵌入 pre-seq），ledger_sequence=最后记录（REPORT）序号；ledger_writer_id=h->writer_id。
10. **state 与错误**：开放 reconcile 一律优先返回 E_NOT_READY/UNKNOWN_OUTCOME/recovery.reconcile（即使状态 ISOLATED/BLOCKED）；只有无其他主错误时 INCOMPLETE 返回 pending/skipped/residual 细节；BLOCKED/ISOLATED 返回首个主错误三元组。

## 7 测试与证据

环境：WSL2 Ubuntu 22.04；GCC 11.4.0；git 2.34.1；仓库 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 BUILD=/var/tmp/lv-mps-m6b-recovery；真实 /var/tmp/lv-mps-m6brec-<pid>-<n>-<tag> 结构 git 仓库+journal+cache+artifact 区（测试结束清理）。未使用桩、未跳过场景；失败注入使用真实文件/真实 store 故障开关。

### 7.1 实现侧单元测试（真实 store/type/artifact）
| 文件 | 检查数 | 覆盖 |
|---|---:|---|
| m6b_recovery_run_test | 36 | 崩溃重建 COMPLETE+ALIVE 实例+二次幂等+重开；AUTH 缺失/DISPOSAL 默认/受限与恢复 MODE/TYPE_BINDING 缺/错/代修复；先决（控制代/隔离证据）；AT0/AT3 拒绝；history；NORMAL 缓存匹配/缺失/零材料/字节不符首差异；CRASH 缺缓存/mismatch；登记缺失/摘要不符；UNVERIFIABLE；快照重导出不符 ISOLATED；撕裂尾 fail-closed |
| m6b_recovery_pending_test | 28 | 无 probe skip/replay；probe COMPLETED/NOT_HAPPENED/PARTIAL/INDETERMINATE/EVIDENCE_UNAVAILABLE/拒答；回填 accepted/idempotent/conflict/unknown/target/version/rolled_back/整批零变更；移交未确认/代/未知 op/子集/全 scope/权威交接/重开持久；对账四类+优先级+RESOLVED+重开+无证据 args |
| m6b_recovery_retire_test | 9 | superseded 用户类型退休后 pin 拒绝+重注册拒绝+current 仍有效；类型+检查器两遍退休不复活；快照仍 current 冲突 fail-closed 且不静默 tombstone |
| m6b_recovery_lost_test | 4 | dev 制品核验→LOST rebuilt/COMPLETE；image_commit 不符；制品缺失；无 artifact 服务 |
| adv_m6b_recovery_crash_evidence | 8 | 证据暂缺→INCOMPLETE；进程重开账本重放；证据后到→COMPLETE（不重放）；重开保留 action/resolution；幂等重跑；fsync_file 故障→非 COMPLETE/LV_OK；去故障重跑→COMPLETE |

### 7.2 负例（negative runner：首行 LVMPS-NEG 指令 + 唯一 LVMPS-NEG-RESULT 行；精确退出码/原因）
| 文件 | 退出/原因 | 断言要点 |
|---|---|---|
| neg_m6b_recovery_precondition | exit=1 E_NOT_READY | writers_not_isolated；BLOCKED；ledger_sequence=0（零写） |
| neg_m6b_recovery_auth_missing | exit=1 E_NOT_READY | AUTH_MISSING/recovery.auth_binding；BLOCKED；非显式默认 |
| neg_m6b_recovery_cache_required | exit=1 E_NOT_READY | NORMAL 缺缓存；cache_missing=1/checked=0；BLOCKED |
| neg_m6b_recovery_snapshot_mismatch | exit=1 E_TYPE_MISMATCH | snapshot_mismatch；ISOLATED；DIFF_SNAPSHOT/offset>0 |
| neg_m6b_recovery_type_binding_missing | exit=1 E_NOT_READY | type_binding；BLOCKED；verified=0 |
| neg_m6b_recovery_registration_missing | exit=1 E_NOT_READY | registration_missing；blocked_instances=1；rebuilt=0 |
| neg_m6b_recovery_at0_refused | exit=1 E_OUT_OF_SCOPE | store.durability_insufficient；BLOCKED；ledger_sequence=0 |
| neg_m6b_recovery_backfill_unknown | exit=1 E_OUT_OF_SCOPE | backfill_unknown；零变更；原项 UNKNOWN |
| neg_m6b_recovery_backfill_conflict | exit=1 E_TYPE_MISMATCH | backfill_conflict；conflicted=1/CONFLICT_ISOLATED；原 COMMITTED+原证据保留 |
| neg_m6b_recovery_handover_unconfirmed | exit=1 E_NOT_READY | handover_unconfirmed；transferred=0/handover_ref=0；责任不变 |
| neg_m6b_recovery_handover_unknown_op | exit=1 E_OUT_OF_SCOPE | handover_unknown_op；transferred=0；责任不变 |

### 7.3 全量/入口复跑命令
```sh
# 独立构建 + 全量 v1.11 测试（含 recovery 新增；lead 复跑用同一命令）
make BUILD=/var/tmp/lv-mps-m6b-recovery v111-test
# 单套（实现侧）
/var/tmp/lv-mps-m6b-recovery/v111/tests/unit/m6b_recovery_run_test
/var/tmp/lv-mps-m6b-recovery/v111/tests/unit/m6b_recovery_pending_test
/var/tmp/lv-mps-m6b-recovery/v111/tests/unit/m6b_recovery_retire_test
/var/tmp/lv-mps-m6b-recovery/v111/tests/unit/m6b_recovery_lost_test
/var/tmp/lv-mps-m6b-recovery/v111/tests/adversarial/adv_m6b_recovery_crash_evidence
```
全量复跑（2026-12-19，BUILD=/var/tmp/lv-mps-m6b-recovery，真实 store/artifact/type_system）：
```text
[run-v111-tests.py] root=/mnt/c/Users/xingg/Desktop/lv-MPS build=/var/tmp/lv-mps-m6b-recovery/v111 suite=all timeout=60s
[v111] contract check / header self-containment check 通过
[run-v111-tests.py] summary suites=unit:84/84,negative:173/173,adversarial:50/50 total=307 passed=307 failed=0
RC=0
```
日志：`/var/tmp/lv-mps-m6b-recovery-full.log`（WSL；亦留存 C:/Users/xingg/AppData/Local/Temp/lvrec_full.log）。本次全量含 recovery 新增：unit 4 个（77 checks）、negative 11 个、adversarial 1 个（8 checks）；全部通过（runner 汇总 307/307）。

### 7.4 独立验证（m6b-verifier）
- 05:55 构建（含 R-1/R-2 修复）：M6b P01–P08 **420/420** 通过；planning P09/P10 通过；P06 45/45（LOST 重建、anchor_echo writer 非零、快照首差异/用户类型 retirement 记 blocked/未覆盖并说明公开 ABI 不可达）。R-1（dev 镜像 signature_ref 空串→artifact.zone）与 R-2（report.ledger_writer_id 恒 0）由 verifier 发现并已在本 lane 修复+回归。
- 独立证据目录：audit/verification/v111/M6b/**（verifier 所有）；本报告仅引用其结论，不替代之。

### 7.5 产物 SHA-256（本 lane 源码/库；最终构建）
| 文件 | SHA-256 |
|---|---|
| src/v111/kernel/recovery/recovery_codec.c | e973ce81ef0d0d5a56b6392fdee1b8e29d05443937ce0ef8fe5f616c9bbb34e0 |
| src/v111/kernel/recovery/recovery_retirement.c | 7c7b98039b9043b22729c649c95391d71e5dd1324a36079f700db2b175436b64 |
| src/v111/kernel/recovery/recovery_service.c | 2dd2d7cefd410adf5819233e0d2fc706fd016da88421cdc4a326199794e51123 |
| src/v111/internal/recovery/recovery_internal.h | 597fbc5ff0c7cceff333bcf4f5037e2747ab01d3c2fa321312ce8a2e1ae057bd |
| tests/v111/unit/m6b_recovery_test_util.h | 4d6ab1dcb41286dea11632979b984d95d71e8a18d1b909f822981daa3b0f77a1 |
| tests/v111/unit/m6b_recovery_run_test.c | 6e6d461f625e4f81099cff4eb1d09d80177f72cae39e3bf91e87a341103c2942 |
| tests/v111/unit/m6b_recovery_pending_test.c | 1e9e4893ad1dbfcad7a914a983824a9fae66e094624d7bce91eb45978b4e3913 |
| tests/v111/unit/m6b_recovery_retire_test.c | c22cf7ef8caeb56673c6b991860536ab6cdd796056bfeba7d23368cce961d172 |
| tests/v111/unit/m6b_recovery_lost_test.c | 999b739a2dcbdb7a2f7d8d0cf7d5b1d85f42bc6d6df5189754af93af9f7f2ff7 |
| tests/v111/adversarial/adv_m6b_recovery_crash_evidence.c | 87aeca4209c0a1308bf2544fae88254679b5c737538b162332520109627c3735 |
| liblvmps_v111.a（BUILD=/var/tmp/lv-mps-m6b-recovery，全量 v111-test 后复核） | ba367f56d48aae635d7064b8ed50a3a73377c6fb6c621d0f456c89f87fbb07e8 |
| 负例 11 个（tests/v111/negative/neg_m6b_recovery_*.c） | 见 git 工作区（未跟踪新文件；逐文件哈希可复算） |

复算命令：`sha256sum <上述路径>`（在 WSL 仓库根）。

## 8 未覆盖与已知限制（显式保留）

1. **跨进程/真实控制面（M6c）**：隔离证据来源/旧写者 fence/实例存活判定（ALIVE/LOST/UNVERIFIABLE）/元进程重建由 M6c 提供；本 lane 校验输入并 fail-closed；真实多进程恢复链未在本 lane 验证（verifier P06 以真实 store/TS 覆盖恢复逻辑；M6c 未实现）。
2. **M6a outbox/effects**：待定输入转换、只读 probe provider、外部发件/重放/补偿均为 M6a/调用方；本 lane 只做 2x2 编排/账本/回填/移交（probe 为测试内真实回调；M6a 实现未联调）。
3. **断电/介质耐久（U3）**：仅做进程重开、fsync 故障注入、journal 撕裂尾；未验证真实断电/块设备/WSL 外推（store lane 同样声明 POWERLOSS_UNVERIFIED）。无“断电后恢复”通过结论。
4. **快照首差异构造**：公共 ABI 难以构造第二合法 registry 差异；实现侧用真实 TS 夹具（目标预置额外用户类型/检查器）覆盖并验证 ISOLATED/首差异；独立 verifier 记 blocked/未覆盖。
5. **用户类型/检查器退休正例**：独立 verifier 因需注册用户类型/CIC 模型记 blocked；实现侧 retire_test 用 M2 夹具真实注册用户类型/检查器并覆盖不复活；base 类型退休 fail-closed 由 verifier 覆盖。
6. **retirement 枚举**：仅对锚点快照中存在的 pair 探测退休对象（M2 快照保留全部记录）；若未来快照 prune 或需对不在快照的退休对阻断后续注册，需结构索引/显式 list helper（当前 M2 语义下无缺口，登记为演进点）。
7. **损坏绑定（mode/auth/type）注入**：store 无绑定损坏故障开关；auth 缺失/过期/撤销、type pin 不符、mode 缺失/受限均已覆盖；无法通过公开 store API 注入“结构完好的坏绑定记录”由 verifier/实现侧后续若需要可经对象字节篡改（未做）。
8. **AT4 跨仓库对账**、真实 GitHub Releases/签名/信任锚（U2/U4）、M8 跨进程/隔离/性能、CIC 语义深处（类型退休的 CIC 重判由 M2/M3 负责）不在本 lane。
9. **未改动**：公共头、Makefile/scripts、README/harness（D-8 由 lead 统一整合）；未提交/未推送。
10. **对 ABI 的假设**：2x2 idempotency 前缀约定、list_pending 返回含已解决项、NORMAL 强制缓存等（§6）为冻结 ABI 下的明确实现约定；若 lead/后续提案调整，需走显式契约变更并同步 verifier。

## 9 协调记录

- **lead**：任务 claim/状态/ETA/停写与最终 SHA 已回报；本报告与测试结果提交 lead 审核；未提交。
- **m6b-store（task-48）**：对齐 D-3 登记 codec（lvmps_store_registration_encode/decode、instances 对象/摘要）、lvmps_store_internal_structure_repo、D-4 retirement 纯存储不透明约定与路径、store ops 导出；联调中发现并反馈 store 2 个真实缺陷（get_type_snapshot selector 掩码、快照读路径 root vs structure repo），store 已修；store 最终导出/符号/报告 audit/implementation/v111-m6b-store-report.md。scan_log 分页：store 说明从首帧校验连续性、from_sequence 仅过滤；我侧在修复 ledger record_hash 覆盖区间后重开/撕裂测试全部通过，无需分页特异处理。
- **m6b-verifier（task-50）**：对齐 2x2 字面量前缀/对账优先级/回填与移交计数及错误三元组；verifier 发现 R-1（dev 镜像 signature_ref 应 NULL）与 R-2（ledger_writer_id 未赋值），均已修复并加回归；发布 retirement/registration 规范布局与公开构造方式。
- **M3/M4/M6a/M6c**：不 include/drive M3 handover/lifecycle（调用方转 lv_pending_item）；binding 记录复用 M4 编解码/校验，消费 store 持久化；retirement 复用 M3 retire 扩展（tombstone 语义）；M6c 控制面/实例分类与 M6a outbox/probe 接口面按契约对接，未联调。

## 10 停写与交接

本 lane 在完成本报告、负例/全量证据、SHA 记录后停写；不再修改写区内文件。最终独立复跑/冻结由 lead 统一执行；如 lead 复跑发现失败，按失败项再授权修改。
