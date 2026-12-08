# 最小校验语境（D-007 的可执行定义）

| 项 | 值 |
|---|---|
| 语境名 | `lv-mps-fixtures` |
| 语境版本 | **CTX-1** |
| 绑定规格 | `LV-MPS-ENG-SPEC-001@v1.2` |
| 论域版本 | `DOMAIN-1` |
| 裁定 | D-007（校验器输入 = 清单 + 语境） |

## 1 为什么需要语境

§11.4 的 `implements` / `requires` 要判「协议存在」，§11.3 的 `requires_modules` 要判「模块组已定义」。
单文件里没有这些事实，所以**清单不能脱离语境判定**：

| 情形 | 结论 |
|---|---|
| 语境非空，协议存在且版本兼容 | 通过（其余全过则 LEGAL） |
| 语境非空，协议不存在 | **PROBLEM `bad_ref`** |
| 语境非空，`requires_modules` 目标不在已知模块集 | **PROBLEM `dep_unknown`** |
| **语境为空**（单文件判定） | **UNDECIDABLE**（§13.0「外部状态不可得」；不得降格成 PROBLEM） |

语境就是校验的论域，必须显式、带版本（方法论 §7）。

## 2 语境内容（规范形态）

下面是本语料的**唯一最小语境**，机器可读。校验器验收时用它构造语境对象。

```yaml
context_version: 1
modules:
  - basic_core
  - demo_cycle
protocols:
  - id: demo.storage@1.0
    content: content:9aca03fc5ecc5b51ed456f0808b49b7ef39e8a215727b55cc59072d8dc66837a
  - id: demo.audit@1.0
    content: content:e49a8f55bebaa92613ed202697d1743f431863e2b606abd1f85b4f0222597dac
  - id: demo.runtime@1.0
    content: content:2a1e7ef9f5525386626a6e14348ce67a1c35f64807d200d16fd44678cf4a5b2c
```

| 语境分量 | 值 | 用途 |
|---|---|---|
| `modules` | `basic_core`、`demo_cycle` | `requires_modules` 的已知模块集（`demo_cycle` 只为让成环样例 `bad_requires_cycle.yaml` 只违反「成环」一条） |
| `protocols` | 三条协议，主.次 = 1.0 | `implements` / `requires` / `provides` 的已知协议集 |

## 3 判定规则（供校验器实现）

1. **存在性**：协议引用 `id` 的别名必须命中 `protocols[].id`（含版本）；`requires_modules` 的元素必须命中 `modules`。
2. **版本兼容**：主版本相同即兼容（§11.5「主版本不同即不兼容」）；次版本不参与兼容判定。
3. **内容地址**：引用必须带 `content: content:<64 hex>`（§5.6 / §11.5）；是否与语境 `content` 相等不作机械比对（`interface_hash` 由工具计算，工具尚未实现，见报告降解说明）。
4. **语境为空**：存在性与版本兼容两类检查全部记 UNKNOWN；其余形态检查照常执行——若同时有明确形态违反，投影仍为 PROBLEM（失败吸收未知只在投影时发生，§13.0）。
5. **不可判定不降格**：语境缺失导致判不了的，记 UNDECIDABLE，不得改记 PROBLEM。

## 4 与本目录样例的关系

| 关系 | 说明 |
|---|---|
| `manifests/module/full.yaml` | 声明与语境同名的三条协议（`interface_hash` 与语境 `content` 逐字相同），用于交叉核对 |
| `manifests/plugin/full.yaml` | `implements` 引用 `demo.storage@1.0`、`demo.audit@1.0`；`requires` 引用 `demo.runtime@1.0`——全部在语境中 |
| `manifests/plugin/bad_implements_unknown_protocol.yaml` | 引用 `demo.ghost@1.0`——语境中不存在 → PROBLEM `bad_ref` |
| `manifests/module/bad_requires_unknown.yaml` | 引用 `ghost_core`——语境 `modules` 中不存在 → PROBLEM `dep_unknown` |
| `manifests/plugin/bad_implements_major_mismatch.yaml` | 语境只有 `demo.storage@1.0`，样例引用 `@2.0`——主版本不同 → 不兼容 |

**语境变更即触发全语料重审**：改本文件（尤其改 `context_version`）后，README 期望表必须整体复核，不能逐条自证无辜。
