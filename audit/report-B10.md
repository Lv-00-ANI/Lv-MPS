# report-B10 · 规格 §10 存储层（逻辑层：段归档 + 锚点 + 缓存重建等价）

> **本层实现的是逻辑层。** 所有持久化都经过 lv_store_io 的三个回调（read / write / list）；
> **真实文件系统绑定是 lv_store_io 的一个实现**，不在本批（B10）范围内。
> 三条理由（写进设计，不只是承诺）：
> 1. **逻辑可测**：内存 IO 就能跑全部判据，不需要真实文件系统；
> 2. **平台无关**：未来 io_uring / POSIX / 内存都能接同一张脸；
> 3. **IO 失败必须能注入**：崩溃恢复的正确性主要靠「IO 半途失败」来验，
>    直接调文件 API 就注入不了 —— 可注入性是正确性的前提。
>
> 论域版本：DOMAIN-1（audit/domain-registry.md）。
> 规格版本：LV-MPS-ENG-SPEC-001@v1.2。

| 字段 | 值 |
|---|---|
| package | B10 规格 §10 存储逻辑层：段归档 + 锚点（I-S1 / I-S3）+ 缓存重建等价（I-S4）+ 三平面边界（§10.1，缓存不得成为事实来源）。实现 src/kernel/store.c 与 src/kernel/store_internal.h（**非 ABI 内部头**：lv_mps.h 为共享只读头，本批不改），内存 IO 参考绑定 + 故障注入，1 个单测 + 7 个必须失败负例。**逻辑层；真实文件系统绑定是 lv_store_io 的一个实现，未实现。** |
| 论域版本 | DOMAIN-1（audit/domain-registry.md；绑定 LV-MPS-ENG-SPEC-001@v1.2） |
| 可写文件 | 1. src/kernel/store.c（新建，75784 B，2515 行）<br>2. src/kernel/store_internal.h（新建，26587 B，422 行，非 ABI 内部头）<br>3. tests/unit/test_store.c（新建，80263 B，2140 行，901 检查）<br>4. tests/negative/neg_store_archived_rewrite.c（新建，7104 B）<br>5. tests/negative/neg_store_anchor_chain.c（新建，9636 B）<br>6. tests/negative/neg_store_anchor_format.c（新建，4232 B）<br>7. tests/negative/neg_store_rebuild_mismatch.c（新建，8589 B）<br>8. tests/negative/neg_store_cache_as_fact.c（新建，8719 B）<br>9. tests/negative/neg_store_io_partial_write.c（新建，8658 B）<br>10. tests/negative/neg_store_history_nonprefix.c（新建，8385 B）<br>11. audit/report-B10.md（本文件）<br>共享文件 Makefile / scripts/ / src/lv_mps.h / src/kernel/sync.h / 其它既有 src/**/*.h **均未改动**（make 的 wildcard 自动收编 src/*/*.c，无需改 Makefile）。 |
| 命令 | 1) 构建前锁检查：mingw32-make lock-check（输出 [lock] free）。<br>2) 全量验收：mingw32-make lock-check（=[lock] free）后执行 mingw32-make clean test（仓库根 C:\Users\xingg\Desktop\lv-MPS；输出重定向落 %TEMP%/b10-final.log；MAKE_EXIT=0）。<br>3) 隔离单测：cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_store.c build/liblvmps.a -o build/test_store.exe；build/test_store.exe。<br>4) 隔离负例：对 tests/negative/neg_store_*.c 逐个 cc（同上 flags）链接 build/liblvmps.a 并运行；正确实现必须 exit 非 0。<br>5) 变异测试（私有临时目录 build/b10-mut/，不落仓库源码；mingw32-make clean 会删除该目录）：把 src/kernel/store.c 副本按单点文本替换成 7 个变异体，cc -c 后与 build/liblvmps.a 一起链接配对负例 / 对照负例 / tests/unit/test_store.c，运行取退出码与 FAIL 数。<br>6) 零 malloc 证据：nm -u build/kernel/store.o。 |
| 退出码 | 0（最后一条命令 mingw32-make clean test；证据：日志末行 [all tests passed]，FINAL_EXIT=0） |
| 产物证据 | 全量日志 %TEMP%/b10-final.log（命令 mingw32-make clean test，**MAKE_EXIT=0**；日志 746 行）。锚点行计数（不含 make 回显脚本文本）：[unit] 段落 **22** 个、[negative] 段落 **228** 个、[adversarial] 段落 **48** 个、**OK: failed as expected 228 行**、FAIL: unexpectedly passed **0** 行、BUG FOUND **0** 行、[all tests passed] **1** 行。单测 test_store: **901 checks, 0 failed**。新增 7 个 neg_store_* 在 make 中全部 OK: failed as expected（隔离运行逐个 exit=1）。证据文件：%TEMP%/b10-final.log、%TEMP%/b10-final.exit（MAKE_EXIT=0）、%TEMP%/b10-mutation-result.txt。<br>构建产物（2026-12-10 03:37~03:39 采集）：build/liblvmps.a | 1027758 B | 03:37:01 | 1AEEA420A0C91DD950EBC35BFF9047B4BF5C6FAC09C2569B9DE7A36211063838；build/test_store.exe | 655413 B | 03:37:34 | 7CD44697CA8154571001351D89A66045A856F0A41FE70117D0826F6404AD863B；7 个 neg_store_*.exe 见 §H.3。<br>文件时间戳与 sha256（2026-12-10 03:24 采集，源码冻结后未再改）：<br>src/kernel/store.c | 75784 B | 2026-12-10 03:16:48 | 5BBCEC838A4891277BEB248FC65344E25D0237203666D895FF461986FC22CED3<br>src/kernel/store_internal.h | 26587 B | 03:08:30 | C923273321FE407CD653444BC58DCEDF3C0D25379901512A0345C8166698FBBA<br>tests/unit/test_store.c | 80263 B | 03:17:40 | 4F3D93D000976D7E1FD4442860EC4D7573937E7423B73C9A24C446806D7490AD<br>7 个负例逐一 sha256 见「负例哈希清单」<br>构建产物（最终全量后采集）：build/liblvmps.a、build/test_store.exe、build/neg_store_*.exe 时间戳与 sha256 见 §H.3。<br>零 malloc 证据：nm -u build/kernel/store.o 只余 lv_arena_alloc / lv_cs_* / memcpy / memcmp / memmove / memset / strcmp / strchr / strncmp / strlen / snprintf，无 malloc/free/calloc/realloc。 |
| 不变量覆盖 | **I-S1 版本库历史永不改写**。载体形态：一个提交 = 一个对象（segments/<段名>/<8 位序号>），提交对象写出后没有任何写路径再碰它（append 只写新的最大序号对象；archive 只写新段首提交对象一次 write）；段内序号必须连续 0..max；open 全量校验每条记录的 magic/长度/seq/parent/crc/内容标识，唯一容忍「最后一个对象无效 = 撕裂尾部」并整体丢弃（§10.7 原则）。判法：任意操作前后旧段对象集合（名字/字节/数量）逐字节相等；旧段可读提交 id 序列是归档前序列的前缀；中间提交被改写/换成另一链合法记录/截断/换位/换尾全部 E_INTERNAL；撕裂尾部丢弃后读出的就是前缀。单测 test_history_prefix_and_bytes / test_archive_old_bytes_unchanged / test_open_full_scan_tamper / test_torn_tail_and_retry；负例 neg_store_archived_rewrite / neg_store_history_nonprefix；变异 m2 / m7。<br>**I-S3 段间锚点存在、因果链不断**。载体形态：非根段首提交是锚点提交（空载荷 + 结构化 anchor 字段），文本逐字 Encoded「Continues-From: <旧段名>#<16 位小写十六进制提交标识>」；活跃段 = 锚点链末端（由引用关系导出，不设独立指针文件）；open 校验锚点格式、前驱存在、前驱最后一个提交 id == 锚点 id、恰一个根段与一个末端、从末端回溯覆盖全部有效段（无环/无第二棵树/无孤儿链）。判法：从最新段回溯可达最旧段且每步前驱段号恰为 cur-1；锚点缺失/断链/错接/双末端全部 E_INTERNAL；锚点格式**逐字**校验（前缀、段名合法、# 位置、恰 16 位小写 hex、无尾随字符）。单测 test_archive_anchor_semantics / test_chain_walk / test_open_chain_errors / test_anchor_format；负例 neg_store_anchor_chain / neg_store_anchor_format；变异 m1 / m6。<br>**I-S4 缓存重建须与原缓存规范字节等价**。载体形态：重建函数吃「类型快照 + 实例注册表」，产出规范缓存字节（版本绑定头 type_id / type_version / content_hash / cache_digest / created_by + 规范约束集正文）；重建不读 cache 平面；校验先校验 content_hash 链（快照对象内容哈希 == 对象名）再逐字节比对；不等 -> E_INTERNAL + 首个差异偏移。判法：重建字节 == 磁盘缓存字节（任意次、任意调用顺序）；缓存由另一快照构建、摘要/正文/头部字段被篡改、对象被截断、版本绑定不符 -> E_INTERNAL 且 first_diff 精确；相等时 first_diff = SIZE_MAX；恢复原缓存后重新通过；校验是只读的（write_calls 不变）。单测 test_cache_build_verify / test_cache_mismatch_first_diff / test_cache_not_fact_source / test_snapshot_plane / test_instance_registry；负例 neg_store_rebuild_mismatch / neg_store_cache_as_fact / neg_store_io_partial_write；变异 m3 / m4 / m5。<br>**§10.1 三平面边界（缓存不是事实来源）**。载体形态：本层没有任何「把 cache/<id> 直接用作约束集」的接口；cache_verify 的唯一成功路径是先重算再比对；cache 生命周期绑定实例（实例不在注册表 -> E_STALE_HANDLE，不采信）；三平面名字/回滚方式落成 lv_store_plane_name / lv_store_plane_rollback 可机械核对。判法：快照 content_hash 链断后缓存自洽但必须被拒绝；缺失实例/悬空快照/版本不符全部拒绝；校验不写 cache。负例 neg_store_cache_as_fact；单测 test_plane_table / test_cache_not_fact_source。<br>**§9.3 / §10.7 IO 失败语义**。载体形态：IO write 契约（失败后对象内容只能是请求内容的前缀）+ 所有 IO 错误原样上抛 + 内存视图只在 write 成功后推进 + 撕裂尾部丢弃 + 同序原地重试。判法：半途失败（0/1/12/len-1 字节）append/archive/cache_build 一律不返回 LV_OK 且不推进内存视图；旧提交不被破坏；整段落盘后报错照常上抛（结果未知，不谎报成功）。单测 test_io_memory_contract / test_torn_tail_and_retry / test_archive_write_failure；负例 neg_store_io_partial_write；变异 m5。 |
| 违规样例 | 7 个必须失败样例（mingw32-make test 全部报告 OK: failed as expected，逐个 exit=1）：<br>1. tests/negative/neg_store_archived_rewrite.c — I-S1：归档后旧段被改写（字节/对象数/可读序列变化）、归档写次数 > 1（归档路径动旧段）。<br>2. tests/negative/neg_store_anchor_chain.c — I-S3：锚点缺失/断链/错接/双末端/回溯不可达根，或这些篡改仍能打开。<br>3. tests/negative/neg_store_anchor_format.c — §10.3 锚点格式：23 种非法形态（15/17 位、大写 hex、非法段名、双空格、尾随垃圾、双 # 等）被接受即违规。<br>4. tests/negative/neg_store_rebuild_mismatch.c — I-S4：「重建结果与原缓存不等却报成功」、差异不可定位/定位错、摘要/正文/截断篡改被接受、恢复原缓存后仍失败。<br>5. tests/negative/neg_store_cache_as_fact.c — §10.1/§6.8：快照被改写（content_hash 链断）后缓存仍被采信、实例不在注册表仍被采信、悬空快照仍成功、版本绑定不符仍成功、校验写入 cache 平面。<br>6. tests/negative/neg_store_io_partial_write.c — §9.3/§10.7：IO 半途失败后 append/archive/cache_build 报成功，或失败后把未落盘提交算作已提交 / 破坏已提交历史。<br>7. tests/negative/neg_store_history_nonprefix.c — I-S1：历史被改成非前缀的六种最小形态（换链记录/换 seq/互换/截断/改归档段末提交/换后继）仍能打开。<br>判别力证据（变异测试，7/7 DETECTED）见 §C：每个变异都让配对负例 exit 0（违规被观察到）且对照负例保持 exit 1、单测变红。 |
| 未完成 | 1. **真实文件系统绑定未实现**：lv_store_io 的 POSIX/io_uring 实现（目录布局、fsync、原子替换、目录枚举）不在本批。本层用内存参考绑定 + 故障注入验证全部判据；文件系统绑定是同一张脸的另一实现。<br>2. **日志平面（§10.4–§10.7）的磁盘绑定未实现**：按任务/写入者子文件、物理时间戳与排序键、条目帧、merged.log 合并、子文件删除；B7-b 的内存日志已承载 §9 语义与 I-S2（已达成），磁盘绑定属同一 IO 脸的未来实现。<br>3. **归档触发策略与日志管理插件（§10.3 可配四条件 / §10.8 四条约束）未实现**：本层只提供手动 archive 原语；「提交数/体积/时间阈值」与「只能归档已确认可归档、删除前必须归档、操作本身记日志、不可删未完成事务日志」属管理插件。<br>4. **缓存生命周期删除（§6.8「实例不在则删除」）未实现**：IO 抽象没有删除原语（§10.8 也把删除留给人工）；本层对缺失实例的缓存返回 E_STALE_HANDLE（不采信），不清理。<br>5. **并发写者未实现**：单写者假设（无锁、无 CAS）；两实例并发 append 同一活跃段会覆盖同一序号对象（见 §F 破坏情况 1）。<br>6. **open 全量校验是 O(历史字节)**：每个提交都验 crc/内容标识/seq/parent；无 trusted-mode / 增量校验快路径（大历史启动代价已登记）。<br>7. **内容标识与摘要用 FNV-1a 64（非密码学哈希）**：碰撞概率工程上可忽略，但不提供抗伪造保证；对抗性依赖 CRC + 内容标识 + 链三重。<br>8. **实例注册表上限 256（registry_load）**：规格未规定上限；超限 E_ARENA_FULL 显式拒绝。<br>9. **未做白盒「arena 分配失败」注入**：capacity 上限路径（E_ARENA_FULL）有覆盖，但 arena 分配在固定大 arena 下不可注入。<br>10. **段内提交数上限 1e6 / 段数上限 64 / 载荷 1 MiB / 快照 128 KiB / 缓存 256 KiB**：规格未规定，均为显式拒绝而非静默截断（与 journal 写入者上限同口径）。<br>11. **本批未新增 adversarial 独立证伪用例**（属 k-verify 职责、不在本包写区）：判别力由 7 组单点变异 + 配对/对照负例 + 单测变红承担（§C）。 |
| 降级说明 | 1) **存储对象布局偏离目录形态**：§10.3/§10.9 的 segments/<段名>.git + repo/ 目录被映射为「段 = 名字空间；提交 = 单对象 segments/<段名>/<8 位序号>；活跃段 = 锚点链末端（无独立指针文件）」。理由：IO 抽象只有 read/write/list，没有 rename/delete；任何「归档时移动/复制旧段」的实现都会引入第二个事实来源，与 I-S1 冲突；活跃段由引用关系导出恰与 §10.3 自身注记「这与层号由引用关系导出同构」同构。文件系统绑定可把链末端软链为 repo/ 以满足目录外观。<br>2) **锚点载体**：§10.3 的「首提交带尾注」实现为「非根段首提交 = 空载荷锚点提交，anchor 为结构化字段」，文本逐字为 Continues-From: <旧段名>#<提交标识>。归档 = 写新段首提交一次 write（单次写即提交点），旧段不移动/不复制/不重写。代价：每次归档产生一个空载荷锚点提交（可读提交数 = 用户提交数 + 1），由 lv_store_segment_user_commits 暴露区分；「只有锚点提交的段」不可再归档（E_NOT_READY）。<br>3) **IO write 契约强于普通文件写**：本层要求「失败后对象内容 = 请求内容的前缀」。真实绑定必须用 tmp+rename 或「追加 + fsync」实现；若绑定失败后把内容改写成非前缀，本层把段判为不可读（拒绝打开，而不是静默接受错数据）。<br>4) **「结果未知」语义**：write 返回错误但整段已落盘时，append/archive 仍返回错误（不谎报成功），但下一个 open 能看到该提交/已归档段。这是 IO 契约允许的合法形态（负例中显式钉住，不隐瞒）。<br>5) **等价尺度（§9.11）**：I-S4 的「规范字节等价」= 整个 cache 对象的字节（含头与摘要）；差异定位 = 首个不同偏移，长度不同时取 min(len)。不做语义等价（键序等语义已由规范编码消解；更宽松的等价会让「缓存不纯」漏检）。<br>6) **三态未用于本层 API**：本层命令用 lv_err 成功/失败，不用 lv_tri；理由：存储命令没有「无法判定」的第三种结果（输入缺失给 E_STALE_HANDLE，若允许 tri 反而可能把「对象不存在」降格成「待定」）。三态用于判定器/报告层（A3/B7），本层不冒充。<br>7) **哈希算法**：content_hash / cache_digest / 提交 id 用 FNV-1a 64（非密码学）；规格未规定算法，内容寻址语义（内容 = 名字）成立，抗碰撞不声明（见「未完成」7）。<br>8) **instances/ 平面可覆盖**：lv_store_instance_put 整体替换同名记录。它是运行时注册表在磁盘的下沉（§6.8 布局），不是版本库历史；真相由 §9 恢复流程保证。<br>9) **类型快照编码为本层内部规范**（magic LVTS1 + 层序列 + 键/掩码）；规格未规定快照序列化格式，本层只要求「同样输入 -> 同样字节」，encode/parse 双向自校验。<br>10) **段内序号与提交 id 的绑定**：提交 id = 对除 id/crc 外全部字段（seq / parent / anchor / payload）的 FNV-1a 64；同一内容序列在任何库上产生同一组 id（单测钉住），这是 I-S1「按 id 序列比较前缀」的前提。<br>11) **归档空段拒绝（E_NOT_READY）**：规格未规定「空段归档」；本层取「没有可归档的新历史就不归档」，避免制造无意义的空段。<br>12) **reanchor 提交 payload 允许非空**：本层写出的锚点提交 payload 恒空；读取侧不强制（保持向前兼容），仅强制 seq==0 才能带 anchor。 |

---

## A. 接口注释 ↔ 规格原文逐条核对（派单硬要求）

> 结论：接口注释与规格原文逐条一致；**3 处规格未规定处按工程决定实现并登记**（物理布局映射、锚点载体形态、哈希算法），**2 处规格有缺口**（G-B10-1..G-B10-2 见 §E）。没有「按错的规格实现」的条款。

| # | 接口注释 / 派单口径 | 规格原文位置与内容 | 结论 / 处置 |
|---:|---|---|---|
| 1 | store_internal.h 头：本层是逻辑层，所有持久化经 lv_store_io 三回调；真实文件系统绑定是该 IO 的一个实现 | 规格 §10 无 IO 抽象条款（§10 是存储语义；物理实现未规定） | **规格未规定，工程决定**：派单硬要求；三条理由写进本报告开头。不影响任何规格语义。 |
| 2 | lv_store_open：「打开是只读的，不调用 write」 | §10.1 版本库 = 核心结构；§9.2 恢复流程「读日志 -> 检查实际状态」 | 一致（读取路径不改库）。本层把「只读」做成可观测判据（单测以 write_calls 不变断言）。 |
| 3 | append：「回滚 = 新提交，不是检出旧提交」 | §10.2 表格逐字：回滚 = 反向提交或新提交覆盖；历史永不改写 | 一致。提交对象只写一次，append 不重写旧对象。 |
| 4 | archive：「旧段不移动、不复制、不重写；归档 = 写新段首提交一次 write」 | §10.3「分段。历史太长就归档旧仓库，开新的不继承历史」；§10.2 历史永不改写 | 语义一致；**物理形态偏离**（规格给 segments/<段名>.git + repo/ 目录，本层给段名字空间 + 链末端），见降级说明 1。 |
| 5 | 锚点文本：「Continues-From: <旧段名>#<提交标识>」 | §10.3 段间锚点原文 | **逐字一致**（前缀/段名/‘#’/16 位小写 hex/无尾随；负例 23 种非法形态）。规格未规定「提交标识」的形式，本层取内容标识（降级说明 10 / 缺口 G-B10-6）。 |
| 6 | 「活跃段 = 锚点链末端，由引用关系导出」 | §10.3「这与层号由引用关系导出同构 —— 段是新层，锚点是跨层引用」 | 一致（同构构造）；规格的 repo/ 目录外观由文件系统绑定用软链满足。 |
| 7 | 「归档触发条件可配（提交数/体积/时间/手动）」 | §10.3 归档触发条件（可配）：建议体积与提交数双阈值 | **未实现策略**（属管理插件 §10.8），本层只提供手动 archive 原语；登记「未完成」3。 |
| 8 | 缓存版本绑定五字段：type_id / type_version / content_hash / cache_digest / created_by | §6.8「缓存必须携带版本绑定」五个字段逐字 | 一致（缓存头逐字段 + created_by 固定生成者串，见缺口 G-B10-3）。 |
| 9 | 「缓存崩溃后不可信任，必须从 types-snapshot + 实例注册表重建」 | §6.8 原文 | 一致；重建签名以「快照 + 注册表」为唯一输入，不读 cache 平面。 |
| 10 | 「重建结果必须与崩溃前缓存规范字节等价，否则拒绝加载并要求重建」 | §6.8 原文 + 判据「先校验 content_hash 链，再与重建结果比对摘要」 | 一致；校验顺序照原文（快照内容哈希先验，再逐字节比对）；违规样例照原文（直接信任磁盘缓存）。 |
| 11 | lv_store_cache_verify：「缓存是实例的一部分，实例不在则缓存不得被采信」 | §6.8 缓存属性表「生命周期：跟实例注册与状态绑定；实例不在则删除」 | 一致（缺失实例 -> E_STALE_HANDLE）；**删除未实现**（IO 无删除原语，降级说明 / 缺口 G-B10-4）。 |
| 12 | 「一提交 = 一对象；撕裂尾部整体丢弃」 | §10.7「不完整条目整体丢弃（当作未开始）」；§10.2 只增不改 | 原则一致（载体从日志条目推广到提交对象，同精神；不是规格对存储层条目的逐字要求，已在降级说明注明）。 |
| 13 | 「IO 写入半途失败不得报成功」 | §9.3 非原子文件写入「可能写一半」；§10.7 不完整条目丢弃 | 一致（派单硬要求：错误可注入）；本层把「失败 = 内容为前缀」写成 IO 契约（降级说明 3）。 |
| 14 | 「三平面：版本库/日志/缓存；回滚 = 新提交 / 按 §9 恢复 / 直接删重建」 | §10.1 表格逐字 | 一致；落成 lv_store_plane_name / rollback 三个纯函数 + 单测。**日志平面**本批只引用 B7-b 的内存实现（I-S2 已达成），磁盘绑定未实现（未完成 2）。 |
| 15 | 「本层不得让缓存成为事实来源（缓存只能由前两者重算）」 | §10.1 缓存特性「可重算」；§6.8「崩溃后不可信任」 | 一致：本层**没有** cache -> 约束集的直接读取接口；唯一成功路径是「先重算再比对」；负例 neg_store_cache_as_fact。 |
| 16 | 错误码只用 lv_mps.h 既有闭集 | §14.7「每个码必须有发射点与判据；未被发射的码不加」 | 一致（本层不新增码；发射点见 §D）。「对象不存在」用 E_STALE_HANDLE 属工程映射（缺口 G-B10-8）。 |
| 17 | 「热路径零 malloc，全部内存取自调用方 arena」 | §7.7 热路径内存（per-call arena） | 一致（nm -u 无 malloc 族）；重建图用调用方 scratch arena。 |
| 18 | 「补充：本层单写者假设」 | 规格 §10 未规定多写入者；§10.5 的多写入者子文件是**日志**平面 | 存储层并发未规定；本层登记为调用方义务（破坏情况 1）。 |

---

## B. 规则 → 单测 → 违规样例 → 变异 对照

| 规则（编号） | 判据 / 契约 | 单测（tests/unit/test_store.c） | 必须失败样例 | 变异 |
|---|---|---|---|---|
| R1 IO 抽象契约 | read 查长度/容量不足/缺对象；write 覆盖/空对象/半途前缀；list 前缀；故障可注入 | test_io_memory_contract | neg_store_io_partial_write | m5 |
| R2 新库 / 参数 / 只读打开 | 0 段、活跃段名 repo、open 不写、回调缺失 E_INTERNAL | test_open_validation_and_fresh | （边界；单测） | — |
| R3 append/读取/确定性 | 提交 id 确定、seq 连续、载荷容量语义、坏句柄 E_STALE_HANDLE | test_append_and_read | （边界；单测） | — |
| R4 I-S1 前缀语义 | 旧对象字节不变；可读 id 序列是前缀 | test_history_prefix_and_bytes | neg_store_archived_rewrite / neg_store_history_nonprefix | m2 |
| R5 I-S1 全量扫描检测篡改 | 中间记录改写/换链/换位/截断 -> E_INTERNAL；仅尾部容忍撕裂 | test_open_full_scan_tamper | neg_store_history_nonprefix | m2 |
| R6 I-S3 归档 + 锚点 | 新段 + 首提交锚点格式逐字 + 指向前驱最后提交；空段/重名/非法名拒绝 | test_archive_anchor_semantics | neg_store_anchor_chain / neg_store_anchor_format | m1 / m6 |
| R7 I-S1 旧段字节前后一致 | 归档后对象集合逐字节不变；归档写次数 = 1 | test_archive_old_bytes_unchanged | neg_store_archived_rewrite | m7 |
| R8 I-S3 链回溯 | 从最新段到达根，每步前驱 id 相符 | test_chain_walk | neg_store_anchor_chain | m1 |
| R9 I-S3 断链/多根/多末端 | 缺前驱/双根/双末端/锚点错接/序号有洞/畸形名 -> E_INTERNAL | test_open_chain_errors | neg_store_anchor_chain | m1 |
| R10 撕裂尾部与重试 | 半途失败丢弃尾部成前缀；同 seq 可重试；整段落盘后报错仍上抛 | test_torn_tail_and_retry | neg_store_io_partial_write | m5 |
| R11 归档写失败语义 | 半途失败不推进段数；重开忽略无效段对象；同名可重试 | test_archive_write_failure | neg_store_io_partial_write | m5 |
| R12 段数容量 | 64 段上限显式 E_ARENA_FULL | test_segment_capacity | （边界；单测） | — |
| R13 锚点格式 | 合法接受、23 类非法拒绝、失败不写输出 | test_anchor_format | neg_store_anchor_format | m6 |
| R14 类型快照平面 | 内容寻址幂等、内容哈希链校验、编码校验、空快照合法 | test_snapshot_plane | neg_store_cache_as_fact | m4 |
| R15 实例注册表 | 唯一 id/type_id 非零/容量/加载/畸形对象 E_INTERNAL | test_instance_registry | neg_store_cache_as_fact | m4 |
| R16 I-S4 重建/校验 | 重建字节 == 磁盘缓存；版本绑定五字段；校验只读；缺缓存/缺实例 E_STALE_HANDLE | test_cache_build_verify | neg_store_rebuild_mismatch | m3 / m4 |
| R17 I-S4 差异定位 | first_diff 精确（正文/摘要/版本/截断/magic）；相等时 SIZE_MAX | test_cache_mismatch_first_diff | neg_store_rebuild_mismatch | m3 |
| R18 §10.1 缓存非事实来源 | 快照链断/实例缺失/悬空快照/版本不符全部拒绝 | test_cache_not_fact_source | neg_store_cache_as_fact | m4 |
| R19 上限 / 拒绝 | 载荷/快照超限 E_ARENA_FULL；空载荷提交合法 | test_limit_rejections | （边界；单测） | — |
| R20 §10.1 三平面表 | 三平面名字与回滚方式可机械核对 | test_plane_table | （结构性；单测） | — |

注：R2/R3/R12/R13/R19/R20 属结构性/边界性规则，删一条检查会让实现崩溃或完全失效，无法做成有价值的单点变异；由单测性质断言覆盖。7 组变异覆盖可删除的关键检查（见 §C）。

---

## C. 变异测试（判别力）

单点文本变异（副本在 build/b10-mut/，**仓库源码未改**，被变异基线 sha256 = 5BBCEC838A4891277BEB248FC65344E25D0237203666D895FF461986FC22CED3）：

| 变异 | 删除/改掉的关键检查 | 配对负例（0 = 违规被观察到） | 对照负例（必须仍 = 1） | 单测 |
|---|---|---|---|---|
| m1 | 删除「锚点提交标识 == 前驱最后提交 id」检查 | neg_store_anchor_chain exit=0 | neg_store_anchor_format exit=1 | 2 failed / 901 |
| m2 | 删除段内 seq / parent 链检查 | neg_store_history_nonprefix exit=0 | neg_store_anchor_chain exit=1 | 2 failed / 901 |
| m3 | 取消缓存逐字节比对与长度比对 | neg_store_rebuild_mismatch exit=0 | neg_store_history_nonprefix exit=1 | 16 failed / 901 |
| m4 | 直接信任磁盘缓存（不校验 content_hash 链、不重建） | neg_store_cache_as_fact exit=0 | neg_store_anchor_chain exit=1 | 26 failed / 901 |
| m5 | append 忽略 write 错误继续报成功 | neg_store_io_partial_write exit=0 | neg_store_rebuild_mismatch exit=1 | 4 failed / 901 |
| m6 | 锚点格式只校验前缀（不校验 16 位小写 hex / 尾随字符） | neg_store_anchor_format exit=0 | neg_store_history_nonprefix exit=1 | 7 failed / 901 |
| m7 | 归档写两次（归档路径多写对象） | neg_store_archived_rewrite exit=0 | neg_store_anchor_chain exit=1 | 1 failed / 901 |

**判读：7/7 DETECTED。** 每个变异都满足「配对负例 exit 0（违规被观察）+ 对照负例 exit 1（失败定向，不是把实现整体搞坏）+ 单测变红」。
原始结果：%TEMP%/b10-mutation-result.txt（本批执行记录；变异体目录 build/b10-mut 未入仓）。
注：m1/m2/m5/m7 的对照来自第一轮，m3/m4/m6 第二轮更换对照后的结果（首轮 m3/m4 的对照选用了依赖同一比较路径的负例，已换成独立路径的对照）。

---

## D. 错误码发射点（建议协调者登记进 audit/error-code-registry.md）

本包**不新增错误码**，只新增既有闭集码的发射点：

| 码 | 值 | 发射点（src/kernel/store.c） | 判据 |
|---|---:|---|---|
| LV_OK | 0 | 全部正常路径；只读打开；缓存校验相等 | — |
| E_INTERNAL | 255 | open（畸形对象名/序号有洞/记录自描述不符/内容标识不符/锚点格式错/链断/多根/多末端/孤儿/IO 回调缺失）；append/archive（非法名/内部不自洽）；commit 读取（记录被改写）；链校验；快照读取（内容哈希不符）/编码畸形；实例记录畸形；缓存校验不等；重建失败（快照编码畸形） | 非法入参 / 内容不自洽 / 链断 / 重建与缓存不等 |
| E_STALE_HANDLE | 10 | 段/提交/快照/实例/缓存对象不存在；cache_verify 缺缓存；cache_build/rebuild 实例不在注册表；悬空快照 | 名字不存在（对象缺失不是「空」） |
| E_ARENA_FULL | 51 | arena 不足；段数 64 / 单段 1e6 / 载荷 1 MiB / 快照 128 KiB / 缓存 256 KiB / 实例 256 上限；读缓冲容量不足（*out_len 给所需） | 容量耗尽（显式拒绝不静默截断） |
| E_TYPE_MISMATCH | 11 | archive 重名/保留名；快照内容地址冲突；注册表重复 id；type_id == 0 | 身份冲突（名字/内容地址/id 是身份） |
| E_NOT_READY | 30 | archive 空库 / 只有锚点提交的段 | 没有可归档的新历史 |

未发射的既有码（E_OWNER_MISMATCH / E_OUT_OF_SCOPE / E_UNJUDGED / E_LEASE_EXPIRED / E_DRAINING / E_DESTROYED / E_POOL_* / E_NOT_POOLABLE）：本层语义不使用（§14.7「未发射的码不加」）。

---

## E. 规格缺口建议（建议协调者登记进 audit/spec-gaps.md）

| 编号（建议） | 位置 | 缺口 | 本实现当前处理 |
|---|---|---|---|
| G-B10-1 | §10.3 / §10.9 | 段与 repo 的**物理布局**未规定；「逻辑段名 / 目录形态 / 活跃段指针」映射留空 | 段 = 名字空间，活跃段 = 锚点链末端；文件系统绑定可用软链满足 repo/ 外观 |
| G-B10-2 | §10.7 / §10.6 | 版本库提交对象是否需要时间戳/写入者/长度自描述未规定（§10.6 排序键只针对日志） | 提交记录有 seq/长度/校验和/内容标识，无物理时间戳 |
| G-B10-3 | §6.8 | 版本绑定字段 created_by 的取值域/语义未定义 | 取固定生成者标识 lv-mps.store.B10.v1（同时承担缓存格式版本） |
| G-B10-4 | §6.8 / §10.8 | 「实例不在则删除缓存」与 IO 无删除原语的矛盾未规定处置 | verify 返回 E_STALE_HANDLE（不采信）；删除交外部/管理插件 |
| G-B10-5 | §10.3 | 归档触发条件「可配」未给配置载体/默认值 | 只提供手动 archive 原语；策略属管理插件 §10.8 |
| G-B10-6 | §10.3 | 锚点中的「提交标识」形式未规定（序号？内容哈希？git sha？） | 取内容标识：FNV-1a64 的 16 位小写 hex |
| G-B10-7 | §6.8 / §10.1 | 缓存正文的编码/规范形态未规定；容量上限未规定 | 本层内部规范编码（LVCS1 + 键字典序）；容量显式上限 |
| G-B10-8 | §14.7 | 「对象/名字不存在」应使用哪个既有错误码未规定 | 统一 E_STALE_HANDLE（句柄失效同族） |
| G-B10-9 | §9.11 | 存储层的等价尺度未规定（字节等价或语义等价） | 取「整个 cache 对象规范字节」；不做语义等价 |
| G-B10-10 | §10.2 / §10.8 | 无删除原语时「历史永不改写」与「空间回收」的关系未规定（删旧段对象会破坏链，不可删） | 段/快照/缓存对象只增不减；GC 缺位（登记未完成 4） |

---

## F. 本设计会破坏的三种情况

| # | 情况 | 破坏机制 | 本设计的边界 / 为什么 |
|---:|---|---|---|
| 1 | **两个 lv_store 实例对同一 IO 并发 append 同一活跃段** | 两个实例都按「当前最大序号 + 1」写同一个对象名；IO write 是整体替换，后写者赢。被覆盖的提交从可读序列中消失 —— 它此前已经对调用方返回过 LV_OK。I-S1 在「任何操作后旧段可读序列是原序列前缀」的意义上被破坏（原序列含被覆盖提交）。本层没有锁/CAS（与 B7-b 日志的多写入者子账不同：那不是版本库）。 | 界：单写者假设（头注释 + 报告登记）；并发防护需在文件系统绑定或上层（单实例锁 §4.8）实现。本层能做的是「不谎报」：写成功后内存视图才推进，但无法阻止另一个实例覆盖。 |
| 2 | **IO 绑定不满足 write 的「失败后内容为前缀」契约** | 若真实绑定把 write 实现成「先截断/清零再写」且失败发生在截断后，失败对象内容不再是请求内容的前缀：open 可能把旧段读成「中间记录无效」而拒绝打开（可用性损失，但不产生错数据，因为 CRC/内容标识会挡住）；更糟的是若绑定把中间字节改成与请求无关的内容，本层无法区分「外部篡改」与「绑定违约」，一律拒绝。 | 界：IO 契约是绑定的正确性责任（tmp+rename 或追加+fsync 都满足前缀语义）；本层用内存绑定把契约做成可执行判据（故障注入负例）。本层不试图猜测「写一半」的中间内容，也不做自动修复。 |
| 3 | **无删除原语 → 缓存/快照/段对象只增不减** | §6.8「实例不在则删除缓存」、§10.8「删除前必须有归档、日志一般不删靠人工删除」在本层都无法执行：被注销实例的缓存、弃用的类型快照、归档失败留下的 provisional 段对象会永久残留（provisional 对象被 open 忽略、不进入链，但物理上还在）。缓存数量的正确性不受影响（校验以实例注册表为准），但空间与生命周期单调增长；「缓存该不该存在」这类判断不属本层。 | 界：删除是管理插件/人工的职责（§10.8 四条约束的对象）；本层只保证「不可采信」与「不进入历史」。真实绑定若能提供 delete/rename，应在绑定层实现缓存回收，并保持段对象不可删（否则 I-S1/I-S3 被破坏）。 |

---

## G. 负例哈希清单（源文件冻结时刻采集，SHA256）

| 文件 | 字节 | sha256 |
|---|---:|---|
| tests/negative/neg_store_archived_rewrite.c | 7104 | BEE30BEE5FEE27D92D2CDFEE12ABE4E071DC086A6E9879E4C1A2AAF3D730B2B2 |
| tests/negative/neg_store_anchor_chain.c | 9636 | BB5713683377FC9E9A8B6E7E5FBEAE4F0B8BF49E39F8DB814C7B000CCFF692A3 |
| tests/negative/neg_store_anchor_format.c | 4232 | 011AF954CC25B3E1E1B6119DEDAB65DAD9551E714E85EF7E843552E1E090666A |
| tests/negative/neg_store_rebuild_mismatch.c | 8589 | 601195D0932130B41B34DECEE9BB4E0F05836C60C62E25030DEAD5929F372D81 |
| tests/negative/neg_store_cache_as_fact.c | 8719 | AF1ABAF56757E690C38DDA689CF9864C23F4BB713D0E5DD91C194651AC64DF68 |
| tests/negative/neg_store_io_partial_write.c | 8658 | 334DD52D56D2C9326149689569B27C69C537E53947A0F1D941DA25835C3B5624 |
| tests/negative/neg_store_history_nonprefix.c | 8385 | 1361C788029F2862F2C126D1ED1DA22A6AC2552FD1BB82D3D8A2D86AB67BC7A1 |

---

## H. 协作与证据留存

### H.1 实现窗口

| 项 | 值 |
|---|---|
| 源码冻结时刻 | 2026-12-10 03:17（store.c 03:16:48 / store_internal.h 03:08:30 / test_store.c 03:17:40），之后只写文档与负例（负例最后修改 03:20:51） |
| 全量验收 | mingw32-make clean test，退出码 0，[all tests passed]；unit 22 / negative 228 / adversarial 48 |
| 构建锁 | 构建前 mingw32-make lock-check = [lock] free；过程中一次因命令超时被中断后留下陈旧锁（make 进程已死），按 scripts/build-lock.sh 的陈旧判据口径（空/非数字/死 owner 判陈旧）确认后清除再重跑，未与其他包并发构建 |
| 证据留存 | %TEMP%/b10-final.log（最终全量日志，746 行）、%TEMP%/b10-final.exit（MAKE_EXIT=0）、%TEMP%/b10-mutation-result.txt（7 组变异结果，7/7 DETECTED）、build/b10-mut/（变异副本，未入仓，clean 后删除） |

### H.2 与其它批次的关系（集成边界）

| 项 | 说明 |
|---|---|
| B7-b 内存日志 | 日志平面的内存语义（§9.1/§9.2/§9.5/§9.7/I-S2）已由 B7-b 承载；本层不重写它，只把 IO 抽象留作其未来磁盘绑定的入口（未完成 2）。 |
| B4-a 约束集 | 缓存重建的对象是 constraint.h 的 lv_cs：重建路径用 lv_cs_create/set/merge 生成规范约束集，再用本层规范编码写出；不复制/不重写 M1–M3 判据。 |
| 登记表 | 实例记录的 type_id 非零与 8 态生命周期口径同 registry.h（type 0 非法）；本层不持有内存登记表，读的是 instances/ 平面的下沉记录。 |
| 共享文件 | Makefile / scripts/ / src/lv_mps.h / sync.h / 其它既有 src/**/*.h 未改；store_internal.h 是新建的非 ABI 内部头（测试以 -Isrc 包含）。 |

### H.3 构建产物（2026-12-10 03:37~03:39 采集）

| 产物 | 字节 | 时间戳 | sha256 |
|---|---:|---|---|
| build/liblvmps.a | 1027758 | 03:37:01 | 1AEEA420A0C91DD950EBC35BFF9047B4BF5C6FAC09C2569B9DE7A36211063838 |
| build/test_store.exe | 655413 | 03:37:34 | 7CD44697CA8154571001351D89A66045A856F0A41FE70117D0826F6404AD863B |
| build/neg_store_anchor_chain.exe | 422712 | 03:39:14 | D6A61BA585136F39A371A5501C1E1C5152C6E6DFE6B2A2F693BD1F78C85F8A11 |
| build/neg_store_anchor_format.exe | 410643 | 03:39:15 | 78591254DF8E801371BDD4518AD89C02A315184C5CE8D69EA41A46A64F833705 |
| build/neg_store_archived_rewrite.exe | 421308 | 03:39:15 | 47380CF927E0C00C030E1646A174417658E5F3199E20047B57FC1457AFB6826C |
| build/neg_store_cache_as_fact.exe | 421594 | 03:39:16 | 6F91915F844DD1165AFC41E88F0D11AC8EB30B98345EA80DCD809CC711598366 |
| build/neg_store_history_nonprefix.exe | 422431 | 03:39:16 | 2F3EEBC10FB416E447A0F308DF2CB3BE55F569B7AE5092C65AF786703F3D52BB |
| build/neg_store_io_partial_write.exe | 421181 | 03:39:17 | 8608622F90F8F17FA24A68C3A6555D4F29F325EA4911BD6301AA2F4726B5B055 |
| build/neg_store_rebuild_mismatch.exe | 417983 | 03:39:18 | 052313A0F3ED293D79A060BAA0CF7CE77440E7A6C4B8B8BE3273B0B818D9B039 |

零 malloc 证据（nm -u build/kernel/store.o）：
未定义符号 = lv_arena_alloc / lv_cs_count / lv_cs_create / lv_cs_key_at / lv_cs_mask / lv_cs_merge / lv_cs_provenance / lv_cs_set / memcmp / memcpy / memmove / memset / strchr / strcmp / strlen / strncmp。
**无 malloc / free / calloc / realloc**；分配唯一来源是调用方 arena（控制块 = open 的 arena；lv_cs 重建图 = 调用方 scratch arena）。

---

## I. 结论（一句话）

§10 的三条存储不变量（I-S1 / I-S3 / I-S4）在本批以**逻辑层 + 可注入 IO** 的形态实现并有正反判据：
段归档不碰旧段、锚点链可回溯到根、缓存重建与磁盘缓存规范字节等价（不等则 E_INTERNAL + 首个差异偏移），
且缓存被结构性排除在事实来源之外（负例 neg_store_cache_as_fact）。
