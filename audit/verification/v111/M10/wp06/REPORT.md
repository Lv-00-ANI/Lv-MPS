# WP-06 独立验证报告（final6 正式 signoff）

| 项 | 内容 |
|---|---|
| 任务 / 验证方 | task-95 / m10-wp06-verifier（独立验证侧，非实现方） |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | **WP-06 独立 signoff：通过（248/248）**；不关闭 MPS-52 整项或任何 G 门 |
| 冻结清单 | `audit/verification/v111/M10/freeze-sha-final6.txt`（SHA-256 `35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e`，25 项） |
| 正式 run-id | `20261220-final6-wp06v-signoff-01` |
| 全新 BUILD | `/var/tmp/lv-mps-m10-wp06v-signoff-final6`（运行前不存在；构建产物 25 项） |
| 证据 | `runs/20261220-final6-wp06v-signoff-01/{env.md,result.json,summary.md,raw/*.log}` |
| 破坏性动作 | 无；未改实现/公共头/Makefile/旧树/`external/`/D13；未提交/推送 |

## 1 结论

在 lead 最终冻结 final6 的同一源码树上，以全新 BUILD、新 run-id 运行独立探针
P01–P04：**248/248 checks 通过，0 fail，0 blocked**；`result.json.overall_pass=true`，
`build_rc=0`、`compile_rc=0`、`notes=[]`。

冻结校验 `freeze.all_ok=true`：清单 25 项（`liblvmps_v111.a`、`libcic.a`、23 个
kplug `.so`）**全部**满足双重比对——冻结路径文件 SHA-256 = 清单值，本次全新 BUILD
产物 SHA-256 = 清单值。关键值：

- `liblvmps_v111.a`：`85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`
- `libcic.a`：`360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`
- 23 kplug 与冻结清单逐项一致；完整 25 项散列见 `summary.md` 与 `result.json.artifacts`。

环境：WSL2 Ubuntu（Linux 6.18.33.2-microsoft-standard-WSL2 x86_64，glibc 2.35），
GCC 11.4.0，CPython 3.10.12，git HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`
（工作区 tracked-dirty=True：M10 未提交改动；本验证以冻结 SHA 而不是 git 干净作为
产物证据）。输入文件 19 项 SHA 见 `env.md`。

## 2 各探针结果

| 探针 | 内容 | expected | checked | passes | failures | blocked | 退出码 |
|---|---|---:|---:|---:|---:|---:|---:|
| M10-WP06-P01 | gate-origin observer 公共 ABI 主探针 | 143 | 143 | 143 | 0 | 0 | 0 |
| M10-WP06-P02 | 真实 bridge/容量预留/独立 ops 注入 | 77 | 77 | 77 | 0 | 0 | 0 |
| M10-WP06-P03 | 成功热路径 wrap 差分 | 13 | 13 | 13 | 0 | 0 | 0 |
| M10-WP06-P04 | 公共头/导出符号静态面 | 15 | 15 | 15 | 0 | 0 | 0 |
| **合计** | | **248** | **248** | **248** | **0** | **0** | |

runner 对每个探针校验：进程 rc=0、summary 存在、verdict=pass、failures=blocked=0、
expected==checked、checked==passes+failures+blocked、cases 数==expected、每条 case
status=pass。任何一项不符即判 fail（本次无）。原始日志：`raw/M10-WP06-P0{1,2,3,4}.log`；
构建/编译日志：`raw/build.log`、`raw/build-probes.log`。

### 2.1 P01 关键证据（gate-origin 全字段 observer / 回退）

- 创建与不可变：非法 api_version/struct_size/observe=NULL 均 `LV_E_INTERNAL`、`*out=NULL`、
  arena 零增长；create 后改写调用方 observer 副本（含 observe=NULL/ctx=NULL）不抑制
  投递；首次 admission 前注册的用户 hook 不能替换/抑制 observer；NULL observer 合法。
- 拒绝全字段（CHECK/AUTH/DISPOSAL 决定 hook）：err/reason/location 保持原值；
  phase=BLOCKED、effect_state=NO、default=actual=BLOCK、fallback_used=0、flags=0、
  fault_id=related_fault_id=0；mode/subject/domain/execution_generation/op/commit_ref
  与请求一致；task=0；可选 refs 全 0；evidence 有界拷贝、digest=FNV、指针非借用；
  决定 hook 的 id_hash/version/path_class/gate-hook-API 正确；component_id_hash=
  FNV(out_diag.component)、version 一致；detail 与 out_diag.location 一致且 detail_hash
  正确；affected_inflight 在另一在途 op 存在时为 1；observer 内采样 stats.rejected=1。
- L0-M10-02 类别：缺 checker→CHECK_REJECT + reason CHECKER_UNAVAILABLE + detail；
  缺 auth→AUTH_DENY + AUTH_MISSING；缺 disposal→DISPOSAL_PLUGIN_FAILED +
  DISPOSAL_UNAVAILABLE；均 default=actual=BLOCK、无 hook 身份/证据；mode 违规→
  MODE_VIOLATION；结构非法 mode 归一 RESTRICTED；版本不匹配 reason= VERSION_MISMATCH；
  这些分类与冻结默认表兼容。
- UNKNOWN：phase=UNKNOWN、reason=UNKNOWN_OUTCOME、category=EFFECT_UNKNOWN、
  effect_state=UNKNOWN、default=actual=PENDING、fallback=0；commit_ref=ticket_id、
  op/mode/actor/domain/execution_generation 正确；observed occurred_at 在 finish
  前后单调钟区间内；evidence 拷贝/摘要；detail 与 diag.location 一致；结算后
  in_flight 已扣减（observer 内 stats.finished=1/in_flight=0），有另一在途时
  affected_inflight=1；同 ticket 同 report 幂等不再调 observer，不同 report 报
  FINISH_CONFLICT 不调 observer；连续事件均为新鲜事实。
- 回退：NULL observer 与 observer 返回非 OK 均写最小记录，记录 flags 含
  MINIMAL_PROJECTION(bit3) 且无高位保留位、phase/reason/mode/subject/op/commit_ref
  正确，diag 含 FALLBACK_USED 不含 FAULT_UNRECORDED，原 err/reason/location 不变；
  stats.minimal_fallbacks++，非 NULL 返回错时 observer_failures++；observer 恢复后
  下一事件全字段且不追加最小记录；UNKNOWN 回退写 UNKNOWN 最小记录。
- 最小日志满：诊断同时含 FALLBACK_USED|FAULT_UNRECORDED，fault_emit_failures++、
  fault_minimal_emit_failures++、minimal_fallbacks 不增，既有最小记录 memcmp 不变；
  UNKNOWN finish 仍返回 LV_OK；NULL observer 同样覆盖。
- 恶意 observer：改写 fact、伪造 out_diag 成功字段、返回 LV_OK 或错误都不改变
  gate 返回码/diag.component/location/flags/detail；下一次事实不被污染；错误返回
  时仍写最小回退。
- 锁外并发：observer 回调内阻塞等待，另一线程在同一 gate 完成 admit+finish 并置位；
  回调内看到 `other_done_at_observe=1`、无超时；拒绝与 UNKNOWN 两路径均覆盖。

### 2.2 P02 关键证据（真实 bridge / 容量 / 注入）

- 独立公共 ops 注入（不借桥）：自定义 observer 内调用
  `lvmps_faults_ops_v1()->emit`；max_facts=1 时第 1 次拒绝全字段入库、无最小记录，
  第 2 次 emit `LV_E_ARENA_FULL/FAULT_LOG_FULL` → gate 显式最小回退（FALLBACK_USED，
  observer_failures/minimal_fallbacks++，服务事实数仍 1）。
- 真实 `lvmps_gate_fault_bridge_open(ops,cfg,R=2)`：`reserved_facts=2`、
  `reserved_audits=4`；max_facts=4/max_audits=8 时普通 emit 只能写入 2 条（4 审计），
  第 3 条普通 emit 拒 `LV_E_ARENA_FULL/FAULT_LOG_FULL/fault.capacity`；普通
  append_audit 拒 `LV_E_ARENA_FULL/CAPACITY/fault.capacity`；gate 经
  `lvmps_gate_fault_bridge_inject` 仍用预留槽成功写入 2 条全字段事实（fault_id 非 0、
  flags 无 MINIMAL_PROJECTION、report=UNRECORDED/required=AT1、DETECTED+
  REPORT_UNRECORDED 审计 sequence 1/2、report_status persisted=0）；第 3 次 gate
  拒绝 emit 满 → bridge observe_failures=1、gate observer_failures=1、显式最小回退，
  服务事实/审计数不变。`ingest_minimal` 空日志 ingested=0；回退后 import 不覆盖
  既有全字段事实。
- 窄预算：max_facts=1/max_audits=2/R=1 时普通 emit 被事实预留直接拒绝，gate 仍可
  用 1 事实+2 审计成功一次，第二次回退；max_facts=4/max_audits=2/R=1 时普通 emit
  被审计预留拒绝（CAPACITY），gate 第一次成功（1 事实+2 审计），第二次因审计容量
  失败并回退。
- 失败关闭：超预留 facts/audits → `LV_E_ARENA_FULL/CAPACITY/fault.capacity` 且
  `*out_faults=NULL`/bridge 清零；`reserved_audits<reserved_facts` → `LV_E_INTERNAL/
  fault.args`；已写 fact 后 reserve/ `bridge_init` → `LV_E_NOT_READY/NOT_READY/
  fault.not_ready` 且计数不变；非内置 ops 带预留 → `LV_E_INTERNAL/INTERNAL/fault.args`；
  非内置 ops 零预留允许并原样转发/计失败；NULL fact/bridge/ops 失败关闭。
- 成功热路径经桥无观察者调用、无事实写入；随后 UNKNOWN 与模式违规拒绝经桥均
  持久化为完整全字段事实。

### 2.3 P03 关键证据（成功热路径零额外成本）

N=128 次成功 admit+finish 在无 observer 与有 observer 两个 gate 上差分：

- observer 调用 0 次；两个 gate 均 admitted=128/finished=128/rejected=0；有 observer
  gate 的 full_emits/minimal_fallbacks/observer_failures/minimal_emit_failures/
  emit_failures 全 0；最小日志计数 0。
- `clock_gettime`：observer 128 vs plain 128（仅既有每 op admit 提交取钟，observer
  无额外取钟）；`pthread_mutex_lock/unlock`：0/0 vs 0/0；`malloc/calloc/realloc/free`
  合计 0 vs 0；arena 增长 0 vs 0；成功路径绝对 alloc=0、lock=0、clock=128（N=128）。
  `--wrap` 拦截仅在计量窗口内计数。

### 2.4 P04 静态面

公共头冻结常量/结构/字段检查全过：observer API=1、MINIMAL_PROJECTION=1<<3、
FALLBACK_USED=1<<2、RESERVED_MASK=~15u、`lv_fault_observer` 形态、
`lv_gate_config.fault_observer` 尾部追加、`lv_gate_stats` 四计数；公共头与
`liblvmps_v111.a` 导出符号无 observer set/remove/delete/clear/suppress 或 fault
delete/clear/suppress/allow/exempt API；observer 不在 hook kind 枚举；bridge 不在
公共头；探针源码 ASCII。仅验证声明/符号面，不替代运行时探针。

## 3 预检与缺陷记录

- final6 冻结前 dirty 预检（`/var/tmp/lv-mps-m10-wp06v-pre`）只用于调试探针，
  不计 signoff。期间暴露的失败均为探针草稿自身缺陷（非法 observer 配置未接线、
  hook ctx 生命周期/注册时点、F3 未切回 LEGAL、并发等待条件、P02 op 对照取错、
  stats 详情求值顺序、F3 finished 预期误写），已修正并全量复跑；**未发现已确认的
  实现缺陷，无实现方缺陷项**。
- 预检期间一次整文件读取/重写截断了 P01 尾部（工具输出长度上限所致），已按原
  探针设计恢复；最终 signoff 的 P01 源文件 SHA 与运行结果均已记录，143 项全通过。
- 正式 run 唯一：`20261220-final6-wp06v-signoff-01`（无失败/中止的正式 run 目录）。
  正式 run 启动后曾短暂等待全局 build lock（约 50s），随后完成全新构建，不改变证据。

## 4 合同解释与残余（不阻塞本次通过）

- **V-WP06-01（L0 澄清建议，非阻塞）**：`gate.h` 正文 "Observer failure/unavailability"
  段同时列出 `fault_minimal_fallbacks++` 与 `fault_observer_failures++`，而
  `lv_gate_stats.fault_observer_failures` 字段注释为 "observer returned non-LV_OK"。
  实现与独立 oracle 采用更具体的字段注释：NULL observer 走显式最小回退
  （`minimal_fallbacks++`、diag FALLBACK_USED），`observer_failures` 仅对非 NULL
  observer 返回非 LV_OK 递增。P01 F4/F5/F6 已按此判定并通过。建议 lead 记 L0 澄清；
  本验证不修改冻结头/实现。
- **R-WP06-02（残余设计限制）**：M0 最小日志的 fault_id 与 M6a 服务 fault_id 各自
  从 1 起编号，`ingest_minimal` 按 fault_id 幂等，因而可能与既有全字段事实撞号而
  跳过最小回退记录（"不覆盖既有全字段事实"成立，见 P02）。后续跨源对账/id 命名
  空间需另行设计，不影响 C1 本次判定。
- P02 为驱动真实内部 host 适配器 `gate_fault_bridge.h` 而包含内部头；该头不是
  公共 ABI，本验证不宣称其为公共观察面。其余探针仅使用公共头。
- 未覆盖/边界：真实用户 `.so` 处置插件联调（WP-16）；断电/崩溃/跨 boot 耐久与
  occurred_wall（U3/存储 WP）；U9 性能预算/目标硬件（P03 仅给差分与计数，不宣称
  预算通过）；M6a 全量报告/flush 语义（既有 M6a 独立证据，不作为本次新证据）；
  MPS-52 其他证据项与整项/MPS-50/44/49/16 的关闭均不在本 WP 范围。

## 5 判定

**WP-06V（task-95）在 final6 冻结树 + 全新 BUILD + 25 项 SHA 全匹配下正式 signoff
通过：248/248，0 failure，0 blocked。** 该结论仅覆盖 C1 gate-origin 全字段 fault
observer 与 WP-06 探针所断言的范围；不关闭 MPS-52 整项，不关闭任何 G 门，不宣称
生产可用，不替代 lead 的最终审核/提交/用户批准。
