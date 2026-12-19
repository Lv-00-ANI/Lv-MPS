# M7 Python 桥与跨语言——独立验证报告（M7.V / task-51）

| 项 | 内容 |
|---|---|
| 报告人 | m7-verifier（独立验证子代理，与 m7-bridge / m0-contract 构建 lane 分离） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M7 切片：CPython 唯一解释器生命周期（init/finalize 调用点、多会话、属主）、GIL/引用/异常/清理、桥值与完整 48B 句柄身份、写回不足 required/零写入/EFFECT_UNKNOWN、模式违规、C↔Python 调用与桥级交接/异常/失败零未记录效果/不静默丢弃、用户插件（业务/checker/auth/disposal）慢路径与失败关闭、strict-hot 拒绝时 Python 调用=0、init 失败仍 fini、fini 重试、在途 unload E_DRAINING、fork 崩溃隔离；MPS-13/17/29 的 M7 切片 |
| 权威 | 用户指示 > D13 v1.11（§11/§14/§17、附录 C）> P-013（D3/D6/D7/D9）> T5（MPS-13/17/29）> 架构报告 §12/§14/§18 > 冻结公共头 > M7 契约（`src/v111/kernel/bridge/README.md`、`src/v111/internal/bridge/bridge_service.h`）> M7 报告 `audit/implementation/v111-m7-bridge-report.md` |
| 写区 | 仅 `audit/verification/v111/M7/**`、`tests/v111/independent/m7v/**`；未改实现/公共头/Makefile/scripts/harness/旧树/external/D13；未提交 |
| 证据边界 | M7 切片只补充 MPS-13/17/29 的 M7 证据，不关闭任何 MPS 整项或 G6/G7/G3 门；旧 309/旧 expected/实现预期表/m7-bridge 自建 `tests/v111/independent/m7/**` 不计入；planning run 不是验收证据 |

## 1 当前状态

**M7 独立验收（M7.V）在声明范围内通过（M7 slice；signoff run 见 §4.3），待 lead 最终签收。** 正式 signoff run 以 **`audit/verification/v111/M7/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/`** 为准：11/11 探针 pass、**363/363 case**、EU1–EU10 全通过、无 fail/error/blocked/timeout/signal/start_error；`legacy_309_counted=false`、`m7_bridge_self_independent_reused=false`、`build_skipped=false`。冻结 lib SHA 与 lead 冻结清单逐项匹配（`88cdd725…`）；tree_hash `897efd7422287c78` 在 run 后复核不变。

- **范围**：M7 切片只补充 MPS-13/17/29 的 M7 证据，**不关闭任何 MPS 整项或 G6/G7/G3 门**；不宣称生产可用/全量完成。
- **缺陷闭环**：D-M7-01/02（真实缺陷）与 D-M7-03/04/05（统计/文档观察）均已由 m7-bridge（task-52）修复/补齐；signoff run 中 P04 66/66（`Handle` 构造被拒，bits=79）、P07 57/57（`dependency_count=1`、failures=23）、P05 23/23（`writeback_short=3`）；详见 §5。
- **冻结口径**：run 在 lead 冻结通知后启动，全新 BUILD `/var/tmp/lv-mps-m7v-signoff`；lib/cic/kplug SHA 与 lead 清单逐项一致（kplug 为 run 后同 BUILD 构建的辅助核对，探针不依赖 kplug；见 §4.3）。未提交。

## 2 交付物

| 交付物 | 路径 |
|---|---|
| 验收计划 | `audit/verification/v111/M7/acceptance-plan.md` |
| 独立 oracle O1–O10 | `audit/verification/v111/M7/oracle/` |
| 证据模板 | `audit/verification/v111/M7/evidence-template.md` |
| 独立探针/夹具/运行器 | `tests/v111/independent/m7v/`（`probes/` 9 个 C 探针、`fixtures/` 探针自建 Python/C 夹具、`scripts/` 运行器/静态面/自检、`config/probes.conf`） |
| 诊断 run | `audit/verification/v111/M7/runs/`（planning-02、real-abi-01/02；append-only） |
| 正式 signoff run | 待修复与冻结后产生 |
| 本报告 | `report.md` |

## 3 方法与独立性

- **真实 ABI + 真实 CPython**：C 探针只 include 冻结公共头 `include/lvmps/**`、M7 文档化服务面 `internal/bridge/bridge_service.h`、探针本地头与标准/CPython 头；链接真实 `liblvmps_v111.a + libcic.a`（whole-archive + `-rdynamic` + CPython embed）。不 include 其它 `src/v111/internal/**`，不读实现内部状态表、实现测试断言、旧 expected 或 m7-bridge 自建 independent。
- **探针自建夹具**：`fixtures/m7v_py_*.py`（raw calls、业务、checker/auth/disposal、fast 声明负例）与 `fixtures/m7v_c_business.c`（公开 user plugin ABI 的 C 直接插件）；测试旋钮/trace 仅为注入与观察，不是权限或信任来源。
- **异源 oracle**：O1–O10 由 D13/T5/P-013/架构报告/冻结头/M7 契约独立推导；值编码与 48B 句柄线格式由探针本地独立实现并逐字节对照；句柄有效性规则独立按 abi.h 实现；不依赖实现编码/测试预期。
- **失败关闭口径**：拒绝必须同时满足精确返回码/具名 reason、预期 Python trace（拒绝前=0）、零部分输出（canary 保持）、状态/句柄账符合；允许须有阳性对照。超时/信号/启动/编译失败不算成功拒绝。
- **非验收 run**：planning（P10/P11）与 `--skip-build` 诊断 run 不计签收。

## 4 证据

### 4.1 Planning 自检 run（非验收）

| run | 结果 |
|---|---|
| `runs/20261219-e1f1a39dc7b5-dirty-2d0c3efd-planning-02` | M7-P10 **15/15**（静态面/独立性/唯一解释器/FAST/公共头/SLOW/范围诚实）；M7-P11 **24/24**（运行器/计数/负例四条件/假 pass 后置校验/run 只增）；EU1–EU8 “未执行（非验收）” |

### 4.2 诊断 run（pre-freeze；非签收）

| run | 结果 | 说明 |
|---|---|---|
| `runs/…-real-abi-01` | P01/P03/P04/P05/P06/P07/P08/P09 fail；P02/P10/P11 pass | 首轮对拍：多数为探针预期/夹具问题（模块缓存、C 恒等桥 entry、session owner 语义、写回计数等），已逐项修正 |
| `runs/…-real-abi-02` | P01/P02/P03/P08/P09/P10/P11 pass；P04 64/2、P05 20/3、P06 41/1、P07 56/1 | P04 2 项=D-M7-01；P07 1 项=D-M7-02；P05/P06 修复后单跑 23/23、42/42 |
| `runs/…-real-abi-03` | P01–P11 全 pass（363/363） | m7-bridge 修复后首轮诊断（BUILD `/var/tmp/lv-mps-m7v`；plugin 05:10 最后微调前） |
| `runs/…-real-abi-04` | **P01–P11 全 pass（363/363）**；lib SHA `072dc76d6ceae4f9b7a1dffa49646e3e6afa046aa0f3fc99f104165c117125b7`；tree `2d0c3efde67dcb8d` | **pre-signoff**：全新 BUILD `/var/tmp/lv-mps-m7v-pre`；D-M7-01..05 修复后回归；非冻结快照，不作为最终签收 |

### 4.3 正式 signoff run（冻结树；判定权威）

| 项 | 值 |
|---|---|
| run | `audit/verification/v111/M7/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/`（`env.md`、`result.json`、`summary.md`、`raw/` 14 文件：11 探针日志 + build-v111.log + build-c-fixture.log + kplug-sha256.log） |
| 命令 | `python3 tests/v111/independent/m7v/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m7v-signoff` |
| 结果 | **11/11 探针 pass；363/363 case；failures=0、blocked=0、timeout=0、signal=null、start_error=false；EU1–EU10 全“通过”；MPS-13/17/29 仅 M7 切片通过；legacy_309_counted=false；m7_bridge_self_independent_reused=false；build_skipped=false** |
| 构建 | `make -s -j8 BUILD=/var/tmp/lv-mps-m7v-signoff/lib v111-build v111-cic` rc=0（32.53s）；C 夹具 `m7v_c_business.so` rc=0 |
| 工作树 | commit `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，dirty；tree_hash `897efd7422287c78`（run 后 WSL `git_info` 复核不变）；未提交 |
| 产物 SHA-256（与 lead 冻结清单逐项一致） | `liblvmps_v111.a=88cdd725044feffe12e3b3a37349ba6b982447f390f1d700853254b757c66b9b`；`libcic.a=360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`；kplug（run 后同 BUILD 辅助构建，探针不依赖）：kernel_auth `e8b51e0c…`、constraint `91090dff…`、decider_cic `5d9850f6…`、lifecycle `06b6dbf2…`、meta_loader `a0fb0d36…`、protocol_system `3b51537e…`、slots_handover `57bd7458…`、type_system `98abc94a…`、base_checkers `c020c2eb…`、base_types `5cc2495e…`（完整见 `raw/kplug-sha256.log`）；C 夹具 `3772788b4c9ef377bc7f46d38341eead8824f778b7ead1c67656117b5e8237d3` |
| 探针/case | P01 32、P02 17、P03 30、P04 66、P05 23、P06 42、P07 57、P08 33、P09 24、P10 15、P11 24（合计 363）；每探针 `count_formula_ok=true`、`expected==checked` |
| 环境 | WSL2 Ubuntu 22.04；GCC 11.4.0；GNU Make 4.3；CPython 3.10.12；git 2.34.1；BUILD `/var/tmp/lv-mps-m7v-signoff`（ext4） |
| 独立复核点 | result.json：`probes[]` 全 pass、expected==checked、count_formula_ok=true、exit_criteria 全“通过”、mps_slice 仅 3 项 M7 切片、legacy_309_counted=false、build_skipped=false、target.lib_sha256 与 env.md/lead 冻结 SHA 一致；`raw/` 齐全；D-M7-01 反例（P04 Handle 构造拒绝）与 D-M7-02 反例（P07 dependency_count=1）在 signoff run 中通过 |

**说明**：run-04（pre-signoff，tree `2d0c3efd`、lib `072dc76d…`）为冻结前全新 BUILD 的强证据；signoff 为 lead 冻结通知后的最终 run。两者均只增不改。

## 5 验证期间发现与闭环

### 5.1 实现/契约缺陷（本代理独立发现）

| # | 类别 | 现象与最小复现 | 状态 |
|---|---|---|---|
| D-M7-01 | 实现（M7 桥，Handle 类型） | `lv_mps.Handle()` 可从 Python 构造：`PyType_FromSpec` 未设 `Py_tp_new`，继承 `object.__new__`，返回全零身份对象；违反 README/report “不可从 Python 构造”。零身份不能伪造有效句柄（入站校验拒绝），但契约违背。P04 证据 bits=206/254（bit128=constructed）。源：`bridge_python.c:201-211`。 | **已闭环**：task-52 增加拒绝型 `bridge_py_handle_new`（TypeError）；signoff run P04 66/66、bits=79 通过 |
| D-M7-02 | 实现（M7 角色适配，checker） | Python checker 声明的 dependencies 在 ops 中丢失：`memset(&p->checker_ops,0)` 后用被清零的 `dependency_count` 决定 dependencies，且从不写回解析计数；ops 恒为 count=0/NULL，类型系统无法做依赖闭合/根校验。P07 证据：`dependency_count=0 dependencies=(nil)`。源：`bridge_python_roles.c:642-649`。 | **已闭环**：task-52 新增 `checker_dep_count` 并写回；signoff run P07 57/57、dependency_count=1 通过 |
| D-M7-03 | 观察（统计） | 会话 `stats.failures` 只读不写，raw/plugin/role 失败后恒为 0（`bridge_core.c:1000`，全桥无递增点）。 | **已闭环**：task-52 增加 `bridge_session_note_failure` 并在失败外层计数；signoff run 观测 P03 failures>=30、P07 failures=23；探针已加断言 |
| D-M7-04 | 观察（统计） | 插件适配写回不足不递增 session `stat_writeback_short`（`bridge_python_plugin.c:1811-1825`）；raw invoke/C 恒等桥递增。 | **已闭环**：task-52 在插件短写回分支递增；signoff run P05 short=3；探针断言 short>=3 |
| D-M7-05 | 文档（契约） | C 恒等桥 entry 名仅实现常量 `"identity"`/`"c"`（`bridge_core.c:29-30`），未写入公共头/`bridge_service.h`/README；探针对齐实现事实并报告缺口。 | **已闭环**：task-52 在 `bridge_service.h` 与 README §2/§4 明确 entry="identity"（别名 "c"）；探针使用 "identity" |

### 5.2 验证侧自查修正（非实现证据）

- **raw invoke 模块缓存**：以文件路径为 entry 时每次执行新模块，模块级状态（Handle 暂存、哨兵）不保留；改为模块名 entry（`call:m7v_py_calls:…`）后句柄暂存/重放与引用计数对照有效。P03 引用计数、P04 stash/handle_probe 因此修正。
- **C 恒等桥 entry 名**：实现只接受 `"identity"`/`"c"`；探针已对齐，并作为 D-M7-05 报告。
- **属主语义**：仅最后一个拥有会话 finalize 受属主线程限制；非最后会话任意线程 detach 只减会话计数不 finalize（README 语义）。P01 按此修正：sessions=2 时 worker fini s1=OK；sessions=1 时 worker fini s2=E_OWNER_MISMATCH 且 ACTIVE 可调用。
- **会话在途语义**：插件适配调用不计入 session `inflight`（按 active_plugins 拒绝 detach → E_NOT_READY）；raw invoke 在途 → E_DRAINING。P08 分别断言，不混用。
- **写回 canary**：先记录短写回 canary 再复用输出缓冲；C 输出缓冲按 required 9 字节扩容；`writeback_short` 统计按 raw/C 路径实况断言（见 D-M7-04）。
- **交接 stage 语义**：`stage` 为最后完成阶段（import 失败=4、export 失败=3、retire 失败=7、成功=8）；O5/P06 已对齐。
- **P09 统计累积**：A5 复用 A4 的 gate 时 callbacks 累计；改为比较增量 `cb_before`。

## 6 MPS 切片与不能外推（计划口径）

- 不关闭 MPS-13/17/29 整项或 G6/G7/G3 门；M7 只验证 Python 桥与 C↔Python 桥级交接切片。
- 不含 M3 槽位/服务代/生命周期、M4 auth host、M6a 处置 host/效果结算/outbox、M6b 持久化/恢复、M6c 内核更新、M8 不可信 Python 隔离/性能分位/插桩；角色探针只验证适配 ops + 真实 gate 拒绝路径，不冒充各 host 端到端准入。
- 桥不持句柄表：不验证句柄语义有效性（存在/代际/所有者/派生）；只验证结构、本次调用身份账、模式标签。
- 超时/步数预算为协作式 trace：不抢占阻塞在 C 扩展/系统调用/死循环中的线程；U9 未声明，MPS-17 只作切片观测、不判通过。
- 同进程 CPython 崩溃/信号不可恢复；P09-B 仅证明进程边界隔离；不可信隔离归 M8。
- 借入解释器只验证宿主解释器与宿主 `lv_mps` 冲突失败关闭；任意第三方扩展 finalize 后重建不保证。
- Python 证据仅 FNV digest（data=NULL,len=0），不验证完整证据字节传输。
- 旧 309/旧 expected/实现方预期表/m7-bridge 自建独立探针不计入；planning run 不计验收。

## 7 复跑

```sh
# 规划/静态自检（非验收）
python3 tests/v111/independent/m7v/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m7v-plan
# 真实 ABI（修复落盘 + lead 冻结快照后，新 run-id）
make -s -j8 BUILD=/var/tmp/lv-mps-m7v/lib v111-build v111-cic
python3 tests/v111/independent/m7v/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m7v
```
