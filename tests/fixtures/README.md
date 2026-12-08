# 清单校验器验收语料（B2-c）

| 项 | 值 |
|---|---|
| 包 | **B2-c 清单样例与违规样例集** |
| 论域版本 | `DOMAIN-1` |
| 绑定规格 | `LV-MPS-ENG-SPEC-001@v1.2` |
| 覆盖判据 | §11.3（模块组七键）、§11.4（插件二十键）、§11.5（协议标识与版本）、§11.7（未列字段）、§13.0（三态契约） |
| 判定语境 | [context.md](context.md)（`CTX-1`，D-007 的可执行定义；**判定 = 清单 + 语境**） |
| 样例总数 | **49**（LEGAL 7 / PROBLEM 37 / UNDECIDABLE 5） |
| 本表地位 | **校验器的验收判据**：逐条判对才算通过；表与磁盘文件一一对应 |

## 1 用途

`validator/` 的清单 Schema 校验器（规格 §11.3/§11.4）以本表验收：

- **合法样例**必须判 `LEGAL`；
- **违规样例**必须判 `PROBLEM` 且报出表中违反码；
- **边界样例**必须判 `UNDECIDABLE`，**不得降格成 PROBLEM，也不得当 LEGAL**。

三态来自 §13.0：合法 = 全部判据通过；有问题 = 有一条明确违反；无法判定 = 判据所需输入不完整或解释不唯一。
「无法判定」是唯一一个「不知道」的取值，**不得因『更严重』而降格**。

## 2 期望结论表

| 文件 | 期望结论 | 期望违反码 | 覆盖点 | 语法形态 |
|---|---|---|---|---|
| `manifests/module/minimal.yaml` | **LEGAL** | — | 只有必填键 module；namespace 缺省（默认 = module）；其余可选键全缺省 | block |
| `manifests/module/full.yaml` | **LEGAL** | — | 七键全给；protocols 三个元素；requires_modules 引用语境（context.md）中已定义的 basic_core；upgrade 用语义化版本 | block |
| `manifests/module/boundary-64-protocols.yaml` | **LEGAL** | — | protocols 基数上边界 64（0–64 的合法端点）；64 条互不重复的协议声明 | block |
| `manifests/plugin/minimal.yaml` | **LEGAL** | — | 只有四个必填键 id/version/interface_hash/handover_class；其余十六键取默认 | block |
| `manifests/plugin/full.yaml` | **LEGAL** | — | 二十键全给；implements 两项、requires 一项（与 implements 无交集）；files 非空 → entry 条件必填已给；协议引用全部命中语境；含 flow 空列表/空映射 | block |
| `manifests/plugin/standalone-with-note.yaml` | **LEGAL** | — | integration=standalone 时 integration_note 必填且已给（条件必填正例）；files 为空故不需要 entry | block |
| `manifests/plugin/json-equivalent.json` | **LEGAL** | — | 与 plugin/full.yaml 语义等价的 JSON（JSON ⊂ YAML；同一棵文档树，验证解析器双格式） | json |
| `manifests/module/bad_missing_module.yaml` | **PROBLEM** | mod_name | 缺必填键 module（spec 11.3） | block |
| `manifests/module/bad_module_empty.yaml` | **PROBLEM** | mod_name | module 为空串，不是小写标识 | block |
| `manifests/module/bad_module_uppercase.yaml` | **PROBLEM** | mod_name | module 含大写，不是小写标识 | block |
| `manifests/module/bad_namespace_uppercase.yaml` | **PROBLEM** | ns_form | namespace 非小写 | block |
| `manifests/module/bad_protocol_id_form.yaml` | **PROBLEM** | proto_id | protocols[].id 不符合「命名空间.成员」形态（缺 .成员） | block |
| `manifests/module/bad_protocol_dup.yaml` | **PROBLEM** | proto_dup | protocols 内重复声明同一协议（id 与 version 相同） | block |
| `manifests/module/bad_protocol_version_four_segments.yaml` | **PROBLEM** | —（G9：规格未给该检查码） | protocols[].version 四段，超过 §11.5 最大段数 3 | block |
| `manifests/module/bad_requires_cycle.yaml` | **PROBLEM** | dep_cycle | requires_modules 自引用成环（目标 demo_cycle 在语境 modules 中，故只有「成环」一条违反） | block |
| `manifests/module/bad_requires_unknown.yaml` | **PROBLEM** | dep_unknown | requires_modules 引用语境 modules 之外的模块 ghost_core | block |
| `manifests/module/bad_protocols_65.yaml` | **PROBLEM** | —（G8：规格未给基数违反码） | protocols 基数 65，超 0–64 上界 | block |
| `manifests/module/undecidable_upgrade_value.yaml` | **UNDECIDABLE** | — | upgrade=nightly：既非语义化版本，也不是可确认的锁定形态；D-007 规定不得降格为 PROBLEM（G5） | block |
| `manifests/plugin/bad_id_uppercase.yaml` | **PROBLEM** | req_id | id 含大写 | block |
| `manifests/plugin/bad_id_too_long.yaml` | **PROBLEM** | req_id | id 长 65 > 64 字符 | block |
| `manifests/plugin/bad_id_empty.yaml` | **PROBLEM** | req_id | id 为空串 | block |
| `manifests/plugin/bad_id_missing.yaml` | **PROBLEM** | req_id | 缺必填键 id | block |
| `manifests/plugin/bad_version_four_segments.yaml` | **PROBLEM** | req_version | version 四段 > 3 段上限 | block |
| `manifests/plugin/bad_version_non_numeric.yaml` | **PROBLEM** | req_version | version 段含非数字（1.0.beta） | block |
| `manifests/plugin/bad_version_empty.yaml` | **PROBLEM** | req_version | version 为空串 | block |
| `manifests/plugin/bad_version_missing.yaml` | **PROBLEM** | req_version | 缺必填键 version | block |
| `manifests/plugin/bad_interface_hash_short.yaml` | **PROBLEM** | iface_hash | interface_hash 63 位 < 64 | block |
| `manifests/plugin/bad_interface_hash_non_hex.yaml` | **PROBLEM** | iface_hash | interface_hash 含非十六进制字符 | block |
| `manifests/plugin/bad_interface_hash_missing.yaml` | **PROBLEM** | iface_hash | 缺必填键 interface_hash | block |
| `manifests/plugin/bad_handover_class_enum.yaml` | **PROBLEM** | handover_class | handover_class=hybrid 不在三枚举（三值规格已全列，故是明确违反） | block |
| `manifests/plugin/bad_handover_class_missing.yaml` | **PROBLEM** | handover_class | 缺必填键 handover_class | block |
| `manifests/plugin/bad_realm_form.yaml` | **PROBLEM** | realm_form | realm 含大写 | block |
| `manifests/plugin/bad_realm_too_long.yaml` | **PROBLEM** | realm_form | realm 长 33 > 32 | block |
| `manifests/plugin/bad_priority_range.yaml` | **PROBLEM** | priority_range | priority=1001 越出 −1000–1000 | block |
| `manifests/plugin/bad_capability_bits.yaml` | **PROBLEM** | capability_bits | capabilities 为字符串而非整数位域（G14） | block |
| `manifests/plugin/bad_params_not_mapping.yaml` | **PROBLEM** | param_spec | params 是序列而非声明映射（只校验 §11.4 已定义的「必须是映射」，内层不校验） | block |
| `manifests/plugin/bad_files_parent_dir.yaml` | **PROBLEM** | files_path | files 含 ../ 上级目录段（entry 已给，避免叠加 entry_missing） | block |
| `manifests/plugin/bad_entry_missing.yaml` | **PROBLEM** | entry_missing | files 非空但缺 entry | block |
| `manifests/plugin/bad_integration_standalone_note_missing.yaml` | **PROBLEM** | integration_note_missing | integration=standalone 但缺 integration_note | block |
| `manifests/plugin/bad_implements_unknown_protocol.yaml` | **PROBLEM** | bad_ref | implements 引用语境（context.md）中不存在的协议 demo.ghost@1.0 | block |
| `manifests/plugin/bad_implements_duplicate.yaml` | **PROBLEM** | dup_impl | implements 内重复同一条协议引用 | block |
| `manifests/plugin/bad_implements_alias_only.yaml` | **PROBLEM** | bad_ref | 协议引用只带 id、缺必填 content（§5.6「只带别名不带内容地址」） | block |
| `manifests/plugin/bad_implements_major_mismatch.yaml` | **PROBLEM** | bad_ref | 语境提供 demo.storage@1.0，引用 @2.0；主版本不同即不兼容（§11.5） | block |
| `manifests/plugin/bad_requires_self_req.yaml` | **PROBLEM** | self_req | requires 引用了自身 implements 的协议（自依赖；G15） | block |
| `manifests/plugin/bad_dup_provides.yaml` | **PROBLEM** | dup_provides | provides 内重复同一条协议引用 | block |
| `manifests/plugin/undecidable_scope_value.yaml` | **UNDECIDABLE** | — | scope=galaxy：三枚举未在规格中列全，不可确认为非法；D-007 规定判 UNDECIDABLE（G3） | block |
| `manifests/plugin/undecidable_integration_value.yaml` | **UNDECIDABLE** | — | integration=banana：三枚举未列全（仅 unlinked/standalone 可确认）；D-007 规定判 UNDECIDABLE（G4） | block |
| `manifests/plugin/undecidable_unlisted_key.yaml` | **UNDECIDABLE** | plugin_unlisted（诊断名，状态仍为 UNDECIDABLE） | 出现二十键之外的字段 frobnicator（§11.7：产生诊断，不判失败） | block |
| `manifests/plugin/undecidable_non_utf8.yaml` | **UNDECIDABLE** | —（编码诊断无违反码） | 文件含非 UTF-8 字节 0xFF（manifest.h：输入编码不合法 → UNDECIDABLE） | block |

> UNDECIDABLE 行的「期望违反码」列：`—` 表示无违反码；`plugin_unlisted` 是 §11.7 的**具名诊断标签**，该插件状态仍为 UNDECIDABLE——诊断名不是失败码。

## 3 判定约定（校验器实现前必读）

### 3.1 协议引用编码（D-006 裁定）

`implements` / `requires` / `provides` / `conflicts` 的元素是**映射**，两个键均必填：

```yaml
implements:
  - id: demo.storage@1.0
    content: content:<64 位小写十六进制>
```

| 键 | 必填 | 含义 |
|---|---|---|
| `id` | 是 | §11.5 人读别名 `<命名空间>.<成员>@<主>.<次>` |
| `content` | 是 | §11.5 内容地址 `content:<content_hash>`（§5.6：只带别名不带内容地址 = 拒绝） |

编码理由（D-006）：两个独立字段可各自校验格式；将来加可选键不必改编码；§11.5「同时携带两者」的字面实现就是两个字段。

### 3.2 判定语境（D-007 裁定）

**校验器的输入是「清单 + 语境」，不是「清单」。** 语境见 [context.md](context.md)（版本 `CTX-1`）：

| 情形 | 结论 |
|---|---|
| 语境非空，协议存在且版本兼容 | 通过（其余判据全过则 LEGAL） |
| 语境非空，协议不存在 | **PROBLEM `bad_ref`**（`requires_modules` 对应 `dep_unknown`） |
| **语境为空**（单文件判定） | **UNDECIDABLE**——不得降格成 PROBLEM |

同一个 `implements` 引用在 A 项目合法、在 B 项目非法：**脱离语境没有真值**。判 PROBLEM 需要语境；无语境就判 UNDECIDABLE（§13.0「外部状态不可得」）。

### 3.3 取值约定

| 项 | 本语料约定 | 依据/缺口 |
|---|---|---|
| `id` / `module` | `[a-z][a-z0-9_]*`；`id` ≤64 字符；语料内 module 名唯一 | §11.3 / §11.4；全局唯一性无跨清单判据（G20） |
| `namespace` | 小写；样例与 module 同名 | §11.3 只说「小写，默认为 module」；与协议 id 前缀的关系未规定（G19） |
| `version` | 1–3 段纯数字点分，每段 ≤1000000；样例用 `1.0` / `1.2.3` | §11.5 |
| `interface_hash` / `content` | 64 位小写十六进制；样例常量 = `sha256(别名@版本)` 的格式合法值 | §11.4 第 18 键；**非工具计算值**（工具未实现，G16） |
| 协议引用 | `{id, content}` 两键均必填 | D-006 / §5.6 / §11.5 |
| `upgrade` | 只取语义化版本三段形态（`1.2.3`）；「锁定」表示法未定义 | §11.3；D-007：其余值一律 UNDECIDABLE（G5） |
| `entry` | 不透明非空标量；定理名语法不校验 | §11.4 第 8 键；D-007（G6） |
| `params` / `slots` | 只校验「必须是映射」（params）；内层不校验 | §11.4 第 6/15 键；D-007（G7） |
| `capabilities` | 非负整数位域；合法样例用 0 | §11.4 第 19 键；宽度与位含义未定义（G14） |
| `scope` | 合法样例只用可确认默认值 `project`；其他值判 UNDECIDABLE | §11.4 第 11 键；枚举未列全（G3） |
| `integration` | 只用可确认值 `unlinked`（默认）/ `standalone`；其他值判 UNDECIDABLE | §11.4 第 16 键；第三值未列（G4） |
| `realm` | 小写，≤32 字符；样例用 `mainline` | §11.4 第 9 键 |
| `priority` | −1000–1000 | §11.4 第 10 键 |
| `files` | 相对路径，不含 `..` 上级目录段 | §11.4 第 7 键；绝对路径/反斜杠细则未定义（G17） |
| `handover_class` | `stateless` / `serializable` / `reinit_only` 三值**规格已全列**，故未知值判 PROBLEM | §11.4 第 20 键 / §8.4 |

### 3.4 语法形态

| 值 | 含义 |
|---|---|
| `block` | 块状 map / 块状序列（2 空格缩进）；叶子位置允许 flow 空列表 `[]` / 空映射 `{}` |
| `flow` | 文档以 flow 形态为主（本语料未使用；flow 里不允许注释） |
| `json` | 严格 JSON（JSON ⊂ YAML，验证解析器双格式） |

本语料只有 `manifests/plugin/full.yaml` 在 block 文档内使用 flow 空列表/空映射（`conflicts: []`、`params: {}` 等），其余 block 文件无 flow。

解析器不支持：块标量 `|`/`>`、单引号字符串、锚点/别名、多文档 `---`、tab 缩进、多行字符串；flow 内不允许注释。

### 3.5 文件头注释与编码

- 违规/边界样例顶部用 **ASCII 注释**写明「违反哪条 / 期望结论与违反码」。
- `manifests/plugin/undecidable_non_utf8.yaml` 有意含非法字节 `0xFF`，**不要重存为合法 UTF-8**（否则该样例失效）。
- `manifests/plugin/json-equivalent.json` 无注释：JSON 不支持注释，其期望结论只以本表为准。

### 3.6 与 `plugin/full.yaml` 的等价性

`manifests/plugin/json-equivalent.json` 与 `manifests/plugin/full.yaml` 必须解析成**同一棵文档树**（键集合与标量值逐一相等，键序无关）。这是决策 D-004「JSON ⊂ YAML」的可执行证据。

## 4 三态分布

| 期望结论 | 数量 | 含义 |
|---|---:|---|
| LEGAL | 7 | 全部判据通过 |
| PROBLEM | 37 | 恰好一条明确违反（每份样例只改一处，见文件头注释） |
| UNDECIDABLE | 5 | 判据输入不完整（语境缺失 / 规格未列全的值 / 编码非法 / 未列字段） |

## 5 规格缺口（详见 `audit/report-B2c.md` 的「未完成」）

| 编号 | 缺口 | 本语料的处置 |
|---|---|---|
| G3 / G4 | `scope` / `integration` 三枚举未列全 | 合法样例只用可确认值；未知值样例期望 UNDECIDABLE |
| G5 | `upgrade` 的「锁定」表示法未定义 | 合法样例只用语义化版本；未知值样例期望 UNDECIDABLE |
| G6 | `entry` 的「定理名」语法未定义 | 按不透明字符串处理，不校验语法（D-007） |
| G7 | `slots` / `params` 内层格式未定义 | 只校验 params 是映射；内层不校验 |
| G8 | `protocols` 基数超 64 无违反码 | 样例结论 PROBLEM、码列写「规格未给」 |
| G9 | `protocols[].version` 段数超限无违反码 | 同上 |
| G10 | module 清单未列字段的行为未规定（§11.7 只写「插件声明」） | 不出 module 未列字段样例 |
| G11 | `conflicts` 元素域未定义（插件标识 or 协议引用） | 合法样例用空列表，不出非空 conflicts 样例 |
| G12 | `depends_on` 无违反码、跨清单存在性无判据 | 合法样例用空列表 |
| G13 | `provides` 与 `implements`「同域」精确含义未定义 | 只出「provides 内重复」负例 |
| G14 | `capabilities` 位域宽度/位含义未定义 | 合法样例用 0；只出「非整数」负例 |
| G15 | `self_req` 的「自引用」精确语义未定义 | 按「requires ∩ implements ≠ ∅」解释（见报告降级说明） |
| G16 | `interface_hash` 由工具计算，工具未实现 | 样例用格式合法常量，不做哈希真实性校验 |
| G17 | `files` 相对路径细则未定义 | 只出 `../` 负例 |
| G18 | `entry_form` 无法构造确定负例 | 不出样例（D-007 后 entry 语法不校验） |
| G19 | namespace 与 protocols[].id 前缀关系未规定 | 样例中二者同名，不判前缀关系 |
| G20 | module / 协议 id 的全局唯一性无跨清单判据 | 只出单文件内重复（`proto_dup`）负例 |

## 6 校验器验收步骤（建议）

1. 读 `context.md`，按 `CTX-1` 构造语境对象；同时验证语境对象自洽（模块名与协议别名非空、主次版本可解析）。
2. 逐个样例：`lv_doc_parse` 解析 → 语义校验（在语境上判存在性/版本兼容）→ 按 §13.0 投影三态。
3. 断言：结论等于本表「期望结论」；PROBLEM 时违反码等于「期望违反码」的具名码（`—` 行不断言码）。
4. **判别力检查（变异）**：删掉校验器中任一关键检查，重跑本表——对应负例必须变红（不通过）。报告里记录删了哪条检查、哪几个样例变红。
5. **语境为空回归**：把语境置空重跑，`bad_implements_unknown_protocol` / `bad_requires_unknown` / `bad_implements_major_mismatch` 必须变 **UNDECIDABLE**（不得仍判 PROBLEM——否则就是把「不知道」降格成「知道」）。

## 7 纪律

- 本目录文件是**语料**，不是实现；`Makefile` 不编译本目录（`tests/fixtures/**` 不进入 `unit/negative/adversarial` 目标）。
- 改任何样例必须同步改本表与 `context.md`（语境变更触发全语料重审）。
- 期望结论必须由规格推出；「我觉得应该这样」不是依据。规格没写清的进报告「未完成」，不得自造判据。
