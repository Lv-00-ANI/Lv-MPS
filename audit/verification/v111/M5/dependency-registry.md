# M5 独立验证依赖登记（dependency-registry）

| 依赖 | 用途 | 来源 | 独立性说明 |
|---|---|---|---|
| `include/lvmps/kernel/deps.h`、`views.h` | D/R/V、两索引、刷新、发布、视图 | 冻结公共头 | oracle 由头文字转写 |
| `include/lvmps/kernel/revocation.h` | 撤销编排/策略/报告/恢复 | 冻结公共头 | 同上 |
| `include/lvmps/kernel/effect.h` | 贡献状态/模板/独立性证据/dispose 结果；探针 effect 替身的契约 | 冻结公共头（M6a） | 只使用类型/枚举/ops 签名；不 include M5 实现 |
| `include/lvmps/plugin/dependencies.h` | 用户声明/暴露/补偿适配器 ABI | 冻结公共头 | 同上 |
| `include/lvmps/plugin/plugin.h`、`kernel/plugin.h` | 用户/内核插件描述符、环境 | 冻结公共头 | 包装装载最小依赖 |
| `include/lvmps/common.h`、`kernel/gate.h`、`kernel/recovery.h` | 基础类型/effect_kind/resolution | 冻结公共头 | 同上 |
| `lvmps_deps_ops_v1()`（`kplug_deps.so` 导出） | 真实 deps 服务 | `make v111-plugins` 产物；`dlopen`+`lvmps_kernel_plugin_v1()->init(env)` | 公共 ops 符号；plugin env 结构来自公共 `kernel/plugin.h` |
| `lvmps_revocation_ops_v1()` | 真实撤销服务 | `liblvmps_v111.a` 直接库符号（头/契约声明可选扩展符号） | 公共符号 |
| `lvmps_deps_host_*`（`lv_deps_host_config/register/compensate/query_compensation/exposure_publication/unregister/list_plugins/...`） | 扩展宿主黑盒验证 | `liblvmps_v111.a` 库符号；公共头未声明，签名登记在探针本地 `m5_deps_host_api.h`（来源：内部头 `src/v111/internal/deps/deps_plugin_host.h` 的导出符号；探针不 include 内部头） | **非公共 ABI 集成面**：只验证行为契约；不宣称公共 ABI 稳定性；报告显式登记 |
| `lvmps_fnv1a64` | 独立 FNV 复算（校验摘要/哈希） | 公共 `common.h` 声明 | 探针模型另有独立实现用于对照 |
| `/var/tmp/lv-mps-m5v-*` | scratch | 探针 mkdtemp | 不写仓库构建产物 |
| D13 v1.11 §4.5–4.6/§5.5/§8.4–8.6/§9/§10.3/§20、T5 MPS-03/09/10/36/37/38、架构 §9 | 语义 oracle 依据 | 生效文档/规划 | 非实现预期表 |
| `audit/implementation/v111-m5-*-report.md`、`v111-m5-contract-review.md` | 了解已知歧义/裁定与范围 | 实现侧报告 | **不作预期来源**；oracle 以头文字优先，裁定分歧记录于 report |

显式不依赖：`tests/v111/unit|negative|adversarial`（实现测试）、旧 `tests/negative/expected.json`、旧 309 结果、实现内部头/状态表。
