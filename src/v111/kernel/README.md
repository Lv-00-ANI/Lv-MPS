# src/v111/kernel/ — 内核插件与最小执行核心

本目录按 D13 v1.11 / P-013 的模块划分放置内核组件实现。**M0.1 仅目录与 README 占位**；真实实现由各 lane 按任务板落地，禁止假桩/假通过。

- **最小执行核心（MK）**：`cell/`（CellCore/门提交/最小故障落盘）、`sched/`（最小调度原语）。这些不变量不可委托给插件，但实现可复用公共头与内部头。
- **内核 C 插件**（由内核授权插件管理、用户不可直接替换、随内核更新/自举路径替换）：`type/`、`auth/`、`constraint/`、`resource/`、`protocol/`、`lifecycle/`、`dep/`、`effect/`、`outbox/`、`fault/`、`store/`、`bridge/`、`diag/`；初始材料为 `meta_loader`、`kernel_auth`、`type_system`、`decider_cic`（在 `cic/`）、`base_types`、`base_checkers`、`constraint`、`boot_update`。可合并 .so，但逐组件登记身份/版本/Cell/权限/状态机，不得合并权限或状态。
- **固定点**在 `src/v111/fp/`；**供给原语**（C 插件装载、git、初始引导）在 `src/v111/boot/`；**CIC 前端/适配**在 `src/v111/cic/`；**宿主/进程**在 `src/v111/host/`。
- **公共 ABI**：只用 `include/lvmps/`；内部头放 `src/v111/internal/<module>/`，不得被公共头包含。内核插件 ABI 在 `kernel/plugin.h` + `kernel/mechanism.h`；用户插件 ABI 在 `plugin/`，二者不得混用。
- **回调与锁**：门提交点只做版本复核/预留/票据；hook/目标回调/插件 init-fini 不在锁内；不得持锁调用解释器/桥/外部 I/O。
- **内核身份不豁免**：内核插件同样作为 Cell 受类型/所有权/授权/门/生命周期约束；不得另造状态机或隐式超级权限。
- **构建**：源文件由 L0 显式加入 `V111_SRC`；每 lane 使用独立 `BUILD`；证据写入 `audit/implementation/v111/`（或按任务板）。
