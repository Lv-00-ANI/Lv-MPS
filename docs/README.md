# 文档索引

> 更新：2026-12-16（旧规格归档/P-012）。当前处于设计与实现迭代阶段；设计文档的实质修改以“提案”记录，待所有者审核后生效；P-001–P-008、P-010–P-011 已并入 D13 v1.11，P-009 已撤回，P-012 完成旧规格归档收口。

## 当前设计入口

| 层次 | 文档 | 说明 |
|---|---|---|
| 理论纲领 | [SDG-001](theory/SDG-001.md)（[PDF](theory/SDG-001.pdf)） | 《系统设计纲领：构造、层化与验证》 |
| 工程设计 | [D13](design/D13-engineering-design.md)（[PDF](design/D13-engineering-design.pdf)） | 《lv-MPS 系统工程设计说明书》v1.11 |
| 历史规范 | [LV-MPS-ENG-SPEC-001](../archive/pre-d13-design/LV-MPS-ENG-SPEC-001.md)（[收口记录](../archive/pre-d13-design/LV-MPS-ENG-SPEC-001-RECONCILIATION.md)） | 旧工程规格 v1.2；已归档，历史参考 |
| 决策流水 | [L01](log/L01-discussion-log.md) | 历史讨论，只追加，不修改 |
| 归档材料 | [archive/pre-d13-design](../archive/pre-d13-design/) | D13 之前的草稿、考古与提取材料；仅作追溯 |

## design/ — 当前工程设计

| 文件 | 内容 |
|---|---|
| [D13-engineering-design.md](design/D13-engineering-design.md) / [PDF](design/D13-engineering-design.pdf) | 系统工程设计说明书 v1.11（含 54 项工程验证要求） |

D01–D12、extracts 与旧规格 v1.2 已归档至 [archive/pre-d13-design](../archive/README.md)；旧规格收口见 [RECONCILIATION](../archive/pre-d13-design/LV-MPS-ENG-SPEC-001-RECONCILIATION.md)。

## theory/ — 系统设计理论

| 文件 | 内容 |
|---|---|
| [SDG-001.md](theory/SDG-001.md) / [PDF](theory/SDG-001.pdf) | 系统设计纲领：构造、层化与验证（第一版） |

## spec/ — 历史规范（已归档）

`docs/spec/README.md` 仅保留指针；旧规格 v1.2 已移至 [archive/pre-d13-design/LV-MPS-ENG-SPEC-001.md](../archive/pre-d13-design/LV-MPS-ENG-SPEC-001.md)，替代关系与开放问题关闭见 [收口记录](../archive/pre-d13-design/LV-MPS-ENG-SPEC-001-RECONCILIATION.md)。当前设计以 D13 v1.11 为准。

## refs/ — 上位方法论（不是我们的设计，不改写）

| 文件 | 内容 | 规模 |
|---|---|---|
| [DESIGN-PHILOSOPHY](refs/DESIGN-PHILOSOPHY.md) | 设计哲学原文 | 136.7 KB |
| [LAYERED-PRESENTATION](refs/LAYERED-PRESENTATION.md) | 层化形态纲领 | 127.4 KB |
| [LAYERED-ABSTRACTION-BRIEF](refs/LAYERED-ABSTRACTION-BRIEF.md) | 纲领简版 | 12.1 KB |
| [AGENT-DESIGN-RULES](refs/AGENT-DESIGN-RULES.md) | Agent 必读摘要 | 9.4 KB |
| [refs 说明](refs/README.md) | 读法与权威说明 | — |

## proposals/ — 设计提案

| 编号 | 状态 | 目标 | 说明 |
|---|---|---|---|
| [P-001](proposals/P-001-unified-cell-model.md) | **已采纳（v0.2）** | D13 v1.3 | 统一执行域（Cell）、开放组合与完整安全能力 |
| [P-002](proposals/P-002-kernel-plugins-git.md) | **已采纳** | D13 v1.3 | 底层固定点、C 内核插件化与 git 版本控制 |
| [P-003](proposals/P-003-authority-ownership.md) | **已采纳** | D13 v1.4 | 授权、约束与所有权统一模型（含内核插件显式授权、子域授权链） |
| [P-004](proposals/P-004-dependency-views-withdrawal.md) | **已采纳** | D13 v1.11 | 依赖视图、服务解析与选择性撤销统一模型 |
| [P-013](proposals/P-013-v111-architecture-contract.md) | **待审** | 实施契约 | v1.11 架构与实现契约：MK/内核插件、类型→所有权、钩子/热慢路径、发布/进程/存储；不新增 MPS |
| [CIC-001](proposals/CIC-001-cic-kernel-requirements.md) | **待审** | CIC 内核（external 只读） | 对 CIC 内核的变更/决策需求；lv-MPS 不改 external |
| [P-012](proposals/P-012-legacy-spec-reconciliation.md) | **已采纳（归档收口）** | 旧规格归档 + 索引 | 旧规格收口：归档 v1.2、冲突裁定、旧开放问题/冻结项关闭；不改 D13/MPS/PDF |
| [P-011](proposals/P-011-self-bootstrap-assembly-verification.md) | **已采纳** | D13 v1.11 | 自举/装配/验证收口：根信任、禁止自证、类型/检查插件根、验证场景与证据口径；不新增机制/MPS |
| [P-010](proposals/P-010-language-trust-deployment.md) | **已采纳** | D13 v1.11 | 语言/信任/部署最小对齐：两轴独立；检查/授权/处置插件语言/放置；不新增机制/MPS |
| [P-009](proposals/P-009-concurrency-hotpath-memory.md) | **已撤回** | —（不并入） | 并发/热路径/内存扩展；复核后撤回，不新增机制/MPS |
| [P-008](proposals/P-008-fault-report-outbox-bindings.md) | **已采纳** | D13 v1.11 | 约束覆盖模式（受限/非受限）、默认禁止、故障事实与处置、outbox、关键绑定、存储降级 |
| [P-007](proposals/P-007-lifecycle-handover-recovery.md) | **已采纳** | D13 v1.11 | 生命周期、交接与元进程重建：内核/半内核角色、独立授权、交接兼容、故障默认+插件替换+失效退回默认 |
| [P-006](proposals/P-006-type-registration-checker.md) | **已采纳** | D13 v1.11 | 类型注册补丁：CIC 模型 + 检查插件；约束执行归内核；半内核拦截；基础类型=资源/所有权/可访问范围 |
| [P-005](proposals/P-005-auth-plugins-default-model.md) | **已采纳** | D13 v1.5 | 授权插件化与内核默认授权修正（含子域独立授权、跨对象修改） |

所有提案在所有者审核前不生效；P-001–P-008、P-010–P-011 已并入 D13，P-009 已撤回，P-012 完成旧规格归档收口。工作规则见 [proposals/README.md](proposals/README.md)，完整状态见 [register.md](proposals/register.md)。

## archive/ — 归档

| 路径 | 内容 |
|---|---|
| [pre-d13-design](../archive/pre-d13-design/) | D01–D12、extracts、旧规格 v1.2 与收口记录 |
| [归档说明](../archive/README.md) | 迁移对照、链接修正与当前有效入口 |

## log/ — 决策流水（只追加）

| 编号 | 文件 | 内容 |
|---|---|---|
| L01 | [讨论日志](log/L01-discussion-log.md) | 49 轮决策记录，含被推翻的 |
