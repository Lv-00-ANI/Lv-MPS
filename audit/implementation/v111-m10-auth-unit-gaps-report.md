# lv-MPS M10 WP-13 实现报告：超深父委托具名有界拒绝 + 引用环具体链观察面

| 项 | 内容 |
|---|---|
| 任务 | task-79（M10.WP13 实现）：MPS-20 嵌套授权具名深度拒绝 + MPS-20/21 引用环具体链观察面 |
| 执行者 | m10-auth-unit-gaps（lead 委派） |
| 日期 | 2026-12-20 |
| 状态 | **实现侧完成，自有正/负测试与既有 unit 回归通过；lead 已接受并冻结 auth.h/unit.h 追加；独立预检 AUTH 47/47、UNIT 34/34、CYCLECHAIN 6/6 已过（lead 转达）；全量 v111-check/negative 待 lead 统一冻结后复跑；未提交、未推送** |
| 依据 | AGENTS.md；D13 v1.11 §5.1、§6.5、§6.6、§13、附录 C MPS-20/MPS-21；P-013 D3/D9；`audit/implementation/v111-m10-gap-plan.md` WP-13；m10-mps20-24-verifier 预检结论与往返确认；lead 2026-12-20 对 A/B 公共头追加的批准 |
| 写区 | `include/lvmps/kernel/auth.h`（仅追加宏/注释）、`include/lvmps/kernel/unit.h`（仅末尾追加字段/宏/注释）、`src/v111/kernel/auth/auth_model_decide.c`、`src/v111/kernel/unit/unit_service.c`、`src/v111/internal/auth/auth_model_internal.h`（仅追加 `auth_source_eval.depth_exceeded`）、`tests/v111/unit/m10_auth_parent_depth_test.c`、`tests/v111/unit/m10_unit_cycle_chain_test.c`、`tests/v111/negative/neg_m10_auth_parent_depth.c`、`tests/v111/negative/neg_m10_unit_cycle_chain.c`、本报告。未改旧树、`external/`、D13、Makefile、既有测试/既有独立探针；未提交 |

## 1 预检缺陷与根因

1. **MPS-20 超深 PARENT_DELEGATE 链**（预检静态读 `auth_model_decide.c:297-302`）：旧实现在父链循环达到 `AUTH_MAX_PARENT_DEPTH`（16）后返回 `UNDECIDABLE/AUTH_UNAVAILABLE`、`status=LV_OK`、`detail=auth.grant_stale`，既不具名也不是明确的有界拒绝；聚合层也没有该状态的传播分支（可能退化为 `AUTH_MISSING` 或依赖其他 source 的 stale/unavailable 分支）。旧循环在恰好 16 跳且第 16 个父授权为根（非 delegable）时也会误触发越界判断（循环退出后无条件 `depth == 16` 即拒绝）。
2. **MPS-20/21 引用环观察面**（预检）：`unit_service.c` 的 DFS 只报告 `unit.cycle` / `cycle_count` / `failed_unit_id` / `failed_edge_index`，没有环上节点 id 序列，公开观察面无法区分 A→B→A 或其他环。

## 2 授权模型修复（MPS-20）

### 2.1 公共头追加（`include/lvmps/kernel/auth.h`，lead 已批准）

- L327-331：decide 错误/诊断映射新增超深父链条目。
- L350：`#define LVMPS_AUTH_MAX_PARENT_DEPTH 16u`。
- L390：`#define LVMPS_AUTH_DETAIL_PARENT_DEPTH "auth.parent_depth"`。
- L534-541：decide 规范规则第 4 步补充：超过 `LVMPS_AUTH_MAX_PARENT_DEPTH` 的 PARENT_DELEGATE 链不再向前遍历，该 delegated source 为 `UNDECIDABLE` + `status=LV_E_DEPTH_EXCEEDED` + `reason=LV_REASON_DEPTH_EXCEEDED` + `detail=auth.parent_depth`；恰好 16 跳完整验证；仅使该 delegated source 失效，其他独立 source 仍可 ALLOW；无 allow/deny 时聚合为同名深度结果。
- 未新增/修改任何 `lv_err`、`lv_reason` 枚举或数值；复用既有闭集 `LV_E_DEPTH_EXCEEDED`（50）与 `LV_REASON_DEPTH_EXCEEDED`（15）。

### 2.2 实现（`src/v111/kernel/auth/auth_model_decide.c`、`src/v111/internal/auth/auth_model_internal.h`）

- `auth_source_eval` 仅追加 `bool depth_exceeded`（internal 头 L152），用于把“深度越界”与 stale/unavailable 区分。
- 父链遍历（L237-295）重写为有界循环：每轮先判断当前 child 是否 PARENT_DELEGATE；若还需再读一层且已走满 `LVMPS_AUTH_MAX_PARENT_DEPTH` 跳，立即产出上述具名结果并 return，绝不再解引用；否则验证父授权的存在/撤销/stale/expired/current+DELEGABLE，再下降一跳。**恰好 16 个 PARENT_DELEGATE 授权（16 跳）完全验证可通过；第 17 个 PARENT_DELEGATE 才拒绝**。旧错误映射（parent missing/revoked/stale/expired/non-delegable）保持原样。
- 聚合（L478、L652-657、L699-710）：新增 `any_depth`；聚合优先级为 **显式 DENY > 任一 ALLOW > 深度越界 > stale > unavailable > missing**。当仅有越界 delegated source 时：`out.status=LV_E_DEPTH_EXCEEDED`、`out.reason=LV_REASON_DEPTH_EXCEEDED`、`out.verdict=LV_TRI_UNDECIDABLE`、`out.action=LV_AUTH_UNDECIDED`、`out.diag.detail=auth.parent_depth`（location `auth.decide.parent_depth`），`st.undecidables` 递增；不再返回 `AUTH_UNAVAILABLE`/`auth.grant_stale`。
- `explain` 的该 source 返回 `status=LV_E_DEPTH_EXCEEDED`、`reason=LV_REASON_DEPTH_EXCEEDED`、`verdict=UNDECIDABLE`、`matched=0`（未改 `lv_auth_source_info` 结构）。
- AUTH hook / gate 路径：`hook_from_eval` 原样传播 `status/reason/diag.detail`；gate 对非 OK 的 hook 结果返回同名 `LV_E_DEPTH_EXCEEDED` 并记 reason，不调用目标回调、不产生效果。独立来源 ALLOW 仍然 LEGAL（仅 `INDEPENDENT_SOURCE` 标志，不带 `DELEGATED_SOURCE`）。

## 3 单元引用环链观察面（MPS-20/21）

### 3.1 公共头追加（`include/lvmps/kernel/unit.h`，lead 已批准）

- L215：`#define LVMPS_UNIT_CYCLE_CHAIN_MAX 64u`（含闭合重复节点）。
- `lv_unit_analysis_report` 末尾（L500-503）追加：`const char *cycle_chain[LVMPS_UNIT_CYCLE_CHAIN_MAX]`、`uint32_t cycle_chain_len`、`uint32_t cycle_chain_truncated`；旧字段顺序/类型/语义全部不变。
- L506：`#define LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE offsetof(lv_unit_analysis_report, cycle_chain)`（旧前缀大小）；L457-482 注释完整规定语义、顺序、截断、所有权/生命周期与 `struct_size` 兼容。

### 3.2 语义

- **首条简单环**：按确定性 DFS 顺序（根按 `(unit_id, unit_version)` 排序，边按声明顺序）检测到的第一条回边 `u -> t`（t 为当前灰祖先）所构成的环；链为 `t -> ... -> u -> t`，**闭合节点重复在末尾**：A→B→A 得 `{A,B,A}`，len=3；D→E→F→D 得 `{D,E,F,D}`，len=4；未截断时 `cycle_chain[len-1] == cycle_chain[0]`（同一指针/字符串）。
- **有界与截断**：容量 64 个 id；环连同闭合 id 超过 64 时只存前 64 个 id，`cycle_chain_truncated=1`、`cycle_chain_len=64`；63 节点环（64 id）恰好不截断。截断仍 **fail closed**：返回 `LV_E_OUT_OF_SCOPE`、reason `OUT_OF_SCOPE`、diag/report.detail `unit.cycle`、`cycle_count` 原值，无 layer/row/registry 副作用。
- **旧字段全部不变**：`result/reason/flags/failed_unit_id/failed_unit_version/failed_content_hash/failed_face_id/failed_edge_index/cycle_count/unit_count/edge_count/max_layer/max_reachable/diag.detail=unit.cycle` 与旧 `cycle_count` 计数算法均保持；`get_unit` 的 diag 仍为 `unit.cycle`（不提供链，行为不变）。自引用仍在 `register_unit` 以 `unit.cycle` 拒绝，不进入分析报告链。
- **所有权/生命周期**：`cycle_chain[i]` 指向 unit service 内部 `unit_slot.unit_id` 固定数组，由服务拥有；在服务 `destroy` 之前、后续任意 `analyze_units/get_unit/list_units` 调用后均保持有效；调用者不得释放，需在服务销毁前复制。服务不分配新内存，因此无泄漏/无悬垂（相对服务生命周期）。
- **struct_size 兼容**（`unit_service.c` L242-259、L1755-1776）：接受 0/当前大小/旧前缀 `LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE`。当前大小与 0：全量清零后写全部字段；旧前缀：当前布局先清零（追加字段为空/零，不发布链）、仅旧前缀承载数据、`report.struct_size` 回显旧值（调用者须提供当前结构体大小的存储）；其他非零大小仍 `E_INTERNAL/unit.args`。

### 3.3 实现（`src/v111/kernel/unit/unit_service.c`）

- `unit_analysis_fail` 追加链字段（L1180-1182，仅内部栈记录）。
- `unit_dfs_ctx` 追加当前 DFS 路径栈（≤`LVMPS_UNIT_MAX_UNITS`）与链缓冲；`unit_dfs_record_cycle`（L1228-1261）在首条回边处从路径栈截取 `t..u` 并追加闭合 `t`，按容量截断；`unit_dfs_visit`（L1263-1292）维护栈并在首条回边调用它。递归深度受 `LVMPS_UNIT_MAX_UNITS`（256）与 `order_n` 上界约束，不无限展开。
- 环失败分支（L1497-1515）仍调用原 `unit_core_fail(..., LVMPS_DETAIL_UNIT_CYCLE, first_slot, first_face, first_edge, cycle_count, ...)`，随后把 `dctx` 的链/长度/截断标志复制到 `fail`；`unit_op_analyze` 失败填充（L1943-1958）只在当前大小 report 时发布链字段；`unit_report_init` 对当前布局整体清零。

## 4 新增测试（实现侧）

1. **`tests/v111/unit/m10_auth_parent_depth_test.c`**：真实 kplug.kernel_auth + 嵌套 18 个 Cell，G0 独立根授权 + G1..G17 PARENT_DELEGATE 链（Ct/ceiling 逐级包含）。断言：恰好 16 跳 `decide` LEGAL（DELEGATED_SOURCE）且 explain source matched；17 跳 `err=LV_OK`、verdict UNDECIDABLE、status E_DEPTH_EXCEEDED、reason DEPTH_EXCEEDED、action UNDECIDED、res.diag.detail 与 e.diag.detail = auth.parent_depth、非 AUTH_UNAVAILABLE/auth.grant_stale；explain source 为 E_DEPTH_EXCEEDED/DEPTH_EXCEEDED/matched=0；gate/AUTH hook 返回 LV_E_DEPTH_EXCEEDED、目标回调 0 次；再发独立 DOMAIN_OWNER 授权后仍 LEGAL（INDEPENDENT_SOURCE，不带 DELEGATED_SOURCE）。
2. **`tests/v111/unit/m10_unit_cycle_chain_test.c`**（15 checks）：真实 unit service。2 环 A↔B（链 A,B,A、len=3、truncated=0、chain[2]==chain[0]、chain[3]==NULL）与旧字段/diag 全部不变；3 环 D→E→F→D（链 D,E,F,D、len=4）；63 节点环恰好 64 id 不截断；64 节点环 65 id → len=64、truncated=1、仍 E_OUT_OF_SCOPE/unit.cycle、failed=m63、链前缀 m00..m63；无环成功报告的追加字段全零；旧链指针跨后续 analyze/get 仍有效；旧 struct_size 调用只填旧前缀并清零追加字段、struct_size 回显旧值；其他非法 struct_size → E_INTERNAL/unit.args；get_unit 的 unit.cycle 不变。
3. **`tests/v111/negative/neg_m10_auth_parent_depth.c`**：17 跳链的 `decide` 具名拒绝 + stats `allows=0, undecidables=1` + gate 拒绝且无效果；成功打印 `LVMPS-NEG-RESULT exit=1 reason=E_DEPTH_EXCEEDED side_effect=0`。
4. **`tests/v111/negative/neg_m10_unit_cycle_chain.c`**：64 节点环在链截断情况下仍失败关闭，旧字段/diag 保持，rows/registry 无副作用；成功打印 `LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0`。

既有 `m4_auth_model_test`、`m4_auth_provider_test`、`m4_auth_lifecycle_test`、`m4_auth_l0_m4_09_test`、`m3_unit_analysis_test`、`m3_unit_service_test` 未改动，回归通过（见 §5）。

## 5 验证证据（WSL Ubuntu 22.04，gcc 11.4.0，本工作树）

环境：`wsl.exe -d Ubuntu -- bash -lc ...`；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；独立构建目录 `BUILD=/var/tmp/lv-mps-wp13`（不使用团队 BUILD）。

| 检查 | 命令（WSL 内） | 结果 |
|---|---|---|
| 修改源语法检查 | `gcc ... -Werror ... -fsyntax-only src/v111/kernel/auth/auth_model_decide.c src/v111/kernel/unit/unit_service.c` | `SYNTAX_OK` |
| ASCII 检查 | `bash scripts/check-ascii.sh` | `OK ascii: 186 files ...` |
| 首次全量 unit 构建+运行 | `make -j8 BUILD=/var/tmp/lv-mps-wp13 v111-unit` | 构建成功；111/112，通过既有全部 111 项（含 m3/m4/独立结构相关 unit）；唯一失败为本任务新测的测试作者错误（见下） |
| 修正新测后 unit 全量运行 | `python3 scripts/run-v111-tests.py --suite unit --build /var/tmp/lv-mps-wp13/v111 --timeout 60`（二进制为上述干净构建 + 仅重编新测） | `summary suites=unit:112/112 total=112 passed=112 failed=0`（含 `m10_auth_parent_depth_test`、`m10_unit_cycle_chain_test` 及全部既有 m3/m4 unit） |
| 新测单独运行 | `.../tests/unit/m10_unit_cycle_chain_test`；`.../tests/unit/m10_auth_parent_depth_test` | `M3U_UNIT PASS: m10_unit_cycle_chain_test checks=15`；auth 测试 `passed=... failed=0` |
| 新负例 1 | `.../tests/negative/neg_m10_auth_parent_depth` | `LVMPS-NEG-RESULT exit=1 reason=E_DEPTH_EXCEEDED side_effect=0` |
| 新负例 2 | `.../tests/negative/neg_m10_unit_cycle_chain` | `LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0` |
| 独立预检（m10-mps20-24-verifier，lead 转达） | verifier 独立探针（`tests/v111/independent/m10/wp13-14/**`，本任务未改） | **AUTH 47/47、UNIT 34/34、CYCLECHAIN 6/6 已过**；独立完整报告/签收归 verifier 写区 |
| 公共头/契约检查 `v111-check` 与全量 negative | 见 §5.1 并发阻断说明 | 未取得最终通过（非本改动引入）；由 lead 统一冻结后复跑 |

**测试修正记录（透明保留）**：首次运行 `m10_unit_cycle_chain_test` 失败 5 项，根因为新测自身问题而非实现：(a) 该 unit service 的 `(unit_id, unit_version)` 在服务内跨 realm 仍要求唯一，新测在第二个 realm 复用 “A/B/C” 导致 `E_TYPE_MISMATCH`，改为 “D/E/F”；(b) 新测对 64 元素数组误读 `cycle_chain[64]`（越界），删除该断言；随后新增的负例也因目标 id 未预填导致注册参数错，已先预填全部 id。修正后新测与新负例均通过（见上表）。没有放宽任何实现断言。

### 5.1 并发树编译状态（如实记录）

在首次干净 `v111-unit` 构建通过之后，其他 lane 继续并发修改了与本任务无关的文件（例如 `src/v111/kernel/disposal/disposal_host.c`、`src/v111/kernel/update/update_a1.c`、`src/v111/kernel/ownership/ownership_service.c` 以及 `include/lvmps/kernel/{fault,gate,update}.h` 等）。随后两次全量 `make ... v111-check v111-negative` 分别在 `disposal_host.c`（`faults_handle == faults` 指针类型比较）、`update_a1.c`（`LV_REASON_UNJUDGED` 未声明、括号、无符号比较）、`ownership_service.c`（未使用函数）等**非本任务写区**文件上以 `-Werror` 失败，`v111-check`/全量 `negative` 因此尚未在本工作树取得通过。本任务涉及的文件在该期间未报错；本任务不修改这些 lane 的文件、不将并发失败计为通过、也不宣称 v111-check/全量 negative 已通过。待并发 lane 稳定后由 lead/verifier 复跑。

## 6 公共头差异与审批

lead 2026-12-20 消息明确批准 A/B 追加，并要求：旧字段不变、旧 `struct_size` 只写旧前缀、追加字段清零、生命周期写明、A→B→A 闭合重复末尾、DFS 顺序确定、补旧/新 struct_size 测试。实现逐条落实：

- A：`include/lvmps/kernel/auth.h` 仅 +19 行（2 个宏 + 注释），无枚举/结构体变化；lead 要求语义与实现一致：status `LV_E_DEPTH_EXCEEDED`、reason `LV_REASON_DEPTH_EXCEEDED`、verdict UNDECIDABLE、action UNDECIDED、detail `auth.parent_depth`、独立来源 ALLOW 优先。
- B：`include/lvmps/kernel/unit.h` 末尾追加 3 个字段 + 2 个宏 + 注释，旧字段位置/类型/语义未动；旧 `struct_size` 当前布局清零、仅旧前缀承载数据、追加字段零；生命周期见 §3.2 与头注释。
- 本报告与公开头 diff 交 lead 复审；未提交。

## 7 未覆盖、限制与残余

1. **独立验证未由本任务执行**：`tests/v111/independent/m10/wp13-14/**` 与 `audit/verification/v111/M10/wp13-14/**` 为 m10-mps20-24-verifier 写区；lead 转达其独立预检 AUTH 47/47、UNIT 34/34、CYCLECHAIN 6/6 已过（独立断言 16/17 跳边界、独立来源优先、gate/explain 及共享头公开结构），正式签收以 verifier/lead 落盘为准；本任务不自行关闭 MPS-20/MPS-21 或任何 G 门。
2. **深度上界是声明式预算，不是对任意长链的证明**：`grant_issue` 本身未限制 17 跳以上链的签发（为保持旧行为，允许签发但决策必须失败关闭）；`decide/explain/AUTH hook` 对超过 16 跳的 delegated 源一律走具名有界拒绝，不再无限递归。根授权（非 PARENT_DELEGATE）不计入 16 跳。
3. **MPS-21 内部递归终止未证明**：本次只解决跨单元引用环的具体链公开观察面；面实现内部递归的终止仍依赖类型/检查插件预算或独立证明（既有 `LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED` 保持）。unit DFS 递归深度由分析图单元数上限 256 约束，环链存储容量 64。
4. **截断时仅发布前缀**：`cycle_chain_len=64, truncated=1` 时不提供完整环长度；需要完整环的项目应自行扩展，但分析仍失败关闭。
5. **旧 `struct_size` 语义**：兼容路径假定调用者提供当前结构体大小的存储（源级兼容旧 struct_size 取值）；真正的旧二进制若只分配旧大小内存并传旧 struct_size，本实现会清零新字段而越界，这不在本次源级兼容目标内。头注释已明示“caller must provide current-struct storage”。
6. **未测**：大规模（>64）多环分布的链选择与性能、截断环与并发分析交错（并发现有 adversarial 仍在）、v111-check/全量 negative 当前树复跑（见 §5.1）。

## 8 协调记录

- lead：task-79 已 claim；A/B 头追加获明确批准并附要求；报告经 lead 复审后**接受并冻结 auth.h/unit.h 追加**；转达独立预检 AUTH 47/47、UNIT 34/34、CYCLECHAIN 6/6 已过；要求 task-79 complete 并保持停写，其他 lane 编译错误待 lead 统一冻结后复跑全量；未提交。
- m10-mps20-24-verifier：预检结论与观察面经消息往返确认（同意宏/token/字段名与语义；探针将断言 res.status=E_DEPTH_EXCEEDED、res.reason=DEPTH_EXCEEDED、detail 前缀 auth.parent_depth（或含 depth）、16 跳 LEGAL/17 跳拒绝、独立来源 ALLOW、explain source 状态、2/3 节点与截断环链等）；实现落盘后已通知其可运行独立探针。
- 其他 lane：未改其写区；记录了并发编辑造成的一次性全量构建失败（§5.1）。
