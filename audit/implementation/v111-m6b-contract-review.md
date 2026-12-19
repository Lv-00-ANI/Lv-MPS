# M6b 契约冻结与实施裁定（Lead）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 审核对象 | M6b 5 头：新增 `kernel/{store,recovery,artifact}.h`；`kernel/{git,image}.h` 追加；`v111-m6b-contract-report.md` |
| 验证 | 5 头独立编译；`M6B CONTRACT SELFTEST` PASS；`check-headers` 41 头起 PASS；`check-ascii`/`check-doc`（m6b-contract 实跑） |
| 结论 | **M6b 公共头与契约冻结**；D-1..D-12 裁定接受；未提交。 |

## 1 接受裁定（D-1..D-12）

- D-1：`Continues-From` 用提交消息 trailer。
- D-2：M6b 拥有 `LVMPS_CACHE_REPRESENTATION_V1`；M2 不新增视图规范字节导出；恢复用 M2 快照权威字节 + rebuilt_bytes 比较。
- D-3：实例登记/pending 账本 codec 由实现版本化、显式格式版本。
- D-4：retire/tombstone 用结构层版本化 retirement record（M3 定义语义；M6b 持久化并在快照/恢复导入后应用；M2 快照格式不变；不复活）。
- D-5：可复现证据（两次独立干净构建 digest）可入发布清单/证据引用，不代替验签/信任。
- D-6：段归档仅完整可达前缀；D-7 无运行时删除 API；D-8 README/harness/contract_check/L0 由 lead 统一整合；D-9 与 binding.h/错误码对齐；D-11 kplug.store/recovery/artifact 接线归 M3/M6c；D-12 隔离证据形式按报告。

## 2 契约澄清 L0-M6b-01（仅注释，2026-12-19）

- 问题：`kernel/git.h` 函数注释对 `lvmps_git_rollback` 无变化（目标树==当前树）写 `E_NOT_READY (git.no_change)`，而错误映射表与契约报告 §3.2 写 `E_TYPE_MISMATCH/TYPE_MISMATCH (git.no_change)`。
- 裁定：采用错误映射表+契约报告口径：`LV_E_TYPE_MISMATCH`，reason `TYPE_MISMATCH`，detail `git.no_change`；由 lead/L0 修正函数注释；行为不变、公共 ABI 不变。已通知 m6b-store/m6b-recovery/m6b-verifier。

## 3 后续

- M6b 实现（task-48 store/git/artifact、task-49 recovery）与独立验证（task-50）；冻结快照 signoff 后做 M6b 出口评审。
- 本文件与证据未提交；最终统一审核/重构与批准后提交。
