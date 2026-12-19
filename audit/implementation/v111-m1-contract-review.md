# M1 契约冻结与实施裁定（Lead）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-18 |
| 审核对象 | `include/lvmps/{type.h,kernel/{type,constraint,auth,meta,initial}.h,plugin/*.h}`、`kernel/plugin.h`（L0-02）、`README`、`tests/v111/harness/{contract_check.c,check-headers.sh,README.md}`、`audit/implementation/v111-m1-contract-report.md` |
| 实跑 | `m1-contract`: `make check-ascii`（57 files OK）、`v111-check`（89 checks + 25 headers PASS）；lead 复跑见下 |
| 结论 | **M1 公共头与契约冻结**；允许 M1 实现 lane 按此落盘；未改 D13 正文/旧树/external；未提交。 |

## 1 接受事项

- 25 个公共头：新增 `type.h`、`kernel/{type,constraint,auth,meta,initial}.h`；终稿 `plugin/{plugin,checker,auth,disposal}.h`；`kernel/plugin.h` 增 `lvmps_plugin_loader_resolve`（L0-02，已批准）；其余 M0 头不变（L0-01 已登记）。
- 类型注册与 CIC：`TypeRegistration`/`lv_type_record`、基础权威与用户注册分相、seal 前后规则、根/无自证/无环/版本/内容哈希、CIC 最小判定（TYPE；预算 STEPS=200000/BYTES=65536/DEPTH=128；PROBLEM→E_TYPE_MISMATCH、UNDECIDABLE/缺 decider/预算→E_UNJUDGED，绝不 LEGAL on error）；模型/范围/抽象/残留/义务必填。
- **基础类型 M1 必需根**：`memory`、`cpu`、`handle`、`ownership`；目录含 GPU/path/quota/effect/service/external_io/exec（未注册扩展项不得在 M1 证据中冒充已实现）。
- **初材顺序**：`meta_loader → kernel_auth → type_system → decider_cic → base_checkers → base_types → constraint`（7 项必需；base_checkers 先于 base_types；boot_update 属 M6c，M1 plan 中出现即拒）。
- **内容哈希**：M1 使用 FNV-1a 64（明确非密码学）；M2 可经新格式/版本引入更强内容地址，不改 M1 版本语义；checker content_hash 与 query content_hash 口径按报告。
- **内核默认授权最小**：仅显式 `kernel_default` 绑定 + 类型/约束/钩子最小；缺绑失败关闭；完整 P/T/B/L/多来源/用户授权绑定/非受限模式 → M4；M1 证据不得宣称完整授权模型。
- 约束允许视图：格式/版本可扩展、不预设 grant 结构；M1 src 最小 entry 与 DENY/空集/缺键/版本语义按头；M2/M4 扩展。
- 用户 C 插件 call/outcome、loader/meta 最小、初始材料 plan/load/seal/失败清理语义按报告 §2/§6/§7；M1 facts 为空、LV_EFFECT_NONE 默认阻断+故障事实；STATE/EXTERNAL/处置属 M6a。

## 2 构建/链接裁定（取代 m1-contract 报告 §4 的 `plugins/` 路径）

- **方案：宿主导出符号（exported host symbols）+ 静态库 whole-archive**；M1 不引入共享库（M8 再评估共享库/进程边界）。
  - 宿主/测试/探针链接：`-Wl,--whole-archive $(BUILD)/v111/liblvmps_v111.a $(BUILD)/v111/libcic.a -Wl,--no-whole-archive -rdynamic -ldl -lm -pthread`（可选顺序；确保所有 `lvmps_*` 与 `lz2_*` 符号进入动态符号表）。
  - 初材 `.so`：`-fPIC -shared`，**不链接** `liblvmps_v111.a`/`libcic.a`；对 `lvmps_*`/`lz2_*` 的引用在 dlopen 时由宿主解析；同一宿主进程内只有一份状态（无副本分叉）。
  - 真实 `lvmpsd`/独立宿主同样须 whole-archive 链接两库并 `-rdynamic`（M8 可迁移共享库，保持契约）。
- **初材源/产物约定（覆盖报告 §4）**：
  - 初材插件包装源：`src/v111/plugins/initial/kplug_{meta_loader,kernel_auth,type_system,decider_cic,base_checkers,base_types,constraint}.c`；**从 `V111_SRC` 自动发现中排除 `src/v111/plugins/**`**（包装源不作为库对象编译，避免重复入口符号）。
  - 服务实现代码放各 lane 模块目录（`src/v111/kernel/{type,auth,constraint,protocol}/**`、`src/v111/cic/**`、`src/v111/initial/**` 等）并编入宿主库；包装源只导出入口 `lvmps_kernel_plugin_v1` 与对应 ops 符号（可调用宿主导出的内部实现）。
  - 产物：`$(BUILD)/v111/kplug/kplug_<name>.so`（7 个）；`make v111-plugins` 构建；`LVMPS_V111_KPLUG_DIR` 宏默认 `$(abspath $(V111_BUILD)/kplug)`，探针亦可用同名环境变量覆盖。
  - 用户示例 C 插件：`examples/v111/user_plugin_demo.c`（或测试夹具）；单独构建为 `.so`（`-fPIC -shared -Iinclude`，不链接宿主库；仅用公共 user ABI/env），产物目录 `$(BUILD)/v111/examples/`（构建规则由 build owner 定）。
  - 失败注入：探针复制真实 `kplug` 目录到 `/var/tmp` 后损坏/移除后序 `.so`，设 `LVMPS_V111_KPLUG_DIR` 指向副本；不改仓库构建产物。
- **构建 owner 任务**：`m0-contract` 承接 task-21（在 task-20 CIC 构建之上）：`v111-plugins` 目标、`plugins/initial` 排除、tests/probes 链接 flags、`LVMPS_V111_KPLUG_DIR`、harness 更新；`m1-verifier` 的探针按本裁定改为 whole-archive 两库 + `-rdynamic`（不再假设 `liblvmps_v111.so`）。

## 3 M1 实现 lane 与写区（lead 派发）

| 任务 | 责任 | 写区 | 交付 |
|---|---|---|---|
| task-21（build） | m0-contract | `Makefile`、`scripts/**`、`tests/v111/harness/**`、`v111-m1-build-report.md` | kplug 构建/链接；不提交 |
| task-22（init） | m1-init | `src/v111/initial/**`、`internal/initial/**`、`tests/v111/unit/m1_initial_*`、`negative/neg_m1_initial_*`、`adversarial/adv_m1_initial_*`、报告 | 初材 catalogs/plan/validate、group load/seal/失败逆序清理、services 绑定；与各服务 ops 对接 |
| task-23（types） | m1-types | `src/v111/kernel/type/**`、`internal/type/**`、`src/v111/plugins/initial/kplug_{type_system,base_types,base_checkers}.c`、tests `*_m1_type*`、报告 | 类型注册/检查器宿主/基础类型与检查器/CIC 最小接入/seal |
| task-24（auth） | m1-auth | `src/v111/kernel/auth/**`、`kernel/constraint/**`、`internal/{auth,constraint}/**`、`src/v111/plugins/initial/kplug_{kernel_auth,constraint}.c`、tests `*_m1_auth*`、`*_m1_constraint*`、报告 | 内核默认授权最小、允许视图编译/安装、默认拒绝/缺绑失败关闭 |
| task-25（loop） | m1-loop | `src/v111/kernel/protocol/**`（meta_loader 最小）、`internal/meta/**`、`src/v111/plugins/initial/kplug_meta_loader.c`、`examples/v111/**`、tests `*_m1_loop*`、报告 | 用户 C 插件加载/取目标/取检查器、受限任务闭环、C 直接插件示例 |
| task-18（cic） | m1-cic（继续） | 既有写区 + `src/v111/plugins/initial/kplug_decider_cic.c` | decider_cic 包装/导出；与类型系统对接 |
| task-19（verify） | m1-verifier | 既有写区 | 按冻结头与 kplug 约定适配探针；真实 ABI |

- lane 间只经冻结公共头/服务 ops/宿主导出符号协作；公共头/Makefile/scripts 仅 L0/lead；构建锁与独立 BUILD 继续；不得桩/假通过；不提交。
- 依赖：tasks 22–25 可并行开发；集成依赖 task-21 构建、m1-cic decider、各 ops；初材加载顺序按冻结头。
- M1 出口：lead 复跑 `v111-test`/`v111-check`/`v111-harness`/锁/文档；`m1-verifier` 真实 ABI（初材顺序/失败清理、类型根/检查器、CIC 判定、默认授权/约束、C 插件/任务闭环、故障）；未覆盖项登记。

## 4 未覆盖（保留）

- M1 仅受限模式/内核默认授权最小/LV_EFFECT_NONE/facts 空；用户授权绑定、非受限、STATE/EXTERNAL 处置、outbox、持久故障、类型快照/恢复、完整 CIC 判定池、协议/装配、Python、跨进程、隔离、性能/TSan 属后续。
- 旧 309 项不计入 v1.11 证据；M1 通过不等于 MPS 整项或生产可用。


## 契约变更 L0-03（2026-12-18，M1 实现期发现）

- 问题：`lv_checker_ops` 注释/冻结语义要求声明预算，但结构缺 `budget` 字段；`lv_checker_record.budget` 又要求非零，导致 USER checker 只能被赋任意默认预算。
- 裁定：L0-03 补丁：`include/lvmps/plugin/checker.h` 的 `lv_checker_ops` 增加 `lv_checker_budget budget`（位于 content_hash 之后、dependencies 之前）；checker 在 ops 中声明 steps/bytes/depth（非零），type system 校验并复制到 record/binding，不提供隐式默认；base checker 同样在 ops 中声明。
- 影响：m1-types 实现/测试、m1-verifier checker 夹具、type system 校验；不改变其它公共契约/服务语义；M1 头需重跑 `v111-check`。
