# lv-MPS M6b.A 存储 / git / 映像 / 制品 / 发布实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-48：M6b.A 存储/git/映像/制品/发布实现 |
| 执行者 | m6b-store（M6b 实现 lane） |
| 日期 | 2026-12-19 |
| 写区 | `src/v111/kernel/store/**`、`src/v111/kernel/artifact/**`、`src/v111/internal/store/**`、`src/v111/internal/artifact/**`、`src/v111/boot/git_cli.c`、`tests/v111/{unit,negative,adversarial}/*m6b_{store,git,artifact}*`、本报告 |
| 未改动 | 公共头 `include/lvmps/**`、`Makefile`、`scripts/**`、旧 `src/`/`tests/`/`examples/`、`external/`、D13/提案正文、recovery lane 文件（`src/v111/kernel/recovery/**`、`internal/recovery/**`、`tests/v111/*m6b_recovery*`）；未 commit/push/reset/checkout |
| 依据 | AGENTS.md；D13 v1.11 §10/§11/§12/§18/附录 B/C；P-013 D5/D7/D9；架构报告 §10/§11/§12/§18；M6b 契约报告（D-1–D-12）；T5 MPS-12/14/15/18/32/54；lead L0-M6b-01 裁定；m6b-verifier 缺陷 A/B |

## 0 结论摘要

1. **交付**：在写区内实现真实可运行的三平面存储 + 辅助区（对象/分段日志/派生缓存/归档/原子发布/同步/类型快照/关键绑定持久化/实例登记 codec/能力与显式降级）、git 写扩展（建仓/直接对象提交/CAS 引用/annotated tag/ancestry/新提交回滚/段归档/Continues-From 段链验证）、artifact/release 服务（dev/release 两区 put/verify/locate/verify_image_artifacts、LVMPS-RM 规范清单编解码、可复现比较、verify_release/publish_release、分离签名引用仅形状/摘要一致、从不验签）。全部为真实 POSIX 文件/git CLI/fsync 路径，无桩、无占位、无静默降级。
2. **导出入口**（D-11：本 lane 不建独立 kplug .so，M3/M6c 接线归后续；实现编入 `liblvmps_v111.a`）：
   - `const lv_store_ops *lvmps_store_ops_v1(void);`
   - `const lv_artifact_ops *lvmps_artifact_ops_v1(void);`（ctx=NULL 模板）与 `lv_err lvmps_artifact_provider_open(const char *root_path, uint32_t flags, lv_artifact_ops **out_ops, lv_diag *diag);`、`void lvmps_artifact_provider_close(lv_artifact_ops *ops);`（flags 必须 0；sqrt 返回的 ops->ctx 已绑定根目录；close 调一次、NULL 安全）。原型在 `src/v111/internal/artifact/artifact_internal.h`（无公共头变更）。
   - git 函数直接用公共 `kernel/git.h`（M0 只读函数未改，写函数 append 在 `src/v111/boot/git_cli.c`）；内部 list/resolve helper 在 `src/v111/internal/store/git_extra_internal.h`。
3. **D-3 实例登记**：由本 lane 在 `src/v111/internal/store/store_internal.h` 定义版本化 `LVMPS-IR` 规范容器（格式见 §2）；持久化为 STRUCTURE 对象 `instances/<name>`；恢复按 `registration_digest = SHA-256(对象字节)` 校验并 decode 出 ProgramImage 字段。提供 `lvmps_store_registration_encode/decode`（decode 零拷贝：字符串在容器内 NUL 结尾，借调用方 bytes）。
4. **D-4 retirement record**：按 lead/与 m6b-recovery 对齐，**编码/路径由 recovery lane 拥有**（`LVMPS-RT`、`retirement/type/<id>/<ver>`、`retirement/checker/<hash>/<ver>`）；store 只以 STRUCTURE 对象 **不透明字节** 持久化并按显式 `revision` 锚点读取（不解析、不另定义路径）；单测 `m6b_store_planes.c` 验证发布/锚点读回逐字节一致。
5. **D-2 `LVMPS_CACHE_REPRESENTATION_V1`**：缓存条目容器由本 lane 固定（§2.4）；恢复侧只需按 key `cache_get` 取原字节并把调用方 `rebuilt_bytes` 与之比对（首差异由 recovery 报告）；本 lane 不提供规范视图编码器（M2 视图字段归 M2，D-2 裁定：M6b 拥有表示版本；缓存条目字节 = 规范表示的 payload 原样）。
6. **lead 裁定 L0-M6b-01（rollback 无变化）**：已按 `LV_E_TYPE_MISMATCH / LV_REASON_TYPE_MISMATCH，detail `git.no_change`` 实现并有负例/单测断言；`kernel/git.h` 注释由 lead 修正，公共 ABI 不变。
7. **真实缺陷修复（D-M6b 登记）**：m6b-verifier 发现 artifact 缺陷 A（manifest decode 对非 NUL payload 切片用 strlen 类 helper）与 B（manifest_serialize 在拷贝 payload 前计算 content_digest）；均已修复并新增独立字节对照/往返单测（§5、§6）。实现自测另发现并修复：snapshot selector 掩码、快照读取路径、十六进制文件名/代际字节序、structure list 前缀边界、binding key 64B 布局、archive 单元目录/名称冲突顺序、store/artifact 互斥锁递归化、cache_put 双释放；详见 §6。
8. **验证**：M6b 单元 4 个（`m6b_git_write`、`m6b_store_core`、`m6b_store_planes`、`m6b_artifact_release`）PASS；负例 6 个（store 4 + git 1 + artifact 1）按精确拒绝码/具名原因/零副作用 PASS；对抗 2 个（store/artifact 篡改）PASS。m6b-recovery lane 独立 BUILD 的全量 `make v111-test` 实跑 **307/307 PASS（RC=0）**，含本 lane 12 个测试的 PASS 行（§5.1）；本代理同 BUILD 复跑在并行链接阶段被系统 Killed（非测试失败）。完整证据见 §5（含其它 lane 既有测试；本报告只对本 lane 写区与行为负责）。真实 git 2.34.1 / WSL2 Ubuntu 22.04 / GCC 11.4.0。
9. **不宣称**：不关闭 MPS 整项/G 门；不宣称生产可用；未做断电/真实块设备耐久（U3）、真实 GitHub Releases/密钥/信任锚/验签（U2/U4）、跨进程并发压测（M8）与恢复编排（m6b-recovery 报告）；§7 列明未覆盖与限制。

## 1 落盘文件与符号

| 文件 | 行数 | 内容 |
|---|---:|---|
| `src/v111/kernel/store/store_core.c` | 1173 | 诊断/路径与名称校验/递归 mkdir/读写/fsync/原子发布/耐久规则/开闭/caps/info/故障注入/递归锁/recovery 结构仓 helper |
| `src/v111/kernel/store/store_objects.c` | 720 | STRUCTURE/DEV/RELEASE 对象发布、读取、显式 sync |
| `src/v111/kernel/store/store_log.c` | 1058 | 分段日志 append/scan/torn-tail/recover/segment id 辅助 |
| `src/v111/kernel/store/store_cache.c` | 751 | 派生缓存 put/get/verify/list/evict |
| `src/v111/kernel/store/store_structure.c` | 1021 | 结构 git 辅助、类型快照 put/get/list、结构仓信用 fsync |
| `src/v111/kernel/store/store_bindings.c` | 867 | LVMPS-BR envelope + 绑定 put/get/list（锚点/代际/到期/撤销） |
| `src/v111/kernel/store/store_archive.c` | 1246 | 归档计划/覆盖验证/单元与 manifest/AT2 读集复核/写集验证 |
| `src/v111/kernel/store/store_registration.c` | 542 | D-3 实例登记规范容器 encode/decode |
| `src/v111/kernel/store/store_hash.c` + `internal/store/store_hash.h` | 202+28 | SHA-256/hex（非安全原语 FNV 仍用 common.h） |
| `src/v111/kernel/store/store_service.c` | 36 | `lv_store_ops` 表与 `lvmps_store_ops_v1` |
| `src/v111/kernel/artifact/artifact_area.c` | 1186 | artifact provider put/verify/locate/verify_image_artifacts、发布与故障注入 |
| `src/v111/kernel/artifact/artifact_release.c` | 1595 | LVMPS-RM 规范编解码、签名引用形状/摘要检查、verify_release、check_reproducible、publish_release |
| `src/v111/kernel/artifact/artifact_service.c` | 195 | `lv_artifact_ops` 表、provider open/close、`lvmps_artifact_ops_v1` |
| `src/v111/internal/store/store_internal.h` | 395 | D-3 codec、日志/缓存/归档/登记格式、故障位、ops 原型 |
| `src/v111/internal/store/git_extra_internal.h` | 40 | 结构层内部 list-resolve 接口 |
| `src/v111/internal/artifact/artifact_internal.h` | 155 | provider/故障/清单 decode arena 原型 |
| `src/v111/boot/git_cli.c` | 3706 | 保留 M0 只读函数；追加 create_repo/commit/update_ref/create_tag/is_ancestor/rollback/archive_segment/verify_segment_chain + 内部 list/resolve |

测试：`tests/v111/unit/m6b_git_write.c`、`m6b_store_core.c`、`m6b_store_planes.c`、`m6b_artifact_release.c`；`tests/v111/negative/neg_m6b_store_{durability,conflict,log_corrupt,binding_gen}.c`、`neg_m6b_git_ref_stale.c`、`neg_m6b_artifact_not_reproducible.c`；`tests/v111/adversarial/adv_m6b_store_tamper.c`、`adv_m6b_artifact_tamper.c`。M6b 恢复 lane 的 `*m6b_recovery*` 文件不属本 lane。

## 2 持久格式（版本化；仅本 lane 拥有者在报告中登记）

### 2.1 目录布局（`<root>`）
```
structure/                                  标准 git 仓（非 bare；工作树不触碰、仓内 index 不使用）
  .lvmps/snapshots/<gen:016x>.ts            M2 LVMPS-TS 规范字节
  .lvmps/bindings/<kind:08x>-<keyhex>/<gen:016x>.br   LVMPS-BR envelope
  <namespace>/<name>                        结构对象（ns 可空；name 可含 '/'；禁止 .lvmps/ 前缀）
artifacts/dev/<ns>/<name>                   dev 对象（命名不可变）
artifacts/release/<ns>/<name>               release 对象（命名不可变；artifact 服务另有自己的区，见 §2.8）
journal/w<writer:016x>/seg-<segment:016x>.log  分段追加日志
cache/<repr:08x>-<type_id:016x>-<type_version:016x>-<content_hash:016x>-<cache_digest:016x>-<created_by:016x>.entry
archive/<archive_name>/manifest.bin + 单元 payload 文件
```
十六进制文件名均按数值大端打印（`%016llx`），实现按大端解析（自测曾捕获小端解析错位并修复）。
暂存文件名 `.lvmps-tmp-<pid>-<counter>-<n>`；`open(RECOVER)` 递归清理暂存文件；`open(VOLATILE)`/volatile 后端用 `mkdtemp` 临时根并在 close 递归删除。

### 2.2 日志帧（144B 头 + payload，小端）
```
0 4 魔数 "LVR1"; 4 4 header_len=144; 8 4 frame_len=144+payload_len; 12 4 kind(1..8)
16 8 payload_len; 24 8 writer_id; 32 8 sequence; 40 8 occurred_at.seconds(i64);
48 4 occurred_at.nanos; 52 4 reserved; 56..103 op(3*u64) + cell(3*u64);
104 8 checksum = FNV-1a64(header[0..103] || payload); 112..143 reserved(0)
```
每写者独立流、序号从 1 连续；本地段滚动阈 `LVMPS_STORE_LOCAL_SEGMENT_ROLL_BYTES = 64KiB`（契约上限 64MiB）；单条记录不跨段。扫描：`records_read`/`payload_bytes`、`HAS_MORE` + `next_writer_id/next_sequence`、`TORN_TAIL`（仅末段不完整尾帧，置 `torn_tail_bytes/torn_tail_segment` 且不返回该帧）、中段/校验/魔数/序号错 → `LV_E_TYPE_MISMATCH/TYPE_MISMATCH log.corrupt` + `corrupt_offset`。撕裂尾存在时 append 拒绝 `log.corrupt`；`open(RECOVER)` 仅截去不完整尾帧字节（整帧丢弃，不改有效记录）并置 `INFO_FLAG_RECOVERY_SCAN`。
**归档范围语义**（`store.archive`）：`prev` = 该写者已归档最大 `through_sequence`（扫描既有 archive manifest）；`through < prev` → `store.archive_overlap`；`through == prev` → `store.archive_empty`；`through` 超出写者流 → `store.archive_gap`；`through` 之后仍有同段记录 → `store.archive_active`（E_NOT_READY/NOT_READY）；`through` 所在段之后为新段 → 该段视为已封存可归档。归档单元名已存在 → `LV_E_TYPE_MISMATCH store.object_conflict`。

### 2.3 归档 manifest（64B 头 + payload，小端；`archive_digest = SHA-256(完整清单字节)`）
```
0 8 "LVMPS-AM"; 8 4 format=1; 12 4 reserved; 16 4 item_count; 20 4 flags(bit0 SOURCES_RETAINED 恒置);
24 8 payload_len; 32 8 payload_hash=FNV(payload); 40 16 reserved(0); 56 8 manifest_hash=FNV(header[0..55]||payload)
payload（按请求顺序）：area u32, reserved u32, evidence_ref u64, str namespace, str name,
  writer_id u64, first_sequence u64, through_sequence u64, record_count u64, bytes u64,
  digest payload_sha256(40B: alg u32=1, reserved u32=0, 32B), str unit_path
str = u32 len + bytes（无 NUL）
```
单元 payload：JOURNAL 为覆盖区间记录按原帧布局重编码的拼接（逐条以原 `checksum` 校验；单元路径 `journal/<writer:016x>-<first:016x>-<through:016x>.log`）；对象为原对象字节（`objects/<dev|release>/[ns/]<name>`）。manifest 最后以原子发布写入为提交点；AT2 时写前复核已归档水位与源（journal 重扫 / 对象重读）不变，写后回读清单并验证 payload 文件大小/摘要/集合。源永不删除/修改。

### 2.4 缓存条目（128B 头 + payload，小端）
```
0 8 "LVMPS-CE"; 8 4 format=1; 12 4 reserved; 16 8 type_id; 24 8 type_version; 32 8 content_hash;
40 8 cache_digest; 48 8 created_by; 56 8 payload_len; 64 4 representation_version; 68 4 flags(0);
72 32 payload_sha256; 104 24 reserved(0); 128 payload
```
键校验：`representation_version==1`，`type_id/type_version/created_by != 0`，`cache_digest == FNV-1a64(payload)`；读/verify 校验 FNV、SHA-256 与完整 key。缺失 `cache.missing`（E_NOT_READY/NOT_READY），损坏 `cache.corrupt`（E_TYPE_MISMATCH/TYPE_MISMATCH），存在异内容 `cache.conflict`。`cache_evict` 仅 unlink 缓存条目（幂等，`out->revision` = 0/1）。

### 2.5 LVMPS-BR 绑定 envelope（64B 头，`kernel/store.h` 规范）
```
0 8 "LVMPS-BR"; 8 4 format=1; 12 4 reserved(0); 16 8 payload_len; 24 8 payload_hash=FNV(payload);
32 8 record_hash=FNV(header[0..31]||payload); 40 24 reserved(0); 64 payload = lvmps_binding_encode(record)
```
逻辑键目录：`keyhex = hex(64B 紧凑键: scope u32, realm u64, domain u64, cell{realm,instance,generation} 3*u64, instance u64, component_id_hash u64, component_version u32)`，目录 `.lvmps/bindings/<kind:08x>-<keyhex>`；当前记录 = 最高 `record_generation` 文件 `<gen:016x>.br`（锚点 commit 的树中）。put：同代同字节幂等；同代异字节或低代 → `LV_E_CONSTRAINT_CHANGED/BINDING_STALE binding.generation`；高代追加新提交。get/list：未知锚点 `git.unknown_commit`；缺失 `ABSENT`（E_NOT_READY/NOT_READY binding.absent，绝不合成默认）；坏 envelope/解码/键不符/校验失败 → `binding.corrupt`（E_TYPE_MISMATCH/TYPE_MISMATCH）；`now!=NULL` 走 `lvmps_binding_validate` → EXPIRED（E_LEASE_EXPIRED，binding.expired）/REVOKED（E_OUT_OF_SCOPE，binding.revoked）；`now==NULL` 用合成钟（ns=0、记录自身 boot_generation）仅做结构校验与撤销位，不评估到期（消费者必须用自身时钟复验）。返回记录字符串借 store 自持 payload 缓冲，直到下一次 binding 调用/close。list 以 kind 前缀过滤，按目录名（keyhex）升序；当前记录损坏即 `binding.corrupt` 并报 `*out_count=total`；cap 不足回填 cap 并 `E_ARENA_FULL`。

### 2.6 类型快照
路径 `.lvmps/snapshots/<generation:016x>.ts`；容器为 M2 `LVMPS-TS` 字节；put 校验 magic/format/schema/type_contract/flags、payload_len/总长、`payload_hash=FNV(payload)`、`snapshot_hash=FNV(header[0..55]||payload)`，绝不解释类型语义；同代同字节幂等（返回当前 head 提交）；同代异字节 `snapshot.conflict`（E_TYPE_MISMATCH/VERSION_MISMATCH）；旧代未存在 `snapshot.regression`；generation==0 拒绝。`get` 必须显式 GENERATION/HASH/LATEST（互斥单选）；缺失 `store.snapshot_missing`；坏字节按 `snapshot.magic/version/malformed/hash` 具名拒绝；输出遵循 `lv_bytes_out`（容量不足零写、`len=required`）。**record.commit 语义**：读取时包含该快照的结构 head 提交（稳定内容；非“引入提交”）；恢复应以显式锚点 generation+snapshot_hash 定位并核对字节。

### 2.7 D-3 实例登记（`LVMPS-IR`）
64B 头：`0 8 "LVMPS-IR"; 8 4 format=1; 12 4 reserved; 16 8 payload_len; 24 8 payload_hash=FNV(payload); 32 8 header_hash=FNV(header[0..31]||payload); 40 24 reserved(0)`；payload：`cell(3*u64), instance_generation u64, registration_generation u64, registered_at_ns u64, image_flags u32, image_format u32, abi_major/minor/patch u32, codec_version u32, type_schema_version u32, artifact_count u32`，随后 7 个字符串（`str = u32 len + bytes + NUL`，NUL 计入 payload 但不计入 len）：instance_name, image_repo, image_commit, manifest_root, compat_manifest, signature_ref, registered_by；再按 name 升序唯一 artifacts：`str name, digest(40), size u64`。对象位置：`publish_object(area=STRUCTURE, namespace="instances", name=<registration_name>, data=这些字节, required_durability=AT3)`；`registration_digest = SHA-256(bytes)`。decode 零拷贝（字符串 NUL 结尾，借输入缓冲；artifact 数组由调用方提供，cap 不足回 `E_ARENA_FULL` 并置 required count；坏 magic/version/hash/畸形 → `LV_E_TYPE_MISMATCH/TYPE_MISMATCH store.corrupt`，recovery 映射为 `recovery.registration_mismatch`）。

### 2.8 artifact/release 区布局（独立于 store 句柄）
```
<root>/dev/<name>                                dev 本地缓存（强制无签名、无保证；不可变：同名异内容 conflict）
<root>/release/objects/<sha256hex>               release 内容寻址不可变对象
<root>/release/names/<name>                      名称索引，内容 = "<sha256hex>\\n"（65B）
<root>/release/manifests/<sha256hex>.rm          规范 LVMPS-RM 字节；最后写入为发布提交点
```
provider open 参数 flags 必须 0；effective durability = AT2（file+dir fsync 实测可用）。dev put 请求 AT0/AT1/AT2 实际至少 AT1（persisted=1），AT2 请求需 AT2；release put 要求 >=AT1 且 <=AT2，否则 `E_OUT_OF_SCOPE/MISSING_COVERAGE store.durability_insufficient`。publish_release 要求 >=AT2。

## 3 能力、耐久与写结果

- **后端**：`posix`（默认；caps = AT1 位 | MULTI_FILE_TXN | REPO_COMMIT | APPEND_ONLY | RECOVER_SCAN；max=AT3；flags 恒含 `POWERLOSS_UNVERIFIED`，不声称断电保证）与 `volatile`（仅 `LV_STORE_CAPS_FLAG_VOLATILE_ONLY`；caps=0；max=AT0；必须带 OPEN_FLAG_VOLATILE 否则 `store.volatile_not_explicit`）。`posix`+OPEN_FLAG_VOLATILE：effective=AT0、ephemeral 临时根、close 删除，不写 root_path；仅 AT0 操作完成（`persisted=0`），AT1+ 拒绝。未知 backend → `E_NOT_READY/store.unavailable`；能力声明超上限 → `E_TYPE_MISMATCH/MISSING_COVERAGE store.capability`（构造上 backend 声明合法，保留检查）。
- **effective 计算**：按 caps 可兑现上限与 max 取小；`required > effective` → `E_OUT_OF_SCOPE/MISSING_COVERAGE store.durability_insufficient`。`RECOVER+READ_ONLY` → `E_INTERNAL/store.args`。
- **写结果**：所有写操作失败默认 `out->outcome = NOT_PUBLISHED`（已显式初始化）；成功仅 `COMPLETED` 且达到请求等级才返回 LV_OK；`persisted=1` 仅当 `COMPLETED && achieved>=required && achieved>=AT1`。对持久后端，非结构写 AT0/AT1 请求实际达到 AT1（fsync file+dir）；AT2 请求达到 AT2；显式 AT0（volatile）完成时 `achieved=AT0, persisted=0`。结构写 AT3：commit 前失败 → NOT_PUBLISHED；ref 前进后仓库 fsync 失败 → `UNKNOWN` + commit 保留、persisted=0、返回 `E_NOT_READY/UNKNOWN_OUTCOME store.sync_unknown`。
- **publish 语义**：暂存独占创建 → 写全（短写循环；ENOSPC→`E_ARENA_FULL/CAPACITY store.no_space`）→ fsync file（失败→NOT_PUBLISHED、`store.sync_failed`）→ `link()` 原子创建（EEXIST 由调用方比较内容；绝不覆盖）→ fsync dir（失败→`PUBLISHED_UNSYNCED`、`E_NOT_READY/UNKNOWN_OUTCOME store.sync_unknown`、persisted=0）。不可变对象/快照/绑定/归档/清单均 create-only；缓存同 key 异内容 conflict；不提供任何 authority 平面删除 API。
- **同步**：`sync` 支持 STRUCTURE/DEV/RELEASE 对象 + FILE/DIR/ALL；AT0 为空操作完成（persisted=0）；file fsync 失败→UNKNOWN/store.sync_failed；dir fsync 失败→UNKNOWN/store.sync_unknown；结构对象 sync 对整个结构仓文件/目录 fsync。缺失对象 `store.object_missing`。
- **显式非持久**：volatile 后端或 VOLATILE 标志；未显式请求的易失/降级永不发生；AT0 不计完成/耐久/恢复（重开即丢，单测验证）。

## 4 关键行为与错误映射（本 lane 实现口径）

### 4.1 store
| 场景 | status/reason | detail |
|---|---|---|
| 参数/非法结构/重复路径/无效键 | E_INTERNAL/INTERNAL | store.args / store.name |
| 绝对/越界/控制字符/空段/./..；保留 `.lvmps/` 对象路径 | E_OUT_OF_SCOPE/OUT_OF_SCOPE | store.name |
| 不支持区域（对象/归档/sync） | E_OUT_OF_SCOPE/OUT_OF_SCOPE | store.area / store.archive_area |
| 耐久不足（含 AT3+ 缓存/日志、AT0 release、AT3+ sync 等） | E_OUT_OF_SCOPE/MISSING_COVERAGE | store.durability_insufficient |
| 易失未显式请求 | E_OUT_OF_SCOPE/MISSING_COVERAGE | store.volatile_not_explicit |
| 后端能力虚报 | E_TYPE_MISMATCH/MISSING_COVERAGE | store.capability |
| 只读打开写操作 | E_NOT_READY/NOT_READY | store.read_only |
| 后端不可用/未知 backend | E_NOT_READY/NOT_READY | store.unavailable |
| 对象/归档项缺失 | E_STALE_HANDLE/HANDLE_STALE | store.object_missing |
| 不可变对象同名异内容 | E_TYPE_MISMATCH/TYPE_MISMATCH | store.object_conflict |
| 输出/负载缓冲不足 | E_ARENA_FULL/CAPACITY（out->len=required） | store.size |
| 写/发布 I/O 失败（预发布） | E_NOT_READY/NOT_READY | store.io |
| ENOSPC | E_ARENA_FULL/CAPACITY | store.no_space |
| 预发布 fsync 失败 | E_NOT_READY/UNKNOWN_OUTCOME | store.sync_failed |
| 已发布但 dir fsync/commit 结果未知 | E_NOT_READY/UNKNOWN_OUTCOME（PUBLISHED_UNSYNCED/UNKNOWN，persisted=0） | store.sync_unknown |
| 日志中段损坏/校验/序号/魔数 | E_TYPE_MISMATCH/TYPE_MISMATCH | log.corrupt（corrupt_offset） |
| 缓存缺失 | E_NOT_READY/NOT_READY | cache.missing |
| 缓存损坏/摘要不符 | E_TYPE_MISMATCH/TYPE_MISMATCH | cache.corrupt |
| 缓存同 key 异内容 | E_TYPE_MISMATCH/TYPE_MISMATCH | cache.conflict |
| 快照缺失 | E_STALE_HANDLE/HANDLE_STALE | store.snapshot_missing |
| 快照 magic/版本/畸形/哈希 | E_TYPE_MISMATCH/TYPE_MISMATCH 或 VERSION_MISMATCH（版本） | snapshot.magic / snapshot.version / snapshot.malformed / snapshot.hash |
| 快照同代冲突 / 旧代回填 | E_TYPE_MISMATCH/VERSION_MISMATCH | snapshot.conflict / snapshot.regression |
| 归档项未结清/活跃/待定 | E_NOT_READY/NOT_READY | store.archive_unsettled / store.archive_active |
| 归档重叠/空/缺口 | E_OUT_OF_SCOPE/OUT_OF_SCOPE | store.archive_overlap / store.archive_empty / store.archive_gap |
| 绑定缺失 | E_NOT_READY/NOT_READY（state ABSENT） | binding.absent |
| 绑定损坏/键不符/envelope 坏 | E_TYPE_MISMATCH/TYPE_MISMATCH（state CORRUPT） | binding.corrupt |
| 绑定到期 | E_LEASE_EXPIRED/LEASE_EXPIRED（state EXPIRED） | binding.expired |
| 绑定撤销 | E_OUT_OF_SCOPE/OUT_OF_SCOPE（state REVOKED） | binding.revoked |
| 绑定同代异内容/低代 | E_CONSTRAINT_CHANGED/BINDING_STALE | binding.generation |

补充：`object_spec.expected_size` 非零不符 → `E_TYPE_MISMATCH/TYPE_MISMATCH artifact.size`；`read_object` 的 `expected_digest` 非零不符 → `E_TYPE_MISMATCH/TYPE_MISMATCH store.corrupt`。STRUCTURE `read_object` 的 revision 未知 → `E_STALE_HANDLE/HANDLE_STALE git.unknown_commit`（不回落 head）。**文件区对象（dev/release）不存摘要旁路**：读取仅按名称取字节，完整性须由调用方以 `expected_digest` 固定或 `artifact.verify`/归档摘要校验；结构对象由 git 对象完整性保护。此项已写入 §7 限制。

### 4.2 git 写扩展
- `create_repo`：路径存在且非空/已是仓 → `git.exists`；支持 bare 标志；`init --initial-branch`；不依赖用户 git 配置（commit/tag 显式身份，禁用 gpg 签名配置）。
- `commit`：显式文件内容（add/replace/delete/executable）；私有 `GIT_INDEX_FILE`（不触碰仓工作树/仓 index/不 checkout）；路径冲突/重复 → `git.path_conflict`；删除不存在/目录 → `git.path_missing`（E_STALE_HANDLE）；ref 仅 `refs/heads/*` 更新/创建或 `refs/tags/*` 仅创建（否则 `git.ref_namespace`）；CAS 失败 → `git.ref_stale`（E_STALE_HANDLE）；create 且 tags 已存在 → `git.tag_exists`（E_OUT_OF_SCOPE）；Continues-From：仅非根段首提交，写入消息末段恰好一行 `Continues-From: <seg>#<commit>`；若调用方消息已含该前缀行 → `git.message`。不产生合并提交。
- `update_ref`：仅 heads（CAS 快进，非快进 → `git.not_fast_forward` E_OUT_OF_SCOPE）或 tags（仅创建；已存在 `git.tag_exists`）。
- `create_tag`：构造 annotated tag 对象（`git mktag`）并经 CAS 仅创建 ref；不创建/不验证签名（单测 grep 无 gpgsig）；已有 → `git.tag_exists`。
- `is_ancestor`：`merge-base --is-ancestor`；未知 → `git.unknown_commit`。
- `rollback`：resolve 目标/当前树；相同树 → **E_TYPE_MISMATCH/TYPE_MISMATCH git.no_change**（L0-M6b-01）；否则以目标树 + parent=expected_current 创建新提交并 CAS（历史保留；旧提交仍可达）；CAS 不符 `git.ref_stale`；非 heads `git.ref_kind`。
- `archive_segment`：在 `<archive_root>/<segment>.git` 建标准裸仓，`fetch <abs src> <tail>` 复制 tail 可达完整前缀并 `refs/heads/archive=tail`；自包含且保留原提交 id；已存在时校验 recorded tail(root refs/heads/archive)、first(=tail 的唯一根)、链、计数，相同 → `ALREADY_PRESENT`，任何不符/非仓 → `git.archive_conflict` 且不覆盖；失败清理新建目录。`first_commit` 可选且须为 tail 祖先（否则 `git.segment_gap`）。
- `verify_segment_chain`：锚点形状/唯一/顺序；首尾解析；root first 无父且为链首；tail 可达链按 `rev-list --reverse --parents` 逐提交验证单父线性（合并 → `git.segment_linear`）；锚点区间连续覆盖无跳段（`git.segment_gap`）；非根段首提交 parent=前段 tail 且消息末段恰一匹配 trailer（缺失/多/值错/非末段出现 → `git.segment_trailer`），根段首无 trailer；tip 必须等于末锚点 tail（`git.segment_tip`/VERSION_MISMATCH）；非空 archive_ref 必须为仓库且含 first/tail、first 为 tail 祖先、归档可达提交数 = 链上位置+1（缺仓/非仓 → `git.archive_missing` E_STALE_HANDLE；tail/first 缺失或不符 → `git.archive_mismatch`）。

### 4.3 artifact/release
| 场景 | status/reason | detail |
|---|---|---|
| 参数/名称越界 | E_INTERNAL/INTERNAL；越界名称 E_OUT_OF_SCOPE/OUT_OF_SCOPE | artifact.args / artifact.name |
| 制品缺失 / 镜像缺失 | E_STALE_HANDLE/HANDLE_STALE | artifact.missing |
| 摘要不符 / 大小不符 | E_TYPE_MISMATCH/TYPE_MISMATCH | artifact.digest / artifact.size |
| 同名异内容 | E_TYPE_MISMATCH/TYPE_MISMATCH | artifact.conflict |
| 源不可读/I/O | E_NOT_READY/NOT_READY | artifact.io |
| 区域/镜像标志不一致（dev/release 混用） | E_OUT_OF_SCOPE/OUT_OF_SCOPE | artifact.zone / release.dev_image |
| locate 输出不足 | E_ARENA_FULL/CAPACITY | artifact.path_size（out.len=required） |
| 清单 magic / 版本 / 畸形 / 哈希 | E_TYPE_MISMATCH/TYPE_MISMATCH（版本 VERSION_MISMATCH） | release.magic / release.version / release.malformed / release.hash |
| commit 不符 | E_OUT_OF_SCOPE/OUT_OF_SCOPE | release.commit |
| 版本字段不符 | E_TYPE_MISMATCH/VERSION_MISMATCH | release.version |
| 制品集合/构建输出不符 | E_TYPE_MISMATCH/TYPE_MISMATCH | release.artifacts |
| manifest_root 不符 | E_TYPE_MISMATCH/TYPE_MISMATCH | release.manifest_ref |
| 发布镜像缺 signature_ref | E_OUT_OF_SCOPE/OUT_OF_SCOPE | release.signature_missing |
| 签名引用形状/签名摘要/locator 不符 | E_TYPE_MISMATCH/TYPE_MISMATCH | release.signature / release.signature_ref |
| 未标 REPRODUCIBLE / 不可复现 | E_OUT_OF_SCOPE/OUT_OF_SCOPE | release.not_reproducible / build.not_reproducible |
| 运行数不足/run_id 重复/次数越界 | E_NOT_READY/MISSING_COVERAGE | build.runs_not_independent |
| 耐久不足 | E_OUT_OF_SCOPE/MISSING_COVERAGE | store.durability_insufficient |
| 写/同步/清单结果未知 | E_NOT_READY/UNKNOWN_OUTCOME | store.sync_unknown / store.sync_failed；publish out.flags `MANIFEST_UNKNOWN` |
| 清单编码输出不足 | E_ARENA_FULL/CAPACITY | release.size（out.len=required） |

- `encode_release_manifest`：校验字段/名称/摘要；artifacts 按 name 升序规范化；确定性编码；先拷贝 payload 再计算 `content_digest=SHA-256(完整字节)`（缺陷 B 修复）；info 填 payload_len/payload_hash/manifest_hash/content_digest。
- `decode`（内部）：按 (ptr,len) 校验 repo/commit/name/摘要/排序/重复/边界/尾随/哈希；字符串复制至调用方提供的 NUL 字符串 arena（缺陷 A 修复），从不修改规范输入字节；`verify_release` 用独立编码字节（verifier 模型）即可通过。
- `verify_release`：要求清单 REPRODUCIBLE；镜像为 release（严格标志）、signature_ref 非空、manifest_root==hex(content_digest)、commit 与 6 版本字段一致、制品集合一致；签名引用形状（DETACHED 置位、长度/非空、signed_digest==content_digest、locator==image.signature_ref）；随后验证 release 区每个制品：names 索引映射、对象大小与 SHA-256。**不读取签名文件、不验签、不解析信任**：`signature_verified` 恒 0、flags 恒含 UNVERIFIED_SIGNATURE，`signature_ref_consistent` 仅表示形状/摘要一致。
- `check_reproducible`：2–8 独立（run_id 非零互异）RELEASE 运行均带 CLEAN_TREE|PINNED_ENV|PINNED_TIME；commit/recipe/environment 一致；制品集（name/digest/size）逐项一致；否则 `build.not_reproducible`（INPUT/DIGEST/SIZE/MISSING/EXTRA 分类）或 `build.runs_not_independent`；成功 `reproducible=1`。
- `publish_release`：要求 AT2；校验清单（REPRODUCIBLE）、镜像/签名引用 crosscheck、≥2 独立可复现构建且构建输出==清单制品；源文件逐个读取并核对 digest/size；按对象/名称索引/清单顺序摄取（已存在同内容复用，异内容 conflict）；**清单最后以 AT2 写入为提交点**；清单写入后回读并重算 SHA-256（AT2 写集验证）；若目录同步失败 → `PUBLISHED_UNSYNCED/UNKNOWN_OUTCOME` + `MANIFEST_UNKNOWN`，清单可见但绝不报成功；后续幂等重试复用已有清单/对象；只报 UNVERIFIED_SIGNATURE|REPRODUCIBLE，signature_verified 不存在/恒 0。

## 5 测试与证据

环境：WSL2 Ubuntu 22.04（Linux 6.18.33.2-microsoft-standard-WSL2），GCC 11.4.0，git 2.34.1；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；独立构建目录 `/var/tmp/lv-mps-m6b`；临时数据在 `/var/tmp/lvmps-m6b-*`（测试自清理）。

| # | 测试 | 类型 | 结果 |
|---:|---|---|---|
| 1 | `tests/v111/unit/m6b_git_write.c` | 真 git 白盒单元：建仓/根提交/增改删/可执行位/CAS stale/路径冲突/命名空间/update_ref/annotated tag 无签名/ancestry/回滚新提交+无变化 no_change/段归档+幂等+冲突/双段链验证+tip 错+跳段+缺归档+缺 trailer+merge 非线/非仓 | PASS（`M6B GIT WRITE: PASS`） |
| 2 | `tests/v111/unit/m6b_store_core.c` | open/caps/info、dev/release/structure 对象、幂等/冲突/缺失/容量语义、expected_size、read revision 锚点、sync、read-only、volatile 后端与 VOLATILE posix、AT4/volatile_not_explicit、故障注入（fsync_file_fail/fsync_dir_fail/write_fail/enospc/short_write/commit_fail/commit_unknown/bogus token） | PASS（`M6B STORE CORE: PASS`） |
| 3 | `tests/v111/unit/m6b_store_planes.c` | journal 分段/分页/from_sequence/payload 容量/撕裂尾/恢复/中段损坏；cache put/get/verify/list/evict/缺失/损坏；快照 put/get（gen/hash/latest）/list/冲突/回归/坏容器/容量；binding put/get/list/锚点 generation/ABSENT/EXPIRED/REVOKED/BINDING_STALE/损坏；archive 活跃段/覆盖/重叠/空/缺口/名称冲突/标志/对象归档/源保留/manifest 文件；D-3 登记 encode/decode/损坏/对象持久化；D-4 retirement 不透明对象锚点读取；recovery 结构仓 helper | PASS（`M6B STORE PLANES: PASS`） |
| 4 | `tests/v111/unit/m6b_artifact_release.c` | dev/release put/verify/locate/verify_image_artifacts；LVMPS-RM 编码 vs 独立手工字节逐字节对照 + content_digest；verify_release（独立字节、signature_verified=0、不验签）；check_reproducible 正/负；verify 负例（manifest_root/signature_ref/signed_digest/dev image/非 REPRODUCIBLE/清单篡改）；publish_release 正例+幂等重试+MANIFEST_UNKNOWN 注入+release 对象/名称索引篡改与缺失 | PASS（`M6B ARTIFACT RELEASE: PASS`） |
| 5 | 6 个负例（`neg_m6b_store_{durability,conflict,log_corrupt,binding_gen}`、`neg_m6b_git_ref_stale`、`neg_m6b_artifact_not_reproducible`） | 正常启动/正常退出/精确退出码 1/具名原因/零副作用/前后状态核对 | 全部 PASS（ad hoc 运行输出 `LVMPS-NEG-RESULT exit=1 reason=... side_effect=0`；`v111-negative` 结果见下） |
| 6 | 2 个对抗（`adv_m6b_store_tamper`、`adv_m6b_artifact_tamper`） | 篡改 dev 对象/日志尾/缓存/release 对象/名称索引；期望摘要固定后拒绝；无越权通过 | PASS（`M6B ADV STORE TAMPER` / `M6B ADV ARTIFACT TAMPER`） |
| 7 | `make BUILD=/var/tmp/lv-mps-m6b v111-test` | 全量：v111-check（contract/headers）+ unit + negative + adversarial + plugins | 见 §5.1（本报告完成时记录实跑输出；该目标覆盖所有 lane 既有测试，非全部属 M6b） |

### 5.1 运行记录（2026-12-19，最终源/库）

- **构建**：`make -j8 BUILD=/var/tmp/lv-mps-m6b v111-build`（含本 lane 全部源）成功产出 `liblvmps_v111.a`；`make ... v111-cic` 产出 `libcic.a`。
- **本 lane 单测（make 构建出的二进制，直接执行）**：`m6b_git_write`、`m6b_store_core`、`m6b_store_planes`、`m6b_artifact_release` 全部 rc=0，末行分别 `M6B GIT WRITE: PASS` / `M6B STORE CORE: PASS` / `M6B STORE PLANES: PASS` / `M6B ARTIFACT RELEASE: PASS`。
- **本 lane 负例（ad hoc 构建，同一库）**：6/6 rc=1 且输出恰好一行 `LVMPS-NEG-RESULT exit=1 reason=<声明> side_effect=0`（durability=E_OUT_OF_SCOPE；conflict=E_TYPE_MISMATCH；log_corrupt=E_TYPE_MISMATCH；binding_gen=E_CONSTRAINT_CHANGED；git_ref_stale=E_STALE_HANDLE；artifact_not_reproducible=E_OUT_OF_SCOPE）；程序内已断言前后状态与零副作用。make 构建的 `neg_m6b_git_ref_stale`、`neg_m6b_artifact_not_reproducible` 直接执行亦 PASS。
- **本 lane 对抗（ad hoc 构建，同一库）**：`adv_m6b_store_tamper`、`adv_m6b_artifact_tamper` 均 rc=0（`... PASS (no counterexample found)`）。
- **全量 `make BUILD=/var/tmp/lv-mps-m6b-recovery v111-test`（m6b-recovery lane 在其独立 BUILD 上实跑，工作区=同一最终源，含本 lane 全部 12 个测试）**：`summary suites=unit:84/84,negative:173/173,adversarial:50/50 total=307 passed=307 failed=0`，`RC=0`；日志 `/var/tmp/lv-mps-m6b-recovery-full.log`。其中本 lane 结果逐项可核：`PASS unit/m6b_artifact_release`、`PASS unit/m6b_git_write`、`PASS unit/m6b_store_core`、`PASS unit/m6b_store_planes`；`PASS negative/neg_m6b_{artifact_not_reproducible,git_ref_stale,store_binding_gen,store_conflict,store_durability,store_log_corrupt}`（exit=1 + 声明 reason + side_effect=0）；`PASS adversarial/adv_m6b_{artifact_tamper,store_tamper}`。
- 本代理随后在同一工作区用 `/var/tmp/lv-mps-m6b` 复跑全量时，`make -j8` 在并行链接阶段被系统 `Killed`（日志 `/var/tmp/v111-m6b-full.log` 末尾 `make: *** Killed`，非测试失败/非编译错误；疑与并发构建资源竞争有关）；此前该 BUILD 上的阻塞为 recovery lane 负例测试的 `m6brec_pending_item`（已由 recovery 修复，见其停写通知与上条全量结果）。最终以 lead 统一复跑为准。本 lane 12 个测试在独立 BUILD 全量中均 PASS。
- **SHA-256 对照**：`lvmps_sha256` 对空串/`abc`/长句输出与 Python 3.10.12 `hashlib.sha256` 完全一致（见 §7.5）。
- 复跑命令见 §8；故障注入项由 `m6b_store_core`、`m6b_artifact_release` 覆盖。

## 6 缺陷与修复登记（D-M6b）

| 编号 | 发现方 | 缺陷 | 修复 | 回归 |
|---|---|---|---|---|
| D-M6b-01 | m6b-verifier | manifest_decode 对非 NUL payload 切片用 strlen 类 helper（commit_ok/validate_name）→ 合法 LVMPS-RM 必被拒且可能越界读 | 改为按 (ptr,len) 校验（commit/name/sorted），并将 repo/commit/names 复制到调用方 NUL 字符串 arena；调用方传 heap arena；规范输入字节不改写 | `m6b_artifact_release` 独立字节 verify/publish PASS；verifier 复跑 P05 |
| D-M6b-02 | m6b-verifier | manifest_serialize 在 memcpy payload 之前计算 content_digest → digest 为“零 payload 清单”的哈希 | 先 memcpy(bytes+64,payload) 再 SHA-256(全字节)；payload_hash/manifest_hash 不变 | 单测逐字节对照 + digest 与独立模型一致 |
| D-M6b-03 | m6b-recovery | `get_type_snapshot` selector 掩码：`~(uint64_t)RESERVED_MASK`（uint32 取反后 cast）错误置高 32 位，任何 selector 被拒 | 改为 `selector_bits & ~(uint64_t)7u`；全局 grep 仅此一处 | 快照单测 gen/hash/latest PASS；recovery 复跑 |
| D-M6b-04 | m6b-recovery | 快照读取用 root 直读文件而非结构 git → ENOENT 被映射 store.corrupt | put 幂等/get/list 全部改用 `lvmps_store_structure_read` | 快照单测往返 PASS |
| D-M6b-05 | 自测 | 十六进制文件名（writer/segment/绑定 generation/快照 generation）按小端解析，ID 错位（如 writer 0x11→0x1100...） | 解析改为大端（MSB 优先）；生成仍 `%016llx` | 日志/绑定/快照分页与锚点单测 PASS |
| D-M6b-06 | 自测 | `structure_list` 对尾随 '/' 前缀与部分目录前缀过滤错误（绑定 put 误判不存在→重复提交） | 支持 slash 结尾前缀与 kind 前缀显式过滤 | 绑定幂等/列表单测 PASS |
| D-M6b-07 | 自测 | binding key 64B 布局中 component_version 覆盖 component_id_hash 高 32 位 | 紧凑布局：scope4+realm8+domain8+cell24+instance8+component8+version4；路径随布局 | 绑定单测通过（临时数据无兼容负担） |
| D-M6b-08 | 自测 | archive 单元目录：mkdir_p 后再 mkdir 必失败；父目录 `archive/` 未创建；计划/名称冲突检查顺序错误；重叠/空判定 | 先查名称存在（冲突先于覆盖检查）；创建父链后独占 mkdir；语义：through<prev overlap、through==prev empty、超流 gap、同段有后继 active | archive 单测全套 PASS |
| D-M6b-09 | 自测 | archive 持 store 锁再调用 scan/segment helper 自锁 → 死锁（m6b_store_planes 挂起） | 互斥锁改递归（store 与 artifact provider）；store 内可重入 | 测试不再挂起；40s timeout 内通过 |
| D-M6b-10 | 自测 | cache_put 幂等/race 分支 free 后 cleanup 再 free → double free | free 后置 NULL | 缓存单测 PASS（ASAN 未跑，见 §7） |
| D-M6b-11 | 自测/契约 | 写失败时 out 未填 NOT_PUBLISHED（保持 0） | publish_object/put_type_snapshot/put_binding/cache_put/sync 初始化 out 为 NOT_PUBLISHED（成功由 fill 覆盖；UNKNOWN/PUBLISHED_UNSYNCED 精确填） | store core 故障测试断言 outcome NOT_PUBLISHED PASS |
| D-M6b-12 | 自测 | 结构对象“替换”期望错误（误以为同名可更新）；契约实为不可变 | 实现保持不可变（同名异内容 conflict）；单测改为新路径生成新提交、旧 revision 可读、head 读返回最新提交 | 单测 PASS |
| D-M6b-13 | lead L0-M6b-01 | `git.h` rollback 无变化状态码歧义（函数注释 E_NOT_READY vs 错误表 E_TYPE_MISMATCH） | lead 裁定 E_TYPE_MISMATCH/TYPE_MISMATCH + detail git.no_change；公共头注释已由 lead 修正；实现/单测按裁定 | git 单测断言 exact；负例/报告口径一致 |
| D-M6b-14 | 自测 | snapshot record.commit 语义未明 | 明确为“读取时包含快照的 head 结构提交”（非引入提交）；恢复用显式锚点 | 文档 §2.6；recovery 不依赖该字段 |
| D-M6b-15 | m6b-recovery | 报告 `scan_log` 分页（from_sequence>1）返回 log.corrupt，建议 expected_seq 从 from_sequence 开始 | 当前实现：`scan_log` 每写者以 `next_seq=1` 起步，j_scan_writer 从流首帧校验连续性，from_sequence 仅作跳过过滤（不跳过完整性）；探针（append 1..3、close/reopen、from=1/2/3/4）均 err=0 且返回 3/2/1/0 条；m6b_store_planes 的 record_cap 分页续扫 PASS。未改；若 recovery 仍有失败需其给 writer/from/段清单复现（其建议的 expected_seq=from_sequence 会与首帧校验冲突） | 探针 & 单测通过；待 recovery 复测 |

## 7 未覆盖、限制与风险（必须保留）

1. **未运行/未证明**：断电/真实块设备耐用性（U3）未验证；WSL/9p 不外推任意 Linux 块设备；`POWERLOSS_UNVERIFIED` 恒置。
2. **签名/发布外部面**：未执行真实签名、密钥/信任锚、GitHub Releases 或等价外部制品区传输（U2/U4）；底层故意不验签——仅验证引用形状/摘要一致；MPS-32 最终关闭仍依赖用户/外部证据。单测以“本地 release 区 + 任意 scheme/key 字符串 + 无签名文件”证明不验签。
3. **MPS-12/14/15/54 的恢复/待定/守卫/跨进程**：recovery 编排、retirement 编码、pending ledger、探测 2x2、责任移交、实例分类属 m6b-recovery lane 与本报告引用其约定；本 lane 仅提供 store 平面/登记 codec/结构仓 helper/不透明 retirement 存储与锚点读。真实多进程/旧控制代/隔离/存活实例重建属 M6c/M8；MPS-12 仅覆盖存储与锚点/登记侧。
4. **并发**：单进程内经每句柄递归互斥锁串行化；跨进程依靠原子 `link()` create-only、git CAS；未做跨进程同 key 缓存/绑定/快照并发竞态压测（M8）；日志 append 假设同一 write 流单写者（跨进程同 writer_id 未加文件锁）；append/scan 每次重读全部段（O(n) 于记录数/段数），适合低频控制路径，不面向海量/热路径（契约：git/日志/归档为低频）。
5. **内存/规模**：archive 将覆盖记录/对象读入内存后写单元（受对象/区间大小限制，非流式）；artifact put/publish 读整文件。SHA-256 为自实现标准算法，已与系统 Python 3.10 `hashlib.sha256` 对照三组输入（空串 / `abc` / `The quick brown fox jumps over the lazy dog`）：`e3b0c442…` / `ba7816bf…` / `d7a8fbb3…` 逐字节一致（未做 NIST 长消息/百万字节向量与性能测试）。
6. **文件区对象完整性**：dev/release named 对象无摘要旁路；读取不自动发现篡改，需 `expected_digest`/artifact.verify/归档摘要固定；结构 git 对象由 git 完整性保护。此与 `store.h` “corrupt/digest mismatch”措辞的张力已记录；若 verifier 要求无期望摘要也检测，则需契约/格式追加（侧车元数据）并另行评审。
7. **快照 commit 语义**：`record.commit` 为读取时 head；非引入提交；如需“首次引入提交”需额外 `git rev-list --reverse` 定位并改契约说明（未做）。
8. **HTTP/外部区**：artifact provider 仅本地目录；GitHub Releases 上传/下载不在实现内（U2）。
9. **测试缺口**：负例每文件一拒绝场景（非穷举）；未跑 ASAN/UBSAN/valgrind（double free 由自测发现并修复）；未做大文件（>数 MB/GB 边界）、64MB 段上限、32 位平台、SHA-256 仓库（64 位 oid）、tag 名/分支名边界穷举；未做跨进程并发试验；未独立验证 `archive_digest` 重算（报告已给布局，verifier 可复算）。
10. **D-11 接线**：store/recovery/artifact 不在 M1 七初材内；未新增 `kplug_store`/`kplug_artifact` .so 或 Stage-0 装载路径；符号已在库内导出并由单测直接调用；M3/M6c 接线待后续。M6b 恢复 lane 的 `*m6b_recovery*` 文件在共享套件中，由该 lane 负责；本报告不为其通过背书。
11. **未改公共头**：所有格式/符号落在 internal 头与实现文件；`include/lvmps/README.md`/harness 登记由 lead 统一整合（D-8）。

## 8 复跑命令

```sh
# WSL Ubuntu，仓库根；独立 BUILD；临时根由测试自建/清理
make BUILD=/var/tmp/lv-mps-m6b v111-test
# 单套件：
make BUILD=/var/tmp/lv-mps-m6b v111-unit
make BUILD=/var/tmp/lv-mps-m6b v111-negative
make BUILD=/var/tmp/lv-mps-m6b v111-adversarial
# 仅本 lane 单测（构建库后）：
cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter -Wshadow \
   -Wstrict-prototypes -Wmissing-prototypes -D_POSIX_C_SOURCE=200809L -pthread \
   -Iinclude -Isrc/v111 tests/v111/unit/m6b_artifact_release.c \
   -Wl,--whole-archive /var/tmp/lv-mps-m6b/v111/liblvmps_v111.a \
   /var/tmp/lv-mps-m6b/v111/libcic.a -Wl,--no-whole-archive -rdynamic \
   -ldl -lm -pthread $(python3-config --embed --ldflags) -o /var/tmp/m6b_artifact_release
/var/tmp/m6b_artifact_release
# 故障注入（仅测试用 env，open 时读取一次）：
#   LVMPS_STORE_FAULT=fsync_file_fail|fsync_dir_fail|rename_fail|write_fail|enospc|
#                     short_write|commit_fail|commit_unknown （逗号分隔；未知 token → store.args）
#   LVMPS_ARTIFACT_FAULT=fsync_file_fail|fsync_dir_fail|rename_fail|write_fail|enospc
```

## 9 文件 SHA-256（本 lane 写区，2026-12-19）

聚合（`src/v111/{kernel,internal}/{store,artifact}/` 共 19 个 .c/.h，按路径排序 sha256sum 清单的 SHA-256）：`3b910a34db883f16d05fd143d58b0da8523fb294646906fd549ea95cae3bfa43`
`src/v111/boot/git_cli.c`：`5d98c8afbe8c6f00c5ccd1cbe82909245251e98609bc40560fe500683ae23b0c`

| 文件 | sha256 前 16 位 | 行数 |
|---|---|---:|
| src/v111/internal/artifact/artifact_internal.h | ebaeee7b2a1122d5 | 155 |
| src/v111/internal/store/git_extra_internal.h | b721c39f32658239 | 40 |
| src/v111/internal/store/store_hash.h | 54cb0c222967474f | 28 |
| src/v111/internal/store/store_internal.h | e3469e4905af141e | 395 |
| src/v111/kernel/artifact/artifact_area.c | 31de37583ea9de25 | 1186 |
| src/v111/kernel/artifact/artifact_release.c | 2071372c791d0b4c | 1595 |
| src/v111/kernel/artifact/artifact_service.c | 2169be2e79326ad6 | 195 |
| src/v111/kernel/store/store_archive.c | 4ceb5c0f1e08fe90 | 1246 |
| src/v111/kernel/store/store_bindings.c | f1cdb959c0150dab | 867 |
| src/v111/kernel/store/store_cache.c | b5f25f794ee6f741 | 751 |
| src/v111/kernel/store/store_core.c | 4eb1e2c96fbcbc05 | 1173 |
| src/v111/kernel/store/store_hash.c | ac6b332659299197 | 202 |
| src/v111/kernel/store/store_log.c | 5d28cdbc5b3b6ab5 | 1058 |
| src/v111/kernel/store/store_objects.c | 5bb73126ebc430c3 | 720 |
| src/v111/kernel/store/store_registration.c | 3dab35fd1cde87b0 | 542 |
| src/v111/kernel/store/store_service.c | b87795040dc4cf12 | 36 |
| src/v111/kernel/store/store_structure.c | f74010af6d06476f | 1021 |
| src/v111/boot/git_cli.c | 5d98c8afbe8c6f00 | 3706 |

测试 SHA（前 16 位）：m6b_git_write `68893023798a8e24`(540)；m6b_store_core `1cb0b75bcfe81435`(568)；m6b_store_planes `656c6ec25ae56c8f`(1032)；m6b_artifact_release `a7fbc32c600ea661`(712)；neg_m6b_store_binding_gen `93293c5430b3732c`；neg_m6b_store_conflict `9a033e590911601e`；neg_m6b_store_durability `78f57dba57972f70`；neg_m6b_store_log_corrupt `360d7d1ef035877e`；neg_m6b_git_ref_stale `b1e525fa20c91acd`；neg_m6b_artifact_not_reproducible `81fc9d9840de2534`；adv_m6b_store_tamper `29dba4fdce0f9796`；adv_m6b_artifact_tamper `257fef933c808aed`。

## 10 最终复跑记录

（由 lead 统一复跑时以实际输出为准；本代理复跑后在本节追加。）

- 本 lane 单元：m6b_git_write / m6b_store_core / m6b_store_planes / m6b_artifact_release — 均 PASS（ad hoc 于最终源+库）。
- 本 lane 负例 6/6、对抗 2/2 — 均 PASS（ad hoc，精确退出码/原因/零副作用）。
- **全量套件**：m6b-recovery lane 在 `/var/tmp/lv-mps-m6b-recovery` 上实跑 `make ... v111-test` → unit 84/84、negative 173/173、adversarial 50/50，**307/307 PASS，RC=0**（日志 `/var/tmp/lv-mps-m6b-recovery-full.log`）；含本 lane 4 单测 + 6 负例 + 2 对抗的 PASS 行（见 §5.1）。本代理同工作区 `/var/tmp/lv-mps-m6b` 的复跑在并行链接阶段被系统 `Killed`（非测试失败，日志 `/var/tmp/v111-m6b-full.log`）。最终以 lead 统一复跑为准。
