# archive/ — 归档材料

本目录保存被取代、仅供追溯的历史材料。**内容不作当前设计依据，也不代表当前验收结论。**
归档采用移动而非删除，旧文件内容保留；源文件已从原位置移出。

## pre-d13-design/

D13 v1.2 之前的系统设计草稿、探索性设计与考古材料：

| 原位置 | 归档文件 | 性质 |
|---|---|---|
| docs/design/D01 | D01-agent-sdk.md | 上层 SDK 早期设计 |
| docs/design/D02 | D02-meta-plugin-system.md | 元插件系统早期方案 |
| docs/design/D03 | D03-type-system-cic.md | CIC 内核分析与前端方案 |
| docs/design/D05 | D05-storage.md | 早期存储与资源模型 |
| docs/design/D06 | D06-task-formalization.md | 任务形式化早期稿 |
| docs/design/D07 | D07-formal-model.md | 早期形式化建模计划 |
| docs/design/D09 | D09-archaeology.md | 考古台账 |
| docs/design/D10 | D10-methodology-audit.md | 方法审计记录 |
| docs/design/D11 | D11-system-design.md | 总体设计评审稿（过程稿） |
| docs/design/D12 | D12-system-design.md | 系统总体设计说明书 v1.2（过程稿） |
| docs/design/extracts/ | extracts/ | 旧原型、旧内核、旧原则与旧实现提取 |
| docs/spec | LV-MPS-ENG-SPEC-001.md | 旧工程规格 v1.2（历史参考） |
| — | LV-MPS-ENG-SPEC-001-RECONCILIATION.md | 旧规格收口记录（P-012） |

D11 的相对链接已按归档位置修正（`../spec`、`../refs`、`../log` → `../../docs/...`）。其余归档文档保持原样，其中旧的 `00-README.md` 等不存在链接为原作者遗留。
本批归档由 2026-12-16 仓库整理完成。P-012 将旧规格 v1.2 归档至本目录并新增收口记录 [LV-MPS-ENG-SPEC-001-RECONCILIATION.md](pre-d13-design/LV-MPS-ENG-SPEC-001-RECONCILIATION.md)；旧规格仅作追溯。

## 当前有效的设计文档不在本目录

- 理论：`docs/theory/SDG-001.md` / `.pdf`
- 工程设计：`docs/design/D13-engineering-design.md` / `.pdf`
- 决策流水：`docs/log/L01-discussion-log.md`
- 当前实现证据：`audit/implementation/`、`audit/verification/`
- 历史规范（已归档，仅追溯）：`archive/pre-d13-design/LV-MPS-ENG-SPEC-001.md`

归档材料的审阅方式：先看 `docs/README.md` 的当前入口；确需追溯才进入本目录。
