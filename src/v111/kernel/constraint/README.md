# src/v111/kernel/constraint/ — 约束服务与编译允许视图（M1 最小，task-24）

- **状态**：M1 已实现并接入初材 `kplug.constraint`（`src/v111/plugins/initial/kplug_constraint.c`）；`tests/v111/unit/m1_constraint_*`、`negative/neg_m1_constraint_*`、`adversarial/adv_m1_constraint_*` 覆盖。证据见 `audit/implementation/v111-m1-auth-report.md`。
- **职责（M1）**：`compile`/`install`/`get_binding`/`uninstall`/`stats`（`lv_constraint_ops`）；编译视图不可变、版本化（view_id/view_version/view_epoch 单调，content_hash=对格式+规范排序条目的 FNV-1a 64）；fast CHECK gate hook 执行允许集合：DENY 优先、显式空集与越界 → PROBLEM/OUT_OF_SCOPE、缺键 → UNDECIDABLE/MISSING_COVERAGE、匹配 allow 且 reserved_units≤max_units（0=无限）→ LEGAL；请求版本与已安装绑定不符 → UNDECIDABLE/VERSION_MISMATCH（提交点复核由 gate 返回 E_CONSTRAINT_CHANGED）。不固定 grant/ACL/capability/P/T/B/L 结构。
- **实现**：`constraint_service.c`。每实例 `calloc` 状态（ops.ctx==state、锁、视图表 256、条目池 4096、绑定表 256、计数），CHECK hook ctx 为每实例 token；视图发布后不可变、读无锁（published acquire）；绑定读取用每槽 seqlock+原子字段（64 次重试失败关闭）；容量耗尽显式 `E_POOL_FULL/CAPACITY`；`destroy` 后 token 置空，陈旧 hook 失败关闭。
- **接口**：`src/v111/internal/constraint/constraint_internal.h`（`lvmps_constraint_service_create/destroy`）；公共契约 `include/lvmps/kernel/constraint.h`。
- **M1 限制/未覆盖**：M1 键为 (effect_kind, target_type)（无协议 op-kind；M2/M3 扩展）；STATE/EXTERNAL 仍受 M0 gate 处置引用/版本/hook 要求约束（M6a）；P/T/B/L 多来源授权与模式属 M4；类型层判断仍在 `kplug.type_system`；性能/严格热路径测量属 M8。
- **构建**：源文件由 `Makefile` 自动发现编入 `liblvmps_v111.a`；使用独立 `BUILD` 经构建锁运行 `make BUILD=<dir> v111-build v111-plugins v111-test`。
