# M6b 独立验证验收计划（M6b.V / task-50）

| 项 | 内容 |
|---|---|
| 验证代理 | m6b-verifier（独立于 m6b-contract / m6b-store / m6b-recovery 实现 lane） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M6b 切片：三平面（结构版本库/运行日志/派生缓存）与辅助区；AT0–AT4/能力/显式降级/写结果不冒充完成；对象/分段日志撕裂尾与中段损坏/归档/原子发布/同步；真实 git 提交/CAS/tag/回滚/段归档/Continues-From/段链；ProgramImage/LVMPS-RM/签名引用不验签/两次干净构建可复现/发布；恢复编排（快照导入与重导出首差异、AUTH/DISPOSAL/MODE/TYPE_BINDING、实例 ALIVE/LOST/UNVERIFIABLE、正常迁移 vs 崩溃重建、2x2 只读探测、待定/回填/对账/责任移交、未结清不 COMPLETE、tombstone 不复活）。MPS-12/14/15/18/32/54 的 M6b 切片。 |
| 状态 | **正式 real-abi signoff 通过（M6b 切片，2026-12-19）**：run 20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01；P01–P10 全 pass、442/442、EU1–EU9 全通过；lib/libcic/kplug SHA 与 lead 冻结值逐项一致；tree_hash 897efd7422287c78。不关闭任何 MPS 整项或 G 门。 |
| 权威 | 用户当前指示；D13 v1.11 §10.4/§10.6、§11、§12.1–12.5、§15.4、§18、附录 B/C；P-013（D5/D6/D7/D9）；T5 MPS-12/14/15/18/32/54；冻结 M6b 公共头 5 个（kernel/{store,recovery,artifact,git,image}.h）+ M0/M1/M2/M3/M4 冻结头（binding.h/type.h/kernel/type.h/git.h/image.h 等）；v111-m6b-contract-report.md 与 lead D-1–D-12 裁定；架构报告 §10/§11/§12/§15/§18。 |
| 写区 | `audit/verification/v111/M6b/**`、`tests/v111/independent/m6b/**`。不改实现/公共头/Makefile/旧树/external/D13；不提交。 |
| 独立性 | 探针只 include `include/lvmps/**` 公共头与探针本地头；不 include `src/v111/internal/**`、实现测试或旧 `src/runtime/`；不读实现预期表/旧 `tests/negative/expected.json`/旧 309 结果。oracle 由 D13/T5/冻结头独立推导；FNV-1a 64、SHA-256、LVMPS-RM/LVMPS-BR/绑定规范字节、git 提交图/树、可复现比较均用探针侧独立实现复算。 |
| 独立工具 | 探针/夹具/故障注入工具/临时仓库/临时 store root 均构建与运行于 `/var/tmp`（私有 BUILD 与 scratch），不向仓库写入构建产物；仅证据写入本任务写区。 |

## 1 判定语汇与失败分类

- 正例通过：返回 `LV_OK` 且公开可观察结果（记录字段、状态、代数、commit/树、文件字节与 digest、git 提交图、恢复报告计数、待定清单、外部效果、零副作用）满足 oracle。
- 负例通过：必须同时满足（a）返回非 `LV_OK` 且 `status` 精确等于 oracle 期望；（b）`reason` 精确等于 oracle（可能接受头内明列的等价映射，如 rollback 无变化，见 §6 歧义）；（c）`diag.detail` 按各头错误表精确匹配 oracle 列出的 token；（d）无副作用（状态/代数/提交/记录/文件/外部效果与调用前一致）；（e）非超时/信号/启动失败/编译失败。超时、信号、无法启动、编译失败不得计为成功拒绝。
- 阻断：实现未落盘/ops 符号缺失/依赖服务（type_system、store、artifact）未就绪时，探针输出 `blocked`（expected=1, checked=0）；blocked 永不等于 pass。
- 失败：oracle 不符、错误原因不符、副作用残留、计数公式不平、零判据、空检查、假通过（如把 unknown 当完成、把未签当已验、把跳过当完成）。
- 运行器后置校验：`expected>0`、`checked>0`、`checked==passes+failures`、`expected==checked+blocked`、无超时/信号/启动错误，否则强制 fail。
- 来源独立性（静态探针 S1–S12）：探针源只引用公共头/探针本地头；不引用实现内部头/实现测试/旧 expected.json；oracle 文档逐项给出 D13/头依据与反例；MPS 切片映射诚实（不关闭整项/G 门）。

## 2 验收单元（EU）与 MPS 切片

| EU | 内容 | 探针 |
|---|---|---|
| EU1 三平面/容量/耐久/显式降级/写结果 | 结构（git/AT3，只增）、运行日志（分段追加、每写者独立）、派生缓存（可删/不自证）分离；能力位与有效耐久独立推导（AT1=ATOMIC+SYNC_FILE+SYNC_DIR；AT2=AT1+MULTI_FILE；AT3=ATOMIC+SYNC_FILE+SYNC_DIR+REPO_COMMIT+RECOVER_SCAN；AT4=AT3+MULTI_REGION）；能力过度声明拒绝（store.capability）；required>effective 拒绝（store.durability_insufficient）；volatile 未显式请求拒绝（store.volatile_not_explicit）；显式 volatile/AT0 不计完成/持久（persisted=0、重开不存）；只读拒绝写；写结果 NOT_PUBLISHED/PUBLISHED_UNSYNCED/COMPLETED/UNKNOWN 与 LV_OK/persisted 不变量；同步/发布/提交失败或未知不报完成；结构/日志/缓存不入 git 的观察 | P01、P08、P09 |
| EU2 对象/分段日志/撕裂尾/中段损坏/归档/原子发布/同步 | 不可变对象（同内容幂等、异内容冲突不覆盖、缺失/摘要不符/非法名拒绝、STRUCTURE 必 AT3、ARTIFACT 区域与耐久）；日志 writer 序号、校验、扫描过滤/分页/HAS_MORE/缓冲不足不截断；外部截断制造撕裂尾（TORN_TAIL，整条丢弃且显式报告、前序完整记录仍返回）；中段字节损坏（log.corrupt，不静默跳过，corrupt_offset）；归档只接受 SETTLED 且非 ACTIVE/PENDING、覆盖连续/无缺口/无重叠、SOURCES_RETAINED 恒置、源记录仍可读、无删除 API；同步/发布失败注入（同步失败/发布失败/ENOSPC/短写）不冒充完成、旧状态完整 | P02、P03、P08 |
| EU3 缓存/类型快照/关键绑定持久化 | 缓存 put/get/verify/list/evict、缺失/损坏/冲突、cache_digest 独立 FNV 复算、cache 缺失不现场重算冒充；类型快照 put/get/list（M2 规范字节校验、generation/hash 选择、同代幂等/冲突、旧代回退拒绝、损坏 magic/version/hash 拒绝）；绑定持久化 envelope（LVMPS-BR 独立字节复算：payload=lvmps_binding_encode、payload_hash/record_hash=FNV、header 64B）、同代幂等/异内容拒绝/低代拒绝、历史保留、按锚点提交读取（未知锚点拒绝、不静默读新 head）、ABSENT/CORRUPT/ACTIVE/EXPIRED/REVOKED 区分、显式默认与缺失区分 | P04、P09 |
| EU4 真实 git 写入/CAS/tag/回滚/段归档/Continues-From/段链 | create_repo 标准仓库；直接对象提交不改工作树/索引；首次提交/快进/CAS 失败（git.ref_stale）不推进/非快进拒绝/ref 命名空间；tag 仅创建、annotated、不可覆盖、不签名；回滚为新提交（树=目标、父=当前、历史保留、无变化拒绝）；is_ancestor 前缀方向；段归档到 `<archive_root>/<seg>.git`（自包含、保留 commit id、幂等/冲突、源只读不删）；Continues-From trailer 恰一行于非根段首提交；verify_segment_chain 正例与缺锚点/跳段/父不符/合并/额外 trailer/归档缺失/冲突/非线性 tip 不符；独立 git CLI 核对提交图/树/archive fsck；两个仓库可用 | P05、P08 |
| EU5 ProgramImage/制品/LVMPS-RM/可复现/签名引用不验签/发布 | dev 强制无签名、不进 release 区；release 签名引用/清单/manifest_root/制品集合一致；制品 put/verify/locate/verify_image_artifacts（缺失/摘要不符/大小不符/同内容幂等/异内容冲突）；LVMPS-RM 独立编码/解码复算（64B header、payload 规范序、payload_hash/manifest_hash FNV、SHA-256 content_digest；坏 magic/version/乱序/重复/尾随/哈希不符拒绝）；两次独立干净构建可复现（不同 run_id、CLEAN_TREE|PINNED_ENV|PINNED_TIME、输入与产物逐项一致）vs 不可复现/输入不符/产物不符/次数不足/重复 run_id；verify_release 恒 signature_verified=0/UNVERIFIED_SIGNATURE、只报 signature_ref_consistent、篡改清单/摘要/引用拒绝；publish_release 依赖可复现证据、签名引用形状与 signed_digest、清单最后写为提交点；底层不验签：未知密钥/伪造签名引用形状一致仍不被判“已验”，未签/篡改制品校验行为与 digest 拒绝 | P06、P09 |
| EU6 恢复：先决条件/历史/快照/绑定/实例 | 旧写者未隔离/控制代不更大 → recovery.writers_not_isolated 且零状态变化；锚点 commit 存在、previous 祖先（前缀方向）、段链核验、坏历史拒绝；类型快照显式锚点导入→重导出字节比对（正常一致；注入额外类型造成重导出差异 → 隔离 + first_diff_offset 首差异，不静默择一）；AUTH 缺失/损坏→失败关闭、显式内核默认→ACTIVE 且报告 flag；DISPOSAL 缺失→默认处置+记录（非错误）；MODE 缺失→仅受限不升级，损坏/异域→失败关闭；TYPE_BINDING 缺失/不符→阻断；实例 ALIVE（不重启/不重发独占权/核验 image_commit）/LOST（快照+登记重建+制品核验+需新授权）/UNVERIFIABLE（不发独占权）；登记对象缺失/摘要不符阻断；LOST 缺 artifact 服务/制品不符阻断；正常迁移缓存必需 vs 崩溃重建缓存可缺且须比对（缺→记录未比较；有→逐字节+首差异）；不复活短期任务授权（NO_TASK_AUTH_GRANTED 恒置） | P07、P09 |
| EU7 待定/2x2 探测/回填/对账/责任移交/tombstone | 2x2：可查+幂等、可查+非幂等、不可查+幂等（仅记下一步，恢复器不重放）、不可查+非幂等（待定/跳过/移交）；探测结果 NOT_HAPPENED/COMPLETED/PARTIAL/INDETERMINATE/EVIDENCE_UNAVAILABLE；全部拒答/临时不可达≠永久不可查、≠未执行；待定账本合并/同 op 幂等/冲突隔离；回填仅 COMMITTED/ROLLED_BACK、未知 op/目标/代整批拒绝零变更、一致重复幂等、冲突隔离保留原待定、ROLLED_BACK 不记为“从未发生”；四类对账观察（意图无提交→VERIFY_TXN；提交缺结果→RECORD_RESULT；引用缺失→BLOCK_WRITES；摘要不一致→ISOLATE），OPEN 阻止 COMPLETE；责任移交（新控制代、接收证据；仅待定/未知责任；旧方失权；未确认不成功；每项 handover_ref）；未结清/跳过/残留/开放对账一律不 COMPLETE（返回非 OK 且报告状态合理）；账本持久化失败失败关闭；tombstone/retirement record 在恢复导入快照后不被复活（D-4，按实现公开记录/观察面） | P07、P08、P09 |
| EU8 故障注入与外部依赖（MPS-18 切片） | 存储故障注入（`LVMPS_STORE_FAULT` 或外部只读/缺目录/文件截断/中段损坏）：写失败/同步失败/提交失败绝不报成功、旧状态保留、未知先报未知；只读/缺 git 依赖时显式失败（不静默降级/不伪装完成）；依赖登记表覆盖实际引用（git CLI、POSIX fsync/rename/link、WSL 文件系统无断电证据、外部制品区/签名/断电=U2/U3/U4）；前提移除（PATH 去 git）使相关结论失效并保留历史；静态核对 M6b 头/实现未引入未登记外部依赖（无网络/加密验签调用） | P08、P09 |
| EU9 静态面/独立性/无假通过/运行器自检 | 探针只 include 公共头；不读实现内部/实现预期表/旧 309；oracle 来源与版本；MPS/EU 映射诚实；runner 计数公式/blocked/fail 规则自检；evidence 目录 append-only；工具/仓库/临时产物在 /var/tmp | P09、P10 |

MPS 切片映射（仅 M6b 切片；不关闭任何 MPS 整项或 G 门）：

| MPS | M6b 切片 | 探针 |
|---|---|---|
| MPS-12（控制进程与实例可分离） | 恢复侧：旧写者隔离/控制代更大先决条件；实例 ALIVE/LOST/UNVERIFIABLE 分类；ALIVE 不重启/不重发独占权；LOST 仅从快照+登记重建且须经正常门重新授权（本切片只验证不签发授权、NO_TASK_AUTH_GRANTED）；UNVERIFIABLE 不发独占权；登记/映像/制品核验；待定责任可移交。真实多进程/控制进程 SIGKILL/唯一控制代/存活实例上下文本体属 M6c/M8 | P07、P09 |
| MPS-14（恢复依据独立于缓存） | 快照+登记为权威；缓存非权威（崩溃重建缺缓存可重建、记录未比较；缓存损坏/不一致隔离+首差异）；正常迁移缓存必需、缺失撤回；不现场重算冒充；短期授权不复活；缺权威输入阻断；同一权威输入重建规范字节一致 | P07、P09 |
| MPS-15（未确认外发不得盲目重放） | 恢复侧：待定账本/2x2 表/只读探测/外部回填（一致幂等、冲突隔离、ROLLED_BACK 语义）/跳过≠完成/未知不报完成/责任可移交。真实外发、收据计数、五故障切面、outbox 状态机与适配插件失效属 M6a | P07、P08、P09 |
| MPS-18（外部依赖必须有出处） | M6b 实际引用集合登记（git/fsync/rename/文件系统/WSL/制品区/签名/断电）；前提移除（git 不可用）显式失败并使相关结论失效；未登记依赖静态检测；U2/U3/U4 显式未覆盖 | P08、P09、dependency-registry.md |
| MPS-32（git 程序版本与发布/开发规则） | 标准 git 与系统 git 互操作、至少两个仓库；核心入 git、状态（任务/租约/临时授权/日志/缓存/outbox）不入 git；提交/CAS/tag/回滚新提交/历史只增；段归档/Continues-From/段链；ProgramImage=commit+digests+版本；dev 强制无签名、release 可复现且签名引用；底层不验签；篡改 digest 拒绝；不加载未提交工作树。真实 GitHub Releases/发布流程/信任锚/真实签名验证=U2/U4 外部 | P05、P06、P08、P09 |
| MPS-54（关键绑定持久化与存储降级） | 显式默认与缺失区分；AUTH 缺/损失败关闭；DISPOSAL 缺→默认+记录；MODE 不自动升级；TYPE_BINDING 缺/不符阻断；恢复同绑定/同代/同内容哈希；存储能力/耐久等级声明与强制；耐久操作不足拒绝（durability_insufficient）；显式非持久不计完成/恢复；写失败/同步失败/未知不报成功；断电=U3 外部 | P01、P02、P04、P07、P08、P09 |

## 3 探针清单（real ABI，C + py）

| 探针 | 源 | oracle | 说明 |
|---|---|---|---|
| M6b-P01 | probes/m6b_p01_planes.c | O1 | 三平面/能力/耐久/volatile/只读/写结果不变量/AT0 不持久/结构 git 与状态不入 git |
| M6b-P02 | probes/m6b_p02_objects_log.c | O2 | 不可变对象/冲突/摘要；日志写入与扫描/分页/撕裂尾/中段损坏；归档规则与保留 |
| M6b-P03 | probes/m6b_p03_snapshot_binding.c | O3 | 缓存存/取/校验/回收；类型快照(真实 M2 导出字节)/损坏/代际；绑定 envelope 独立复算/锚点/状态/代冲突 |
| M6b-P04 | probes/m6b_p04_git.c | O4 | 真实 git 仓库/直接对象提交/CAS/tag/回滚/段归档/Continues-From/段链（正例+负例+独立 git CLI 核对） |
| M6b-P05 | probes/m6b_p05_image_release.c | O5 | ProgramImage/制品/LVMPS-RM 独立复算/可复现/签名引用不验签/发布与篡改 |
| M6b-P06 | probes/m6b_p06_recovery_core.c | O6 | 恢复先决条件/历史/快照导入重导出首差异/AUTH/DISPOSAL/MODE/TYPE_BINDING/实例 ALIVE/LOST/UNVERIFIABLE/缓存路径/tombstone |
| M6b-P07 | probes/m6b_p07_pending_reconcile.c | O7 | 2x2 探测/待定合并/回填/对账/责任移交/未结清不 COMPLETE/账本持久化失败 |
| M6b-P08 | probes/m6b_p08_faults.c | O8 | 存储故障注入（sync/rename/write/ENOSPC/commit fail/unknown）/只读/git 缺失/归档越权/诊断诚信 |
| M6b-P09 | scripts/static_surface_probe.py | O9 | 静态公共面/独立性/范围/旧证据排除/oracle 来源/依赖登记（S1–S12） |
| M6b-P10 | scripts/runner_selftest.py | O9 | 运行器/诊断诚信自检（R1–R8） |

探针夹具：`probes/m6b_fixture.[ch]`（真实 arena/handle/CellCore/fault/judge/gate/loader/Stage-0/初材 + boot + `fx->services.type_system`；解析 `lvmps_store_ops_v1` / `lvmps_artifact_ops_v1` / `lvmps_recovery_ops_v1` 与 artifact provider open/close）；`m6b_model.[ch]`（独立 FNV-1a 64、SHA-256、LVMPS-RM/LVMPS-BR/绑定规范字节、追加/首差异、git 输出解析）；`m6b_helpers.[ch]`（store 打开/临时 root/对象/日志/绑定/快照/恢复请求/探测 provider/构建 attestation 构造）；`m6b_probe_common.[ch]`（JSONL 行/计数/finish）。

## 4 运行与证据

```sh
# 真实 ABI（仅 lane 停写 + lead 冻结快照后；新 run-id，append-only）
make -j8 BUILD=/var/tmp/lv-mps-m6bv/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m6b/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6bv
# 规划/静态自检（不作验收）
python3 tests/v111/independent/m6b/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m6bv-plan
# 语法/编译自检
bash tests/v111/independent/m6b/scripts/syntax_check.sh
bash tests/v111/independent/m6b/scripts/compile_check.sh
```

- 证据目录：`audit/verification/v111/M6b/runs/<date>-<commit12>[-dirty-<tree8>]-<backend>-NN/`，含 `env.md`、`result.json`、`summary.md`、`raw/*.log`；目录独占创建，不覆盖。`result.json.exit_criteria` 为每次 run 的判定权威。
- 环境：WSL Ubuntu（GCC 11.4.0、CPython 3.10.12、git 2.34.1）；Windows 结果不作 Linux 验收；run 记录 uname/gcc/make/git/tree_hash/lib SHA-256/kplug SHA-256。
- 独立构建：私有 `/var/tmp` BUILD；不修改仓库构建产物；`v111-build` 只编译 `src/v111/**`，不混旧树。运行期临时仓库/存储根/故障注入工具位于 `/var/tmp/lv-mps-m6bv-*`，每个 run 使用独立 scratch 子目录并在结束时保留（证据）或按记录清理。
- 真实签收：等 m6b-store/m6b-recovery 停写并由 lead 通知冻结快照后，以新 run-id 跑 real-abi；记录 tree_hash/lib SHA/关键 kplug SHA 与 lead 冻结值一致；更新 README/report，并给 lead 最终签收摘要。未执行前不宣称通过。

## 5 未覆盖与外部依赖（显式）

1. 不关闭任何 MPS 整项或 G 门；M6b 仅提供上述 M6b 切片证据。
2. 真实多进程/控制进程 SIGKILL/唯一控制代/存活实例上下文（M6c/M8）、真实 outbox/外发适配/收据/五故障切面（M6a）、依赖视图 D/R/V（M5）、内核更新 A0–A3（M6c）、Python 桥、隔离/性能/TSan（M8）不在 M6b 范围；M6b 恢复以单进程真实 public-ABI 黑盒验证恢复决策与报告，不替代 M6c/M6a 联调。
3. 断电/介质耐久（U3）：WSL 非真实块设备断电；本验证仅覆盖进程崩溃/文件系统故障注入与声明（POWERLOSS_UNVERIFIED），不外推到任意 Linux 断电保证。
4. 真实 GitHub Releases/独立制品区承载与发布流程（U2）、签名形式/密钥/信任锚与真实验签（U4）：本验证只验证签名引用形状/摘要一致与“底层不验签/签名不产生信任”；真实发布与验签由用户/发布方证据。
5. 真实类型语义/CIC 判定由 M2 覆盖；M6b 只做快照容器字节校验与恢复导入/重导出比对，不重新证明 M2 类型语义。M6b 绑定持久化复用 M4 规范编码，M6b 只验 envelope/锚点/代际/状态与恢复同绑定；M4 相对权威规则以 M4 证据为准。
6. 实现内部日志记录/账本/实例登记/retirement record 的规范编码由实现版本化（D-2/D-3/D-4）；M6b 可独立复算公开规范（LVMPS-RM、LVMPS-BR、绑定、快照容器、日志 checksum 若布局可得）；内部 codec 仅通过公开行为/黑盒记录验证，必要时在报告中登记“未独立复算”的限制。日志 checksum 的规范字节布局未在 store.h 固定；探针验证非零、跨记录变化与损坏检测，不冒充已独立复算布局。
7. 旧 309 项、旧 expected.json、实现方测试预期表不计入 M6b 证据与计数。
8. 崩溃切面深度：M6b 覆盖进程内写失败/同步失败/外部撕裂尾/中段损坏/重开恢复；真实断电与内核级崩溃由 U3/M6c 外部证据承担。

## 6 契约歧义/待对接（已向 lane 提出，保留裁决）

1. **rollback 无变化错误码（已裁定 L0-M6b-01，2026-12-19）**：`LV_E_TYPE_MISMATCH / TYPE_MISMATCH / git.no_change`（lead 采用错误映射表口径并修正 git.h 注释）；探针按此精确断言。
2. **retirement record / 实例登记 / ledger codec**：D-2/D-3/D-4 由实现版本化并在报告登记。M6b 探针按 lane 提供的公开可观察面/格式构造合法记录（优先通过公共 store object 接口/公开 ops），若某类记录无公共构造面，则仅作恢复行为观察并在报告登记可验证性限制。
3. **artifact provider 实例化**：artifact 头只声明 ops 符号；m6b-store 额外导出 `lvmps_artifact_provider_open/close` 供 provider 绑定 root（无公共头）。探针使用该文档化入口并在 env/report 记录；若后续由 kplug 装配替代，按新入口适配。
4. **恢复绑定的逻辑键/实例注册命名**：以 m6b-recovery 报告的键控规则与 D-3 命名约定为准；oracle 只依赖契约语义（锚点读取、缺失/损坏/代际/同绑定），不硬编码键值。待 lane 确认后落盘到 O6/O7 与探针。
5. **tombstone 不复活**：D-4 采用结构层 retirement record；M6b 探针通过公开 store/恢复行为验证。**裁定（2026-12-19，lead 接受）**：base 类型 retirement 记录发布/读回/fail-closed 已覆盖（P06）；用户类型 retirement 正例与快照重导出首差异正例需注册用户类型（依赖内部 CIC 前端），公共 ABI 无法构造第二合法 registry 状态 → 记 **blocked/未覆盖**，不伪装通过。
6. **已闭环缺陷**：V-M6b-01/02（artifact manifest decode 非 NUL 切片 / serialize content_digest 顺序）、V-M6b-03/04（recovery LOST dev signature_ref 归一化 / report.ledger_writer_id）均已由实现 lane 修复并经探针复跑确认（详见 report.md §3）。
7. **契约澄清**：缓存 key 含 cache_digest（不同内容=不同 key；同 key 异内容只经伪造/碰撞按 cache.corrupt 拒绝；cache.conflict 为防御路径）；short_write 允许实现重试完成后服务完整字节；不可复现发布接受 release.artifacts/build.not_reproducible 等拒绝 token（均不产生发布）。

## 7 对接状态

- 2026-12-19：m6b-store 已确认入口：`lvmps_store_ops_v1()`、`lvmps_artifact_ops_v1()` + `lvmps_artifact_provider_open/close`、git 公共函数；store backend `posix`（默认）/ `volatile`；故障注入环境变量 `LVMPS_STORE_FAULT`（open 读取，fsync_file_fail/fsync_dir_fail/rename_fail/write_fail/enospc/commit_fail/commit_unknown 等，最终以报告为准）；D-4 retirement 记录为 STRUCTURE 对象 `retire/<type_id_hex>`。
- m6b-recovery 已确认恢复入口、构造规格（D-3 登记 codec/D-4 retirement 记录路径与 helper）、2x2 约定、错误三元组表；P06/P07 按此实现并验证。
- 2026-12-19 05:55 预冻结：P01 59、P02 58、P03 51、P04 97、P05 39、P06 45、P07 44、P08 27 全部通过；P09 13、P10 9 通过。
- 2026-12-19 07:07（UTC 23:07）正式 signoff：lead 冻结快照（lib 88cdd725…、libcic 360eb27c…、kplug 逐项一致）→ run 20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01：P01–P10 全 pass、442/442、EU1–EU9 全通过、exit 0；证据已落盘并回填 report/README。