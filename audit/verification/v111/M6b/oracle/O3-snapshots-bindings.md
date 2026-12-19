# O3 类型快照、派生缓存与关键绑定持久化（M6b-P03/P04/P07）

| 项 | 内容 |
|---|---|
| 条款 | D13 §12.1（长期/短期/权威输入、关键绑定）、§12.5（关键绑定与存储降级）、§19.3；P-013 D7；T5 MPS-14/54；kernel/store.h、kernel/binding.h、type.h（LVMPS-TS）、kernel/type.h |
| 观察面 | store.put_type_snapshot/get_type_snapshot/list_type_snapshots；put_binding/get_binding/list_bindings；cache_*；type_system.export_snapshot（M2 公共 ABI）作为权威字节来源；外部字节操作制造损坏；独立 FNV/SHA-256 与 LVMPS-TS/LVMPS-BR 布局复算 |
| 独立生成 | 由 type_system 导出真实快照；独立构造绑定记录与规范字节；外部损坏注入 |

## 独立预期

### S1 类型快照存储
- 权威字节来源：初始化 boots + 初材（含 base_types/base_checkers）后调用 `fx->services.type_system->export_snapshot` 得到规范 LVMPS-TS 容器字节 A（探针独立校验 magic "LVMPS-TS"、SHA-256(A)、header 字段与快照 hash 布局按 type.h 头注释）。
- put_type_snapshot(A, required AT3) → LV_OK、outcome=COMPLETED、achieved≥AT3、persisted=1、commit 非零、revision/size/digest 与 A 一致（SHA-256）；同代同字节重复 → 幂等；get_type_snapshot 显式 generation 或 snapshot_hash 或 LATEST 均返回逐字节 A，record 字段（format/schema/type_contract/payload_len/payload_hash/snapshot_hash/content_digest/commit）与独立解析一致。
- 容器校验（不依赖类型语义）：改 magic → E_TYPE_MISMATCH/TYPE_MISMATCH/snapshot.magic；改 format/schema/type_contract → VERSION_MISMATCH/snapshot.version；截断/尾随/坏长度 → TYPE_MISMATCH/snapshot.malformed；翻转 payload 不改 hash → TYPE_MISMATCH/snapshot.hash（或 payload_hash/snapshot_hash 不符）；全部拒绝且零副作用（不产生提交/不覆盖已有）。
- 代际：同 generation 异字节 → `E_TYPE_MISMATCH/VERSION_MISMATCH/snapshot.conflict`（不覆盖）；低于已存最新代的未存快照 → VERSION_MISMATCH/snapshot.regression（旧代不可回填覆盖）；新 generation 追加（保留旧代，旧代仍可按其 generation/hash 读取）；required < AT3 → durability_insufficient。
- get 缺失（不存在的 generation/hash）→ `LV_E_STALE_HANDLE/HANDLE_STALE/store.snapshot_missing`；乱选多项/非法 selector → E_INTERNAL/store.args 或 store.snapshot_missing（按头）；输出缓冲不足 → E_ARENA_FULL + out.len=required，写零字节。
- 不解释/认证类型语义：put 不因“快照中包含未知类型”而拒绝（容器级有效即可）；类型语义由 type_system.import_snapshot 验证（M2）。

### S2 关键绑定持久化（envelope）
- 规范 payload：探针按 binding.h 独立构造合法记录（至少：AUTH_BINDING explicit kernel default、AUTH_BINDING user plugin、DISPOSAL_BINDING kernel default、MODE_GRANT、TYPE_BINDING）并用独立编码器（O9）输出规范字节 P（含末尾 content_hash）；独立校验 P 长度/字段/哈希。
- put_binding(record, required AT3) → LV_OK/COMPLETED/persisted=1/commit 非零；返回 revision=record_generation、digest=SHA-256(P)（按头“size/digest describe the written bytes”）；结构持久字节 envelope 独立复算：64B header：magic "LVMPS-BR"、format=1、reserved=0、payload_len=len(P)、payload_hash=FNV(P)、record_hash=FNV(header[0..31]||P)、其余保留 0；payload==P。若实现将 envelope 编码为结构对象/文件，探针通过外部字节/对象读取核对（若不可见，降级为 API 行为 + 报告登记限制）。
- 同代同字节 → 幂等（同 commit，不追加新提交）；同代异字节/低代 → `LV_E_CONSTRAINT_CHANGED/BINDING_STALE/binding.generation`（无覆盖/不回滚/不重新激活），旧记录仍可读取且 generations 只增（历史保留：旧代按锚点 commit 仍能读到旧记录）。
- get_binding（当前 head，now=有效时钟）：ACTIVE → LV_OK/state=ACTIVE，返回记录字段与规范字节一致；ABSENT（无记录，含未知 kind/key）→ `LV_E_NOT_READY/NOT_READY/binding.absent`，out_state=ABSENT 且输出零化——**缺失绝不当默认**；REVOKED（flags 含 REVOKED）→ `LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE/binding.revoked`；EXPIRED（expires_at_ns≤now 或 boot_generation 不符）→ `LV_E_LEASE_EXPIRED/LEASE_EXPIRED/binding.expired`；now=NULL 时仅结构+REVOKED 评估（时间型报 ACTIVE）。
- 显式默认与缺失区分：put AUTH explicit kernel default 记录（auth_kind=1、provider_id_hash=0xf04b5d7ad3765230、provider_version≠0、provider_api_version=LVMPS_AUTH_API_VERSION、provider_path_class=LV_AUTH_FAST、provider_caps=0、authority=DOMAIN_OWNER 或 ASSEMBLY/DOMAIN_AUTH_PLUGIN、issuer_id_hash≠0、flags=0）→ get 返回 ACTIVE 且记录为显式默认；未 put 任何 AUTH 时 get 返回 ABSENT 而非默认。
- 锚点读取：get_binding(..., structure_commit = 旧 commit)：读到该锚点时的记录（旧代或缺失），不得静默读新 head；未知 commit（伪造 hex）→ `LV_E_STALE_HANDLE/HANDLE_STALE/git.unknown_commit`；空/NULL 用 head。list_bindings(kind, commit, ...) 返回该锚点下每个逻辑键最高代；坏记录 → E_TYPE_MISMATCH/TYPE_MISMATCH/binding.corrupt 并 *out_count=total，不静默跳过；容量不足 → E_ARENA_FULL 且 *out_count=total，填充 cap。
- 损坏注入：外部定位当前记录/envelope 字节（若可见）翻转 payload 或 header 一字节 → get_binding 返回 state=CORRUPT、E_TYPE_MISMATCH/TYPE_MISMATCH/binding.corrupt（不返回旧代“看似有效”），结构/其它记录不变；不可定位则记录 blocked。
- 绑定记录不自证：put 对非法记录（自绑定/DOMAIN_AUTH_PLUGIN 无 proof/用户声明 kernel scope/plugin authority 等）由 binding 层校验拒绝（详见 M4）；store 只校验 envelope/代际/规范字节，不自创 provider 语义。

### S3 缓存与权威分离
- cache_put/get 用 cache_digest=FNV(payload) 独立复算；缺失/损坏/冲突见 O2；缓存删除（evict）不影响快照/绑定/结构对象。
- 缓存元数据键含 type_id/type_version/content_hash/created_by/representation_version；探针用独立 FNV 校验 cache 文件（若可见）或 cache_verify 结果；同一快照在缓存缺失时仍可读（快照为权威）。

## 判定
- 快照容器/绑定 envelope 的独立复算不符、同代/低代冲突未拒、缺失被当默认、锚点读取读新 head、损坏未报 corrupt → 失败。
- 类型语义/CIC 判定正确性不在本 oracle；M6b 只验证字节容器、存储与恢复对接。
