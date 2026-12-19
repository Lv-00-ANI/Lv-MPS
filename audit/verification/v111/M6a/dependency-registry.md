# M6a 独立验证依赖登记（dependency-registry）

本登记覆盖 M6a 独立探针/运行器实际引用的外部依赖与边界；未登记的隐式依赖不得作为证据前提。对应 T5 MPS-18 的登记口径（M6a 切片）。

| 类别 | 依赖 | 用途/引用点 | 可替代/限制 |
|---|---|---|---|
| 运行环境 | WSL2 Ubuntu 22.04 Linux（GCC 11.4、GNU Make、CPython 3.10） | 构建/运行真实 ABI 探针；env.md 记录 uname/gcc/make/git/python | Windows 结果不作 Linux 验收 |
| 构建 | `make BUILD=/var/tmp/lv-mps-m6av/lib v111-build v111-cic v111-plugins`；`scripts/compile_check.sh` | runner real-abi 后端的构建/探针编译 | 私有 BUILD，不写仓库构建产物 |
| 公共 ABI 符号入口 | `lvmps_store_ops_v1()`、`lvmps_faults_ops_v1()`、`lvmps_effect_ops_v1()`、`lvmps_outbox_ops_v1()`、`lvmps_disposal_host_ops_v1()`（零参，文档符号名；头未声明原型，探针 extern） | 取得 ops 表；P01–P05 全部 | 符号缺失 → 探针 blocked（不算通过） |
| 公共 ABI 函数 | `lvmps_arena_create`、`lvmps_boot_generation`、`lvmps_fnv1a64`、`lvmps_err_name/reason_name`、`lvmps_fault_log_create`、`lvmps_fault_emit`、`lvmps_fault_action_from_disposition` | 夹具/独立 FNV 对照/最小投影构造 | 只经 `include/lvmps/**` |
| 存储后端 | `kernel/store.h` posix 后端（lvmps_store_ops_v1()->open，root 在 `/var/tmp/lv-mps-m6av-*/store`，required_durability=AT3）；journal/put_binding 内部使用文件系统同步与系统 git CLI | effect begin/影子/apply/dispose 持久化、outbox 意图/状态/载荷、faults 报告、binding 持久化 | 真实持久化路径依赖 Linux 文件系统 fsync/rename 与 git CLI（store 层 M6b 已登记）；不覆盖断电 |
| 时钟 | 探针注入单调时钟 `m6a_fx_clock`（now/boot_generation 可控）；boot_generation 取 `lvmps_boot_generation()` | 期限/影子期限/outbox deadline、事实 occurred/assigned boot | 确定性；不依赖墙钟 |
| 适配器（probe 内） | `lv_outbox_adapter_ops` 经公共 ABI 注册的真实回调（send/query/compensate 脚本化结果） | P04 驱动真实 outbox 状态机与适配器校验/hold | 非真实网络/外部服务；仅契约级外发语义 |
| 处置 provider / retire guard（probe 内） | `lv_disposal_ops`（v1）、`lv_disposal_ext_ops`、`lv_retire_guard_ops`（hold/release 计数）经公共 ABI 注入 | P03 驱动真实处置宿主 | 非真实用户 .so、非真实 M3 元数据 provider/retire guard 服务 |
| 临时存储 | `/var/tmp/lv-mps-m6av-*`（fixture mkdtemp；probe 退出时自行清理；runner 证据只写 `audit/verification/v111/M6a/runs/`） | scratch 根/探针编译输出 `/var/tmp/lv-mps-m6av/bin` | 不写仓库源码树 |
| 无网络 | 探针/runner 不使用 socket/curl/wget/http；P06 静态核对 | — | 真实外部服务/GitHub 为 U2/U4 未覆盖 |
| 断电/介质 | 未使用真实块设备断电注入；未使用 `LVMPS_STORE_FAULT` 故障注入环境变量（当前探针通过无 store/容量/期限等公共路径验证失败诚实） | — | 断电 U3 未覆盖；外推禁止 |

## 未使用/未依赖

- 未依赖实现内部头/实现测试/旧 expected.json/旧 309 计数/`src/runtime`。
- 未依赖 M5 revocation / M6b recovery / M6c host 服务；M6a 探针不调用它们（与 m5-revocation 报告所述联调属 M5 独立验证范围）。
- 未依赖 `external/` 或 CIC 内核（v111-cic 只由 make 构建链引入，不影响 M6a ops）。
