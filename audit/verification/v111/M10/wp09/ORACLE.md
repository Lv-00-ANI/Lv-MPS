# M10 WP-09 独立 Oracle（task-91）

本文件只从生效设计/冻结公共契约推导预期，不读取实现侧测试或预期表。

## O1 派生类型注册治理（MPS-42/14；kernel/type.h M10 C3）

1. **身份**：新类型 `origin=USER`、`type_id` 非 base 区间、`handle_type_tag>=0x2000` 且不与其它 `type_id` 冲突、名称不占用 `base.` 命名空间、`type_version/type_id/tag` 非零；否则沿用 `register_type` 映射 `E_OUT_OF_SCOPE/OUT_OF_SCOPE` 或 `E_TYPE_MISMATCH/TYPE_MISMATCH`。父 `(id,version)` 必须已注册，否则 `E_OUT_OF_SCOPE/MISSING_COVERAGE`。
2. **模型继承**：派生注册结构没有调用方模型字节字段；成功记录必须复制父的规范 CIC model bytes（`format/encoding/len/content_hash` 与字节全等），不得篡改父/根。
3. **checker 继承**：`inherit_checker=1` 复用父 checker 绑定并忽略请求 checker 字段；USER 父的 USER checker 成功，base 父的 base-root checker 因 M1“USER 类型不得绑定 base-root checker”被拒；`inherit_checker=0` 要求 checker 已注册、已 rooted、且绑定恰为新 `(type_id,type_version)`；复用父 checker 显式绑定新类型应 `E_TYPE_MISMATCH/TYPE_MISMATCH`；未知 checker `E_TYPE_MISMATCH/MISSING_COVERAGE`。
4. **根/闭包/构成对应**：派生仍须经同一治理路径：成员链须已注册、非自引用、并覆盖 checker 根 base 类型及直接依赖绑定类型；不满足 → `E_TYPE_MISMATCH/TYPE_MISMATCH`（缺成员/自引用按既有 M1 映射 `E_OUT_OF_SCOPE/...`）。
5. **CIC**：模型必须经当前 fixed-point judge 以同一预算重判；`LEGAL` 才成功。独立探针用公共 `lvmps_judge_bind/unbind` 临时绑定包装 decider：缺 decider → `E_UNJUDGED/CHECKER_UNAVAILABLE`，UNDECIDABLE 包装 → `E_UNJUDGED/UNDECIDABLE` 且 `stats.cic_undecidable+1`，PROBLEM 包装 → `E_TYPE_MISMATCH/TYPE_MISMATCH` 且 `stats.cic_problem+1`；恢复原 decider 后同一请求成功。成功 view 的 `cic_evidence_*` 必须等于探针对父模型独立调用 `lvmps_judge_decide` 得到的 evidence triple。
6. **幂等/冲突/零变更**：同 `(id,version)` 同内容 → `LV_OK` 且类型/检查器计数、registry generation、规范导出字节全不变；异内容 → `E_TYPE_MISMATCH/VERSION_MISMATCH` 且零变更；参数错误 → `E_INTERNAL/INTERNAL` 且零变更；注册失败后 `export_snapshot` 字节必须与失败前全等（规范导出是全 registry 状态的完整字节函数）。
7. **版本化**：同 `type_id` 新版本成功会让旧版本 `status=SUPERSEDED`，旧记录 content_hash/model 不变、旧 TypePin 仍验证成功、旧版本 view 仍 VALID；新版本 current，内容哈希不同。
8. **容量**：持续派生直至注册表满，下一次注册须 `E_POOL_FULL/CAPACITY` 且零变更；满时既有记录的同内容幂等重放仍应 `LV_OK` 且零变更（重复检查先于容量）。容量数值不硬编码，以真实失败为准（上限尝试 600 次）。

## O2 快照容器与首差异 oracle（kernel/type.h §compare_snapshot；lvmps/type.h 容器）

1. **独立容器校验**：探针自行实现 FNV-1a 64（offset basis `14695981039346656037`，prime `1099511628211`）、64 字节头解析、payload/snapshot 哈希重算，不调用实现助手；独立 FNV 必须与 `lvmps_fnv1a64` 相等。
2. **首差异定义**：`first_diff_offset` 为 0-based 首个不同字节；一个字节串为另一真前缀时 offset=较短长度，`kind=LENGTH`；全等 `kind=EQUAL`、offset=0、`common_prefix=长度`；`common_prefix`=首个不同字节下标或较短长度。独立 oracle 以逐字节扫描给出 `(equal,kind,offset,common_prefix)`，并独立计算两端 FNV 哈希。
3. **compare_snapshot 成功字段**：`LV_OK` 表示比较完成；`struct_size/flags` 输入按调用方值保留（本探针用 `sizeof`；另测调用方 struct_size=sizeof+77 的非零合法值被保留）；`anchor_len/current_len`、`anchor_hash/current_hash`、`anchor_snapshot_hash`（anchor 头 offset 56）、`current_snapshot_hash`（当前重导出头）、`reserved=0`。比较只读：before/after `export_snapshot` 字节、stats、check/view stats 全不变。
4. **首差异正例**：真实 registry A（base + 用户 checker + 派生 D1）与 B（再派生 D2）满足 B.gen=A.gen+1、B.types=A.types+1、checkers 不变；`compare(A)` 首差异必为 header generation 字段 offset 24。真实第三 env T 以相同注册序列得到同 generation、同 checker section、同长度快照，但 D1 的类型名/scope 不同 → 首差异必为 T 中 D1 type_record 的 `content_hash` 字段（记录起点+40），且总差异字节数≥3（content_hash、name、scope 等），证明不是只比头部。
5. **结构负例**：anchor 为 LVMPS-TS 容器；坏 magic、len<64、截断致 `payload_len!=len-64`、尾随字节、flags≠0、checker/type 计数超上界、payload_len 不符 → `E_TYPE_MISMATCH/TYPE_MISMATCH` + `snapshot.malformed`；format/schema/type_contract 不符 → `E_TYPE_MISMATCH/VERSION_MISMATCH` + `snapshot.version`；payload_hash、snapshot_hash 或未重算的 payload 字节变化 → `E_TYPE_MISMATCH/TYPE_MISMATCH` + `snapshot.hash`。所有失败后状态不变。
6. **参数负例**：NULL out / out.struct_size 非 0 且非 sizeof / out.flags≠0 / anchor.ptr=NULL 且 len>0 → `E_INTERNAL/INTERNAL` + `snapshot.args`（out 的 struct_size/flags 等预填字段不得被改写）；anchor=NULL, len=0 归入 malformed（len<64）。
7. **截断/容量**：(a) 纯 helper 对有效快照的严格前缀返回 `LENGTH`、offset=前缀长度；(b) 合法 4 MiB（`LVMPS_TYPE_SNAPSHOT_MAX_BYTES`）容器被 compare 接受并按独立扫描报告首差异；(c) MAX+1 字节容器被 `snapshot.malformed` 拒绝；(d) `export_snapshot` 容量不足返回 `E_ARENA_FULL/CAPACITY`、`out.len`=所需长度、短缓冲零部分写、info 仍填充。
8. **多差异/最早偏移**：构造 header-valid anchor（改动 payload 单字节、3 个 payload 字节、或 payload+generation 并重算哈希），compare 必须报告最早不同字节位置；独立扫描校验偏移与差异字节数。
9. **纯 helper**：`lvmps_type_snapshot_first_diff` 无状态；NULL out 或 NULL a/b 且长度>0 → `E_INTERNAL`；NULL 且长度 0 合法；填 `equal/kind/offset/lengths/FNV/common_prefix`，`anchor_snapshot_hash=current_snapshot_hash=0`，`reserved=0`，保留调用方 struct_size/flags；差分 200 对随机长度/共享前缀向量全部匹配独立 oracle。
10. **导入回放**：新真实 env 以相同 checker 元数据重注册后导入 B → `LV_OK`、`appended_types=B.type_count-base_count`、`matched_types=base_count`、`verified_checkers=B.checker_count`、`status_updates=0`、`new_current_types=2`、`registry_generation=snapshot_generation=B.gen`、`snapshot_hash=B.header hash`；重导出逐字节等于 B；`compare(B)` equal=1；再次导入幂等零变更。

## O3 旧 M2 API 3→2 兼容（kernel/type.h 冻结说明；L0-05）

- `LVMPS_TYPE_SYSTEM_API_VERSION==3`、`LVMPS_TYPE_SYSTEM_API_VERSION_M2==2`、ops 符号不变 `lvmps_type_system_ops_v1`。
- `lv_type_system_ops` 既有 14 个函数指针顺序/偏移保持（`register_checker` 起每项 `sizeof(void*)`）；`register_derived_type`、`compare_snapshot` 恰追加在 `check_view_stats` 后；`sizeof(lv_type_system_ops)==offsetof(compare_snapshot)+sizeof(void*)`；服务 `api_version=3`、`struct_size==sizeof`，全部旧/新 ops 非 NULL。
- 旧 M1/M2 操作功能回归：`m2_setup_user_pair` 真实注册 checker/type；export size-query/短缓冲/确定性；`verify_type_pin` 成功与 mismatch；`get_current_type`；`compile_check_view`/`get_check_view`/`invalidate_check_views`/`revalidate_check_views`/`check_view_stats`；`import_snapshot` 同快照幂等；使用 M10 派生注册后旧 export/pin/view/import 仍一致。

## O4 type service lookup 失败关闭（internal/type/type_service_lookup.h 契约）

- 仅精确 `(cells,gate)` 匹配且实例 active 时返回该实例 ops，`*out_ops` 借用、`ctx` 为该实例；成功为 `LV_OK`。
- `cells/gate/out_ops` 为 NULL → `E_INTERNAL/INTERNAL`；有任何失败 `*out_ops=NULL`。
- 无活动实例、实例非活动/已 fini、或多于 1 个匹配 → `E_NOT_READY/NOT_READY`；不返回半初始/已 fini 实例；只读不改 registry。
- 独立探针：未 boot 的 fx0 无实例失败；活动 fx1/fx2 各解析到自己且互不相同；交叉 `(cells1,gate2)`/`(cells2,gate1)` 失败；卸载 fx1 type 插件后 fx1 失败而 fx2 仍成功且可再次失败关闭。（内部 seam 证据；非公共 ABI。）

## O5 与 M6b recovery 首差异语义对齐（recovery.h `first_diff_offset`；M6b O6）

- 在真实 M6b store 中保存 anchor A（AT3 结构提交），真实 recovery（crash-rebuild）对当前 registry B 运行：锚定快照导入/校验后 recovery 重导出 registry，若与锚定字节不同则 `state=ISOLATED`、`first_diff_kind=LV_RECOVERY_DIFF_SNAPSHOT`、`first_diff_offset` 为首差异字节（0-based；前缀取较短长度）。
- 同一 A/B 对：`compare_snapshot(A)` 与纯 helper 与独立字节扫描得到的 offset 必须与 recovery 报告全等（本 WP 预期 24，因仅 generation 先变化）；错误码 `LV_E_TYPE_MISMATCH/TYPE_MISMATCH`，detail 为 `recovery.snapshot_mismatch`（或 `recovery.snapshot`）。
- 对照：registry B + 锚定 B 的 recovery run 不报告 snapshot first-diff（`first_diff_kind=NONE, offset=0`）。
