# src/v111/kernel/type/ — kplug.type_system 实现（M1 + M2 + M10 C3）

- **状态**：M1 最小类型系统 + M2 完整类型系统增量已实现（task-23 / task-29）；M10 C3 受治理派生类型注册 + 快照首差异比较已实现（WP-09 / task-82）；无桩、无默认放行。
- **公共契约**：`include/lvmps/type.h`、`include/lvmps/kernel/type.h`（API=3，`_M2=2` 保留；M10 追加 `register_derived_type`/`compare_snapshot` 与纯 helper `lvmps_type_snapshot_first_diff`）、`include/lvmps/plugin/checker.h`。
- **内部头**：`src/v111/internal/type/type_internal.h`（初材包装/宿主导出 helper）、`type_state.h`（M2/M10 内部状态/槽/视图/快照/比较 helper，仅实现与实现侧测试使用）、`type_service_lookup.h`（`lvmps_type_service_lookup(cells,gate,...)`：按真实 CellCore/gate 解析活动 type 服务实例，供 assembly 默认 stage-8 verifier 使用；失败关闭，非公共 ABI）。
- **源文件**：
  - `type_system.c`：检查器/类型注册、根/自洽/构成-依赖对应、ownership（M1 档 + M2 扩展与 content hash）、CIC 判定与证据三元组、seal/stats、get_current_type/TypePin、M10 受治理派生类型注册（复用已注册父类型规范 CIC model bytes；可继承父 USER checker 或绑定新 USER checker；同 register_type 校验/不可变/视图）、内部 type 服务实例注册表、插件生命周期。
  - `type_view.c`：编译检查视图（compile/get/invalidate/revalidate/stats）、CIC 证据变化重编、fast CHECK 门钩子（只用 VALID 视图；STALE→`E_CONSTRAINT_CHANGED`；INVALID 保留精确失败码/预算）。
  - `type_snapshot.c`：规范快照导出/导入（64B 头 + 排序 payload + FNV 哈希；checker 不来自快照；只增/防回退/防复活；VERIFY_ONLY；CIC 重判；原子应用；为新追加类型编译视图）；M10 `compare_snapshot`（只读重导出 + 已验证 anchor 容器 + 精确首差异位置/长度/FNV/容器 snapshot_hash）与纯 helper `lvmps_type_snapshot_first_diff`（无状态/无分配；EQUAL/CONTENT/LENGTH；NULL→`LV_E_INTERNAL`）。
  - `base_checkers.c`：11 项 base-root 检查器（fast/O(1)、显式预算 1024/4096/8）。
  - `base_types.c`：11 项 base 类型目录/注册；全部填充完整 M2 ownership 扩展（每维 holder/rule/flags、action rules、effect attribution）。
- **初材包装**：`src/v111/plugins/initial/kplug_{type_system,base_checkers,base_types}.c`（仅转发入口与 ops 符号，不链接宿主库）。
- **边界**：类型是约束集；检查器只做类型层三态判断，不执行约束/处置；所有权仅声明与可采纳性判断，实际转移/END/授权由内核机制执行。M2 无 checker/type unregister/retire（M3）；无持久化/恢复编排（M6b）；SLOW 检查器注册拒绝（`SLOW_PATH_DISALLOWED`）。
- **证据**：`audit/implementation/v111-m10-type-report.md`（M10 C3）、`v111-m2-types-report.md`（M2）、`v111-m1-types-report.md`（M1）。
- **构建**：`src/v111/**` 自动发现；使用独立 `BUILD` 经构建锁运行 `make BUILD=<dir> v111-test`。
