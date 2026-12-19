# M4 授权/模式/关键绑定——独立验证报告（M4.V / task-45）

| 项 | 内容 |
|---|---|
| 报告人 | m4-verifier（独立验证子代理，与 m4-contract / m4-auth / m4-modes 实现 lane 分离） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M4 切片：内核默认授权模型 P/T/B/L、多来源委托/独立、撤销/到期/响应期限、策略/决策计划、跨对象修改、授权插件绑定与失败关闭、非受限模式授予与跨模式、关键绑定结构记录与恢复不升级、生命周期与独立授权连续性；MPS-33/34/39/40/46/51/54 的 M4 切片 |
| 权威 | D13 v1.11（§6.1–6.7、§7、§8、§9.5、§10.4/10.6、§12.1/12.5、§19.1–19.4；附录 C）、P-013（D3/D4/D7/D9）、T5（MPS-33/34/39/40/46/51/54）、架构报告 §6/§8/§10、M4 冻结 5 头与 `v111-m4-contract-review.md` 裁定 |
| 写区 | 仅 `audit/verification/v111/M4/**`、`tests/v111/independent/m4/**`；未改实现/公共头/Makefile/scripts/harness/旧树/external/D13；未提交 |
| 证据边界 | M4 切片只补充 MPS-33/34/39/40/46/51/54 的 M4 证据，不关闭任何 MPS 整项或 G3/G4/G5 门；旧 309/旧 expected/实现预期表不计入；planning run 不是验收证据 |

## 1 当前状态

**M4 独立验收（M4.V）在声明范围内通过（M4 slice；signoff run 见 §2/§4.4），待 lead 冻结快照确认/签收。** 正式 signoff run 以 **`audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-05/`** 为准：13/13 探针 pass、**460/460 case**、EU1–EU9 全通过、无 fail/error/blocked/timeout/signal/start_error；`legacy_309_counted=false`。L0-M4-09 反例（P08 E2 16 case）已随修复通过。

- **范围**：M4 切片只补充 MPS-33/34/39/40/46/51/54 的 M4 证据，**不关闭任何 MPS 整项或 G3/G4/G5 门**；不宣称生产可用/全量完成。
- **冻结口径**：run-05 树标识 tree_hash=`fe7403436d15efb7`（commit `e1f1a39…` dirty，未提交）；M4 实现源 mtime ≤03:11，run-05 构建于 03:14；产物 SHA 见 §4.4。若 lead 冻结树与 run-05 树标识不同，则以冻结树新 run-id 复跑为准。
- **验证期间发现并闭环的真实缺陷**：D-1 TYPE_BINDING decode（m4-auth 修）；D-2 grant_get latest 回归（m4-auth 修）；D-3 L0-M4-09 DOMAIN_AUTH_PLUGIN ModeGrant 随 AuthBinding 移除/替换失效（m4-modes/m4-auth 修）。详见 §5。

## 2 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划 | `acceptance-plan.md` |
| 独立 oracle O1–O10 | `oracle/` |
| 证据模板 | `evidence-template.md` |
| 独立探针/夹具/运行器 | `tests/v111/independent/m4/` |
| 规划自检 run（非验收） | `runs/`（见 §4） |
| 最终 signoff run | 待产生 |
| 本报告 | `report.md` |

## 3 方法与独立性

- **公共 ABI 真实证据**：C 探针只 include `include/lvmps/**` 与探针本地头；链接真实 `liblvmps_v111.a + libcic.a`（whole-archive + `-rdynamic`）；通过公共 `lvmps_plugin_loader_resolve` 解析 `kplug.kernel_auth` 导出的 `lvmps_kernel_auth_model_ops_v1` / `lvmps_mode_ops_v1`；用户授权 provider 为探针本地 `lv_auth_ops`/`lv_auth_m4_ops` 夹具，经公开 `bind_provider` 传入；不 include `src/v111/internal/**`，不读实现测试/预期表/旧 expected。
- **异源 oracle**：`oracle/O1–O10` 由 D13/T5/P-013/架构报告/冻结 5 头独立推导；binding 规范字节/FNV 由 `m4_binding_oracle.c` 独立实现并与实现逐字节对照；不依赖 FNV 抗碰撞做安全判定。
- **负例口径**：拒绝须同时满足返回码/具名 reason（及契约钉住的 detail）、零目标回调/零预留/零效果/状态不变；超时/信号/启动/编译失败不算成功拒绝；零判据/计数不平/空检查判失败。
- **多实例说明**：P07 为 strict-hot 与 non-strict 两套 gate 配置，使用复制 kplug 目录至 `/var/tmp` 后独立 boot（kplug wrapper 每映射单实例；等价于同进程独立实例，不声称产品进程隔离/恢复）。

## 4 证据

### 4.1 规划/静态自检 run（非验收）

| 项 | 值 |
|---|---|
| run | `runs/20261219-e1f1a39dc7b5-planning-01/` |
| 命令 | `python3 tests/v111/independent/m4/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m4v-plan` |
| 结果 | M4-P12 **12/12**（计划/oracle 焦点、公共头自包含、探针仅公共头、无旧 expected/旧测试读取、范围诚实、探针齐全、M4 契约在盘、故障事实无删除 API、user ABI 隔离、oracle 溯源、M4 公共面 + M1 API=1 兼容、模式≠信任静态）；M4-P13 **8/8**（零判据/不平衡/超时/信号/启动失败/负例四条件/计数公式/run 只增/变异对照/blocked-only/后置校验） |
| 判定 | **非验收**：EU1–EU8 均“未执行”；M4 实现验收未完成 |

### 4.2 真实 ABI signoff run

（待 M4 实现 lane 停写与 lead 冻结快照后填写：run-id、tree/lib/kplug SHA、命令、每探针结果、EU/MPS 切片状态、缺陷闭环、未覆盖。）

## 4.3 Pre-signoff 诊断 run（非验收；用于探针/实现对拍）

以下 run 在 M4 实现 lane 收尾、共享树仍被并行修改期间产生，**不作为 M4 验收/signoff 证据**；仅记录探针与实现的对拍过程与发现。

| run | 方式 | 结果 | 说明 |
|---|---|---|---|
| `20261219-e1f1a39dc7b5-dirty-db540858-real-abi-01` | 正常构建 | blocked | 构建锁 180s 超时，全部 C 探针未执行（保留） |
| `20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-02` | `--skip-build` 复用并行 lane 02:50 构建 lib | 10/13 pass；P03 1 fail、P05 1 fail、P11 2 fail | 早期诊断；失败原因均为探针预期/时序（P03 跨 boot 在 task_bind 即 E_LEASE_EXPIRED；P05 解码 checker_id 非 NUL 用 strcmp；P11 在 STOP 后/grant 复用）已修正，非实现缺陷 |
| `20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-03` | 正常构建（`/var/tmp/lv-mps-m4v-signoff`，构建 37.58s，lib SHA 记录于 result.json） | 12/13 pass；P08 blocked（编译时源码正在编辑 L0-M4-09 反例） | P01 50/50、P02 32/32、P03 41/41、P04 20/20、P05 52/52、P06 44/44、P07 31/31、P09 21/21、P10 22/22、P11 50/50、P12 12/12、P13 8/8；非冻结树、非验收 |

**重要**：上述 pre-signoff 结果不能替代正式 signoff；正式 signoff 需在 lead 宣布 M4 实现 lane 停写并冻结 tree/lib/kplug SHA 后，以全新 run-id 在同一快照上复跑全部探针（含 L0-M4-09）。

### 4.4 正式 signoff run（冻结树 897efd74；判定权威）

| 项 | 值 |
|---|---|
| run | `audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/`（env.md、result.json、summary.md、raw/ 14 文件） |
| 命令 | `python3 tests/v111/independent/m4/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m4v-signoff4` |
| 结果 | **13/13 探针 pass；460/460 case；failures=0、blocked=0、timeout=0、signal=null、start_error=false；EU1–EU9 全“通过”；MPS-33/34/39/40/46/51/54 仅 M4 切片通过；legacy_309_counted=false；build_skipped=false** |
| 构建 | `make -s -j8 BUILD=/var/tmp/lv-mps-m4v-signoff4/lib v111-build v111-cic v111-plugins` rc=0（30.06s；10 kplug + 8 examples） |
| 工作树 | commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，dirty；tree_hash `897efd7422287c78`（lead 第二版冻结树）；未提交 |
| 产物 SHA-256（与 lead 第二版冻结清单逐项一致） | liblvmps_v111.a `88cdd725044feffe12e3b3a37349ba6b982447f390f1d700853254b757c66b9b`；libcic.a `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`；kplug_kernel_auth.so `e8b51e0cecaf9175945a5fbdfd27c5721c6778180f8807b728b08308fd312334`；kplug_constraint.so `91090dfffc21de6319cc145bd1584cc1c06d80f2bd7df8c8fa2132e373cf1030`；kplug_decider_cic.so `5d9850f6264582590eae0e1eb7b862a5383e347a7f8dbaac8c531781d961f69f`；kplug_lifecycle.so `06b6dbf2b76cf2e1940d66ccbd13f2a0def43bf8e4b9fbaa617ea56efaf440ec`；kplug_meta_loader.so `a0fb0d363692236a95a4dd861eb2f6527805a304e1bf168922238827845ce949`；kplug_protocol_system.so `3b51537e4d461f5aff1418b90ec83a2c5aea538dc2af3b6294554b7105bf5965`；kplug_slots_handover.so `57bd7458e15fe12c3ee519e88497cc2b91bfef73dffde79548371ea68a6684bf`；kplug_type_system.so `98abc94a32beda6e18c421086ef95a66ce397cea70a2d2f9fc9e50730d54c321`；kplug_base_checkers.so `c020c2eb9a6ff441f98704deeddbd4250840af1fd2e8c8a0b5e62232f4357a7d`；kplug_base_types.so `5cc2495e8d4407c7953aa471d63a4800de531bf2321ae6c9321d996c8ae2edf8` |
| 环境 | WSL2 Ubuntu 22.04；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；BUILD `/var/tmp/lv-mps-m4v-signoff4`（ext4） |
| 探针/case | P01 50、P02 32、P03 41、P04 20、P05 52、P06 44、P07 31、P08 77、P09 21、P10 22、P11 50、P12 12、P13 8（合计 460） |
| M4 源指纹（辅助，与前一冻结相同） | 18 个 M4 相关源/头文件排序 sha256 汇总 `c20156806c37b2f20c3bc2bad22ff2406ee9a64f0a7bb243f560ca23bf072dbe`（auth_model.c `8ff80961…`、auth_model_bind.c `ab9305ef…`、auth_model_decide.c `0d3b2427…`、modes_service.c `de65c9ae…`、modes_boundary.c `53fd986b…`、binding_codec.c `e7c9f66b…`）；M4 源自 03:12 后零改动，库 SHA 变化来自 M6b/M3/M7 最终构建 |
| 独立复核点 | result.json：probes[] 全 pass、expected==checked、count_formula_ok=true、exit_criteria EU1–EU9 全“通过”、mps_slice 仅 7 项 M4 切片、legacy_309_counted=false、build_skipped=false、target.lib_sha256 与 env.md/产物 SHA 一致；raw/M4-P01..P13.log + build-v111.log 齐全 |

**说明**：本 run 在 lead 第二版正式冻结后以全新 BUILD 重跑；tree_hash、12 项产物 SHA 与其余证据一致。此前 run-06/run-05（tree `fe740343…`、旧库 SHA `973bc310…`）为前一冻结时点的全通过 pre-freeze 强证据，保留于 §4.5。

### 4.5 历史全通过 run（pre-freeze；保留，不作最终判定）

### 4.5 pre-freeze run-05（同树同产物，保留作历史）

| 项 | 值 |
|---|---|
| run | `audit/verification/v111/M4/runs/20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-05/`（env.md、result.json、summary.md、raw/ 14 文件） |
| 命令 | `python3 tests/v111/independent/m4/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m4v-signoff2` |
| 结果 | **13/13 探针 pass；460/460 case；failures=0、blocked=0、timeout=0、signal=null、start_error=false；EU1–EU9 全“通过”；MPS-33/34/39/40/46/51/54 仅 M4 切片通过；legacy_309_counted=false** |
| 构建 | `make -s -j8 BUILD=/var/tmp/lv-mps-m4v-signoff2/lib v111-build v111-cic v111-plugins` rc=0（incremental 7.11s；10 kplug + 8 examples） |
| 工作树 | commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，dirty；tree_hash `fe7403436d15efb7`；未提交 |
| 产物 SHA-256 | liblvmps_v111.a `973bc31004ac0201b2794102c1f46d4edd3bd8ece0dce23d6c543a3a5ad8dc50`；libcic.a `fba3893013a37ddfb33756b2e79f3689bb5624442340dac3f372c644531ac0b0`；kplug_kernel_auth.so `0e16bd9967f845c06eb7cbf7fa052cd34911657fd5ef143c86d4f5ce831b6a05`；kplug_constraint.so `abd63b680b5632b22a5c05c238adfb88260b703c1cf96d451dad94a1d4387994` |
| 环境 | WSL2 Ubuntu 22.04；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；BUILD `/var/tmp/lv-mps-m4v-signoff2`（ext4） |
| 探针/case | P01 50、P02 32、P03 41、P04 20、P05 52、P06 44、P07 31、P08 77、P09 21、P10 22、P11 50、P12 12、P13 8（合计 460） |
| M4 源指纹（辅助） | 18 个 M4 相关源/头文件排序 sha256 汇总 `c20156806c37b2f20c3bc2bad22ff2406ee9a64f0a7bb243f560ca23bf072dbe`（auth_model.c `8ff80961…`、auth_model_bind.c `ab9305ef…`、auth_model_decide.c `0d3b2427…`、modes_service.c `de65c9ae…`、modes_boundary.c `53fd986b…`、binding_codec.c `e7c9f66b…`）；用于与 lead 冻结快照比对 |
| 独立复核点 | result.json：probes[] 全 pass、expected==checked、count_formula_ok=true、exit_criteria EU1–EU9 全“通过”、mps_slice 仅 7 项 M4 切片、legacy_309_counted=false、target.lib_sha256 与 env.md/产物 SHA 一致；raw/M4-P01..P13.log 齐全 |

**说明**：run-05/run-06 属前一冻结时点（tree fe740343、旧库 SHA）；第二版正式冻结后的最终 signoff 为 §4.4 run `…-dirty-897efd74-real-abi-01`。

## 5 验证期间发现与闭环

### 5.1 实现/契约缺陷（本代理独立发现）

| # | 类别 | 现象与最小复现 | 状态 |
|---|---|---|---|
| D-1 | 实现（m4-auth，binding_codec） | `TYPE_BINDING` 的 `lvmps_binding_decode` 无法解出自身 `encode` 的合法记录（2 pins 289B / 1 pin 237B → `E_TYPE_MISMATCH/binding.corrupt`）；AUTH/DISPOSAL/MODE_GRANT 正常，独立 oracle 与 encode 输出逐字节一致。根因：checker_id 借用输入缓冲无 NUL，decode/validate 用 strcmp/strlen。 | **已闭环**：m4-auth 02:14 修复（encode 字节不变）；最终 signoff 中 P05 52/52 通过 |
| D-2 | 实现（m4-auth，auth_model） | `op_grant_get` 中 `latest` 未赋值，导致未撤销有效 grant 的 `grant_get` 也返回 `E_CONSTRAINT_CHANGED/auth.grant_stale`；并残留调试 fprintf。 | **已闭环**：m4-auth 02:24 修复；最终 signoff 中 P03 41/41、P10 22/22、P11 50/50 通过 |
| D-3 | 实现（m4-modes/m4-auth，L0-M4-09） | 移除/替换 DOMAIN_AUTH_PLUGIN 的 AuthBinding 后，`grant_check` 与 `cell_mode` 仍返回 ACTIVE，重绑新 provider 后旧 ModeGrant 仍 ACTIVE（`cell_add` 路径已正确拒绝 `mode.plugin_unsupported`）。 | **已闭环**：m4-modes/m4-auth 03:05–03:12 修复（grant_check/cell_mode 重验当前 AuthBinding；绑定移除/替换/到期使旧 ModeGrant 失效；rebind 不自动复活，须重新授予）；P08 E2 16 case 在最终 signoff 全部通过（P08 77/77） |

### 5.2 验证侧自查修正（非实现证据）

- **M2 类型 CHECK hook**：gate 的 required CHECK 同时包含 `kplug.type_system` 的 fast CHECK hook；M4 gate 探针需先注册最小用户类型+检查器并 `compile_check_view`（`m4_fx_setup_gate_type`），否则 gate 因缺 type view 返回 `E_UNJUDGED/MISSING_COVERAGE`（非 AUTH 失败）。已加 P01/P06/P07/P09/P10。
- **P03 到期/跨 boot**：`decide` 对非零 `query.now` 生效；service-clock 到期用短过期+sleep 验证；跨 boot 发放的 T 在 `task_bind` 即 `E_LEASE_EXPIRED/auth.grant_expired`，探针接受该 fail-closed 路径。
- **P04 未知 OP flags**：`lvmps_auth_op_facts_encode` 在进入 decide 前拒绝未知 flags；探针按 `err != LV_OK` 即失败关闭判定（不误读清零的 out）。
- **P05 解码 checker_id**：`decode` 借用的 `checker_id` 非 NUL 终止，独立断言改用 `strncmp(..., len)`；另按契约允许 `record_version` 错误映射 `binding.version`、`flags/reserved` 参数错误映射 `E_INTERNAL/binding.args`、内核组件缺 material 映射 `binding.authority`。
- **P08 受限父结构**：受限父下独立授予要求 grantor≠直接父 Cell；用中间受限 Cell + 根授权构造，并补 L0-M4-09 E2 段（独立根 r9 避免与其他段串扰）。
- **P08 服务时钟**：`cell_add` 的到期判定用服务时钟；过期 cell_add 反例改为短过期后 sleep 复测。
- **P10**：T 授权撤销（AUTH 层）与 ModeGrant 撤销（模式层）独立：分别验证；非受限 actor 的 B.mode=UNRESTRICTED，受限模式目标请求因 B.mode 不符失败关闭；非受限 actor 无 allow view（constraint 豁免）且无 B 时 AUTH_MISSING；重绑定/新 cell 按 CELL/DOMAIN 绑定分开。
- **P11**：STOP 后独立 grant 记录保留但不可用（`grant_get` 可为 stale 或 OK，`grant_list` 必含）；DESTROYED 用未 STOP 过的新 Cell 验证 `grant_get -> LV_OK` 且 B 丢弃；SAME_GENERATION/REAUTH 用独立根避免父停止污染后续用例。
- **运行器**：增加 Python embed 链接参数（whole-archive 含 M7 bridge）；`git_info` 超时提高并在失败时报错（避免把超时当 clean 树，首次 run 曾出现 tree=e3b0 空哈希）；`--skip-build` 仅用于诊断并记录 `build_skipped`，不作为 signoff。

## 6 未覆盖与不能外推（计划口径）

- 不关闭 MPS-33/34/39/40/46/51/54 整项或 G3/G4/G5 门；M4 只验证授权/模式/绑定切片的真实 ABI 行为。
- M6b 持久化/恢复编排/崩溃/断电/存储降级/降级声明；M6a 效果结算/outbox/响应期限执行；M6c 内核更新/自举；M7 用户插件语言/桥/信任放置；M8 跨进程/隔离/信任锚/性能/fast 分配与系统调用插桩。
- M3 完整生命周期/交接/retire guard/user plugin loader 未落盘时，真实卸载保护、真实 user plugin 解析、父停止/移交编排登记 blocked/uncovered；M4 只以公开 ABI 可观察面验证消费语义，不冒充 M3 证据。
- MPS-34 五维所有权记录、转移双确认、未决义务结清归 M3/M5/M6b；M4 仅授权连续性切片。
- 模式≠信任只验证可观察非蕴含（无 trust 字段/API、非受限不产生自动权限）；不可信原生隔离归 M8。
- 旧 309/旧 expected/实现预期表不计入；planning run 不计验收。

## 7 复跑

```sh
# 仅规划/静态自检（非验收）
python3 tests/v111/independent/m4/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m4v-plan
# 真实 ABI（lead 冻结快照；本次 signoff 使用 BUILD=/var/tmp/lv-mps-m4v-signoff4）
make -j8 BUILD=/var/tmp/lv-mps-m4v-signoff4/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m4/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m4v-signoff4
```