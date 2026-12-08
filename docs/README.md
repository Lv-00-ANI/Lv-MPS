# 文档索引

**权威顺序**：`spec/` > `../PROJECT.md` > `design/` > `log/` > `design/extracts/`

## spec/ — 规范性文档（唯一权威）

| 编号 | 文件 | 内容 | 状态 |
|---|---|---|---|
| LV-MPS-ENG-SPEC-001 | [工程规格](spec/LV-MPS-ENG-SPEC-001.md) | 19 章 + 附录 A/B | v1.2 待评审 |

## design/ — 设计支撑（非规范，可被规范推翻）

| 编号 | 文件 | 内容 |
|---|---|---|
| D01 | [Agent SDK](design/D01-agent-sdk.md) | 上层 SDK 设计 |
| D02 | [元插件系统](design/D02-meta-plugin-system.md) | 语言选型、桥架构、三块基础 |
| D03 | [类型系统](design/D03-type-system-cic.md) | CIC 内核分析与前端方案 |
| D05 | [存储](design/D05-storage.md) | git + 日志 + 缓存、资源模型 |
| D06 | [任务形式化](design/D06-task-formalization.md) | 约束（强制）+ 描述（不强制） |
| D07 | [形式化建模](design/D07-formal-model.md) | 建模范围与五个问题 |
| D09 | [考古台账](design/D09-archaeology.md) | 三轮共 30 项吸收记录 |
| D10 | [方法论审计](design/D10-methodology-audit.md) | 按设计论重排 + 十条原则审计 |

**缺 D04 / D08** —— 编号空缺是正常的（合并或废弃后编号不重用）。

## design/extracts/ — 旧材料提取（不是设计依据）

| 文件 | 条目 |
|---|---|
| [00-提取标准](design/extracts/00-提取标准.md) | 提取规范 |
| [A-旧原型](design/extracts/A-旧原型.md) | 20 |
| [B-内核规格](design/extracts/B-内核规格.md) | 25 |
| [C-原则与裁定](design/extracts/C-原则与裁定.md) | 20 |
| [D-旧实现](design/extracts/D-旧实现.md) | 20 |
| [99-汇总](design/extracts/99-汇总.md) | 分级去重 |

## refs/ — 上位方法论（不是我们的设计，不可改写）

| 文件 | 内容 | 规模 |
|---|---|---|
| [DESIGN-PHILOSOPHY](refs/DESIGN-PHILOSOPHY.md) | 设计哲学原文 | 136.7 KB |
| [LAYERED-PRESENTATION](refs/LAYERED-PRESENTATION.md) | 层化形态纲领 | 127.4 KB |
| [LAYERED-ABSTRACTION-BRIEF](refs/LAYERED-ABSTRACTION-BRIEF.md) | 纲领简版 | 12.1 KB |
| **[AGENT-DESIGN-RULES](refs/AGENT-DESIGN-RULES.md)** | **Agent 必读摘要** | 9.4 KB |
| [refs 说明](refs/README.md) | 读法与权威说明 | — |

## log/ — 决策流水（只追加）

| 编号 | 文件 | 内容 |
|---|---|---|
| L01 | [讨论日志](log/L01-discussion-log.md) | 49 轮决策记录，含被推翻的 |
