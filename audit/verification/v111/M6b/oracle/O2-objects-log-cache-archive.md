# O2 对象、分段日志、缓存、归档、原子发布与同步（M6b-P02/P08）

| 项 | 内容 |
|---|---|
| 条款 | D13 §12.1（日志/缓存/归档/只追加）、§12.2（原子发布/同步）、§12.4（归档保留）；T5 MPS-14/15/54；kernel/store.h |
| 观察面 | publish_object/read_object/append_log/scan_log/cache_*/archive/sync 的公开结果；外部文件（截断/翻转/只读/权限）；git 提交树；重开后的读/扫描 |
| 独立生成 | 手工定向 + 外部文件故障注入 + 数据不变量 |

## 独立预期

### O1 不可变对象
- STRUCTURE 对象：required_durability 必须 AT3；非 AT3 → durability_insufficient（E_OUT_OF_SCOPE/MISSING_COVERAGE）。成功：LV_OK、outcome=COMPLETED、achieved≥AT3、persisted=1、commit 非零、size=字节数、digest=SHA-256(字节)（探针独立 SHA-256 复算）；read_object 得到原字节与同 digest/size；`revision` 缺省读 head、指定 commit 读历史版本。
- 同内容再发布：幂等（不产生空提交或等价返回既有 commit；SOURCES 不变），旧字节不变。
- 同名异内容：拒绝（头表：不可变对象同名异内容 → E_TYPE_MISMATCH/TYPE_MISMATCH，detail store.object_conflict 或 git 路径冲突对应的头列 token；以 store.h 为准优先 store.object_conflict），旧内容仍可读、不被部分覆盖。
- 缺失读 → `LV_E_STALE_HANDLE/HANDLE_STALE/store.object_missing`；expected_digest 不符 → E_TYPE_MISMATCH（store.corrupt）；输出容量不足 → E_ARENA_FULL 且 out.len=required 且不写部分数据。
- 名称校验：绝对路径、`..`、`.`、空段、控制字符 → E_OUT_OF_SCOPE/OUT_OF_SCOPE/store.name；空名/缺名 → E_INTERNAL/store.args 或 store.name。
- 来源：source_path 与 inline 二选一；两者皆空/皆给、source_path 不存在 → 拒绝且零副作用。
- ARTIFACT_DEV：AT0 可接受，persisted 按 E2（volatile 时 0）；不得进入 RELEASE 区（外部验证目录分离）。
- ARTIFACT_RELEASE：required≥AT1；AT0 请求 → durability_insufficient 或按头表拒绝。

### O2 分段日志 append
- 每 writer 独立：writer A 序号 1,2,3；writer B 序号 1,2；scan writer=A 只返回 A 的 1..3，writer=B 返回 B 的 1..2；scan writer=0 按 writer 升序覆盖全部。
- 记录字段：writer_id/sequence/kind/op/subject/occurred_at/payload 原样往返；payload 字节精确相等；checksum 非零且同内容稳定（注：日志 checksum 规范布局未在公共头固定，探针不独立复算布局，仅验证非零与损坏检测；限制登记）。
- 校验：未损坏扫描全部通过；记录数/序号连续；from_sequence 含下界。
- 分页：record_cap 小 → HAS_MORE、next_writer_id/next_sequence 继续；已返回记录不被截断；payload_buf 不足时不返回放不下的记录（不截断 payload）；最终遍历覆盖全部记录且每条恰一次。
- 约束：payload > LOG_RECORD_MAX → E_ARENA_FULL/CAPACITY（store.capacity）；required AT3/AT4 → 拒绝（durability_insufficient 或头表）；writer_id=0 → 拒绝。

### O3 撕裂尾与中段损坏（外部文件注入）
- 撕裂尾：写入 3 条完整记录（AT2，确认持久）；外部找到该 writer 段文件并截断尾部若干字节（使其最后一条记录不完整）；重新打开（或直接 scan）：返回 LV_OK + TORN_TAIL 标志 + torn_tail_bytes>0，不返回被撕裂记录；前 2 条完整记录仍返回且字段正确。**不得**静默忽略而不报 TORN_TAIL，也不得把撕裂尾当完整记录返回。
- 撕裂尾不推断外部动作未发生：恢复/对账侧只把日志当索引（O7），不据此判“未执行”。
- 中段损坏：写入 4 条记录；外部翻转第 2 条记录区域中的一个字节（定位方式：对该 writer 段文件在合法记录区间内偏移；探针先扫描文件/记录边界若不可得则对第 2 条 payload 特征串所在文件偏移随机翻转；不破坏长度头优先翻转 payload 字节）；scan → 非 LV_OK，status=E_TYPE_MISMATCH、reason=TYPE_MISMATCH、detail=log.corrupt、corrupt_offset>0；不得静默跳过损坏记录后返回后续记录为“完整历史”。（若扫描到损坏前已复制记录，按头注释仅诊断用途。）
- 空/不存在 writer：scan 返回 0 条（非错误）或按头表明确；不得伪造记录。

### O4 缓存
- put/get：payload 往返精确；cache_digest 必须等于探针独立 FNV-1a 64(payload)（不匹配 → TYPE_MISMATCH/cache.corrupt 或 store.corrupt，以头/实现报告为准，拒绝且不写）；key 字段（type_id/type_version/content_hash/created_by/representation_version）往返。
- 同 key（含 cache_digest）同内容幂等（LV_OK、persisted=1）；cache_digest 属 key：不同内容→不同 cache_digest→不同 key，各自独立共存（不覆盖）；同 key 异内容仅能以伪造/碰撞 cache_digest 触发，此时按 `cache.corrupt` 拒绝（`cache.conflict` 为不可达/防御路径；探针以 bad_digest 验证拒绝与零覆盖）。
- get 缺失 → E_NOT_READY/cache.missing（不得现场重算/伪造）；容量不足 → E_ARENA_FULL 且 out.len=required。
- corrupt：外部翻转缓存文件字节或写入坏 digest → cache_get/cache_verify 报 cache.corrupt（不返回伪造内容）；cache_verify 重算 SHA-256 与 FNV。
- cache_list 返回元数据（不加载 payload）；cache_evict 幂等并只影响缓存（删除后 cache_get miss；snapshot/binding/结构对象仍在）。
- 缓存不作为权威：重启/恢复不依赖缓存（O6）。

### O5 归档
- 正例：writer 写入 3 条；archive 请求 item={area=JOURNAL, writer_id, through_sequence=3, flags=SETTLED, evidence_ref≠0}，required AT1/AT2，新 archive_name；成功：outcome=COMPLETED（或按 E2）、flags 含 SOURCES_RETAINED、items_archived≥1、records_archived=3、archive_digest 非零、persisted 按 E2；源记录仍可 scan 到 3 条（源未删）；外部归档区出现不可变归档文件/manifest。
- 未结清：flags 不含 SETTLED → E_NOT_READY/store.archive_unsettled；含 ACTIVE 或 PENDING → 拒绝（store.archive_active/store.archive_unsettled）；零副作用。
- 覆盖：through_sequence=0/无记录 → store.archive_empty 或 archive_gap（零覆盖拒）；through_sequence 不存在/超范围 → archive_gap/empty；重复归档同一范围 → archive_overlap/archive_empty；部分（如先 2 后 2 再 5）按连续覆盖接受或明确拒，不静默忽略缺口。
- 归档对象：ARTIFACT_DEV/RELEASE 对象项，SETTLED 后归档；manifest 记录 digest；源对象仍可读；未结清/ACTIVE 拒绝。
- 无删除 API：静态面检查 store.h 无 delete/truncate；归档后源仍在（行为观察）。
- 归档结果不得在持久失败/同步未知时报 LV_OK（见 O8）。

### O6 同步/原子发布（故障注入，详见 O8）
- sync 成功：outcome=COMPLETED、persisted 按 E2；缺失对象 sync → store.object_missing。
- 发布前失败（write/rename 失败）：outcome=NOT_PUBLISHED、旧状态完整、目标不存在或旧内容不变；不得报 LV_OK。
- 发布后同步失败/未知（fsync 文件/目录失败或 commit_unknown）：非 LV_OK；outcome ∈ {PUBLISHED_UNSYNCED, UNKNOWN}、persisted=0、detail ∈ {store.sync_failed, store.sync_unknown}；不得声称完成。重开后文件可能可见（若已发布）或不存在；需按重查处理。
- ENOSPC/短写：拒绝（store.no_space / store.io），不报成功，不产生半写对象（重读旧状态完整或对象不存在）。
- 结构提交失败/未知：结构写不前进或 forward 后报未知；ref 不部分推进；旧 head 完整。

## 判定
- 撕裂尾/中段损坏必须被**显式**检测（标志或具名错误），不得静默；源保留；不可变对象不被覆盖；缓存缺失不得伪造；归档不得删除未结证据。
- 外部注入需确保确实作用于目标文件（探针记录路径/偏移/前后摘要），若无法定位实现布局则记 blocked/未覆盖，不伪造通过。