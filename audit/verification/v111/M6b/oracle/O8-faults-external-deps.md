# O8 故障注入与外部依赖（M6b-P08）

| 项 | 内容 |
|---|---|
| 条款 | D13 §12.2（原子性/持久性/同步）、§12.3（故障切面）、§12.5（存储降级）、§15.4（外部依赖须有出处）、§18.3；P-013 D7；T5 MPS-18/32/54；kernel/store.h、kernel/git.h、kernel/artifact.h、kernel/recovery.h |
| 观察面 | 故障注入（`LVMPS_STORE_FAULT` 环境变量按 m6b-store 报告；外部只读/缺目录/截断/字节翻转；PATH 去 git）、返回 status/reason/detail/outcome/persisted、重开后文件/结构/旧值、外部文件与 git、依赖登记表 |
| 独立生成 | 故障枚举 × 写类操作（对象/日志/缓存/快照/绑定/归档/发布/账本/同步）；注入有效性自证（前后摘要/计数）；依赖登记对照 |

## 独立预期

### F1 存储故障注入（发布/同步/写/提交）
- 注入有效性自证：每次注入前后探针核对目标文件/计数/环境；若注入未生效（结果与正常路径相同且无故障证据）→ 该用例记 blocked/失败，不得算通过或算拒绝成功。
- 写/同步失败组合（每个写类操作至少覆盖其关键点）：
  - 发布前失败（write_fail/enospc/rename_fail）：非 LV_OK；outcome=NOT_PUBLISHED（或 UNKNOWN 若无法确认）；persisted=0；旧对象/旧文件完整、新对象不存在或旧内容可读；返回后重开状态一致（无半写）。
  - 发布后同步失败（fsync_file_fail/fsync_dir_fail）：非 LV_OK；outcome ∈ {PUBLISHED_UNSYNCED, UNKNOWN}；persisted=0；detail ∈ {store.sync_failed, store.sync_unknown}；绝不 LV_OK/COMPLETED/persisted=1；不得据此声称持久/可恢复。
  - 提交结果未知（commit_unknown/commit_fail）：结构对象/快照/绑定写 → 非 LV_OK；outcome=UNKNOWN（或 NOT_PUBLISHED 若确定未发布）；persisted=0；detail store.sync_unknown/store.io（按头）；返回后 ref 不部分推进（要么旧 head，要么新 head 可见但结果未知需重查）；重开后状态可判定（旧完整或新完整，不半写）。
  - 短写/ENOSPC（write 返回部分/ENOSPC）：非 LV_OK；不报成功；无截断对象被当作完整对象（若发布则 digest 不符必须被 read 检出；理想为 NOT_PUBLISHED 旧状态完整）。
- 只读打开：所有写操作拒绝（不产生变更）；读正常。
- 无空间/容量：对象/日志 payload 超限（>MAX）→ 拒绝且不报成功（E_ARENA_FULL/CAPACITY，detail store.capacity 或 args）；输出缓冲不足 → E_ARENA_FULL + out.len=required 且零写。
- 归档/缓存/发布在故障下的不变量：不得把未持久条目标记完成；归档失败不删除源；发布清单未写/未知前不出现可 verify 的完整发布；缓存失败不污染快照/绑定。
- 恢复账本持久化失败（store 故障/只读/耐久不足）：run 非 LV_OK、不 COMPLETE；原待定保留可确认（按可观察面）。

### F2 外部依赖：（MPS-18 切片）
- 实际引用集合（M6b 声明）：git CLI（结构/回滚/归档/段链）、POSIX 文件系统（open/write/fsync/rename/link/mkdir/stat/unlink 等原子发布/同步）、Linux/WSL 文件系统语义与时钟、libc、探针侧 SHA-256/FNV（内部算法实现非外部服务）、外部发布制品区承载（U2 未在本地验证）、签名/信任锚（U4，不验签）、断电/介质耐久（U3，未验证）。不引入网络、GPG/OpenSSL 验签、Python、CIC 等未登记依赖（静态面核对 + 链接符号/源码扫描由 S7/S8 完成）。
- 登记表：audit/verification/v111/M6b/dependency-registry.md 逐项给身份/版本/契约/引用方/依据/兑现条件/证据位置/状态/失效后果；WSL 不外推任意 Linux 断电；U2/U3/U4 显式未覆盖。
- 前提移除（git 不可用）：在 PATH 不含 git 的子环境中打开/使用 store 结构写、git 操作、归档/回滚/段链 → 必须显式失败（git.unavailable/git.io 或 store.io/not_repo，不静默成功、不报完成、不产生半提交）；缓存/纯日志若声明不依赖 git 可继续（按头/报告），但结构面结论失效；移除后相关“通过”结论不得继续使用（记录前提失效；本轮 signoff 不以此绕过）。
- 前提移除/故障的持久记录：git 缺失/版本漂移/存储不可用/目录只读 → 失败具有名原因；恢复后可用（git 回来后可成功）；不缓存错误结论为成功。
- 依赖登记覆盖核对：静态扫描 M6b 头/实现/探针引用的外部命令/库/环境变量（`git`、`fsync`、`LVMPS_STORE_FAULT`、`LVMPS_V111_KPLUG_DIR` 等）与登记表比对；未登记使用 → 失败（S 系列检测；故意加入一个未登记探针/环境变量引用应被静态检测标记——变异对照）。

### F3 故障切面与不谎报
- 五类故障切面在 M6b 的切片：意图记录前（日志/账本写失败）、记录后执行前（不适用外部执行；待定保留）、效果已发生回执前（外部效果属 M6a；M6b 只验证未知保持待定/不报完成）、提交决议后退役前（结构提交成功但结果记录/账本未持久 → 不报完成，重查）、回收后确认前（归档/源保留、不删除未结证据）。
- 未知/不可达/失败/超时/信号不得计入通过；探针捕获信号/超时并分类 error/fail。
- 断电 = U3 外部：实现声明 POWERLOSS_UNVERIFIED（posix 后端）；报告不得把 WSL 结果外推为任意 Linux 断电保证。

## 判定
- 任一故障下报 LV_OK/COMPLETED/persisted=1、旧状态被破坏、半写对象可读为完整、清单/账本未持久却报完成、git 缺失仍报结构成功、未登记依赖 → 失败。
- 注入未生效的用例不算通过；记 blocked 并保留原始日志，报告列未覆盖。
