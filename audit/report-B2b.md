# report-B2b 清单 Schema 校验器（§11.3 / §11.4，三态）

| 字段 | 值 |
|---|---|
| `package` | B2-b：按规格 §11.3（模块组七键）与 §11.4（插件二十键）实现清单 Schema 校验，返回三态 |
| `论域版本` | **DOMAIN-1**（`audit/domain-registry.md`，绑定 `LV-MPS-ENG-SPEC-001@v1.2`）。未使用论域外实体名：实现只消费 `manifest.h` 已声明的文档树类型（`lv_doc/lv_node_kind/lv_pos`）与 `lv_mps.h` 的三态/错误码/报告类型（`lv_tri/lv_err/lv_report/lv_arena`）；新增的 `lv_ctx / lv_manifest_kind / lv_schema_result` 是判定输入/输出载体（与 `lv_report` 同类），**不是第五类论域实体**；不新增论域实体、不新增错误码。 |
| `可写文件` | 1. `src/manifest/schema.c`（新建，45 KB）<br>2. `src/manifest/schema.h`（新建，**私有头**；派单要求「static 或私有头」，未改冻结的 `manifest.h`）<br>3. `tests/unit/test_schema.c`（新建，956 checks）<br>4. `tests/unit/test_schema_fixtures.c`（新建，49 份验收驱动；派单验收方式点名要求）<br>5. `tests/negative/neg_schema_mod_name.c`<br>6. `tests/negative/neg_schema_ns_form.c`<br>7. `tests/negative/neg_schema_proto_id.c`<br>8. `tests/negative/neg_schema_proto_version.c`<br>9. `tests/negative/neg_schema_proto_hash.c`<br>10. `tests/negative/neg_schema_proto_dup.c`<br>11. `tests/negative/neg_schema_dep.c`<br>12. `tests/negative/neg_schema_plugin_required.c`<br>13. `tests/negative/neg_schema_plugin_fields.c`<br>14. `tests/negative/neg_schema_ref_rules.c`<br>15. `tests/negative/neg_schema_context_regression.c`<br>16. `tests/negative/neg_schema_gap_undecidable.c`<br>17. `tests/negative/neg_schema_three_state.c`<br>18. `tests/negative/neg_schema_parse_passthrough.c`<br>19. `tests/negative/neg_schema_shape_rules.c`<br>20. `audit/report-B2b.md`（本文件）<br><br>**共享文件零改动**：`Makefile`、`src/lv_mps.h`、`src/manifest.h`、`src/kernel/internal.h` 均未触碰（`git diff --stat -- Makefile src/lv_mps.h src/manifest.h src/kernel/internal.h` 为空）。`src/manifest/schema.h` 超出派单「可写」列举，属派单明文允许的「私有头」形态（先例 `src/kernel/internal.h`），已在「提议」中给出公共化方案。 |
| `争论域` | 规格 **§11.3**（模块组清单七键）、**§11.4**（插件清单二十键）、**§11.5**（协议标识与版本）、**§11.7**（未列字段 = 无法判定）、**§13.0**（三态契约与投影）、**§13.1**（预期基数）、**§5.6**（内容地址作为类型身份）、**§8.4**（handover_class）；裁定 **D-006**（协议引用 = `{id, content}` 两键）与 **D-007**（判定 = 清单 + 语境，语境空 -> UNDECIDABLE）；共享论域 **DOMAIN-1**。验收语料与语境：`tests/fixtures/README.md`（49 份期望表）+ `tests/fixtures/context.md`（CTX-1）。缺口依据：`audit/spec-gaps.md`。 |
| `判据` | ① `mingw32-make clean test` exit 0（派单完成判据 1）；② 49/49 语料逐行对齐 README 期望结论（完成判据 3）；③ 每条规则有测试、每条检查配**必须失败**的违规样例（完成判据 2）；④ 变异测试：删掉一条规则 -> 对应用例必须变红（完成判据 4）；⑤ 三态不降格：缺口字段与空语境引用判 UNDECIDABLE（§13.0 / D-007 / spec-gaps 纪律 2）；⑥ `lv_report` 记账 I-R3（`checked == passes + failures + unknowns`）且 `checked == expected`（§13.1）。 |
| `结论` | **通过**。49 份样例 **49/49 对齐**（LEGAL 7 / PROBLEM 37 / UNDECIDABLE 5；37 份 PROBLEM 中 35 份违反码与期望逐字相同，2 份规格未给码按要求只断言结论、不断言码）。`mingw32-make clean test` **exit 0**。15 个 `neg_schema_*` 必失败样例全部「failed as expected」。6 组变异全部使对应用例变红且对照负例仍为绿。三态不降格与 I-R3 有独立回归（空语境回归 3 例、`[ctx-empty]` 检查、记账自检 `schema.internal` 分支）。 |

## 证据

### 1. 构建与全量测试（最后一条命令，逐字）

`cd C:\Users\xingg\Desktop\lv-MPS`
`mingw32-make clean test`  ->  **MAKE_EXIT=0**

关键行（日志尾部）：

[unit] tests/unit/test_schema.c
unit test_schema: 956 checks, 0 failed
RESULT: PASS
[unit] tests/unit/test_schema_fixtures.c
...
[ctx-empty] OK tests/fixtures/manifests/plugin/bad_implements_unknown_protocol.yaml UNDECIDABLE（语境为空不降格）
[ctx-empty] OK tests/fixtures/manifests/module/bad_requires_unknown.yaml      UNDECIDABLE（语境为空不降格）
[ctx-empty] OK tests/fixtures/manifests/plugin/bad_implements_major_mismatch.yaml UNDECIDABLE（语境为空不降格）
[json-eq] OK full.yaml 与 json-equivalent.json 同树（SAME_TREE）
schema fixtures: 49/49 对齐（期望表逐行一致）
RESULT: PASS
[negative] tests/negative/neg_schema_*.c（15 个）
  OK: failed as expected
[all tests passed]

### 2. 49 份样例逐行结果（期望表对齐，节选分布）

| 组 | 样例数 | 结果 | 规则计数证据（checked = 通过+失败+未知） |
|---|---:|---|---|
| LEGAL | 7 | 全部 LEGAL | `module/minimal` checked=10 (p=10)；`module/full`=28；`module/boundary-64`=330（10+5×64）；`plugin/minimal`=25；`plugin/full`=32（25+2×2+3×1）；`plugin/standalone-with-note`=25；`plugin/json-equivalent`=32 |
| PROBLEM | 37 | 全部 PROBLEM；35 份违反码逐字命中，2 份（`bad_protocols_65`、`bad_protocol_version_four_segments`）按 README「—」行只断言结论 | 典型：`bad_requires_cycle` checked=13 (f=1 dep_cycle)；`bad_protocol_dup`=20 (f=1 proto_dup)；`bad_implements_duplicate`=29 (f=1 dup_impl)；`bad_requires_self_req`=30 (f=1 self_req) |
| UNDECIDABLE | 5 | 全部 UNDECIDABLE，**无一降格为 PROBLEM** | `undecidable_upgrade_value` u=1；`undecidable_scope_value` u=1；`undecidable_integration_value` u=1；`undecidable_unlisted_key` u=1 code=`plugin_unlisted`；`undecidable_non_utf8` 解析直通 UNDECIDABLE（report.expected=0，未进入规则检查） |

驱动逐份输出 `[i/49] OK <文件> <结论> code=<码> checked=<N> (p=.. f=.. u=..)`；不符时输出 `[i/49] MISMATCH <文件> 期望=.. 实际=..`（见 `tests/unit/test_schema_fixtures.c:35` 的期望表、`:413` 的 main）。

**「检查了 N 条规则」的 N 是清单形状的函数**（固定规则 + 逐元素规则）：
module = `10 + 5×protocols + 3×requires_modules`；plugin = `25 + 2×implements + 3×requires + 1×provides`。
每条规则恰好产生一条 `lv_report_pass/fail/unknown` 记录，故 `checked == expected == passes + failures + unknowns`；驱动对每份样例断言 `checked == expected`（坏记账会被 `schema.internal` 位标成 PROBLEM，测试会红）。

### 3. 证据位置（代码）

| 载体 | 位置 |
|---|---|
| 三态校验入口（doc / text） | `src/manifest/schema.c:1525` / `:1585` |
| 语境对象与自洽校验 | `src/manifest/schema.c:356`（create）、`:372`（add_module）、`:404`（add_protocol，id/content 形态非法 -> `E_INTERNAL`） |
| §11.3 七键（含 protocols 元素 5 条、requires 3 条） | `src/manifest/schema.c:679`、`:782`、`:837` |
| §11.4 二十键（ref/exist/dup/self/files/entry/provides 等） | `src/manifest/schema.c:941`、`:978`、`:1022`、`:1116`、`:1166`、`:1258`、`:1343` |
| 空语境回归 | `tests/unit/test_schema_fixtures.c:250` |
| JSON/YAML 同树（D-004 可执行证据） | `tests/unit/test_schema_fixtures.c:364` |
| 规则级单测（每条规则三类用例 + 抗体） | `tests/unit/test_schema.c`（18 个 test 函数） |

### 4. 产物时间戳（2026-12-09）

`build/manifest/schema.o` 190279 B 01:28:34；`build/liblvmps.a` 330692 B 01:28:34；
`build/test_schema.exe` 595785 B 01:28:41；`build/test_schema_fixtures.exe` 541761 B 01:28:42；
`build/neg_schema_*.exe`（15 个）01:28:50–01:28:57（全量 `clean test` 重跑后）。

### 5. 零动态分配（热路径硬约束旁证）

`nm -u build/manifest/schema.o` 未定义符号仅：
`lv_arena_alloc`、`lv_doc_as_str`、`lv_doc_as_u64`、`lv_doc_at`、`lv_doc_count`、`lv_doc_get`、`lv_doc_key_at`、`lv_doc_kind`、`lv_doc_parse`、`lv_doc_pos`、`lv_report_fail`、`lv_report_init`、`lv_report_pass`、`lv_report_project`、`lv_report_unknown`、`memcmp`、`memcpy`、`strcmp`、`strlen`。
**无 `malloc/free/calloc/realloc`**；语境从传入 arena 分配。

## 违规样例

### 1. 语料侧（必须判 PROBLEM 的 37 份，`tests/fixtures/manifests/`）

| 违反码 | 样例（相对 `tests/fixtures/manifests/`） |
|---|---|
| `mod_name` | `module/bad_missing_module.yaml`、`module/bad_module_empty.yaml`、`module/bad_module_uppercase.yaml` |
| `ns_form` | `module/bad_namespace_uppercase.yaml` |
| `proto_id` | `module/bad_protocol_id_form.yaml` |
| `proto_dup` | `module/bad_protocol_dup.yaml` |
| `dep_cycle` | `module/bad_requires_cycle.yaml` |
| `dep_unknown` | `module/bad_requires_unknown.yaml` |
| （规格未给码，结论必为 PROBLEM） | `module/bad_protocols_65.yaml`、`module/bad_protocol_version_four_segments.yaml` |
| `req_id` | `plugin/bad_id_uppercase.yaml`、`plugin/bad_id_too_long.yaml`、`plugin/bad_id_empty.yaml`、`plugin/bad_id_missing.yaml` |
| `req_version` | `plugin/bad_version_four_segments.yaml`、`plugin/bad_version_non_numeric.yaml`、`plugin/bad_version_empty.yaml`、`plugin/bad_version_missing.yaml` |
| `iface_hash` | `plugin/bad_interface_hash_short.yaml`、`plugin/bad_interface_hash_non_hex.yaml`、`plugin/bad_interface_hash_missing.yaml` |
| `handover_class` | `plugin/bad_handover_class_enum.yaml`、`plugin/bad_handover_class_missing.yaml` |
| `realm_form` | `plugin/bad_realm_form.yaml`、`plugin/bad_realm_too_long.yaml` |
| `priority_range` | `plugin/bad_priority_range.yaml` |
| `capability_bits` | `plugin/bad_capability_bits.yaml` |
| `param_spec` | `plugin/bad_params_not_mapping.yaml` |
| `files_path` | `plugin/bad_files_parent_dir.yaml` |
| `entry_missing` | `plugin/bad_entry_missing.yaml` |
| `integration_note_missing` | `plugin/bad_integration_standalone_note_missing.yaml` |
| `bad_ref` | `plugin/bad_implements_unknown_protocol.yaml`、`plugin/bad_implements_alias_only.yaml`、`plugin/bad_implements_major_mismatch.yaml` |
| `dup_impl` | `plugin/bad_implements_duplicate.yaml` |
| `self_req` | `plugin/bad_requires_self_req.yaml` |
| `dup_provides` | `plugin/bad_dup_provides.yaml` |

### 2. 本包新增的必失败样例（`tests/negative/neg_schema_*.c`，15 个；`make negative` 全部 `OK: failed as expected`）

每个文件断言一类**被禁止的结局**；正确实现时断言不成立 -> `EXIT_FAILURE`（make negative 记 OK）；删掉对应检查后断言成立 -> `EXIT_SUCCESS`（make negative 记 FAIL，即变红）。

| 样例 | 被禁止的行为（必须失败的方向） |
|---|---|
| `neg_schema_mod_name.c` | 缺 `module` / 空串 / 含大写 / 非字符串 被判 LEGAL |
| `neg_schema_ns_form.c` | `namespace` 含大写 / 空串 / 非字符串 被判 LEGAL |
| `neg_schema_proto_id.c` | 协议 id 缺成员 / 多段 / 含大写 / 缺键 被判 LEGAL |
| `neg_schema_proto_version.c` | 协议版本四段 / 非数字段 / 缺键 被判 LEGAL |
| `neg_schema_proto_hash.c` | 协议 `interface_hash` 短 / 非十六进制 / 缺键 被判 LEGAL |
| `neg_schema_proto_dup.c` | 协议重复声明 / 65 条超基数 被判 LEGAL（并检查「同 id 不同 version」不得被判 PROBLEM） |
| `neg_schema_dep.c` | 语境非空时未知模块 / 自引用成环 / 非标识模块名 被判 LEGAL |
| `neg_schema_plugin_required.c` | 缺 id/version/interface_hash/handover_class、id 非小写、版本四段、handover 非三枚举 被判 LEGAL |
| `neg_schema_plugin_fields.c` | realm 非小写/超长、priority 越界、capabilities 非整数、params/slots 非映射、files 含 `../`、files 非空缺 entry、standalone 缺 note、description 非文本、depends_on 非标识 被判 LEGAL |
| `neg_schema_ref_rules.c` | 只带别名缺 content、语境中不存在协议、主版本不符、implements 重复、requires 自依赖、provides 重复 被判 LEGAL |
| `neg_schema_context_regression.c` | **语境为空时未知协议/未知模块被判 PROBLEM（降格）或 LEGAL**；并检查非空语境对照不得 UNDECIDABLE |
| `neg_schema_gap_undecidable.c` | §11.7 未列字段、`scope`/`integration` 未知值、`upgrade` 非 semver、非空 `conflicts`、非字符串 `entry` 被降格判 PROBLEM（应 UNDECIDABLE）或放行 LEGAL |
| `neg_schema_three_state.c` | 全过判成 PROBLEM/UNDECIDABLE；失败+未知投影成 UNDECIDABLE；记账破坏 I-R3/预期基数 |
| `neg_schema_parse_passthrough.c` | 非 UTF-8 被判 LEGAL/PROBLEM（应 UNDECIDABLE）；语法错误被判 LEGAL/UNDECIDABLE（应 PROBLEM） |
| `neg_schema_shape_rules.c` | 自由文本非标量、protocols/元素形状错、implements/requires/provides/conflicts/note 形状错 被判 LEGAL；module 协议元素未列字段被降格判 PROBLEM；显式空值（`params:`/`namespace:`）被误判 PROBLEM |

### 3. 变异测试（判别力证据；临时副本在 `%TEMP%\b2b-mut\`，未落仓库）

方法：把 `src/manifest/schema.c` 复制到 `%TEMP%` 后做单点删除，直接以源码重编译 `test_schema_fixtures.c` / `test_schema.c` / 对应负例（不走 `build/liblvmps.a`，避免旧对象）；对照负例 `neg_schema_mod_name` 用未变异源码编译，验证失败是定向的。

| # | 删掉的检查 | 语料变红（MISMATCH 文件） | 单测 | 对应负例 |
|---|---|---|---|---|
| A | 重复引用检测（`ref_same_ref` 恒 false） | `plugin/bad_implements_duplicate`、`plugin/bad_dup_provides`（2/49 不符） | 956 checks / **9 failed** | `neg_schema_ref_rules` 退出码 **0**（VIOLATION: duplicate implements/provides -> LEGAL） |
| B | `files` 的 `..` 上级目录段检测 | `plugin/bad_files_parent_dir`（1/49） | 956 / **9 failed** | `neg_schema_plugin_fields` 退出码 **0** |
| C | `handover_class` 三枚举检查 | `plugin/bad_handover_class_enum`（1/49） | 956 / **4 failed** | `neg_schema_plugin_required` 退出码 **0** |
| D | 空语境「未知 -> UNDECIDABLE」闸门（降格为 PROBLEM） | 主表 49/49 仍绿，但 `[ctx-empty]` 回归 2 条变红（unknown_protocol / major_mismatch） | 956 / **10 failed** | `neg_schema_context_regression` 退出码 **0** |
| E | 协议存在性检查（未知协议被接受） | `plugin/bad_implements_unknown_protocol`、`plugin/bad_implements_major_mismatch`（2/49） | 956 / **15 failed** | `neg_schema_ref_rules` 退出码 **0** |
| F | 协议重复声明（`proto_dup`） | `module/bad_protocol_dup`（1/49） | 956 / **5 failed** | `neg_schema_proto_dup` 退出码 **0** |

六组变异中，**对照组 `neg_schema_mod_name` 始终退出码 1**（行为未受牵连），排除「变异把整个实现搞坏」的替代解释。

## 未判定项

> 编号说明：以下「语料 G#」采用 `tests/fixtures/README.md` §5 的**本地编号**（该表 G3=scope、G4=integration、G5=upgrade、G6=entry、G7=slots/params、G8=protocols 基数、G9=版本段数、G10=module 未列字段、G11=conflicts、G12=depends_on、G13=provides 同域、G14=capabilities、G15=self_req、G16=hash 计算、G17=files 细则、G18=entry_form、G19=namespace 前缀、G20=全局唯一）。
> **它与 `audit/spec-gaps.md` 的 G# 不是同一套**（该表 G1=scope、G2=integration、G3=upgrade、G4=entry、G5=slots、G6=params、G7=implements 编码、G8=语境）。下游引用时必须带出处。

| # | 未判定项 | 原因 / 当前处置 |
|---:|---|---|
| 1 | **跨清单 `requires_modules` 环** | 单份清单只能看见自己的出边；CTX-1 语境只给模块名集合、不给依赖边，A->B->A 的环不可判。当前只判自环（`dep_cycle`，`bad_requires_cycle`），非自环边记 pass。语料 `module/full.yaml` 期望 LEGAL 也要求如此。**建议登记为语料 G21 / spec-gaps 新行**：语境升级为「模块依赖图」（CTX-2）才能判。 |
| 2 | module 名 / 协议 id 的**跨清单全局唯一性**（语料 G20） | 无跨清单判据、语境不含全量清单集合；只判单文件内重复（`proto_dup`）。 |
| 3 | `namespace` 与 `protocols[].id` 前缀关系（语料 G19） | 规格未规定，未判（样例二者同名只是语料写法）。 |
| 4 | `entry` 的「定理名」语法（语料 G6） | D-007 规定按不透明字符串、不校验语法；非字符串是否算 `entry_form` 未裁决（语料 G18）-> 判 UNDECIDABLE，不判 PROBLEM。 |
| 5 | `params` / `slots` 内层结构（语料 G7） | 只判「必须是映射」；内层不校验。 |
| 6 | 非空 `conflicts` 的元素域（语料 G11） | 元素域（插件标识还是协议引用）未定义 -> 非空列表判 UNDECIDABLE；空列表判通过。 |
| 7 | `provides` 与 `implements`「同域」精确含义（语料 G13） | 只判元素形态（D-006 两键）与 `dup_provides`；**不判 provides 引用的语境存在性**（§11.4 未给该违反码）。 |
| 8 | `depends_on` 跨清单存在性（语料 G12） | 无违反码、无判据；只判形态（序列 + 插件标识形态）。 |
| 9 | `interface_hash` / `content` 的**真实性**（语料 G16） | 只判 64 位小写十六进制形态；不比对语境 `content` 相等（`interface_hash` 由工具计算，工具未实现；context.md §3.3 明确不作机械比对）。 |
| 10 | `capabilities` 位宽 / 位含义（语料 G14） | 只判「非负整数位域」；上界与位含义未定义，不判。 |
| 11 | `files` 的绝对路径 / 反斜杠 / `.` 段（语料 G17） | 细则未定义，不判；只判 `..` 上级目录段。 |
| 12 | module `protocols[].capabilities / deterministic / budget` 内层 | 规格元素表给了键名但未给违反码与精确取值域；未建检查（元素级只判 map / 未列键 / id / version / interface_hash）。若需判，须先补规格。 |
| 13 | 所有引用类检查在**语境域为空**时的粒度 | D-007 只说「语境为空 -> UNDECIDABLE」。实现细化为：模块集为空 -> 模块存在性 UNKNOWN；协议集为空 -> 协议存在性 UNKNOWN（分别判定）。「只有模块集、无协议集」的语境未被裁定明确，登记待确认。 |
| 14 | `standalone` + `integration_note: ""` | 按「键已给」放行（规格默认值列为「空」；`integration_note` 无条件必填已满足）。空串是否算「必填已满足」未裁决。 |
| 15 | 自由文本字段（`title/description/integration_note`）的标量类型 | 接受任意标量（string/u64/bool）；映射/序列判 PROBLEM（规格无码 -> `code=NULL`）。数字标量算不算「自由文本」未裁决，选择放行以避免误杀自然写法。 |
| 16 | `priority` 的非十进制整数写法 | 解析器不产出有符号/十六进制整数；校验器自解析 `+/-十进制`，`-5` 合法；`0x10`、`1_000` 等 YAML 1.2 整数写法会被判 PROBLEM（当前语料未要求，登记为解析层降级的连带后果）。 |
| 17 | 大列表（>256 个元素）的重复 / 自依赖检查 | 为避免无界 O(n²)，超过 256 元素时重复/自依赖规则记 UNDECIDABLE（不静默放行）；规格未给规模上限，登记为可判定规模上限。 |

## 提议（public 化；按派单要求写在本字段，待协调者加入 `src/manifest.h`）

当前 API 在私有头 `src/manifest/schema.h`（`src/` 与 `tests/` 可见，插件/外部模块不得包含）。B3 装载链需要稳定的公共入口，建议并入 `src/manifest.h`（**由协调者改共享头**，本包不动）：

typedef struct lv_ctx lv_ctx;

typedef enum {
    LV_MANIFEST_MODULE = 0,   /* §11.3 模块组清单（七键） */
    LV_MANIFEST_PLUGIN = 1,   /* §11.4 插件清单（二十键） */
    LV_MANIFEST_KIND__COUNT = 2
} lv_manifest_kind;

typedef struct {
    lv_tri      verdict;  /* 投影后的三态（§13.0） */
    const char *code;     /* 首个失败/诊断的具名码；规格未给码时为 NULL */
    const char *rule;     /* 首个失败/诊断的规则标识（稳定 ASCII 名，诊断用） */
    lv_pos      pos;      /* 首个失败/诊断的位置 */
    lv_report   report;   /* 规则级计数；checked == passes+failures+unknowns */
} lv_schema_result;

lv_ctx *lv_ctx_create(lv_arena *a);
lv_err  lv_ctx_add_module(lv_ctx *c, const char *name);
lv_err  lv_ctx_add_protocol(lv_ctx *c, const char *id, const char *content);
lv_tri  lv_schema_validate_doc(const lv_doc *root, lv_manifest_kind kind,
                               const lv_ctx *ctx, lv_schema_result *out);
lv_tri  lv_schema_validate_text(lv_arena *a, const char *text, size_t len,
                                lv_manifest_kind kind, const lv_ctx *ctx,
                                lv_schema_result *out);

理由：① 校验器是 B3 装载链的前置门，签名必须冻结；② `lv_schema_result` 携带码/规则/位置/报告，是下游诊断与回归的唯一入口；③ 若协调者认为私有头已足够（同 `kernel/internal.h` 先例），则保持现状，B3 允许包含私有头，本提议可撤回。

## 实现口径与降级说明（规格/裁定未写死处的选择，逐条登记）

| # | 口径 | 依据 | 若无此口径的后果 |
|---:|---|---|---|
| 1 | 标识字符类 `[a-z][a-z0-9_]*` 用于 `module/id/namespace/realm/协议别名两段` | §11.3「小写标识」、§11.4「小写标识」；语料 §3.3 的取值约定 | 若规格本意允许连字符等，合法清单会被判 PROBLEM（见「破坏的三种情况」2） |
| 2 | 版本 = 1–3 段纯数字、每段 <= 1000000；解析器的 u64 单段节点（如 `version: 1`）等价于单段版本 | §11.5 | 直接拒 u64 节点会把 `version: 1` 误杀 |
| 3 | 协议引用 = D-006 两键 `{id, content}` 均必填；`content` 形态 `content:<64 位小写十六进制>`；省版本默认 1.0；`@*` 是唯一显式通配；**次版本不参与兼容**（主版本相同即兼容） | D-006、§11.5、§5.6 | 少判 content 会放过「只带别名」；把次版本纳入兼容会误杀合法引用 |
| 4 | 引用类检查的语境域：模块集/协议集分别可用；对应域为空 -> UNKNOWN | D-007（细化为域粒度） | 整体判空会连「只有模块集」的语境也误记 UNKNOWN |
| 5 | 插件未列字段 -> UNKNOWN + 诊断名 `plugin_unlisted`；module 未列字段 -> UNKNOWN（无具名诊断） | §11.7（明确只写「插件声明」）、语料 G10（module 未规定） | 判 PROBLEM 会破坏向前兼容；静默忽略会把版本错配当不存在 |
| 6 | 规格写了取值域但**没给违反码**的检查：protocols 基数/协议版本段数/协议 hash 形态/自由文本非标量/`slots` 非映射 -> **PROBLEM 且 code=NULL**，绝不发明码 | §11.3/§11.4 码列表「—」；语料 G8/G9 的期望结论是 PROBLEM | 若因无码而放行，明写的取值域不可执行；若发明码，违反「规格没写不得自行发明」 |
| 7 | 缺口值（`scope`/`integration` 未知、`upgrade` 非 semver、非空 `conflicts`、`entry` 非字符串、`params/slots` 内层）-> UNDECIDABLE | D-007、spec-gaps 纪律 2、语料 G3/G4/G5/G11/G18 | 降格为 PROBLEM 会破坏三态契约（§13.0） |
| 8 | `self_req` = `requires ∩ implements ≠ ∅`（按别名+版本，通配覆盖任意实现版本） | 语料 G15 的解释；`bad_requires_self_req` 期望 | 语义未逐条写死，若裁决不同该样例期望需重审 |
| 9 | `dep_cycle` 只判自环 | 单清单可见性；语料 `bad_requires_cycle` 只要求自环 | 见「未判定项 1」 |
| 10 | `capabilities` 只判非负整数；`budget/deterministic` 不判 | §11.4 键 19；语料 G14 | 位宽未定义，硬判会误杀 |
| 11 | 列表 >256 元素的重复/自依赖规则记 UNDECIDABLE | 可判定规模上限（防 O(n²) 无界） | 见「未判定项 17」 |

## 本设计会破坏的三种情况

**1）假绿：跨清单的环与全局重名在本校验器上不可见。**
`requires_modules` 只判「自环 + 目标在语境模块集里」；`module` 名与协议 id 的全局唯一性无判据（语料 G20）。
于是 A->B->A 的依赖环、两个模块组同名、两份清单声明同一协议 id，都会得到 **LEGAL**。
破坏场景：B3 装载链若以本包 LEGAL 作为唯一门禁，会在装配期才发现环/重名，甚至栈溢出或注册表冲突。
补救：语境升级为「模块依赖图」+ 全量清单集合（CTX-2，`context_version` 升版触发全语料重审），或由注册表（B3）做跨清单校验并把结果并入报告。

**2）假红：把规格只写「小写」的地方收紧成 `[a-z][a-z0-9_]*`（以及把「文本」收紧成标量）。**
`namespace`、`realm`、协议别名两段都按小写标识实现；规格原文只说「小写」（realm 还只说「小写，≤32 字符」）。
若团队真的写 `namespace: team-x` / `realm: edge-cloud`，或写 `priority: 0x10`、含数字的 `title` 以外的 YAML 惯用形态，本校验器会判 **PROBLEM（且往往无码）**，合法清单被拒。
破坏场景：清单作者被迫改写写法，或为通过校验引入无意义的字符类约束；误杀比漏判更贵（协调者已记录「假阳性比假阴性更贵」）。
补救：规格补全字符类/整数写法（升 §11.3/§11.4 判据），或把字符类放宽到「无大写即可」，并同步负例。

**3）阻断：缺口值一律 UNDECIDABLE，前向兼容的清单在「只接受 LEGAL」的装载器上不可装配。**
按 D-007 与 spec-gaps 纪律 2，`scope`/`integration` 第三枚举、`upgrade` 的锁定形态、module 未列字段、`entry` 非字符串等都判 UNDECIDABLE 且不降格。
这本身是对的（「不知道」不能写成「知道」），但**代价是把不确定性推给了装载层**：若 B3 只允许 LEGAL 装配，规格尚未补全期间，任何使用新枚举/新锁定形态/新字段的清单都无法装载 —— 表现上与「非法」一样，只是诊断更诚实。
破坏场景：规格演进窗口内，插件系统最擅长的「向前兼容装配」（§11.7 的存在理由）被门禁层抹掉。
补救：装载器区分「LEGAL 装配 / UNDECIDABLE 带诊断装配（受限模式）/ PROBLEM 拒绝」三档（§11.7 的判据本来就要求「其他插件不因它中止装配」），并在 `lv_schema_result` 的 `report.unknowns` 上暴露明细。
