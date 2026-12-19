# M6a 独立验证验收计划（M6a.V / task-63）

| 项 | 内容 |
|---|---|
| 验证代理 | m6a-verifier（独立于 m6a-contract / m6a-effects / m6a-outbox 实现 lane） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M6a 切片：效果域/贡献记录/处置模板与逐操作记录/影子校验/逆与补偿/共享写与独立性；处置宿主（绑定/提供者/重试/期限/回退/审计）；outbox 九态与外发语义；完整故障 v2/默认动作表/append-only/报告与 flush/最小投影。对应 T5 MPS-07/08/15/38/52/53/54 的 M6a 切片。 |
| 状态 | **正式 real-abi signoff 通过（M6a 切片，2026-12-19）**：run `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01`（lead 冻结 VM1/lead-final3；tree_hash 957223e4ae8e1c79；全新 BUILD `/var/tmp/lv-mps-m6av-final3`）：242/242 checks pass（P01–P05 209 + P06 20 + P07 13），exit_criteria=true；15 项制品 SHA-256 与 lead 冻结值逐项一致。不关闭任何 MPS 整项/G 门。 |
| 权威 | 用户当前指示；D13 v1.11 §8.3–8.7、§9.5、§10.2–10.6、§12.3–12.5、§20.4–20.5；P-013 D3/D6/D7/D8；T5 MPS-07/08/15/38/52/53/54；冻结公共头 `kernel/{effect,outbox,disposal,fault}.h`、`plugin/{disposal,checker,auth}.h`、`kernel/{binding,recovery,store,gate}.h`；M6a 契约评审/裁定（D-3/D-4/D-5/D-6/D-7/D-12）与 lead 裁定 L0-M6a-01。 |
| 写区 | `audit/verification/v111/M6a/**`、`tests/v111/independent/m6a/**`；不改实现/公共头/Makefile/旧树/external/D13；不提交。 |
| 独立性 | 探针只 include `include/lvmps/**` 公共头与探针本地头；不 include `src/v111/internal/**`、实现测试或旧 `tests/negative/expected.json`；不读实现预期表/旧 309 结果。oracle 由冻结头契约文字、D13/T5 与独立转写（默认动作表、FNV-1a 64、影子模型）推导。 |

## 1 判定语汇与失败分类

- 正例通过：返回 `LV_OK` 且公开可观察结果（记录字段、状态、代数、持久标志、回调计数/观察、审计/事实、导出项）满足 oracle。
- 负例通过：必须同时满足（a）返回非 `LV_OK` 且 status 精确等于 oracle 期望的 `lv_err`；（b）reason 精确等于冻结头错误映射给出者；（c）`diag.detail` 精确等于稳定 token；（d）零副作用（状态/代数/记录数/回调次数/已有事实未变）；（e）非超时/信号/启动失败/编译失败。头内明确列出等价映射或经 lead 裁定的歧义在 oracle 中登记并精确取其一或列出允许集合（见各 Oracle §歧义）。
- 阻断（blocked）：ops 符号缺失/服务未就绪/探针二进制缺失（编译失败不得算拒绝通过）；blocked 永不等于 pass。
- 失败：oracle 不符、错误码/原因不符、副作用残留、计数公式不平、零判据、空检查、假通过（unknown 当完成、SENT 未先行、回退未记录、最小投影冒充全字段等）。
- 运行器后置校验：`expected>0`、`checked>0`、`checked==passes+failures`、`expected==checked+blocked`、无超时/信号/启动错误；否则强制 fail。
- 独立静态核对（P06）：探针只引用公共头/本地头；不出现实现内部路径/旧证据/网络；注册表/文档/oracle 覆盖全部要求 MPS；ABI 无 allow/delete 作用面；runner 不删除证据、不运行实现测试。

## 2 验收单元（EU）与探针

| EU | 内容 | 探针 |
|---|---|---|
| EU1 效果模板/域/begin/稳定 ID | 模板注册不可变（同 id+version 同内容幂等、异内容冲突、边界/可逆性/入口一致性）；域创建 OPEN/空；begin 持久化后发放稳定 contribution/record id，record_generation=1，贡献/逐操作记录字段完整（target/op/exec gen/读写集/dedup/entry 身份/responsible/baseline/compensation）；同 op 同内容幂等同 id、同 op 异内容冲突零 id；idempotency scope 越界/缺 baseline 拒绝；dispose 仅登记后允许 | P01 |
| EU2 影子九步/apply/逆补偿 | 影子失败（真实写非零/试验逆不可调用/基线不等/未声明区变化/代前影子）=> passed=0、shadow_ref=0、状态/代数不变、零真实状态；通过影子 => 必需 steps、real_writes=0、贡献 SHADOW_PASSED 且记录 SHADOW_VALIDATED、代数+1；apply 未 shadow/wrong shadow 拒绝；PERFORMED+VERIFIED→APPLIED；重复同 outcome 幂等、异 outcome state_conflict；dispose 错责任人拒绝零调用；正确逆调用→UNDONE/DISPOSED；回调内重入读取成功（锁外）；重复逆→ALREADY_DONE 不二次执行；界外模板无影子要求、补偿→COMPENSATED；共享写/别名无排他恢复权 dispose 拒绝且零调用 | P01 |
| EU3 独立性证据 | PROVEN 要求全部必需 tests 且各等价性布尔为 1；缺 test 拒绝；shared_write 无排他恢复权拒绝/冲突；存/取/按贡献列出；未知 evidence id 拒绝；证据非授权（不改变 M5 判定） | P01 |
| EU4 待定/resolve/移交/关闭 | UNKNOWN 不当完成、PENDING_RESPONSIBILITY 保留；dispose UNKNOWN 不盲重试（零调用）；export_pending 项 action=0/next_responsible=NULL/resolution=UNKNOWN、cap=0 不报成功；批量 resolve 全量校验（任一无效整批零变更）、一致重复幂等、COMMITTED→APPLIED 后可 dispose、ROLLED_BACK=发生且已补偿（非 CANCELLED）、冲突保留先前 resolution 并 ISOLATED；UNKNOWN 解决值拒绝；transfer 需接受证据且控制代严格更大，成功移交 handover_ref/新责任方/旧方失权；close 含 REGISTERED 拒绝、含 pending 成功保留且可导出、关闭不可重开/不可再次 begin | P02 |
| EU5 处置宿主 | 事实先于插件（回调内可 find_fact）、默认 containment 已施加；绑定：ABSENT→默认+flag+审计、无 followup；EXPLICIT KERNEL_DEFAULT 与 ABSENT 区分；无 CELL 记录时回落 DOMAIN scope，存在 CELL plugin binding 时覆盖 DOMAIN 默认（解析顺序）；EXPIRED/REVOKED→默认不调插件；PLUGIN 路径校验 provider 身份/版本/类别，retire guard hold/release；v1 HANDLED→STILL_BLOCKED、默认仍在、审计 PLUGIN_ATTEMPT/RESULT、原事实不变；失败→fallback+关联 DISPOSAL_PLUGIN_FAILED 事实（category/related/fallback/phase/effect_state/plugin id 版本）+FALLBACK 审计；有界重试按 provider.max_retries+1 与 request.max_attempts 取界；期限：now>=deadline 不调插件、回调内超期返回视为 timeout+fallback+followup；ext：允许动作（ISOLATE）生效、禁止动作（BLOCK）回退、DEFERRED 不完成不重试；provider 版本/类别不匹配/不可用→回退+显式 flag+followup；回调内重入被拒（disposal.reentrant）；事实表满时 FOLLOWUP_UNRECORDED 显式失败关闭 | P03 |
| EU6 outbox | 拒绝：BLOCKED_ATTEMPT/缺 ALLOWED 引用/缺 auth_ref/AT3 耐久/缺 fault_id 的 fault report 均零记录；FAULT_REPORT 正例+WITHDRAWN；正常流 INTENT→ARMED（claim owner/claim id 唯一）→SENT（回调内读到 SENT+persisted=1）→CONFIRMED（仅 receipt verified）→补偿→RESOLVED(ROLLED_BACK)；重复 submit 幂等、同 op 异内容冲突；另一代 arm 被拒（send_claimed），错 claim send 零调用；UNKNOWN 不确认/不报完成；非幂等不可查 retry 拒绝（blind_retry_disallowed）且零发送；query 不可用/超时不是 NOT_HAPPENED；queryable+idempotent：NOT_HAPPENED 证据→NOT_SENT，新授权后 query-first replay→CONFIRMED；不可查+幂等：无新授权拒绝、新授权范围内重放→CONFIRMED；FAILED 无 NO_EFFECT 保证→UNKNOWN、带保证→NOT_SENT；NOT_CONNECTED→NOT_SENT；EXECUTED 无验证回执≠CONFIRMED；adapter error→UNKNOWN 不丢；withdraw INTENT/ARMED→WITHDRAWN、SENT 后拒绝、INTENT 不能 send、过期 deadline 零调用；回调内另一代 arm 被拒（单发送权）；handover 需接受证据+新控制代、旧方 retry 被拒、新方仍受盲重试策略约束；adapter 不可用→非 OK+OUTBOX_UNAVAILABLE 事实+记录保留；export_pending 仅未结、action=0/next=NULL、cap=0 非成功 | P04 |
| EU7 故障 v2 | 全字段 emit 保持一致、服务赋 fault_id/boot/occurred_at/occurred_wall、evidence/detail 复制且 digest=独立 FNV、report_state/required/achieved/report_op；默认动作表（16 内核类+1 用户类 ×4 phase ×2 mode）与独立转写 oracle 全等且 mode 不放宽；非法 phase/不一致 effect_state/default 表不符/fallback actual≠default/related 不存在/类别 0 均拒绝零追加；append-only：追加审计不改事实、不降 fact 数、sequence 递增、audit_id 唯一；EXTERNAL_QUEUED/EXTERNAL_RESULT 审计反映到 report_status；未知 fault 的 append_audit/report_status→E_STALE_HANDLE/HANDLE_STALE/fault.unknown；无 store：emit 成功但 UNRECORDED + REPORT_UNRECORDED（不谎报）、flush NOT_READY persisted=0、attempted<=batch_limit；事实表满 E_ARENA_FULL+CENTRAL detail+fault 不丢既有、不追加；ingest_minimal：按 fault_id 导入、MINIMAL_PROJECTION flag、无法提供的全字段为 0、detail=minimal_projection、default/actual 按表与 disposition 派生、幂等不重复、NULL log 拒绝；全字段 emit 不带 MINIMAL_PROJECTION | P05 |
| EU8 静态独立性/诚信 | 见 P06/P07：include 面、无实现/旧证据引用、/var/tmp scratch、无网络、探针不写证据；注册表/source 一致；ABI 无删除/放行；oracle/文档完整与范围诚实；runner 不自删证据/不跑实现测试；P07 计数/超时/信号/blocked/非零退出/公式/run-id 独占/注册表自检 | P06/P07 |

## 3 MPS 切片映射（仅 M6a 切片；不关闭整项/G 门）

| MPS | M6a 切片与探针 |
|---|---|
| MPS-07 撤权语义与失联模式一致 | M6a 责任边界：操作只在当前责任人/执行代/责任方下可处置；移交后旧方失权（P02/P04）；期限过期拒绝新调用/新发送（P03/P04）；资源侧隔离/三方生效点/租约时钟属 M5/M4/M6c。 |
| MPS-08 先登记处置后发生效果 | 模板+逐操作记录先持久化再 apply；影子九步真实写=0；失败/拒绝零真实效果；逆/补偿可独立调用（P01）；处置宿主只在记录事实与默认 containment 后调用（P03）。进程崩溃/断电切面不在此探针（见未覆盖）。 |
| MPS-15 未确认外发不得盲目重放 | outbox 意图/武装/发送/确认/未知/待定/已解决/NOT_SENT/WITHDRAWN；未知不完成、非幂等不可查无盲重试、查询证据裁决、回填/冲突、责任移交（P04）；效果侧 pending/resolve/export（P02）。真实网络外部收据/断电属外部。 |
| MPS-38 贡献记录与选择性撤销 | 贡献/处置记录全字段与稳定 ID、跨重复 begin/移交保持不变；共享写/别名无排他恢复权拒绝；独立性证据充分性校验；pending/export/移交（P01/P02）。M5 四栏报告/选择性撤销策略本体属 M5。 |
| MPS-52 故障事实与处置 | v2 全字段/阶段（阻断/生效/未知/旁路）/默认动作表/append-only 无删除/审计/报告不谎报；处置宿主顺序、绑定解析、provider 校验、有界重试、期限、回退追加关联事实、不得放行（P03/P05）；M0 gate 最小记录只经 ingest_minimal 标 MINIMAL_PROJECTION（D-3）。 |
| MPS-53 outbox 外部动作语义 | outbox 为内核插件（不新增固定点，本探针不改插件清单）；被阻断不入、九态、at-least-once 声明（不允许 exactly-once 接口）、单发送权、持久意图/SENT 先行、适配失效不完成（P04）；真实进程崩溃五切面/断电不在此探针。 |
| MPS-54 关键绑定持久化与存储降级 | 处置绑定 ABSENT/EXPLICIT_DEFAULT/EXPIRED/REVOKED/PLUGIN 区分与回退记录（P03）；存储缺失时故障事实 UNRECORDED、flush NOT_READY、report_status persisted=0（P05）；begin 在耐久不足/无 store 时不发放可用 id/失败关闭（P01/P02 通过 AT2 正例与 AT3 拒绝/有效性检查覆盖）；AUTH/MODE/TYPE 绑定属 M4/M6b。 |

## 4 探针清单（real ABI，C + py）

| 探针 | 源 | Oracle | 断言数（当前树） |
|---|---|---|---:|
| M6a-P01 | probes/m6a_p01_effect.c | O1/O2 | 50 |
| M6a-P02 | probes/m6a_p02_effect_lifecycle.c | O1/O2 | 32 |
| M6a-P03 | probes/m6a_p03_disposal_host.c | O3 | 31 |
| M6a-P04 | probes/m6a_p04_outbox.c | O4 | 57 |
| M6a-P05 | probes/m6a_p05_faults.c | O5 | 39 |
| M6a-P06 | scripts/static_surface_probe.py | O6 | 20 |
| M6a-P07 | scripts/runner_selftest.py | O6 | 13 |

合计 209 条真实 ABI 断言（P01 50 + P02 32 + P03 31 + P04 57 + P05 39）+ 20 条静态 + 13 条自检 = 242；具体数以 result.json 为准（不预置通过）。

夹具：`m6a_fixture.[ch]` 使用真实 `lvmps_arena_*`、`lvmps_store_ops_v1()`（posix 后端，AT3 结构库）、`lvmps_faults_ops_v1()`、`lvmps_effect_ops_v1()`、`lvmps_outbox_ops_v1()`、`lvmps_disposal_host_ops_v1()`；所有 ops 通过公共符号名以零参入口取得（头内未声明原型，探针按文档符号 extern 声明并登记在 dependency-registry）。测试时钟由夹具注入（确定性 now/boot_generation）；适配器/处置 provider/retire guard 为探针侧真实回调实现（不修改实现）。

## 5 独立性/不复用实现预期

1. 不从实现测试/预期表复制断言；oracle 由冻结头契约文字/错误 token 宏与 D13/T5 推导；默认动作表在 m6a_model.c 独立转写为函数并按表逐类比较。
2. 独立复算：FNV-1a 64（m6a_model.c 与公共 lvmps_fnv1a64 独立并用于 payload/receipt/evidence/digest 断言）；error 三元组按头映射精确断言；影子用独立探针副本模型。
3. 探针不 include 内部头、不读实现内部状态；读取仅经公共查询 ops（get_*、stats、list_audit、find_fact 等）。
4. 静态探针 P06 逐源核对 include/禁用引用；runner 只跑 M6a 探针，不跑实现测试，不读旧 expected.json。
5. 所有测试产物（scratch 根）在 `/var/tmp/lv-mps-m6av-*`；证据只写本任务 runs 目录，目录独占创建、绝不覆盖。

## 6 运行与证据

```sh
# 静态/独立性（不作验收）
python3 tests/v111/independent/m6a/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m6av
# 正式 real-ABI（仅 lane 停写 + lead 冻结后；新 run-id）
python3 tests/v111/independent/m6a/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6av
```

- 证据目录：`audit/verification/v111/M6a/runs/<date>-<commit12>[-dirty-<tree8>]-<backend>-NN/`，含 `env.md`、`result.json`、`summary.md`、`raw/*.log`。`result.json.exit_criteria` 为当次判定权威。
- 环境：WSL2 Ubuntu 22.04（GCC 11.4.0、GNU Make、CPython 3.10）；Windows 结果不作 Linux 验收。env.md 记录 uname/gcc/make/git/python、commit/dirty/tree_hash、liblvmps_v111.a/libcic.a/kplug .so SHA-256、build/compile rc。
- 私有 BUILD：`/var/tmp/lv-mps-m6av/lib`（runner 以 `make BUILD=... v111-build v111-cic v111-plugins` 构建）；探针二进制 `/var/tmp/lv-mps-m6av/bin`。不修改仓库构建产物。
- 正式签收（已完成，2026-12-19）：lead 冻结 VM1/lead-final3 后，以全新 BUILD `/var/tmp/lv-mps-m6av-final3`、新 run-id `20261219-e1f1a39dc7b5-dirty-957223e4ae8e1c79-real-abi-01` 跑 real-abi：242/242、exit_criteria=true；lib/liblcic/13 kplug 共 15 项 SHA-256 与 lead 冻结值逐项一致（0 mismatches）；已回填 report/README。此前预冻结 run 仅作过程证据。

## 7 发现与裁定（已闭环）

| 编号 | 位置 | 内容 | 处置 |
|---|---|---|---|
| V-M6a-01 | P05 `fault.report_status_unknown_fault_rejected` | `report_status` 未知 fault 返回 E_INTERNAL/fault.args；头映射为 E_STALE_HANDLE/HANDLE_STALE/fault.unknown | lead 裁定按头修；m6a-effects 已修（fault_service.c op_report_status 清零 out + E_STALE_HANDLE/HANDLE_STALE/fault.unknown）；本探针在 `/var/tmp/lv-mps-m6av/lib` 重建后复跑 39/39 通过 |
| V-M6a-02 | P04 `outbox.second_execution_cannot_arm_while_claimed` | 另一代对已 ARMED 记录 arm 返回 NOT_READY/outbox.state；outbox.h:172-173 映射为 OWNER_MISMATCH/send_claimed | lead 裁定按头修；m6a-outbox 已修（先判 claim，另一代→OWNER_MISMATCH/OWNER_MISMATCH/outbox.send_claimed；同代对已 ARMED 仍 state）；P04 收紧为唯一 send_claimed 后复跑 57/57 通过 |
| V-M6a-03 / L0-M6a-01 | P05 `fault.fact_capacity_full_fail_closed` | 事实表满返回 E_ARENA_FULL + detail fault.capacity + reason FAULT_LOG_FULL（审计满 CAPACITY）；fault.h 文字原写 CAPACITY | lead 接受与 M0 对齐并更新 fault.h 注释；oracle 接受 FAULT_LOG_FULL 或 CAPACITY（detail/err 仍精确） |
| 备注 | P04 submit required_durability=0 | 视为使用 config.default_required_durability（AT2）成功；AT3 被 durability_insufficient 拒绝 | 与 outbox_config 注释一致；probe 用 AT3 作拒绝负例 |

## 8 未覆盖/外部依赖（显式）

1. 不关闭任何 MPS 整项或 G 门；M6a 只提供上述 M6a 切片证据；M5 四栏报告/独立撤销策略、M6b 存储/恢复编排、M6c 更新/多进程、M7 桥、M8 并发/隔离/性能不在本验证。
2. 断电/介质耐久（U3）：WSL 不能证明真实断电；本探针只验证契约级持久化/失败路径与公开状态；不外推任意 Linux 断电保证。
3. 真实外部服务/GitHub/网络/收据（U2/U4）：外发/查询/补偿由脚本化适配器经公共 ABI 驱动真实 outbox 状态机；不构成真实网络/真实外部收据证据，不覆盖真实用户 .so 处置插件/M3 元数据 provider 解析/真实 retire guard 服务（以独立 fake provider/retire guard 覆盖宿主契约）。
4. 绑定 CORRUPT 与 store-unavailable 注入：未通过公共 ABI 黑盒注入（M6b P04 已覆盖 store 层 corrupt 状态）；M6a 覆盖 ABSENT/EXPLICIT_DEFAULT/EXPIRED/REVOKED/ACTIVE_PLUGIN 与回退。
5. D-3：M0 gate 最小故障日志未加 observer；gate-origin 事实只能经 ingest_minimal 做有损投影（已标 MINIMAL_PROJECTION），不与 M6a emit 全字段事实混同；MPS-52 的 gate-origin 全字段来源不在本探针。
6. 并发/压力/TSan/热路径性能（M8）：不在 M6a；探针单进程确定性，含一次回调内重入与单发送权检查。
7. 旧 309 项、旧 expected.json、实现方测试预期表与实现内部测试不计入 M6a 证据与计数。
8. 外部依赖登记见 `dependency-registry.md`。
