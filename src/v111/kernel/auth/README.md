# src/v111/kernel/auth/ — 内核默认授权服务（M1 最小，task-24）

- **状态**：M1 已实现并接入初材 `kplug.kernel_auth`（`src/v111/plugins/initial/kplug_kernel_auth.c`）；`tests/v111/unit/m1_auth_*`、`negative/neg_m1_auth_*`、`adversarial/adv_m1_auth_*` 覆盖。证据见 `audit/implementation/v111-m1-auth-report.md`。
- **职责（M1）**：显式 `LV_AUTH_BINDING_KERNEL_DEFAULT` 绑定/查询/解绑/统计（`lv_kernel_auth_ops`）；fast AUTH gate hook 校验绑定版本元组（`auth_version`/`binding_gen`/`task_gen`）；缺绑/不一致/非默认/服务销毁后一律失败关闭（`E_UNJUDGED/AUTH_MISSING`，零回调、故障事实由 gate 记录）。允许集合/类型判定分别由 `kplug.constraint` 与 `kplug.type_system` 承担；本服务不固定 grant/ACL/capability 结构。
- **实现**：`auth_service.c`。每实例 `calloc` 状态（ops.ctx==state、锁、计数、256 绑定槽），AUTH hook ctx 为每实例 token；钩子读取无锁（每槽 seqlock + 原子字段，64 次重试后失败关闭），控制面操作串行化；`destroy` 后 token 保留并指向空（M1 gate 无 remove-hook API，陈旧 hook 失败关闭而非 UAF）。
- **接口**：`src/v111/internal/auth/auth_internal.h`（`lvmps_auth_service_create/destroy`）；公共契约 `include/lvmps/kernel/auth.h`。
- **M1 限制/未覆盖**：仅受限模式与显式 kernel-default 最小授权；完整 P/T/B/L、用户授权插件绑定、多来源独立授权/委托、非受限授予/恢复、关键绑定持久化属 M4/M6a/M6b；性能/严格热路径测量属 M8。
- **构建**：源文件由 `Makefile` 自动发现编入 `liblvmps_v111.a`；使用独立 `BUILD` 经构建锁运行 `make BUILD=<dir> v111-build v111-plugins v111-test`。
