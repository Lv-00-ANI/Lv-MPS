# O1 三平面、耐久等级、显式降级与写结果（M6b-P01/P08）

| 项 | 内容 |
|---|---|
| 条款 | D13 v1.11 §12.1（三个平面）、§12.2（原子性与持久性）、§12.5（存储降级）；P-013 D7；T5 MPS-54；kernel/store.h 头注释与结构定义 |
| 观察面 | `lv_store_ops`（caps/info/open/close/publish_object/read_object/append_log/scan_log/cache_*/put_binding/get_binding）、公开返回 status/reason/diag.detail、`lv_store_write_result` 字段、`lv_store_info`、真实文件系统与 git CLI 外部观察 |
| 独立生成 | 手工定向 + 不变量（outcome/persisted/durability 关系枚举）+ 外部文件观察 |

## 独立预期

### E1 能力与有效耐久
- 输入能力掩码 C 与声明 max M；独立推导 `cap_max`：
  - AT1：需 `ATOMIC_REPLACE|SYNC_FILE|SYNC_DIR` 全有；
  - AT2：需 AT1 位 + `MULTI_FILE_TXN`；
  - AT3：需 `ATOMIC_REPLACE|SYNC_FILE|SYNC_DIR|REPO_COMMIT|RECOVER_SCAN`；
  - AT4：需 AT3 位 + `MULTI_REGION`。
- 有效耐久 = 满足条件的最高级别，且不超过 M。**M 高于 cap_max → 拒绝**：`LV_E_TYPE_MISMATCH / LV_REASON_MISSING_COVERAGE / store.capability`（E_TYPE_MISMATCH 为 status，MISSING_COVERAGE 为 reason；实现若用 open/caps 一侧均为失败，以头表为准）。
- 非持久后端（volatile-only）未显式 `LV_STORE_OPEN_FLAG_VOLATILE` → `LV_E_OUT_OF_SCOPE / LV_REASON_MISSING_COVERAGE / store.volatile_not_explicit`，零状态变化。
- 显式 VOLATILE：info.flags 含 VOLATILE、effective_durability=AT0；info.flags 含 POWERLOSS_UNVERIFIED（WSL/9p 无断电证据，posix 后端恒置）。
- 请求 required_durability > 有效耐久 → `LV_E_OUT_OF_SCOPE / LV_REASON_MISSING_COVERAGE / store.durability_insufficient`，零副作用。
- 默认 posix：有效耐久至少 AT3；AT4 请求被拒（durability_insufficient）。
- 只读打开：mutating 操作（publish_object/append_log/cache_put/put_binding/put_type_snapshot/archive）→ `LV_E_NOT_READY`（store.read_only 或头表允许的 store.*），读操作可用，零副作用。

### E2 写结果不变量（所有写类操作）
设 `r` 为 `lv_store_write_result`（或 log append result 的 outcome 字段组）：
1. `status==LV_OK` **当且仅当** `outcome==COMPLETED` 且 `achieved>=required` 且 `persisted==1`（显式 AT0 完成例外：outcome==COMPLETED、achieved==AT0、persisted==0；此时必为 volatile/AT0 有效耐久）。
2. `persisted==1` 仅在 `outcome==COMPLETED && achieved>=AT1 && achieved>=required` 时为真；其余任何 outcome 下 persisted 必为 0。
3. 失败时 status ≠ LV_OK；outcome ∈ {NOT_PUBLISHED, PUBLISHED_UNSYNCED, UNKNOWN}（按场景）。`UNKNOWN`/同步失败绝不得配 LV_OK 或 persisted=1。
4. `achieved>=required` 且 outcome==COMPLETED 时 status 必须 LV_OK；不得“成功但报未知/未持久”。
5. 独立枚举检查：四个 outcome × achieved∈{AT0..AT4} × required∈{AT0..AT4} 的合法组合；实现返回的任何 (status,outcome,achieved,persisted) 必须满足上述关系。

### E3 显式非持久不计完成/恢复
- 以 VOLATILE 打开、append_log required AT0：outcome=COMPLETED、achieved=AT0、persisted=0；随后 close 并重新以新 store 打开同 root（或新 volatile 实例）：该记录不存在（非持久不计恢复保证）。
- VOLATILE 下 required≥AT1 的耐久操作 → 拒绝（durability_insufficient）；不得静默降级为 AT0 完成。
- posix 下 required AT0 的 AT0 请求：若实现完成于 ≥AT1 则 persisted=1；若以 AT0 完成则 persisted=0——两者按 E2 判定，不硬编码。

### E4 三平面隔离（外部观察）
- 结构写（publish_object STRUCTURE / put_type_snapshot / put_binding）产生 git commit（`lv_git_oid` 非零，可由 `git -C <root> cat-file -t <commit>` 或 store 结构 repo 验证；结构 repo 由实现根目录下标准 git 仓库承载，探针以 git CLI 外部定位并记录路径）。
- 运行日志记录与缓存条目**不进入**结构 git 提交树（独立 `git ls-tree -r --name-only <commit>` 不含日志/缓存文件；由外部文件系统定位 journal/cache 与结构 repo 的相对位置）。
- 结构历史只增：写入后历史提交仍可达（`git merge-base --is-ancestor`），无删除/截断 API（静态面 S）。

## 正例/对照
- posix 打开 → info 报 AT3、POWERLOSS_UNVERIFIED；结构对象 AT3 写成功且重开可读；日志 AT1 写成功且重开可扫描；缓存 AT1 写成功且重开可读。
- volatile 显式打开 → AT0；AT0 日志/缓存完成 persisted=0，重开不存。
- 只读打开 → 读成功、写拒绝。
- 独立复算：用 `lv_store_info` 的 capability_mask 与 backend_max_durability 验证有效耐久；与预期间接比对。

## 负例/反例
- 无 VOLATILE 打开 volatile 后端 → volatile_not_explicit。
- posix 请求 AT4 → durability_insufficient（零副作用）。
- 只读写 → 拒绝；文件/结构不变。
- 写结果中把 PUBLISHED_UNSYNCED/UNKNOWN 报成 LV_OK（见 O8 故障注入 P08）。
- 把 AT0 显式完成算作持久（persisted=1 或重开可恢复）→ 失败。
- 将日志/缓存写入结构 git 树 → 违背三平面（观察立刻失败）。

## 判定
- 任一不变量违反、错误 (status,reason,detail) 不符、失败有副作用、或把非持久/未知当完成 → 失败，不得用“功能可用”抵消。
- 对实现未暴露的观测（如无法定位存储布局）记录 blocked/未覆盖，不推定通过。
