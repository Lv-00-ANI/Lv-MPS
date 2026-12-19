# lv-MPS M6b.1 契约与公共头报告（存储/恢复/git/映像/发布）

| 项 | 内容 |
|---|---|
| 任务 | task-34：M6b.1 M6b 契约与公共头（存储/恢复/git/映像/发布） |
| 执行者 | m6b-contract（L0 委托） |
| 日期 | 2026-12-19 |
| 状态 | **lead 审核接受（2026-12-19）并已裁定 D-1–D-12**；公共头保持停写（后续变更走显式契约变更）；本代理未冻结/未提交、未推送 |
| 依据 | AGENTS.md；D13 v1.11（§10.4/§10.6、§12.1–12.5、§15.4、§18、附录 B/C）；P-013（D5/D7/D9）；架构报告 §10/§11/§12/§15/§18、§3.4、§8.5；T5 MPS-12/14/15/18/32/54；M2 出口评审；冻结 M0/M1/M2 头；M3/M4 落盘头（kernel/binding.h、kernel/handover.h 等） |
| 写区 | include/lvmps/kernel/{store,recovery,artifact}.h（新增）、include/lvmps/kernel/{git,image}.h（追加）、本报告 |
| 未改动 | 旧 src/、tests/、examples/；external/；D13/提案正文；Makefile/scripts/**；README*（含 include/lvmps/README.md）；tests/v111/harness/**；M0/M1/M2 其他已有头（含 common.h/type.h/kernel/type.h/kernel/boot.h 等）；未执行 commit/push/reset/checkout |
| 实现边界 | 本任务**只定稿 M6b 公共 ABI 与契约**，不写实现/桩；存储/恢复/制品/git 实现由后续 M6b lane 落地，独立验证由 verifier 落地；旧 309 项与 M0–M2 证据不计入 M6b |

## 0 结论摘要

1. **5 个 M6b 公共头**：新增 kernel/store.h（973 行）、kernel/recovery.h（865 行）、kernel/artifact.h（514 行）；追加扩展 kernel/git.h（483 行）、kernel/image.h（290 行）。M0 的 git 只读函数/错误映射、ProgramImage/boot 记录、全部既有枚举/常量/布局**保持不变**；image.h/git.h 只改头注释并追加，未动任何既有声明。
2. **三平面 + 辅助区**：结构版本库（git，AT3 提交，只增）、运行日志（分段追加、每写者独立、撕裂尾显式丢弃、中段损坏报错）、派生缓存（可删、不可自证、永不作权威）；辅助区为 dev 本地制品缓存、release 独立制品区与 sealed archive。store.h 固定对象/分段日志/缓存/归档/原子发布/同步/类型快照/关键绑定持久化；绑定逻辑类型与规范编码复用 M4 kernel/binding.h，不重复定义。
3. **能力与耐久等级**：AT0–AT4 与能力位（原子替换/文件同步/目录同步/多文件事务/仓库提交/多区域/追加/恢复扫描）绑定；后端声明能力，声明超过能力可兑现上限即拒绝（store.capability）；耐久操作能力不足拒绝（store.durability_insufficient）；显式非持久模式必须显式请求（store.volatile_not_explicit）；写结果显式区分 NOT_PUBLISHED/PUBLISHED_UNSYNCED/COMPLETED/UNKNOWN，只有 COMPLETED 且达到请求等级才返回 LV_OK，同步/提交结果不明报 UNKNOWN_OUTCOME 且 persisted=0；非持久不计完成/耐久/恢复；power-loss 未验证显式标记（WSL/9p 不外推）。
4. **git 写入/段归档/回滚**：直接对象提交（不触碰工作树/索引）、CAS 引用更新（无 force、无删除、只快进）、annotated tag（不创建/不验证签名）、回滚为**新提交**（保留历史）、旧段归档为 <archive_root>/<segment>.git（自包含可达历史、源仓库只读不删）、Continues-From: <旧段>#<末提交> 锚点与段链验证（根/父连续/trailer 唯一/无合并无跳段/归档副本/前缀方向）。
5. **ProgramImage/制品/可复现构建/发布清单/签名引用**：规范发布清单容器（LVMPS-RM，64B 头 + 确定 payload + FNV evidence hashes + SHA-256 content_digest）；分离式 lv_signature_ref 对 content_digest 签名；release 规则（signature_ref 非空、manifest_root=content_digest hex、artifact 集合一致、REPRODUCIBLE 标志）；dev 强制无签名且不进 release 区；可复现=至少两次独立干净构建（不同 run_id、CLEAN_TREE/PINNED_ENV/PINNED_TIME）输入与产物摘要逐项一致，否则拒绝发布；**底层只校验引用形状/摘要一致，从不验签、不解析信任锚**，结果恒报 signature_verified=0 与 UNVERIFIED_SIGNATURE。
6. **恢复编排**：先决条件（旧写者已隔离、新控制代代际更大）→ 结构历史/前缀/段链核验 → 类型快照显式锚点导入/重导出字节比对（首差异）→ 关键绑定按锚点提交恢复（AUTH 缺/损失败关闭、DISPOSAL 缺/损默认并记录、MODE 不自动升级、TYPE_BINDING 缺/不符阻断）→ 实例 ALIVE/LOST/UNVERIFIABLE 分类与登记/digest/制品核验 → 正常迁移强制缓存/崩溃重建仅权威输入+旧缓存比对 → 待定账本合并与 2x2 只读探测 → 结构-日志对账（四类观察）→ 责任结清/移交/报告；未结清、跳过、残留、开放对账均不得报 COMPLETE；恢复不执行原操作、不签发或复活短期授权、不写结构提交、不删证据。
7. **错误码/原因闭集不扩**：M6b 新操作沿用 M0/M1/M2 闭集，以 (status, reason, diag.detail) 三元组区分；git.*、store.*、artifact.*、release.*、build.*、recovery.*、probe.*、snapshot.*、log.*、cache.*、binding.* token 宏化在对应头（binding.* 由 M4 定义，store 复用）。仅按 binding.h 既有约定转发 22（LV_E_CONSTRAINT_CHANGED，binding.generation）。
8. **自测**：WSL Ubuntu GCC 11.4.0 下 5 头逐个独立编译通过；ad hoc 自测程序 M6B CONTRACT SELFTEST: PASS（ABI/常量/能力/布局/宏/符号/魔数）；check-headers.sh **40 个公共头**全部 PASS；make check-ascii **98 files** OK。make v111-check 在**其他 lane（m7）**的 src/v111/kernel/bridge/bridge_python.c: Python.h 处失败（缺 Python include 路径，非 M6b 头/契约问题，见 §6）；M6b 头独立校验与 header 检查均通过。
9. **未更新 README/harness/Makefile/scripts**（按任务要求）；公共头总数由 26 变为 40（M3 +9、M4 +2、M6b +3），include/lvmps/README.md、契约变更登记（建议 L0-08 起）与 harness 必需头/contract_check 需由 lead 指派后续统一更新；本报告登记为待办，不冒充已完成。
10. **不宣称**：不关闭任何 MPS 整项或 G 门；未写实现、未运行 M6b 机制、未做真实 git/fsync/崩溃/断电/发布/验签/跨进程验证；未冻结。

## 1 交付物与头清单

| 文件 | 变更 | 行数 | 符号/版本 | 关键内容 |
|---|---|---:|---|---|
| include/lvmps/kernel/store.h | **新增** | 973 | LVMPS_STORE_API_VERSION=1；LVMPS_STORE_OPS_SYMBOL "lvmps_store_ops_v1" | AT0–AT4/能力/显式降级；三平面 + 辅助区；对象发布/读取/同步（结构/制品区）；分段日志 append/scan（撕裂尾/中段损坏）；派生缓存 put/get/verify/list/evict；归档（SETTLED 才能归档、永不删源）；类型快照 put/get/list（M2 LVMPS-TS 字节校验与只增）；关键绑定 put/get/list（M4 lv_binding_record 规范字节 + LVMPS-BR envelope、按锚点提交读取） |
| include/lvmps/kernel/recovery.h | **新增** | 865 | LVMPS_RECOVERY_API_VERSION=1；LVMPS_RECOVERY_OPS_SYMBOL "lvmps_recovery_ops_v1" | 恢复模式（正常迁移/崩溃重建）；锚点（结构提交/前驱/快照/段链）；实例分类；重建材料/cache 比对；只读探测 lv_recovery_probe；待定项 lv_pending_item；2x2 决策动作；外部回填；四类对账观察；责任移交；报告状态/计数/首差异/绑定状态；open/close/run/backfill/transfer/list_pending/list_reconcile |
| include/lvmps/kernel/artifact.h | **新增** | 514 | LVMPS_ARTIFACT_API_VERSION=1；LVMPS_ARTIFACT_OPS_SYMBOL "lvmps_artifact_ops_v1" | 两区（DEV_LOCAL/RELEASE）；制品 put/verify/locate；镜像制品核验（缺失/摘要不符拒绝）；构建 attestation 与可复现比较；发布清单 canonical 编码；verify_release（清单/映像/制品/签名引用一致性，不验签）；publish_release（>=2 独立干净构建、可复现、REPRODUCIBLE 标志、AT2 多文件逻辑提交、清单最后写入为提交点） |
| include/lvmps/kernel/git.h | **追加**（M0 只读函数/错误映射不变） | 483 | 直接函数；LVMPS_GIT_CONTINUES_FROM_KEY 等 | create_repo；commit（显式文件、CAS、Continues-From trailer）；update_ref（快进/创建、无 force/删除）；create_tag（annotated、不签名）；is_ancestor；rollback（新提交恢复目标树）；archive_segment（<seg>.git 自包含前缀）；verify_segment_chain（锚点/父连续/trailer/线性/无跳段/归档/前缀） |
| include/lvmps/kernel/image.h | **追加**（M0 ProgramImage/lv_boot_attempt/规则不变） | 290 | LVMPS_SIGNATURE_REF_FORMAT_V1=1；LVMPS_RELEASE_MANIFEST_FORMAT_V1=1/SCHEMA_V1=1 | dev/release 规则补充；分离式签名引用 lv_signature_ref；规范发布清单 lv_release_manifest、lv_release_manifest_info、lv_release_artifact；LVMPS-RM 容器布局（64B 头、payload、payload_hash/manifest_hash/SHA-256 content_digest）；manifest_root=content_digest hex（release） |

**兼容性核对（M0/M1/M2 冻结语义）**：
- git.h：M0 的 lvmps_git_resolve/verify_commit/read_file/is_repo 签名与错误映射逐字保留；新增内容全部在 lvmps_git_is_repo 之后。
- image.h：LVMPS_DIGEST_*、lv_digest、lv_artifact、LV_IMAGE_FLAG_*、lv_program_image、lv_boot_stage、A0–A3 位、lv_boot_attempt 均未改；新增内容在 lv_boot_attempt 之后。
- 未修改 common.h（错误码/原因闭集、三态、ABI 版本保持 1.0）、type.h、kernel/type.h、kernel/boot.h 等 M1/M2 头。
- 自测静态断言复核：ABI 1.0、image format 1、codec/type-schema 1、lv_digest=40、lv_artifact=48、lv_git_oid=65、LV_E_CONSTRAINT_CHANGED=22、LV_E_DEPTH_EXCEEDED=50、lv_boot_*/lv_image_flag 旧值均不变。

## 2 契约设计要点

### 2.1 三平面与辅助区（store.h）

| 区域 | 语义/权威 | 耐久/写入 | 删除/保留 |
|---|---|---|---|
| STRUCTURE（平面 1） | 结构版本库（git）：类型快照、关键绑定、实例登记、结构对象；权威、只增；历史只增，回滚走新提交 | AT3 提交（经 git 供给）；对象/快照/绑定写入返回结构 commit；按锚点提交读取 | 接口无删除；旧记录保留在历史 |
| JOURNAL（平面 2） | 运行日志：意图/观察/故障事实/待定/收尾/对账/归档留痕；定位与责任记录，**不是**外部效果事实；按写者独立分段追加 | AT0/AT1/AT2；记录含 writer/seq/物理时间/op/cell/kind/checksum（FNV-1a 64 完整性，不是安全原语） | 只追加；无自动删除；撕裂尾整体丢弃且必须显式报告；中段损坏报 log.corrupt，不静默跳过 |
| CACHE（平面 3） | 派生缓存：实例长期编译约束/检查视图/类型-CIC 缓存；**可删、不可自证、永不作权威** | AT0–AT2；键含 type_id/type_version/content_hash/cache_digest(FNV)/created_by/representation_version；cache_digest 校验 | 仅缓存可 evict（幂等）；不触及快照/绑定/登记/日志；共享引用由调用方确认 |
| ARTIFACT_DEV | dev 本地制品缓存；强制无签名；无复现/保留保证；不进 release 区 | AT0–；返回实际 achievability；persisted=0 时不得当耐久完成 | 不可变；同名异内容冲突 |
| ARTIFACT_RELEASE | 独立发布制品区（GitHub Releases 或等价，承载为外部 U2） | 不可变、SHA-256 内容寻址；put >= AT1，publish >= AT2 多文件逻辑事务 | 不可变；无删除 API |
| ARCHIVE | sealed archive 单元；保留、非权威 | 归档单元+manifest 原子发布（AT1/AT2）；源记录保留 | 不自动删除；源记录不变；人工删除需可验证归档+留痕，不在本运行时 API 内（§5 D-7） |

### 2.2 能力、耐久与“不冒充完成”

- **等级**：AT0 上下文内效果；AT1 单文件原子替换（同目录独占暂存→完整写入/短写检查→fsync 文件→原子发布→fsync 目录）；AT2 多文件逻辑事务（不保证同时可见；保护后重读读集、提交后验证实际变更集⊆写集且摘要一致）；AT3 版本库提交；AT4 跨仓库/区域不原子、对账+补偿。
- **能力位与等级**：LVMPS_STORE_CAPS_AT1/AT2/AT3/AT4 宏给出每级必需能力；后端 max_durability 超过能力可兑现上限即 store.capability 拒绝；有效耐久 = 已声明且可兑现；power_loss 仅在证据存在时声称，否则 LV_STORE_CAPS_FLAG_POWERLOSS_UNVERIFIED 并在 info 报告（WSL/9p 不外推为任意 Linux 块设备保证，U3 外部证据）。
- **打开**：required_durability 高于有效耐久 → store.durability_insufficient；有效耐久为 AT0 时必须显式 LV_STORE_OPEN_FLAG_VOLATILE（否则 store.volatile_not_explicit）；只读打开写操作 store.read_only；RECOVER 仅回收陈旧暂存文件/报告撕裂尾，不删证据。
- **写结果**：lv_store_outcome = NOT_PUBLISHED（已知无可见变化、旧状态完整）/ PUBLISHED_UNSYNCED（可见但未达耐久）/ COMPLETED（达到请求等级）/ UNKNOWN（已发布但同步/提交结果不明，需重查）。LV_OK 仅与 COMPLETED 同现；persisted=1 仅当 COMPLETED、达到请求等级且 >= AT1；AT0 显式完成 persisted=0，不计完成/耐久/恢复保证。同步/发布后失败→LV_E_NOT_READY/UNKNOWN_OUTCOME（store.sync_unknown/store.sync_failed），绝不报成功。
- **对象**：不可变名称；存在则先验内容（同内容幂等、异内容 store.object_conflict，无部分覆盖）；仅缓存可替换/回收。
- **日志**：写者流独立序号从 1 单调；scan_log 显式 TORN_TAIL（可整体丢弃，不得据此推断外部动作未发生）、HAS_MORE 分页（不截断任何已返回记录）；中段损坏 E_TYPE_MISMATCH/log.corrupt 并给 corrupt_offset。
- **归档**：只接受 SETTLED 且非 ACTIVE/PENDING 的项；日志按写者覆盖区间（未归档、连续、存在、无缺口/重叠，必要时封存尾段）；对象验证存在/摘要；输出 archive manifest 摘要；SOURCES_RETAINED 恒置；无删除。
- **缓存**：cache_get 缺失 E_NOT_READY/cache.missing（不得现场重算冒充原版本）、损坏 cache.corrupt；cache_verify 重算 SHA-256 与 FNV；cache_list 供孤立缓存对账；cache_evict 幂等并仅作用于缓存。

### 2.3 关键绑定持久化与类型快照（与 M2/M4 对接）

- **绑定**：store.h include kernel/binding.h，直接使用 lv_binding_record/lv_binding_kind/lv_binding_key/lv_binding_state/lv_binding_validation 与 lvmps_binding_encode/decode/validate/content_hash，不重复定义。store 只加持久化 envelope：LVMPS-BR 64B 头（format、payload_len、payload_hash=FNV(payload)、record_hash=FNV(header[0..31]||payload)）+ payload=lvmps_binding_encode 规范字节；逻辑键 (kind, key) 只增历史、record_generation 单调、当前取最高代；同代同字节幂等、同代异内容/低代回退 LV_E_CONSTRAINT_CHANGED/BINDING_STALE (binding.generation)；历史旧代保留。get_binding 可按 structure_commit 锚点读取（恢复用锚点，不静默读新 head；未知锚点拒绝），now 非空走 lvmps_binding_validate（到期/撤销/有效），now 为空仅结构+撤销、时间型记录由消费者用自身时钟复验；返回 ACTIVE/EXPIRED/REVOKED/ABSENT/CORRUPT 与 binding.h 的 binding.absent/corrupt/expired/revoked 映射；**缺失不被解释为默认**（显式内核默认为一条 ACTIVE record）。list_bindings 返回 kind 下每个逻辑键当前记录；坏记录 binding.corrupt 不静默跳过。
- **类型快照**：put_type_snapshot 接受 M2 LVMPS-TS 规范容器字节，校验 magic/format/schema/type_contract/边界/payload_hash/snapshot_hash 并计算 SHA-256 content_digest（不替代 type_system.import_snapshot 的类型语义校验）；同代同字节幂等、同代异字节 snapshot.conflict、旧代回填 snapshot.regression、新代追加；AT3 结构提交。get_type_snapshot 必须显式 generation 或 snapshot_hash（LATEST 为显式 opt-in）；缺失 store.snapshot_missing；损坏 snapshot.magic/version/malformed/hash。恢复用显式锚点导入并重导出比对，首差异报告，绝不静默择一。

### 2.4 git 写入、段归档、Continues-From 与回滚（git.h）

- **直接对象提交**：changes[] 提供显式文件内容/删除/可执行位；不触碰工作树与索引；expected_old 非空为 CAS 更新（父=expected_old，只快进），空为创建引用（可选 parent 根/起点）；ref 仅 refs/heads/*（更新/创建）或 refs/tags/*（仅创建）；无 force、无删除、无历史改写；并发 CAS 失败 git.ref_stale 且不部分推进。
- **回滚**：lvmps_git_rollback 在 refs/heads/* 上创建新提交，树=目标提交树、父=当前 head（CAS）、旧历史保留；目标树与当前相同拒绝 git.no_change；不移动引用、不改写历史。
- **段归档**：lvmps_git_archive_segment 在 <archive_root>/<segment_name>.git 建立标准仓库，包含 tail_commit 可达的完整历史前缀（自包含、保留原提交 id）；源仓库只读不删；已存在则核验同链幂等（ALREADY_PRESENT），不一致 git.archive_conflict 不覆盖；first_commit 可选且须为 tail 祖先。
- **Continues-From**：新段首提交的提交消息体尾部写**恰好一行** Continues-From: <old-segment>#<old-tail-commit>（RFC-822 风格 git trailer，和 git log/interpret-trailers 互操作；草案默认，§5 D-1）；只在非根段首提交写。
- **段链验证**：lvmps_git_verify_segment_chain 按序核验：锚点形状/唯一合法段名；非根段 continues_from_* 等于前段名/前段 tail；first_commit 是 tail_commit 祖先；非根段首提交 parent=前段 tail 且恰有一个匹配 trailer；根段首提交无 parent 无 trailer；链上其它提交无 trailer；逐提交单父线性、无合并、无缺提交、全链覆盖；最后 tail 等于 tip_commit（或末锚点 tail）；非空 archive_ref 为有效标准仓库并含对应 first/tail；is_ancestor 提供前缀方向核验。缺锚点/跳段/合并/父不符/归档缺失/冲突均具名拒绝。

### 2.5 ProgramImage、制品、可复现构建、发布清单与签名引用（image.h + artifact.h）

- **dev**：DEV_UNSIGNED、signature_ref==NULL、无发布清单（manifest_root 可为 NULL 或本地清单引用）；制品在 ARTIFACT_ZONE_DEV_LOCAL；强制无签名、无复现/保留保证；不得进入 release 区；artifact 记录置 DEV_UNSIGNED；AT0 完成 persisted=0。
- **release**：RELEASE_SIGNED、signature_ref 非空、manifest_root=规范发布清单 SHA-256 content_digest 小写 hex（64）、compat_manifest 为兼容声明引用；制品集合与发布清单逐项一致（name+SHA-256，顺序不敏感）；清单 REPRODUCIBLE 标志必须置位；制品在 RELEASE 区按摘要/名称核验；篡改/缺失拒绝，绝不按不符摘要运行（MPS-32）。
- **规范发布清单**：LVMPS-RM，64B 头（magic/format/schema/flags/artifact_count/payload_len/payload_hash/manifest_hash，manifest_hash=FNV(header[0..55]||payload)）+ 规范 payload（repo、commit、6 个版本字段、recipe_digest、environment_digest、按 name 升序的唯一 artifact {name, SHA-256, size}）；content_digest=SHA-256(全字节)，不存于头，供分离式签名；解码拒绝坏 magic/version/非规范/重复/尾随/哈希不符，不“修复”。encode_release_manifest 确定性、lv_bytes_out 语义。
- **可复现构建**：机制不执行构建；lv_build_attestation 记录 commit/recipe_digest/environment_digest/工具链与环境声明摘要/产物集合/run_id/干净与固定环境标志；check_reproducible 要求 2–8 次独立（run_id 非零且互异）RELEASE 构建、均含 CLEAN_TREE|PINNED_ENV|PINNED_TIME，commit/recipe/env 相同且产物 name/digest/size 全同；否则拒绝（build.not_reproducible 或 build.runs_not_independent）并给首差异 artifact/类型；成功仅 LV_OK。
- **发布**：publish_release 要求清单（含 REPRODUCIBLE）、匹配的 release ProgramImage、>=2 独立构建（可复现且等于清单产物）、完整本地 sources、签名引用形状与 signed_digest==content_digest、image.signature_ref==signature.locator、image.manifest_root==hex(content_digest)；按 AT2 摄取不可变制品（已存在同内容复用）并**最后**写清单为逻辑提交点；清单写入结果不明→UNKNOWN_OUTCOME+MANIFEST_UNKNOWN，不报成功。签名从不验证；verify_release/publish_release 恒置 signature_verified=0/UNVERIFIED_SIGNATURE，只报 signature_ref_consistent。
- **签名责任**：底层不验签、不取密钥、不判信任；签名形式/密钥/信任锚/真实 GitHub Releases 承载为发布流程与用户证据（MPS-32 U2/U4），登记为未覆盖。

### 2.6 恢复编排、待定、对账与责任移交（recovery.h）

- **先决条件**：domain/execution_generation 有效；new_control_generation > old_control_generation；isolation_ref 或 isolation_evidence.len>0；否则 recovery.writers_not_isolated 且零状态变化。
- **步骤**（D13 §12.3、架构 §11.3）：结构历史/前驱/段链 → 锚点快照导入与重导出字节比对（不静默择一，首差异偏移）→ 绑定按锚点恢复（AUTH 缺/损失败关闭；DISPOSAL 缺/损默认并记录；MODE 缺失仅受限不升级、损坏/异域失败关闭；TYPE_BINDING 缺/不符阻断）→ 实例 ALIVE/LOST/UNVERIFIABLE（ALIVE 不重启不重发独占权；LOST 从快照+登记重建且须经正常门重新授权；UNVERIFIABLE 不发独占权；登记对象 instances/ 按锚点读取并校验 SHA-256，缺失/不符阻断；LOST 需制品核验）→ 长期材料/cache 比对 → 待定账本合并（同 op 幂等、冲突隔离）与只读探测 2x2 决策 → 结构-日志对账四类观察 → 责任结清/移交/报告持久化。
- **2x2**：可查+幂等→先查，确认未发生/完成；部分→待定；查不到≠未执行。可查+非幂等→先查，明确证据才前滚/撤回。不可查+幂等→仅在幂等范围与有效去重键且**重新授权后**重放（恢复器不重放）。不可查+非幂等→待定；默认跳过+报告或移交；**跳过≠完成**。可查但暂不可达=EVIDENCE_UNAVAILABLE（证据暂缺），不当作永久不可查。探测为只读合同（不改日志/不取得原操作权限），provider 用 E_OUT_OF_SCOPE/probe.not_handled 拒答后尝试下一个；全部拒答→EVIDENCE_UNAVAILABLE。
- **待定项**：op/task/exec gen、阻断原因、影响范围、相关资源、target_ref/expected_version、原处置声明、责任方、resolution(unknown/committed/rolled_back)、action、证据/来源、下一责任/步骤、截止/重试条件、handover_ref。
- **回填**：仅 COMMITTED|ROLLED_BACK；ROLLED_BACK 表示外部已补偿/撤回，**绝不**记为“原动作从未发生”；未知 op/目标/版本/代不匹配整批拒绝零变更；一致重复幂等；冲突隔离、保留原解决与待定；同批一致记录原子应用；冲突返回 E_TYPE_MISMATCH/VERSION_MISMATCH/recovery.backfill_conflict。
- **对账**：lv_recovery_txn_observation 四类：意图无提交→VERIFY_TXN（事务标识核对实际变更，不能仅凭缺声明判未执行）；提交缺结果→RECORD_RESULT（核验归属/写集/内容后补记，不重复提交）；结果引用版本/段缺失→BLOCK_WRITES（保留悬挂引用/影响范围、禁相关写、恢复锚点或移交）；两侧摘要不一致→ISOLATE（争议版本隔离，先核对序列化/来源再前滚或补偿）。开放 finding 阻止 COMPLETE；list_reconcile 可查；恢复不写结构提交。
- **责任移交**：transfer 要求新控制代更大、接收方接受证据（acceptance_ref 或 takeover_evidence）；仅移交待定/未知效果责任，不转任务授权/资源/效果所有权/内核绑定；成功后旧方失去已移交项的写/结清权、每项记录 handover_ref、保留接管证据；未确认不是成功；失败前失败保持旧责任与原项。
- **报告**：state ∈ {COMPLETE, INCOMPLETE, BLOCKED, ISOLATED}；计数 confirmed/pending/residual/skipped/refused、实例分类、cache/material 比对、对账计数、绑定状态与显式默认/用户插件标记、首差异、结构锚点/快照、ledger seq、下一责任、证据；NO_TASK_AUTH_GRANTED 恒置；仅 COMPLETE 返回 LV_OK；账本持久化失败即失败关闭（不出现“已解决但未持久却报完成”）。
- **与 M3 边界**：不 include/drive handover.h/lifecycle.h；调用方把 lv_handover_info.cleanup_ref/residual_items、lv_lifecycle_event（cell/op/evidence/cleanup/residual）与 M6a outbox 待定项转为 lv_pending_item 输入；恢复只做待定/责任账移交与报告（m3 已确认无冲突）。

## 3 错误映射摘要（完整表见各头注释与 token 宏）

### 3.1 store.h

| 场景 | status / reason | detail token |
|---|---|---|
| 参数/struct_size/flags/保留非零、非法名/键、记录形状/重复路径 | E_INTERNAL/INTERNAL | store.args/store.name |
| 名称绝对/越界（.././空段/控制字符） | E_OUT_OF_SCOPE/OUT_OF_SCOPE | store.name |
| 不支持的区域 | E_OUT_OF_SCOPE | store.area |
| 请求耐久 > 有效耐久/不支持等级 | E_OUT_OF_SCOPE/MISSING_COVERAGE | store.durability_insufficient |
| 非持久模式未显式请求 | E_OUT_OF_SCOPE/MISSING_COVERAGE | store.volatile_not_explicit |
| 能力声明超过可兑现上限 | E_TYPE_MISMATCH/MISSING_COVERAGE | store.capability |
| 只读/不可用/I/O | E_NOT_READY（NOT_READY/UNKNOWN_OUTCOME） | store.read_only/store.unavailable/store.io |
| 对象/快照/缓存缺失 | E_STALE_HANDLE/HANDLE_STALE（缓存 E_NOT_READY） | store.object_missing/store.snapshot_missing/cache.missing |
| 不可变对象同名异内容 | E_TYPE_MISMATCH/TYPE_MISMATCH | store.object_conflict/cache.conflict |
| 对象/缓存/快照/记录损坏或摘要不符 | E_TYPE_MISMATCH/TYPE_MISMATCH（清单版本类 VERSION_MISMATCH） | store.corrupt/cache.corrupt/snapshot.magic/snapshot.version/snapshot.malformed/snapshot.hash |
| 快照同代冲突/旧代回填 | E_TYPE_MISMATCH/VERSION_MISMATCH | snapshot.conflict/snapshot.regression |
| 日志负载/容量超限 | E_ARENA_FULL/CAPACITY | store.capacity |
| 日志中段损坏 | E_TYPE_MISMATCH/TYPE_MISMATCH | log.corrupt |
| 输出/负载缓冲不足 | E_ARENA_FULL（out.len=required） | store.size |
| ENOSPC | E_ARENA_FULL/CAPACITY | store.no_space |
| 同步/提交失败未知 | E_NOT_READY/UNKNOWN_OUTCOME（outcome UNKNOWN/PUBLISHED_UNSYNCED，persisted=0） | store.sync_failed/store.sync_unknown |
| 归档项未结清/活跃 | E_NOT_READY/NOT_READY | store.archive_unsettled/store.archive_active |
| 归档区域/缺口/重叠/空 | E_OUT_OF_SCOPE/OUT_OF_SCOPE 或 E_NOT_READY | store.archive_area/store.archive_gap/store.archive_overlap/store.archive_empty |
| 绑定缺失/损坏/过期/撤销/代冲突 | 见 §2.3；E_NOT_READY/E_TYPE_MISMATCH/E_LEASE_EXPIRED/E_OUT_OF_SCOPE/E_CONSTRAINT_CHANGED | binding.absent/binding.corrupt/binding.expired/binding.revoked/binding.generation |

### 3.2 git.h（M6b 写扩展；M0 只读映射不变）

| 场景 | status / reason | detail token |
|---|---|---|
| 参数/路径/身份/消息/重复或冲突路径 | E_INTERNAL | git.args/git.path/git.path_conflict/git.identity/git.message |
| 路径越界、ref 命名空间、force/非快进、tag 已存在、回滚非分支 | E_OUT_OF_SCOPE/OUT_OF_SCOPE | git.path/git.ref_namespace/git.not_fast_forward/git.tag_exists/git.ref_kind |
| CAS 失败、未知提交、缺失 ref/路径/归档 | E_STALE_HANDLE/HANDLE_STALE | git.ref_stale/git.unknown_commit/git.path_missing/git.archive_missing |
| 非仓库/对象损坏 | E_STALE_HANDLE | git.not_repo |
| 段锚点/trailer/缺口/非线性/tip、归档冲突、回滚无变化 | E_TYPE_MISMATCH（锚点/tip 用 VERSION_MISMATCH） | git.segment_anchor/git.segment_trailer/git.segment_gap/git.segment_linear/git.segment_tip/git.archive_conflict/git.archive_mismatch/git.no_change |
| 仓库已存在、git 不可用/IO | E_NOT_READY | git.exists/git.unavailable/git.io |

### 3.3 artifact.h

| 场景 | status / reason | detail token |
|---|---|---|
| 参数/记录/名称/重复冲突 | E_INTERNAL/E_OUT_OF_SCOPE | artifact.args/artifact.name/release.args/release.record |
| 制品缺失 | E_STALE_HANDLE/HANDLE_STALE | artifact.missing |
| 摘要/大小不符、同名异内容 | E_TYPE_MISMATCH/TYPE_MISMATCH | artifact.digest/artifact.size/artifact.conflict |
| 区域/镜像标志不一致 | E_OUT_OF_SCOPE/OUT_OF_SCOPE | artifact.zone/release.dev_image |
| 清单 magic/版本/畸形/哈希 | E_TYPE_MISMATCH（版本 VERSION_MISMATCH） | release.magic/release.version/release.malformed/release.hash |
| 清单与映像 commit/版本/制品集合/manifest_root 不符 | E_OUT_OF_SCOPE（commit）或 E_TYPE_MISMATCH | release.commit/release.version/release.artifacts/release.manifest_ref |
| 发布签名引用缺失/形状/签名摘要/locator 不符 | E_OUT_OF_SCOPE/E_TYPE_MISMATCH | release.signature_missing/release.signature/release.signature_ref |
| 不可复现/未标 REPRODUCIBLE | E_OUT_OF_SCOPE/OUT_OF_SCOPE | build.not_reproducible/release.not_reproducible |
| 运行数不足/run_id 重复 | E_NOT_READY/MISSING_COVERAGE | build.runs_not_independent |
| 存储耐久不足/同步未知 | 见 §3.1 | store.durability_insufficient/store.sync_unknown |
| 输出缓冲不足 | E_ARENA_FULL（out.len=required） | release.size/artifact.path_size |

### 3.4 recovery.h

见头注释错误映射表与 §2.6；关键：recovery.writers_not_isolated、recovery.history、recovery.authority_missing、recovery.auth_binding、recovery.cache_required、recovery.material_mismatch、recovery.snapshot_mismatch、recovery.registration_missing/mismatch、recovery.reconcile、recovery.pending/skipped/residual、recovery.backfill_unknown/conflict、recovery.handover_unconfirmed/unknown_op、recovery.artifact_unavailable/mismatch；token 宏 LVMPS_RECOVERY_DETAIL_*。

## 4 对接清单

| 对接方 | 接口/文件 | 约定 | 状态 |
|---|---|---|---|
| M2 类型/快照 | type.h LVMPS-TS 容器、kernel/type.h export_snapshot/import_snapshot/compile_check_view/revalidate_check_views、lv_type_pin | store 只做字节级容器/哈希校验与只增存储；恢复用显式 generation/snapshot_hash 导入→重导出字节比对（首差异）；类型/检查器语义与 CIC 仍由 type_system 判定；TypePin 不在快照内，经 kernel/binding.h 的 TYPE_BINDING 持久化 | 头已对齐；实现待 M6b lane |
| M4 绑定/模式 | kernel/binding.h（lv_binding_record/kind/key/state/validation、lvmps_binding_encode/decode/validate/content_hash、binding.* token）；kernel/modes.h、auth.h | store 用 LVMPS-BR envelope 持久化 lvmps_binding_encode 字节，按 (kind,key) 只增、按锚点提交读取；显式默认=ACTIVE 记录，缺失=ABSENT 不默认；恢复按 AUTH/DISPOSAL/MODE/TYPE_BINDING 规则处理；m4 确认不改我 5 个头 | **已落盘并与 m4 对齐**；联合编译通过 |
| M3 协议/交接/生命周期 | kernel/{handover,lifecycle,retire}.h；lv_handover_info.cleanup_ref/residual_items、lv_lifecycle_event、tombstone | 不 include/drive；调用方转 lv_pending_item；recovery 不定义槽位/六相/双准入；责任移交仅待定/未知效果账；retire/tombstone 与 M2 快照的持久表示**未决**（§5 D-4） | 无文件冲突；m3 已确认 |
| M6a 效果/outbox/故障 | 待 M6a 头；日志 LV_LOG_KIND_FAULT/PENDING/CLOSEOUT/RECONCILE；lv_recovery_probe | 恢复消费 outbox/effects 待定与只读探测 provider；不定义 outbox 状态机、不发送/重试；故障事实不可删仍归 M0/M6a；恢复持久化故障/待定/收尾记录到 journal | 接口预留；M6a 实现对接 |
| M6c 自举/控制/元进程重建 | kernel/boot.h、kernel/image.h、控制代/实例代（M6c host/control） | 恢复要求已隔离旧写者（新控制代>旧控制代+证据）；实例 ALIVE/LOST/UNVERIFIABLE 输入来自 M6c；新元进程核验映像/制品用 artifact.h；内核更新走 M6c 内核路径，恢复不改内核绑定；不复活短期授权 | 接口预留 |
| Stage-0/boot/制品供给 | image.h release 记录、artifact.h 符号 lvmps_artifact_ops_v1 | boot A0 规则不变；M6b 制品核验在 boot/image 之后或由 artifact supply 提供；release manifest_root=content_digest hex；签名只引用不验 | 头已定义；provider 打包待定（§5 D-11） |
| M5/M9 验证 | T5 MPS-12/14/15/18/32/54；独立 verifier | 观察面：store 能力/结果/日志撕裂/缓存缺失、git 历史/段链/归档、release 清单/签名引用/不验签、recovery 报告/待定/回填/移交/对账；不依赖实现预期表 | 待 verifier 计划落地 |

## 5 待 lead 审核/裁定事项（建议默认）

| 编号 | 事项 | 建议/当前契约 | 影响 |
|---|---|---|---|
| D-1 | Continues-From 放置：提交消息 trailer vs 提交对象自定义 header | 当前选**消息体末段 trailer**（Continues-From: <seg>#<tail>，git log/interpret-trailers 互操作）；若 lead 要求 header，需改 git.h 文档与实现 | 段链兼容/互操作；MPS-32 段锚点 |
| D-2 | 长期约束缓存规范字节的拥有者：M2 只给视图字段/content_hash，未给视图规范字节导出；恢复用 lv_recovery_material.rebuilt_bytes + LVMPS_CACHE_REPRESENTATION_V1 比较 | 建议由 M6b 实现在内部头/报告固定 LVMPS_CACHE_REPRESENTATION_V1 规范编码（按 M2 视图字段），由 type/check-view 重建路径产出；若 lead 认为应属 M2，则需 M2 追加导出接口（L0 变更） | MPS-14 规范字节/首差异验证 |
| D-3 | 实例登记记录（instances/ 命名空间）与待定账本 journal payload 的规范字节 | 头固定位置、kind、锚点读取、SHA-256 digest 校验与必含事实；具体 codec 由 M6b 实现版本化并在报告登记；若需公开 ABI，后续追加 | MPS-12/14 验证可观察性 |
| D-4 | M3 retire/tombstone 与 M2 快照：M2 快照无 tombstone 字段，import_snapshot 不表达 retired；M3 要求 export/import 不复活 retired 且保留 tombstone | 当前 M6b 头**未**解决；建议 lead 裁定：由 M3/M6b 在结构层以显式 retirement structure record（store 对象/绑定类）持久化并由 recovery 阻断已 retired 类型，或在 M2/M3 扩展 retire-to-snapshot 字段/bit；本报告登记为未覆盖 | MPS-45/47、MPS-14 |
| D-5 | 可复现证据是否进入发布清单 | 当前清单只带 REPRODUCIBLE 标志，两构建 attestations 由 publish 校验；verify_release 不能仅凭清单重证可复现；可复现证据留发布报告/外部 U2 | MPS-32 关闭依赖外部证据；若需可离线重证，加 evidence digest/attestations 字段 |
| D-6 | archive_segment 归档内容：完整可达历史前缀 vs 仅本段 | 当前选**完整可达前缀**（自包含、原提交 id、可独立 fsck/验证）；若要求仅段内提交，需处理悬空 parent/git fsck | 归档验证/存储成本 |
| D-7 | 运行日志/归档的人工删除 | 当前运行时 API **无删除/截断**；archive 永不删源；人工删除须外部可验证归档+留痕；不提供 prune op | MPS-15/54 保留证据；如需 prune，需另立严格前置 op |
| D-8 | include/lvmps/README.md、tests/v111/harness 必需头/contract_check、契约变更登记 | 本任务按指示未编辑；公共头 40 个，需 lead 指派更新（建议 L0-08：M6b 新头/扩展；L0-09：M3 九头；L0-10：M4 绑定/模式；README 26→40；M6b 契约检查/自测接入 harness） | 文档/检查一致性 |
| D-9 | store put_binding 代冲突转发 22（LV_E_CONSTRAINT_CHANGED/BINDING_STALE） | 与 binding.h 对齐；common.h 注“22 由声明它的接口发出”，store.h 已明确声明；若 lead 认为 store 不应发 22，可改为 E_TYPE_MISMATCH/VERSION_MISMATCH 但会与 binding.h 不一致 | 错误契约一致性 |
| D-10 | 恢复失败是否直接写故障事实 | 当前 recovery 报告+journal 记录；故障事实由调用方/M0/M6a 写入，避免恢复依赖故障插件可用性；若 lead 要求 recovery 内置 fault emit，需在 config 加 faults | MPS-54/52 |
| D-11 | 非初始内核插件 kplug.store/kplug.recovery 与制品服务的装载/符号解析 | 头定义 lvmps_store_ops_v1/lvmps_recovery_ops_v1/lvmps_artifact_ops_v1；store/recovery 不在 M1 七初材内，按 P-013 属其余内核插件，由 M3/M6c 装载装配路径接入；artifact provider 可为 boot/Stage-0 supply 或内核服务 | M6b 实现接线 |
| D-12 | 恢复先决条件“旧写者已隔离”的证据形式 | 当前要求 new_control_generation > old_control_generation 且 isolation_ref/isolation_evidence 非空；M6c 控制面提供；恢复自身不 fence | MPS-12 负例“旧写者未隔离” |

## 6 未覆盖/未完成（显式保留）

1. **无实现/桩**：lvmps_store_*/lvmps_recovery_*/lvmps_artifact_*、git 写/段/回滚、发布清单编解码、绑定 envelope 编解码、缓存/日志/归档均未实现；本任务不宣称 M6b 通过。
2. **未执行真实机制**：未做真实 git 提交/CAS/回滚/归档/段链、fsync/rename/目录同步/崩溃切面、断电、WSL/9p 耐久、并发写者、ENOSPC/EIO/短写/坏段/坏缓存/坏绑定/坏清单、真实 release/signing/GitHub Releases、真实签名验证与信任锚（U2/U4）、真实断电（U3）。MPS-32 最终关闭需用户/外部证据。
3. **跨 lane 未接线**：M6a outbox/effects 待定与探测 provider、M6c 控制代/实例分类/元进程重建、M3 交接/生命周期残留在本契约中仅定义对接面/输入记录；未联调。
4. **retire/tombstone 持久化**（D-4）：lead 已裁定采用**结构层版本化 retirement record**（M3 定义不可复活/tombstone 语义；M6b 持久化并在恢复导入快照后应用；M2 快照格式不变；不复活）。按停写要求，当前 5 头**未新增** retirement record 类型；由 M3/M6b 实现 lane 在结构对象/绑定类记录上落地并在恢复中应用（若需公开 ABI 类型，走后续显式契约变更）；当前头不声称保留退休状态。
5. **AT4 跨仓库**：只定义等级/能力/对账原则；多仓库原子性不承诺，跨库对账/补偿实现归 M6b 实现与 M6c/M9。
6. **未运行**：v111-test/v111-plugins/v111-harness/lock-test/check-doc（本任务只做头/契约）；make v111-check 受 m7 的 bridge_python.c: Python.h 阻塞（非 M6b 头；见 §7）；M0/M1/M2 测试未在最终树复跑；旧 309 项不计。
7. **文档/检查未更新**：README、harness 必需头/contract_check、契约变更登记、测试/验证计划（MPS-12/14/15/18/32/54 的 M6b 探针）未由本任务落盘（D-8）。
8. **未覆盖的语义细节**：缓存共享引用计数/回收（调用方职责）；日志归档后的检索/索引策略；跨进程存储缓存校验（M8）；恢复的报告编码/账本 codec（D-3）；实例注册记录字段校验（仅摘要+位置+必含事实）；ModeGrant 与恢复的细粒度组合（M4 规则）；发布清单 manifest_root 对 dev 无约束（dev 清单本地引用）。
9. **已审核接受、保持停写**：lead 已接受 5 头并裁定 D-1–D-12（见 §10）；任何后续字段/语义变更仍须走显式契约变更并通知 M3/M4/M6a/M6c/verifier。

## 7 自测与证据（WSL Ubuntu，2026-12-19）

环境：WSL2 Ubuntu 22.04（Linux 6.18.33.2-microsoft-standard-WSL2），cc GCC 11.4.0，git 2.34.1；仓库 /mnt/c/Users/xingg/Desktop/lv-MPS；独立构建目录 /var/tmp。临时自测源码位于 C:/Users/xingg/AppData/Local/Temp/m6b-selftest.c（**未入库**，按任务“头自测 ad hoc cc”）。

| # | 命令 | 结果 |
|---:|---|---|
| 1 | 5 头逐个独立编译：cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -fsyntax-only -x c include/lvmps/kernel/<h>（git/image/artifact/store/recovery） | 全部 OK-*（RC=0）；无警告 |
| 2 | cc ... -Iinclude m6b-selftest.c -o /tmp/m6b-selftest && /tmp/m6b-selftest | M6B CONTRACT SELFTEST: PASS；输出：sizeof: program_image=88 boot_attempt=136 release_manifest=152 release_manifest_info=96 signature_ref=88 artifact_record=88 store_ops=184 recovery_report=296 pending_item=200 store_write_result=152（临时测试最后一项标签曾误写为 binding_store_result，实际类型为 lv_store_write_result；报告以类型名为准）。**m4 于 00:37 更新 binding.h（仅 lifecycle 事件字段/注释，无 record/canonical 结构变化）、00:40 更新 auth.h 后已复跑**：store/recovery 独立编译 OK、自测 PASS、check-headers 40 头 PASS、check-ascii 98 files OK |
| 3 | make check-ascii | RC=0：OK ascii: 98 files（含 5 个 M6b 头与 M3/M4 新头；公共头全 ASCII/LF） |
| 4 | bash tests/v111/harness/check-headers.sh | RC=0：[headers] PASS: 40 public headers compile standalone (C17, -Werror); required set present; user/kernel surface separated（M0/M1/M2 26 + M3 9 + M4 2 + M6b 3） |
| 5 | make BUILD=/var/tmp/lv-mps-m6b-check v111-check | **失败（非 M6b）**：src/v111/kernel/bridge/bridge_python.c:40:10: fatal error: Python.h: No such file or directory（m7 bridge 正在落盘、构建未带 Python include；在 M6b 头/契约之前停止）。M6b 头独立编译与 header 检查（#1/#4）通过；建议 lead 在 m7/构建稳定后复跑 v111-check |

**自测内容**：m6b-selftest.c 包含 kernel/{git,image,artifact,store,recovery}.h + M2/M4 头，编译期断言：ABI 1.0/旧 image flag/boot 旧值/lv_digest=40/lv_artifact=48/lv_git_oid=65/旧 22/50 值/快照常量；AT0–AT4、能力掩码、三平面+辅助区、outcome 值；LVMPS-RM/LVMPS-BR/Continues-From/符号字符串；发布/构建/发布 flags；恢复模式/状态/实例/探测/解决值/动作/对账/报告/回填 flags；binding.h 类型转发。运行期断言全部 token 宏与文档字符串一致（git.*/store.*/artifact.*/release.*/build.*/recovery.*/probe.*/log.*/snapshot.*/binding.*/cache.* 抽样 14 项）及符号/魔数；并打印关键结构大小。**不执行任何 M6b 机制**。

**未改动核对**：未编辑 README.md、include/lvmps/README.md、tests/v111/harness/**、Makefile、scripts/**、M0/M1/M2 其他已有头、旧树、external/、D13/提案；未 commit/push/reset/checkout。git status 显示 include/lvmps/ 整体为未跟踪新树（含其他 lane 文件），不据此判断他人改动；M6b 仅落盘上述 5 头 + 本报告。

## 8 协调记录

- **lead**：task-34 已 claim；读 AGENTS/P-013/架构 §10/§11/§12/§15/§18/T5/M2 出口评审/冻结头；本报告与 5 头落盘后通知 lead 并请冻结/裁定；未提交。
- **m3-contract**：确认写区不冲突（M3 九头不触碰 store/recovery/artifact/git/image）；M3 handover/lifecycle 用 opaque cleanup_ref/residual_items/事件对接、不 include recovery；recovery 不 include/drive M3 头；已登记 retire/tombstone→快照缺口（D-4）。
- **m4-contract**：确认 kernel/binding.h 类型/枚举/规范编码/校验/状态/token 命名；store 定义 LVMPS-BR envelope 并 include binding.h，不重复定义；get_binding 增 structure_commit 锚点与 now（到期/撤销评估）；按 binding.h 映射 binding.absent/corrupt/expired/revoked/generation；联合编译通过；m4 确认不改我 5 头。
- **M6a/M6c/M5/M9**：接口面已在 §4 登记；待后续 lane 实现/验证对接（outbox 待定与探测 provider、控制代/实例分类、元进程重建、MPS 探针）。

## 9 后续步骤（建议）

1. lead 已审核接受 5 头并裁定 D-1–D-12（§10）；公共头保持停写。README/harness/L0 登记由 lead 在 M3 MPS-21 补丁 + M4/M6b 头 + Python 构建完成后统一整合（D-8）；M6b 实现 lane 承接 D-2/D-3/D-4/D-5 的落地。
2. 冻结后实现 lane：先 store（AT1/AT2/AT3、对象/日志/缓存/快照/绑定/归档）与 git 写/段/回滚，再 artifact/release，再 recovery；绑定/快照先接 M2/M4 真实接口。
3. 独立 verifier：按 T5 MPS-12/14/15/18/32/54 设计黑盒/故障注入探针（崩溃切面、日志撕裂/中段损坏、缓存缺失/损坏/首差异、正常迁移 vs 崩溃重建、回填冲突、责任移交、git 历史只增/段锚/回滚、release 可复现/签名引用/不验签、存储能力不足/降级不冒充完成）。
4. M6c/M6a 联调：控制代隔离/实例分类/待定与 outbox 对账/责任移交、内核路径与恢复边界；U2/U3/U4 外部证据登记。
5. 全量 MPS 证据与最终审核后由 lead 决定提交；本代理不提交。


## 10 lead 审核裁定补记（2026-12-19，审核后；仅文档更新，公共头停写）

lead 审核接受 task-34 交付（5 头；未改既有声明语义），裁定如下（与本报告 §5 对应）：

| 编号 | lead 裁定 | 对契约/后续实现的影响 |
|---|---|---|
| D-1 | **用提交消息 trailer Continues-From** | 与 git.h 当前契约一致，无需改头；实现按消息体末段 trailer 写入/解析，段链验证按此。 |
| D-2 | **M6b 拥有 LVMPS_CACHE_REPRESENTATION_V1**；M2 不新增视图规范字节导出；恢复用 M2 快照权威字节 + rebuilt_bytes 比较 | 与 recovery.h/store.h 当前设计一致；M6b 实现须固定规范编码并供 verifier 复算/首差异验证。 |
| D-3 | 实例登记 / pending 账本 codec 由实现版本化、显式格式版本 | 与当前头（位置/摘要/必含事实 + 实现定义 codec）一致；实现须给出版本常量与文档，verifier 通过公共 store/recovery 观察。 |
| D-4 | 采用**结构层版本化 retirement record**：M3 定义不可复活/tombstone 语义；M6b 持久化并在恢复导入快照后应用；M2 快照格式不变；不复活 | 当前 5 头未新增 retirement 类型（按停写要求）；M6b 实现 lane 以结构对象/绑定类记录持久化并在 recovery 导入快照后应用/阻断已 retired 类型；若需要公开 ABI 类型，另走显式契约变更（并向 M3 对齐）。 |
| D-5 | 可复现证据（两次独立干净构建 digest）**可入发布清单/证据引用**，不代替验签/信任 | 当前 image.h 发布清单只有 REPRODUCIBLE 标志、两构建 attestations 由 publish 校验；M6b 实现可在发布证据/清单扩展中承载证据引用（若改清单 canonical 布局，需显式版本/契约变更并同步 verifier）；签名仍只引用不验签。 |
| D-6 | 段归档**仅完整可达前缀** | 与 git.h archive_segment 当前契约一致。 |
| D-7 | **无运行时删除 API** | 与 store.h/recovery.h 当前契约一致；archive 永不删源；人工删除在运行时 API 外。 |
| D-8 | README/harness/contract_check/L0-08+ 由 lead 在 M3 MPS-21 补丁 + M4/M6b 头 + Python 构建完成后统一整合 | 本任务未改 README/harness；公共头 40 个（26 + M3 9 + M4 2 + M6b 3）待统一登记。 |
| D-9 | 与 binding.h/错误码对齐 | store.h 已转发 22（LV_E_CONSTRAINT_CHANGED/BINDING_STALE，binding.generation）；M4 binding.h 00:37 更新仅为 lifecycle 事件/注释，无 record/canonical 变化；已复跑联合编译/自测/headers/ascii 通过。 |
| D-10 | （报告建议默认：recovery 不直接 emit 故障事实，报告+journal；故障事实由调用方/M0/M6a） | 当前头按此实现；如实现期需改变另行契约变更。 |
| D-11 | kplug.store/recovery/artifact 接线归 M3/M6c | 头只固定符号/ops；装载装配/诊断由 M3/M6c 接入。 |
| D-12 | 隔离证据形式按报告 | 保持 new_control_generation > old + isolation_ref/isolation_evidence 非空；M6c 控制面提供；恢复自身不 fence。 |

**停写与状态**：公共头保持停写，不再改动；本补记仅更新报告。task-34 已 complete；未提交/未推送。v111-check 当前被 m7 Python 构建缺 Python.h 阻断（非 M6b 写区），lead 已派 task-37 给 m0-contract 接 Python 构建；待整合后复跑。D-2/D-3/D-4/D-5 的实现落地由 M6b 实现 lane 承接，并在实现报告中登记格式版本/证据引用/retirement record 的具体编码与验证方式。

