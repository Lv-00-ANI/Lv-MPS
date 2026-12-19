# M6b 独立验证报告（M6b.V / task-50）

| 项 | 内容 |
|---|---|
| 验证代理 | m6b-verifier（独立于 m6b-contract / m6b-store / m6b-recovery 实现 lane） |
| 日期 | 2026-12-19 |
| 状态 | **正式 signoff 通过（M6b 切片）**：run 20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01（全新 BUILD /var/tmp/lv-mps-m6bv-signoff；P01–P10 全 pass、442/442、EU1–EU9 全通过、exit 0；lib/libcic/kplug SHA 与 lead 冻结值逐项一致；tree_hash 897efd7422287c78）。不关闭任何 MPS 整项或 G 门；不宣称生产可用/全量完成。 |
| 论域 | D13 v1.11 M6b 切片：三平面与 AT0–AT4/能力/显式降级/写结果不变量；对象/分段日志撕裂尾与中段损坏/缓存/归档/原子发布/同步；真实 git 写入/CAS/tag/回滚/段归档/Continues-From/段链；ProgramImage/制品/LVMPS-RM/可复现/签名引用不验签/发布；恢复（先决/历史/快照/绑定/实例/缓存/2x2/待定/回填/对账/移交/未持久不完成/tombstone fail-closed）。MPS-12/14/15/18/32/54 的 M6b 切片。 |
| 权威 | 用户当前指示；D13 v1.11 §10.4/§10.6、§11、§12.1–12.5、§15.4、§18、附录 B/C；P-013 D5/D6/D7/D9；T5 MPS-12/14/15/18/32/54；冻结 M6b 5 头 + M0–M4 冻结头；lead D-1–D-12 与 L0-M6b-01。 |
| 写区 | `audit/verification/v111/M6b/**`、`tests/v111/independent/m6b/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交。 |
| 独立性 | 探针仅 include 公共头与探针本地头；不 include `src/v111/internal/**`、实现测试或旧树；不读实现预期表/旧 expected.json/旧 309。独立模型（FNV-1a 64、SHA-256、LVMPS-RM、LVMPS-BR、绑定规范字节、LVMPS-TS 头/哈希、首差异）在 `tests/v111/independent/m6b/probes/m6b_model.c` 独立实现；D-3/D-4 构造规格仅作输入构造（见 m6b_inputs.h 说明），断言来自 D13/T5/冻结头与独立模型。独立工具/临时仓库/store root/制品均在 `/var/tmp`。 |

## 1 结论（正式 signoff）

- **正式 signoff run**：audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/；全新 BUILD=/var/tmp/lv-mps-m6bv-signoff；lead 冻结快照（实现/测试 lane 全停写）。
- **P01–P10 全 pass**：P01 59、P02 58、P03 51、P04 97、P05 39、P06 45、P07 44、P08 27、P09 13、P10 9 = **442/442 case**；failures=0、blocked=0、timeout=0、signal=null、start_error=false；exit 0；legacy_309_counted=false。
- **EU1–EU9 全部通过**；MPS-12/14/15/18/32/54 仅 M6b 切片通过。
- **目标 SHA 与 lead 冻结值逐项一致**：tree_hash 897efd7422287c78（commit e1f1a39d dirty；以 run 开始为准）；liblvmps_v111.a 88cdd725044feffe12e3b3a37349ba6b982447f390f1d700853254b757c66b9b；libcic.a 360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83；kplug_type_system 98abc94a…54c321、kplug_base_types 5cc2495e…ae2edf8、kplug_base_checkers c020c2eb…f4357a7d、kplug_meta_loader a0fb0d36…45ce949、kplug_kernel_auth e8b51e0c…d312334、kplug_constraint 91090dff…73cf1030、kplug_decider_cic 5d9850f6…d961f69f（均与 lead 冻结值一致）。
- 预冻结证据保留：planning run 20261219-e1f1a39dc7b5-dirty-f49bc1b5-planning-01（P09/P10）与 dry run 20261219-e1f1a39dc7b5-dirty-f49bc1b5-real-abi-01（工作树 f49bc1b5；非最终 signoff）。
- **不关闭任何 MPS 整项或 G 门**；仅 M6b 切片。**不宣称生产可用/全量完成**；旧 309 不计。
- 发现并闭环的阻断缺陷见 §3；残余限制/未覆盖见 §5。

## 2 探针与结果（预冻结直跑，待 signoff run 复跑）

| 探针 | 覆盖要点 | case | 结果 |
|---|---|---:|---|
| M6b-P01 | 三平面分离（结构 git/日志/缓存不入结构树）；caps/effective 独立推导（AT1/AT2/AT3/AT4 能力位）、AT4 拒绝、volatile 未显式拒绝、显式 volatile AT0 不计持久、持久重开、只读拒绝；写结果 outcome/persisted/LV_OK 不变量；结构 git 外部核对 | 59 | pass 59/59 |
| M6b-P02 | 不可变对象（source_path/零字节/冲突/缺失/摘要/容量/非法名）；DEV/RELEASE 对象；日志 writer 序号/字段/校验/未知 writer；**外部截断撕裂尾**（TORN_TAIL、前两条完整保留、不返回撕裂记录）、**外部翻转中段损坏**（log.corrupt+corrupt_offset）；缓存 put/get/verify/evict/坏 digest/坏缓存；归档（分段边界、范围 1..3 与 4..5、重复报 empty、未结清/ACTIVE/PENDING 拒绝、空覆盖拒绝、对象归档、源保留、归档单元存在） | 58 | pass 58/58 |
| M6b-P03 | 真实 M2 export 快照字节（独立 LVMPS-TS 头/哈希校验）；put/get(generation/hash/LATEST)/list；幂等、同代冲突、旧代回退、坏 magic/version/hash/截断；绑定 LVMPS-BR envelope 独立复算、digest/size、同代幂等同代异内容/低代拒绝、锚点读取（旧代/未知 commit）、ABSENT/REVOKED/EXPIRED/now=NULL、缺失≠默认、显式默认与用户插件区分、DISPOSAL/MODE/TYPE_BINDING、list | 51 | pass 51/51 |
| M6b-P04 | 真实 git：create_repo、显式对象根/快进提交（树/模式/空文件/工作树未动）、CAS 失败 ref 不变、命名空间、删除缺失、重复路径、越界路径、空消息、update_ref 创建/快进/非快进、is_ancestor 与 git merge-base 对照、annotated tag 无签名/已存在拒绝、rollback 新提交/树=目标/历史保留/无变化（L0-M6b-01）/CAS/未知 target、段归档自包含/fsck/幂等/冲突、Continues-From 唯一 trailer、**两段链正例**与缺 trailer/多余 trailer/锚点不符/tip 不符/归档缺失/错配/根段带 continuation 负例（外部 git CLI 核对） | 97 | pass 97/97 |
| M6b-P05 | 独立 LVMPS-RM 编解码与实现字节逐字节对照（344B 等）、content_digest 独立 SHA-256、确定性；dev/release 制品 put/verify/locate（读回定位文件）/verify_image_artifacts；篡改摘要拒绝；dev 不进 release；可复现 2 次独立干净构建 vs digest/输入/次数/重复/脏 run 反例；verify_release（正常/伪造签名引用仍 signature_verified=0/篡改 hash/magic/签名摘要/manifest_root/签名引用/commit/制品集合/dev 镜像/缺签名/缺 REPRODUCIBLE）；publish_release 成功/幂等/不可复现拒绝且无可验证发布残留 | 39 | pass 39/39 |
| M6b-P06 | 先决（控制代不更大/无隔离证据 → writers_not_isolated 零状态变化）；历史（未知锚点/previous 非祖先 → recovery.history）；正例 crash rebuild（全部绑定、cache 缺 → COMPLETE、计数/flags/锚点/ledger seq/重开 list 0）；normal 缺 cache → cache_required；normal 有 cache → COMPLETE；crash cache 不一致 → ISOLATED/material_mismatch/first_diff=7；anchor 快照缺失 → 阻断；AUTH 缺失 → AUTH_MISSING/binding_auth_state=ABSENT；TYPE 缺失/foreign → recovery.type_binding；DISPOSAL/MODE 缺失 → 默认处置记录+仅受限+COMPLETE；MODE 过期 → 仅受限不升级；实例登记真实 codec：ALIVE（不重建）、image 不符、UNVERIFIABLE、登记缺失、摘要不符；LOST+制品核验重建、无 artifacts ops → artifact_unavailable、制品不符 → artifact_mismatch；D-4 base 类型 retirement 记录发布/读回 magic LVMPS-RT/fail-closed recovery.type_binding | 45 | pass 45/45 |
| M6b-P07 | 2x2 无 probe（幂等→REPLAY_REAUTH、非幂等→SKIP_PENDING、未决不 COMPLETE）；probe 结果（NOT_HAPPENED→NOT_PERFORMED、COMPLETED→CONFIRMED+COMMITTED、PARTIAL/INDETERMINATE/EVIDENCE_UNAVAILABLE/全部拒答→AWAIT_EVIDENCE）；回填（目标/版本不符整批拒绝零变更、一致重复幂等、冲突隔离+同批一致项仍应用、COMMITTED/ROLLED_BACK 语义、重开持久）、待定/账本重开；对账四类（意图无提交→VERIFY_TXN/INCOMPLETE、提交缺结果→RECORD_RESULT/INCOMPLETE、引用缺失→BLOCK_WRITES/BLOCKED、摘要不一致→ISOLATE/ISOLATED），组合与计数、RESOLVED+证据→COMPLETE；移交（控制代不更大、未确认、未知 op、成功 transferred/remaining/handover_ref/新旧责任/重开持久、无待定项 → handover）；只读存储下 run 非 OK 且不 COMPLETE | 44 | pass 44/44 |
| M6b-P08 | 故障注入：fsync_file/fsync_dir/rename/write/ENOSPC/短写（短写被重试后服务完整内容或拒绝，不产生截断对象）/commit_fail/commit_unknown（对象/绑定：不报完成、persisted=0、UNKNOWN）、日志 fsync 失败、归档失败源保留、只读；外部依赖前提移除：PATH 去 git 后 commit 显式失败且 ref 不动、结构写不报完成、git 恢复后可用 | 27 | pass 27/27 |
| M6b-P09 | 静态面 S1–S13：计划/oracle/依赖登记存在与焦点；M6b 头自包含；探针仅公共/本地/标准头；不读旧 expected/内部树；范围诚实（不关闭、MPS 映射、U2/U3/U4）；探针注册表；契约/常量；无删除 API；用户 ABI 隔离；oracle 独立；独立模型复算；依赖登记且实现无验签/网络调用； documented 入口白名单 | 13 | pass 13/13 |
| M6b-P10 | 运行器/诊断诚信 R1–R9：零判据/空检查 fail、超时/信号/启动失败分类、负例四条件、计数公式、append-only run 目录、变异对照、blocked-only、post-check 强制 fail、scope/planning 诚实 | 9 | pass 9/9 |

合计：**442/442**（P01–P08 420 C + P09 13 静态 + P10 9 自检）；P09/P10 在 planning 与 real-abi 均运行。

## 3 发现并闭环的缺陷（交实现 lane 修复，验证方不改实现）

| 编号 | 发现 | 证据 | 状态 |
|---|---|---|---|
| V-M6b-01（对应 store A） | `artifact_release.c` manifest decode 对 payload 内非 NUL 切片（commit/artifact name）调用 strlen 型校验 → 任何规范 LVMPS-RM 清单 `verify_release`/`publish_release` 均报 `release.malformed`/越界读风险 | P05：独立模型与实现 encode 字节逐字节相等（equal=1），随后 verify 返回 E_TYPE_MISMATCH/release.malformed | **已修复**（decode 按 (ptr,len) 校验并复制 NUL arena；P05 39/39） |
| V-M6b-02（对应 store B） | `manifest_serialize` 在拷贝 payload 前计算 `info.content_digest` → encode 返回的 content_digest 不是清单字节 SHA-256 | P05：encode 字节相等但 content_digest 与独立 SHA-256 不符 | **已修复**（先 memcpy 再算；P05 独立对照通过） |
| V-M6b-03（对应 recovery R-1） | `stage_instances` 将 D-3 解码出的空串 `signature_ref=""`（非 NULL）直接交给 `verify_image_artifacts`；dev 镜像要求 NULL → dev 镜像 LOST 实例一律 `recovery.artifact_mismatch` | P06 instance.lost_rebuilt（err=11 state=BLOCKED rebuilt=0；制品完整） | **已修复**（最新源码 P06 LOST 重建通过） |
| V-M6b-04（对应 recovery R-2） | `lv_recovery_report.ledger_writer_id` 未赋值恒 0 | P06 positive.anchor_echo（writer=0） | **已修复**（最新源码 P06 writer 非零） |

验证方自身模型的修正（不属实现缺陷，记录独立性）：独立模型最初对非连续 header||payload 哈希（LVMPS-RM manifest_hash、LVMPS-TS snapshot_hash、LVMPS-BR record_hash）按连续内存计算，已按各头规范修正为 header[0..N] 与 offset 64 payload 分别哈希；P05 与实现字节对照、P03 真实快照解析随即通过。

## 4 澄清/契约歧义

- L0-M6b-01：rollback 无变化 = `LV_E_TYPE_MISMATCH/TYPE_MISMATCH/git.no_change`（P04 精确断言通过）。
- 缓存逻辑键含 `cache_digest`：不同内容对应不同 key，各自独立共存；同 key 异内容仅伪造/碰撞摘要可触发，按 `cache.corrupt` 拒绝（P02 以 bad_digest 验证）；`cache.conflict` 为防御路径，不作正例断言。
- P08 short_write：实现以重试完成完整写入（读回 5 字节完整内容、digest 正确、persisted=1）——视为正确处理（不产生截断对象）；oracle 允许“正确重试完成”或“显式拒绝”。
- P05 不可复现发布：构建与清单制品不符时实现返回 `release.artifacts`（先于 build 证据检查）而非 `build.not_reproducible`；两者均为拒绝且不产生发布，oracle 接受任一拒绝 token，并要求无成功发布/不可 verify 通过。
- D-3/D-4 内部 codec（登记/待定账本/retirement）由实现版本化；验证方按文档化构造 helper 生成合法输入并独立核对公开 magic/digest/锚点/行为，不把内部 codec 字节当 oracle；日志 checksum 规范布局未在公共头固定，仅验证非零/稳定/损坏检测。

## 5 未覆盖与限制（显式）

1. **快照导入重导出首差异正例**（`recovery.snapshot_mismatch`/first_diff kind=SNAPSHOT）：需第二合法 registry 状态（注册用户类型/CIC 模型，依赖内部 CIC 前端），公共 ABI 无法构造；未伪造通过。已覆盖快照锚点缺失阻断与 M2 导入/重导出独立字节校验（P03 独立 LVMPS-TS，P06 snapshot.anchor_missing_blocks）。注：signoff run 的 P06 探针显示名仍沿用“快照首差异”标题（配置在 signoff 后改为“快照锚点”），实际断言以 §2 表与 result.json cases 为准。列为可验证性缺口/未覆盖，不关闭 MPS。
2. **用户类型 retirement 后不复活正例**：同上需用户类型；已覆盖 base 类型 retirement 记录发布/读回/fail-closed（P06）与 M3 retire 语义（M3 证据）；用户类型持久 tombstone 正例列为未覆盖。D-4 结构记录持久化/恢复应用与冲突 fail-closed 已按公开面验证到基类型与缺失/冲突路径。
3. 真实多进程/控制进程 SIGKILL/唯一控制代/存活实例上下文（M6c/M8）、真实 outbox/外发/收据/五故障切面（M6a）、D/R/V 依赖视图（M5）、M7 Python 桥、隔离/性能/TSan（M8）不在 M6b。
4. 真实 GitHub Releases/独立制品区承载与发布流程（U2）、签名形式/密钥/信任锚/真实验签（U4）：仅验证本地发布区机制、签名引用形状/摘要一致与“不验签/签名存在≠信任”；U2/U4 外部未关闭。
5. 断电/介质耐久（U3）：WSL 非真实断电；只验证进程内写/同步/提交失败、外部撕裂尾/中段损坏、重开与 POWERLOSS_UNVERIFIED 声明；不外推任意 Linux。
6. M2 类型语义/CIC 判定与 M4 授权相对权威规则不重新证明；M6b 验证容器字节、存储、恢复对接与绑定枚举/状态/代际/锚点。
7. 验证方未执行 M6b 之外测试；旧 309/实现预期表不计。
8. 正式 signoff 数字/run-id/SHA/证据见 §6；预冻结直跑与 dry run 仅作过程记录，不计最终签收。

## 6 正式 signoff 记录

- 命令：python3 tests/v111/independent/m6b/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6bv-signoff
- run-id：20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01
- 时间：2026-12-18T23:07:32Z 起（UTC）；commit e1f1a39dc7b5057e27a200eda804ed88c39ea408；dirty=true；tree_hash 897efd7422287c78（run 开始；报告文件可更新）；build_dir /var/tmp/lv-mps-m6bv-signoff/lib。
- 产物 SHA：lib 88cdd725…66b9b、libcic 360eb27c…6aa83、kplug 7 项（见 env.md/result.json）与 lead 冻结值逐项一致。
- 结果：P01 59/59、P02 58/58、P03 51/51、P04 97/97、P05 39/39、P06 45/45、P07 44/44、P08 27/27、P09 13/13、P10 9/9 = 442/442；EU1–EU9 全通过；MPS-12/14/15/18/32/54 切片通过；SIGNOFF_RC=0。
- 证据：runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/{env.md,result.json,summary.md,raw/*.log}（append-only；raw 含构建日志、每个探针 stdout/stderr、rc/信号/超时/耗时、二进制/脚本 SHA）。
- 未覆盖：见 §5 与 result.json.uncovered（不关闭 MPS/G 门；U2/U3/U4 外部；快照重导出首差异正例与用户类型 tombstone 正例因公共 ABI 不可构造记未覆盖）。

## 7 证据索引

- **正式 signoff**：audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/。

- 计划/oracle：`audit/verification/v111/M6b/acceptance-plan.md`、`oracle/O1–O9`、`evidence-template.md`、`dependency-registry.md`。
- 预冻结 planning run：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-f49bc1b5-planning-01/`（P09 13/13、P10 9/9；非验收）。
- 预冻结 real-abi dry run（非最终 signoff，工作树 f49bc1b5）：`audit/verification/v111/M6b/runs/20261219-e1f1a39dc7b5-dirty-f49bc1b5-real-abi-01/`（P01–P10 全 pass，EU1–EU9 全通过，exit 0；等冻结后以新 run-id 复跑）。
- 预冻结直跑（非证据 run，仅调试）：`/var/tmp/lv-mps-m6bv-compile`（私有构建/探针/scratch）；日志 `/var/tmp/m6b_compile.log`、`/var/tmp/m6b_b.log`。
- 工具/探针源：`tests/v111/independent/m6b/`（README、config、probes、scripts）。
- 最终签收 run：`audit/verification/v111/M6b/runs/<signoff-run-id>/`（冻结后生成）。