# M10 WP-10 五维所有权机制与 kplug.resource 实现报告

- 日期：2026-12-20
- 任务：task-83（M10.WP10，C5 五维所有权 + C6 kplug.resource 包装器）
- 写区：`src/v111/kernel/ownership/**`、`src/v111/internal/ownership/**`、`src/v111/plugins/initial/kplug_resource.c`、`tests/v111/{unit,negative,adversarial}/*m10_ownership*`、本报告
- 约束遵守：未改公共头、Makefile、scripts、harness、旧树、`external/`、D13；未提交、未推送
- 状态：**实现完成；G-WP10-1（HANDOVER 自移交）已修复并回归，WP-10 定向构建/测试与独立预检场景全绿；正式 signoff 待 verifier；MPS-34/35/46 整项不由此报告单独关闭**
- 更新：2026-12-20 追加 G-WP10-1 修复（§7）；其余章节保留原 WP-10 首版记录

## 0 结论摘要

1. 按冻结的 `include/lvmps/kernel/ownership.h` 实现真实服务：五维独立记录、每键单主、`ownership_generation` 代际、`check_write` 旧主即时失权、双确认转移（发起→接收确认→义务结清/显式移交→生效）、未知效果义务永不丢弃、END 三选一（RELEASE/TRANSFER/POOL）、get/list/get_transfer/list_transfers/list_obligations/stats、失败关闭与具名 detail。
2. 真实接线：`verify_type_pin` 与类型声明（COATTACHED / SEPARABLE / NON_TRANSFERABLE / 缺失维度 / 类型服务不可用）；CellCore 身份存在性；gate 会话与合法 op id；lv_fault_log 不可删最小故障事实；M6b store 日志持久化（先持久化后提交内存）与 open 回放恢复。
3. 包装器 `kplug_resource.c` 为独立 `.so`（v111-plugins 自动发现），导出 `lvmps_kernel_plugin_v1` 与 `lvmps_ownership_ops_v1`；真实 plugin loader 装载/解析/卸载/重载均通过。
4. 新增测试：4 个 unit（service **82** checks，含 G-WP10-1 的 2 个具名回归 / type 34 / persist 33 / plugin 18）、2 个 negative（E_OWNER_MISMATCH / E_DRAINING，严格 runner 通过）、1 个 adversarial 并发（9 checks）。全部经 `scripts/run-v111-tests.py` 子集根跑通（7/7）。G-WP10-1 修复后独立预检 5 探针 231/231 pass（见 §7）。
5. 残余/交接：`kplug.resource` 的清单/初始材料接线（manifest 表、`initial_plan` 等）不在本任务写区，需 lead/WP-07 写者登记；`src/v111/kernel/resource/README.md` 占位仍在写区外；独立验证未做；整项 MPS 关闭待 verifier。

## 1 交付物

| 文件 | 行数 | 内容 |
|---|---:|---|
| `src/v111/kernel/ownership/ownership_codec.h` | 86 | 私有 slot 结构（内联有界 evidence，最大 1024B）与事件 codec 声明 |
| `src/v111/kernel/ownership/ownership_codec.c` | 655 | `LVMPSOW1` format 1 规范事件编解码（记录/转移/义务） |
| `src/v111/kernel/ownership/ownership_service.c` | 3305 | 服务 ops、校验、类型/CellCore/gate/fault/store 接线、持久化/回放、查询/统计、插件生命周期 |
| `src/v111/kernel/ownership/README.md` | — | 目录说明（占位 README 被本目录取代的说明） |
| `src/v111/internal/ownership/ownership_internal.h` | 51 | kplug.resource 身份、插件 init/fini、内核集成身份 hash |
| `src/v111/plugins/initial/kplug_resource.c` | 93 | 独立 .so 包装器，导出 kernel plugin 与 `lvmps_ownership_ops_v1` |
| `tests/v111/unit/m10_ownership_test_util.h` | 279 | 真实 M1/M2 环境 + 所有权服务启动、owner/op/pin/类型注册辅助 |
| `tests/v111/unit/m10_ownership_service_test.c` | 1000 | 核心正例/边界/查询/故障事实/END/义务/双确认 |
| `tests/v111/unit/m10_ownership_type_test.c` | 463 | 真实类型声明集成（COATTACHED/NON_TRANSFERABLE/缺失/不可用）、容量、open 校验 |
| `tests/v111/unit/m10_ownership_persist_test.c` | 618 | 真实 M6b store 持久化、关闭/重启回放、双确认间崩溃恢复、故障注入 |
| `tests/v111/unit/m10_ownership_plugin_test.c` | 344 | 真实 `.so` 装载、符号/描述符、ops 全流程、多实例、卸载/重载、缺 gate 失败关闭 |
| `tests/v111/negative/neg_m10_ownership_dual_owner.c` | 94 | 双主拒绝 E_OWNER_MISMATCH，零副作用 + 故障事实 |
| `tests/v111/negative/neg_m10_ownership_unknown_effect_drain.c` | 175 | 未知效果未清结拒绝 E_DRAINING，零副作用 |
| `tests/v111/adversarial/adv_m10_ownership_race.c` | 520 | pthread 竞争 acquire / begin+confirm / END vs 迟到未知效果 |
| `audit/implementation/v111-m10-ownership-report.md` | — | 本报告 |

未改公共头/构建/脚本/旧树/external/D13；未提交。

## 2 实现语义与关键裁定

### 2.1 记录、代际与单主

- 键 = `(object_id, object_generation, dimension)`，dimension 恰为 `LV_OWNERSHIP_DIM_*` 一位。每键最多一条记录；已存在再 `acquire/derive` → `E_OWNER_MISMATCH / OWNER_MISMATCH / ownership.dual_owner`，记录不变。
- 记录 `record_id`、转移 `transfer_id`、义务 `obligation_id` 由服务单调分配、非零、不复用；`ownership_generation` 从 1 起，在 confirm / END RELEASE / END POOL 生效时 +1；`record_generation` 每次记录变更 +1。
- 五维可分：同一 `(object, generation)` 可各自拥有不同 owner（cell / logical / pool）；`check_write` 只对指定维度当前 owner 且代际一致、状态为 HELD 或 TRANSFER_PENDING 时成功。旧主在 confirm 后立即 `E_OWNER_MISMATCH / OWNER_MISMATCH / ownership.not_owner`；现主旧代际 → `E_CONSTRAINT_CHANGED / BINDING_STALE / ownership.stale`；未知键 → `E_STALE_HANDLE / HANDLE_STALE / ownership.unknown`。

### 2.2 取得/派生

- `acquire`：actor 必须匹配被建立的 owner（CELL 要求 cell 一致；LOGICAL/POOL 以 `owner_id_hash` 匹配且可选 cell 一致）；actor 与 CELL/非零 cell POOL owner 必须在真实 CellCore 中存在。可选 `type_pin` 非零时经真实 `verify_type_pin` 核验并检查声明覆盖该维度。
- `derive`：父记录存在、actor 为父当前 owner、父处于 HELD 或 TRANSFER_PENDING、`expected_parent_ownership_generation` 相等；子键已存在 → dual_owner。有效 `type_pin` 取请求的 pin，否则继承父 `type_pin`。
- 类型规则：
  - COATTACHED acquire：同 `(object, generation)` 其他未 ENDED 维度的 owner 视为已确立的类型默认 owner，新维度 owner 必须与其相等，否则 `E_OUT_OF_SCOPE / OUT_OF_SCOPE / ownership.non_transferable`；
  - COATTACHED derive：子 owner 被强制为父当前 owner（忽略请求中的不同 child_owner）；
  - 有维度声明且非 COATTACHED 时，只有 SEPARABLE 才允许 derive 到与父不同的 child_owner，否则 `E_OUT_OF_SCOPE / OUT_OF_SCOPE / ownership.non_transferable`；
  - 声明缺该维度或 pin 未知/哈希不匹配 → `E_OUT_OF_SCOPE / MISSING_COVERAGE / ownership.type`；类型服务不可用或 `verify_type_pin` 未就绪 → `E_NOT_READY / NOT_READY / ownership.type`；零 `type_pin.type_id` 不查类型，仅适用机制规则（M1 无 M2 扩展的声明不施加 SEPARABLE 限制）。

### 2.3 双确认转移与义务

- `transfer_begin`：仅当前 owner、记录 HELD、`expected_ownership_generation` 相等、非 NON_TRANSFERABLE、接收者有效且不为当前 owner；创建 `PENDING_RECEIVER` 转移（`confirmations=1`，发起方已确认，`required_confirmations=2`，记录 begin 时 open 义务快照），记录变 `TRANSFER_PENDING` 但 owner/代际不变，当前 owner 仍可写。
- `transfer_confirm`：仅接收者 actor 可确认/拒绝；`expected_ownership_generation` 与转移/记录代际不符 → stale；非 pending → `E_NOT_READY / ownership.transfer_state`；非接收者 → `E_OWNER_MISMATCH / ownership.not_owner`。
  - `accept=0`：转移 CANCELED、记录回 HELD、owner 与代际不变、pending 清零；之后再次 confirm → transfer_state。
  - `accept=1`：对 begin 时 open 及确认时仍 open 的每个义务都必须在 `resolutions[]` 有处理，否则 `E_DRAINING / NOT_READY / ownership.obligations` 且转移保持 pending、旧主仍为 owner、零变更。
  - SETTLE：必须非空 evidence；UNKNOWN_EFFECT 无证据 → `E_NOT_READY / NOT_READY / ownership.unknown_effect`（保持 OPEN）；非 unknown 无证据 → `E_INTERNAL / ownership.args`。HANDOVER：`new_responsible` 必须是转移接收者且需非空证据；无效目标/缺证据对 UNKNOWN_EFFECT → `E_OUT_OF_SCOPE / ownership.unknown_effect` 或 `E_NOT_READY / ownership.unknown_effect`，其他 → `E_INTERNAL / ownership.args`。
  - 全部处理成功后一次原子生效：owner=receiver、`ownership_generation+1`、记录 HELD、pending 清零、义务 SETTLED 或 HANDED_OVER（responsible=receiver）、`unknown_effects` 不清零（handover 仍计数）、转移 CONFIRMED（confirmations=3、新代际、计数）。额外对非 OPEN 义务提交 resolution → `E_NOT_READY / ownership.obligations`。
- `obligation_add`：当前 owner 或内核集成身份（`kplug.effects`/`kplug.outbox`/`kplug.recovery` 的 FNV-1a 64 hash，真实内核集成专用，非用户输入）可添加；其他 → not_owner；未知 kind/args → `E_INTERNAL / ownership.args`；容量满 → `E_POOL_FULL / CAPACITY / ownership.capacity`；ISOLATED 记录拒绝；ENDED 记录仍允许当前 owner/集成登记迟到未知义务（责任保留，不恢复写权）。
- `obligation_resolve`：当前记录 owner、该义务 responsible 或内核集成可调用；SETTLED 不可变 → `E_NOT_READY / ownership.obligations`；CAS 期望代际不符 → stale；HANDOVER 已 HANDED_OVER 必须给非零 `expected_obligation_generation` 且换到不同 responsible；SETTLE 未知效果需证据（否则 unknown_effect，状态保持 OPEN）；SETTLE 后 unknown 计数递减，HANDOVER 保持计数。
- 记录动态 flags：`UNKNOWN_OBLIGATIONS`（unknown_effects>0）、`RESPONSIBILITY_RETAINED`（unknown>0 或 handed_over>0）；类型声明的 COATTACHED/NON_TRANSFERABLE 在 acquire/derive 时落入记录 flags 并持久化。

### 2.4 END 三选一

- 仅记录 HELD 时允许；动作非 RELEASE/TRANSFER/POOL → `E_INTERNAL / ownership.args`，在任何变更前拒绝。
- RELEASE：open 义务 >0 → `E_DRAINING / NOT_READY / ownership.obligations`；成功后 state=ENDED、`ownership_generation+1`、flags 置 ENDED、pending 清零，owner 字段保留最后持有者供审计（`check_write` 因状态非 HELD/TRANSFER_PENDING 而以 not_owner 拒绝）；已 HANDED_OVER 义务仍归属其 responsible，不丢账。
- TRANSFER：与 `transfer_begin` 相同并另把记录置 `ENDING`（END 意图已记录但非写权限，`check_write` 失败），返回 pending 转移；接收者确认后按确认规则转给接收者（HELD、新代际），拒绝则回 HELD、旧主不变；NON_TRANSFERABLE → `E_OUT_OF_SCOPE / OUT_OF_SCOPE / ownership.non_transferable`。
- POOL：要求 `target.kind==POOL` 且是活跃池 owner；活跃定义 = 已被现有记录 owner、转移 from/to 或义务 responsible 引用（包括以 POOL owner 身份 acquire/derive 建立引用；无公开 register_pool 操作）。非 POOL/不活跃 → `E_OWNER_MISMATCH / OWNER_MISMATCH / ownership.not_owner`；NON_TRANSFERABLE 先拒绝 non_transferable。成功后 owner=pool、`ownership_generation+1`、state=HELD；所有 open 义务原子转 HANDED_OVER、responsible=pool、unknown 仍计数。
- END 请求中的 `resolutions` 字段未使用（契约仅要求 RELEASE 零 open、TRANSFER 走后续确认、POOL 自动移交；只校验指针形状）。

### 2.5 失败、故障事实与查询

- 所有请求严格校验 `struct_size==sizeof`、flags/reserved 为零、枚举/owner/键/维度合法、非零 id、合法 op id（`lvmps_op_id_valid`）；不合法 → `E_INTERNAL / INTERNAL / ownership.args`（除特别映射）。
- 写操作（acquire/derive/transfer_begin/transfer_confirm/end/obligation_add/obligation_resolve/check_write）的 `out` 允许 NULL（仅不填输出）；查询 get/list/get_transfer/list_transfers/list_obligations/stats 要求必要输出非 NULL。
- 每次操作失败计入 `stats.rejects` 及分类计数（`stale_rejects`/`owner_rejects`（not_owner+dual_owner）/`capacity_rejects`）；所有失败路径不修改记录/转移/义务/ID。
- 每次带有效 actor 的写操作或 check_write 失败，向真实 `lv_fault_log` 追加不可删 BLOCKED 故障事实（subject=actor、op、reason、mode 取 Cell 当前 mode 或 RESTRICTED、BLOCK 处置、evidence 截断至 256B）；日志满时忽略错误但拒绝语义不变。
- `list_*`：按 id 升序稳定输出；cap 不足时填 cap 条、`*out_count=总数` 并返回 `LV_E_ARENA_FULL / CAPACITY / ownership.capacity`（cap==0 时 out 可为 NULL）；未知键 get/list_obligations → `E_STALE_HANDLE / ownership.unknown`。
- `stats.objects` 为所有权维度记录数；held/transfer_pending/ended/isolated 为记录状态计数；obligation 计数按义务状态实时统计；unknown_effects 为各记录计数之和；transfers_started/confirmed/declined 由转移槽推导；end_actions 为运行期成功 end 调用计数（重启回放后近似为 ENDED 记录数）。

### 2.6 持久化（M6b store）与恢复

- 每次成功变更生成**一个完整事件**（记录 + 转移 + 本次变更义务的新快照），`LV_LOG_KIND_CUSTOM`，`writer_id=cfg.writer_id`，经 `store->append_log` 以 `required_durability` 追加；payload 为 `LVMPSOW1`/format 1 的规范小端编码，不透明容器私有于服务。
- **先持久化、后提交内存**：只有 append 返回 LV_OK 且 outcome==COMPLETED、persisted==1、achieved>=required、sequence!=0 才更新内存并返回成功；否则返回 `LV_E_NOT_READY / NOT_READY 或 UNKNOWN_OUTCOME / ownership.store`（容量类返回 E_ARENA_FULL/CAPACITY/ownership.store），内存视图不变。UNKNOWN 且实际已落盘的语义为调用方未知：当前实例不报成功、不显示该变更；重启回放可能见到它（未知结果固有）。
- `open` 配置 store 时校验 api_version/struct_size/append_log/scan_log/非零 writer_id/handle；required_durability 在 1..=2（AT1/AT2，日志 API 上限）内；若 store->info 存在则要求 effective_durability>=required。AT3/AT4 对日志后端起层无法满足，fail closed（E_NOT_READY/ownership.store）；无 store 仅允许 AT0，否则 E_NOT_READY/ownership.store。
- 回放：`open` 用 `scan_log(writer_id, from_sequence=0)` 分页扫描该 writer 流，逐事件解码并按 id upsert（记录键冲突/非法实体/负载校验失败 → open 失败 LV_E_NOT_READY/ownership.store；超出容量 → E_POOL_FULL/ownership.capacity）。扫描到 TORN_TAIL 时按 store 语义忽略整个撕裂尾并保留之前完整记录。重建 next_* id（max+1）与派生计数。空/新 store 正常。
- 已验证场景：acquire+unknown obligation+transfer_begin 后关闭（崩溃）→ reopen：pending 转移/旧主/义务保持；reopen 后 confirm 成功 → 再重启确认 owner=c2、gen=2、obligation HANDED_OVER 仍为 unknown；END RELEASE 后重启保持 ENDED；故障注入（错误/未同步/UNKNOWN）均未提交内存且具名 store 拒绝。

### 2.7 并发

- 每个服务实例一把 `pthread_mutex_t` 线性化所有操作（含查询/统计），锁内不做用户回调；check_write 为短临界区。持有锁期间只调用 CellCore/gate op id/类型 pin 查询/clock/fault_log 追加/store append 等内核固定服务。
- 测试：8 线程同键 acquire 恰 1 成功；7 线程同代转移 begin 恰 1 成功、随后并发 confirm 恰 1 成功（其余 named failure），最终唯一 owner、gen=2、旧主立即失败、unknown 义务 HANDOVER 给胜出接收者并仍计数；16 轮 END RELEASE 与迟到 UNKNOWN_EFFECT add 竞争，任一交错下义务都存在且 unknown 保持计数（END 先则记在 ENDED 记录上，add 先则 END 得 E_DRAINING 且记录 HELD）。

### 2.8 插件身份与构建

- `kplug.resource`：id hash `0x1ea651551f59ba70`（FNV-1a 64 of `kplug.resource`）、version 1、ABI 1.0、build_id `lvmps-m10-ownership-v1`、`LV_KPLUG_KIND_GENERIC`、无 loader 依赖；init 要求 env 的 gate/cells/faults/arena 非空（缺失 → NOT_READY，loader 记录失败），创建一份 ops 表；ops->open 使用调用方 config 中的 arena/cells/gate/faults/types/store/clock 创建独立服务实例（一个 wrapper 实例可开多个独立服务）；fini 释放。
- 未改 Makefile：`src/v111/kernel/ownership/*.c` 由 `V111_SRC` 自动发现进入 `liblvmps_v111.a`；`src/v111/plugins/initial/kplug_resource.c` 由 `V111_PLUGIN_SRC` 自动编译为 `$(BUILD)/v111/kplug/kplug_resource.so`。实际产物存在且经 loader 装载成功。

## 3 验证证据（WSL2 Ubuntu，GCC 11.4.0）

环境：`wsl.exe -d Ubuntu`，Linux 6.18.33.2-microsoft-standard-WSL2 x86_64，`gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`，工作树为当前未提交 dirty 工作区（含其他 lane WIP）。独立构建目录：`/var/tmp/lv-mps-m10-own`。

### 3.1 构建

- 语法/严格 flags（`-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -Isrc/v111 -Iexternal/level-cic-kernel/src`）：
  - `ownership_codec.c`、`ownership_service.c`、`kplug_resource.c` 全部 `-fsyntax-only` PASS。
- 库构建：`make -j8 BUILD=/var/tmp/lv-mps-m10-own LV_MPS_INTERNAL=1 _v111_lib` → RC=0，`[ok] /var/tmp/lv-mps-m10-own/v111/liblvmps_v111.a`（含 `obj/kernel/ownership/ownership_codec.o`、`ownership_service.o`）。
- 插件：`make ... _v111_plugins` → 生成 `/var/tmp/lv-mps-m10-own/v111/kplug/kplug_resource.so`（49,088 B）。
- 测试二进制：`make ... <7 个目标>` → BUILD_OK（全 -Werror）。

### 3.2 定向测试（官方 runner，子集 root）

为仅选择本 WP 测试而不等待/波及他 lane，在 `/var/tmp/m10o-root/tests/v111/{unit,negative,adversarial}` 复制本任务 7 个测试源，然后：

```
python3 scripts/run-v111-tests.py --suite unit --build /var/tmp/lv-mps-m10-own/v111 --root /var/tmp/m10o-root --timeout 90
python3 scripts/run-v111-tests.py --suite negative --build /var/tmp/lv-mps-m10-own/v111 --root /var/tmp/m10o-root --timeout 60
python3 scripts/run-v111-tests.py --suite adversarial --build /var/tmp/lv-mps-m10-own/v111 --root /var/tmp/m10o-root --timeout 90
```

结果（全 PASS）：
- unit：4/4 — `m10_ownership_service_test` exit=0 passed=76 failed=0；`m10_ownership_type_test` 34/0；`m10_ownership_persist_test` 33/0；`m10_ownership_plugin_test` 18/0。
- negative：2/2 — `neg_m10_ownership_dual_owner` exit=1 reason=E_OWNER_MISMATCH side_effect=0；`neg_m10_ownership_unknown_effect_drain` exit=1 reason=E_DRAINING side_effect=0。
- adversarial：1/1 — `adv_m10_ownership_race` exit=0 passed=9 failed=0。
- 直接执行同 7 二进制结果一致（unit 0，negative 1 且打印 `LVMPS-NEG-RESULT` 行，adversarial 0）。

### 3.3 静态/契约检查

- `bash scripts/check-ascii.sh` → RC=0，`OK ascii: 192 files ...`（本任务新 C 源全 ASCII/LF；README/报告为 MD 豁免）。
- `bash tests/v111/harness/check-headers.sh` → RC=0，`[headers] PASS: 53 public headers compile standalone ...`（未改头）。
- `make BUILD=/var/tmp/lv-mps-m10-own v111-check` 曾因其他 lane 持构建锁（`_v111_negative`）等待超时，未取得本轮结论；内部 `_v111_check` 重跑时因其他 lane 修改触发大量重编并在 90s 超时被截断。**v111-check 全量结果不计为本任务通过证据**，由 lead 整合复跑。

## 4 与既有设施接线核对

| 设施 | 接线证据 |
|---|---|
| type（M1/M2/M3） | 非零 TypePin 经 `types->verify_type_pin` 真实校验；真实 base.memory 与自定义 USER 类型（5 维 + 逐维标志）测试通过；缺维度/未知 pin/哈希不符/类型服务 NOT_READY 均 fail closed |
| identity（CellCore） | CELL owner 与 actor 均检查真实 `lvmps_cell_core_get`；LOGICAL/POOL 以 hash（+可选 cell）匹配 actor；未知/已销毁身份拒绝 |
| gate | 服务 open 要求有效 gate；写操作/check_write 的 op 必须 `lvmps_op_id_valid`（测试用真实 `lvmps_gate_op_id` 生成）；不新增 gate hook，不代替授权/类型/门 |
| faults | 所有带有效 actor 的写/check_write 拒绝调用真实 `lvmps_fault_emit`；测试验证 fault count +1、phase BLOCKED、reason 与 subject；服务从不删除/抑制事实 |
| store（M6b） | 真实 `lvmps_store_ops_v1()` 打开 /var/tmp 根并 AT2 追加/扫描；关闭-重开回放；日志事件数=3（acquire+obligation_add+transfer_begin）；故障注入器验证失败/UNKNOWN/未同步不提交内存 |
| 生命周期/撤销/效果/outbox/recovery | 本任务不修改其代码（写区外）；提供语义接口：生命周期 END 三选一、check_write 守卫、义务交接（含 `kplug.effects/outbox/recovery` 集成 hash 的 add/resolve 授权）供 WP-16/WP-17 联调；未做跨服务自动调用集成 |

## 5 未覆盖、残余与交接事项

1. **清单/初始材料登记不在本写区**：未发现 `lvmps_kernel_plugin_manifest` 实现或 `kplug.resource` 清单条目（当前树中 `initial_plan.c` 仅 M1 8 项；`initial.h` 有 `LV_INIT_RESOURCE` 与清单 API 声明）。需 WP-07/lead 写者在 manifest/RESOURCE 条目、启动/装载计划中登记 `kplug.resource`（C6：仅声明、非 REQUIRED），否则 `manifest=loaded` 核对无法枚举本包装器。`src/v111/kernel/resource/README.md` 占位仍在（写区外），建议 lead 归档/移除。
2. **AT3/AT4 耐久未支持**：所有权日志走 store journal（append_log 上限 AT2）；配置 AT3/AT4 以 E_NOT_READY/ownership.store 失败关闭。若部署要求 AT3，需契约/存储布局扩展（例如结构仓库快照 + 可定位版本），不在本实现内冒充完成。
3. **未知落盘结果（UNKNOWN outcome）**：服务不报成功、不显示内存变更；但存储层可能已耐久写入，重启回放后会出现。这是未知结果固有语义，未做在线对账/隔离（WP-17 可在此之上做恢复对账）。
4. **统计口径**：`stats.objects`=维度记录数；`end_actions` 重启后近似为 ENDED 记录数（POOL/END TRANSFER 不区分）；`rejects` 等运行计数不持久化。若验证要求严格累计语义，需后续显式契约口径。
5. **活跃 POOL 定义**：无 register_pool API；本实现以“已被记录/转移/义务引用”为 active。独立验证若需其他注册方式，请反馈 lead 裁定（可能需要合同补充或由测试先通过 acquire 建立引用）。
6. **集成路径未自动触发**：M3 retire guard END、M5 贡献/撤销、M6a pending/unknown effect 的实际联调调用不在 WP-10 写区，尚未接入（本任务提供 API 与真实测试；WP-16/WP-17 联调）。
7. **全量回归/独立验证**：v111-check 全量因构建锁未完成；独立 verifier 尚未执行；MPS-34/35/46 整项未由本报告关闭。其他 lane 的 WIP（assembly/disposal 等）在本轮曾报错，后续已由各自 lane 修复到库可构建，但全量测试结果需 lead 复跑。
8. **未提交**：按约束未 git commit/push；工作区 dirty（含其他 lane 修改）。

## 6 交接命令（复跑）

```
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make -j8 BUILD=/var/tmp/lv-mps-m10-own LV_MPS_INTERNAL=1 _v111_lib _v111_plugins'
# 构建/运行单个测试（示例）
wsl.exe -d Ubuntu -- /var/tmp/lv-mps-m10-own/v111/tests/unit/m10_ownership_service_test
wsl.exe -d Ubuntu -- /var/tmp/lv-mps-m10-own/v111/tests/adversarial/adv_m10_ownership_race
# 官方 runner 子集 root 方式见 §3.2
```

（本报告所有“通过”仅指上述已执行命令与结果；未执行项已列于 §5。）


## 7 G-WP10-1 修复（HANDOVER 同 responsible 必须拒绝）

### 7.1 根因与修复

- 根因：`own_do_obligation_resolve` 的 HANDOVER 分支只在 `old_state == HANDED_OVER` 时检查 `new_responsible != old->responsible`；OPEN 义务自移交（new_responsible 等于当前 responsible）被错误接受，义务从 OPEN 变 HANDED_OVER、`obligations_open` 1→0 而责任未移动，随后 END RELEASE 因 open==0 成功 ENDED，绕过排空。
- 修复（`src/v111/kernel/ownership/ownership_service.c`，`own_do_obligation_resolve` HANDOVER 分支）：无论 old_state 为 OPEN 还是 HANDED_OVER，`new_responsible` 必须与当前 `old->responsible` 不同（owner 相等按 kind/hash/cell 三元组），否则返回 `LV_E_INTERNAL / LV_REASON_INTERNAL / ownership.args`（复用既有闭集错误码与 detail，不新增 reason/err）。HANDED_OVER 仍额外要求非零 `expected_obligation_generation` CAS（先检查，保持原映射 `E_CONSTRAINT_CHANGED / BINDING_STALE / ownership.stale`）。拒绝发生在任何记录/义务变更与持久化之前；OPEN 自移交拒绝后 `obligations_open` 保持 1，END RELEASE 仍被 `E_DRAINING / NOT_READY / ownership.obligations` 拒绝。真实移交给不同 responsible 的路径不变（仍允许）。

### 7.2 回归测试（已加入 `m10_ownership_service_test.c`）

- `handover_to_same_responsible_rejected_new_owner_required`：OPEN 的 PENDING_EFFECT 义务 HANDOVER 到当前 responsible（c1）→ 期望 `LV_E_INTERNAL / LV_REASON_INTERNAL / ownership.args`。
- `self_handover_must_not_bypass_release_drain`：上述自移交被拒后义务仍 OPEN、responsible=c1、generation=1、记录仍需 open=1；随后 END RELEASE → 期望 `LV_E_DRAINING / LV_REASON_NOT_READY / ownership.obligations`，记录保持 HELD/gen1/open1。
- 辅助回归：`self_handover_leaves_obligation_open_and_responsible`、`self_handover_release_attempt_leaves_record_held`、`handover_to_different_responsible_still_allowed`（正常移交给 c2 仍成功）。

### 7.3 复跑证据（2026-12-20，同一 WSL2 环境与 `/var/tmp/lv-mps-m10-own`）

- 重建：`make -j8 BUILD=/var/tmp/lv-mps-m10-own LV_MPS_INTERNAL=1 _v111_lib` RC=0；7 个测试二进制与 `kplug_resource.so` 重建成功（`_v111_plugins` RC=0）。
- 直接运行 7 二进制：
  - unit service **82/0**（含两个具名回归 PASS）、type 34/0、persist 33/0、plugin 18/0；
  - negative dual_owner exit=1 reason=E_OWNER_MISMATCH side_effect=0；unknown_effect_drain exit=1 reason=E_DRAINING side_effect=0；
  - adversarial race **9/0**。
- 官方 runner 子集根（同 §3.2 方式重拷源后）重跑：unit 4/4、negative 2/2、adversarial 1/1，全 PASS。
- 独立预检探针（用 `tests/v111/independent/m10/wp10/scripts/build_probes.sh` 针对本修复构建到 `/var/tmp/m10o-wp10-probes`，以 `LVMPS_V111_KPLUG_DIR=/var/tmp/lv-mps-m10-own/v111/kplug` 直接运行 5 探针，**未写 audit/verification 证据目录**）：
  - M10-WP10-P01：73/73 pass；P02：**83/83 pass**；P03：31/31；P04：13/13；P05：31/31；合计 231/231 pass、0 fail、0 blocked。
  - 说明：P02 独立探针中 `ob.self_handover_must_not_bypass_release_drain` 位于 `if (rc == LV_OK)` 条件块内，修复后首个 case 被拒即不再执行该子 case（所以 P02 计 83 而非 84）；本实现方 unit 回归 `self_handover_must_not_bypass_release_drain` 已直接断言拒绝后 END RELEASE 得 E_DRAINING。请 verifier 在签收重跑时按此口径核对（或由 verifier 调整探针覆盖）。
- `bash scripts/check-ascii.sh`：RC=0，`OK ascii: 205 files`。
- 未改公共头/旧树/external/D13/Makefile/scripts/harness/verifier 目录；未提交。

### 7.4 交接

- task-93（G-WP10-1）修复完成；请 lead/m10-ownership-verifier 复核并更新独立预检记录；正式 signoff 仍需 lead 冻结 SHA 后由 verifier 重跑。
- 其余残余/未覆盖同 §5（AT3/AT4、UNKNOWN 落盘、统计口径、活跃 POOL 定义、跨服务自动联动、全量 v111-check 由 lead 复跑）。
