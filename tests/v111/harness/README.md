# tests/v111/harness — v1.11 契约、构建与测试入口自检

本目录验证 **M0–M10 公共契约（53 头；含 M3 协议/装配/槽位/交接/生命周期/retire/unit、M4 授权/绑定/模式、M5 依赖视图/撤销/补偿、M6a 效果/outbox/处置/完整故障、M6b 存储/恢复/制品/发布、M6c 更新/回滚/代际/控制进程/host/信任隔离、M10 C1–C6 故障 observer/装配五维验证/派生类型/真实 A1/五维所有权/kplug 清单与 WP-13 auth/unit）、构建骨架、CIC/kplug/CPython 构建接入、v111 测试入口与运行器协议**，不是机制内核或 M1–M7 服务实现证据，也不替代独立验证（`tests/v111/independent/` 与 `audit/verification/v111/`）。

| 文件 | 作用 |
|---|---|
| `contract_check.c` | 编译期 `_Static_assert`（错误码/三态/模式/关键结构布局/枚举，M1 契约常量：类型契约/基础类型 ID 与保留区间/ownership 五维/允许视图格式与上界/auth 绑定种类/初材 ID 与 7 项必需集/用户调用 outcome/钩子族位/各服务 ABI 版本；M2 增量：快照容器/上界/导入标志/TypePin/编译检查视图常量、ownership 扩展 flags、`LVMPS_TYPE_SYSTEM_API_VERSION=2`、`kernel/cic.h` 版本/池/缓存/能力/边界常量与 `LVMPS_CIC_EVIDENCE_VERSION=2`、`lv_type_pin`/`lv_check_view_filter` 布局）+ 运行期检查 `src/v111/abi/contract.c` 的纯 helper（名称、`tri_and`、ID 有效性、FNV-1a、时间/到期、ABI 兼容、运行时信息、diag 清空、机制表能力位）与 M1/M2 服务/符号名/诊断 token 字符串；**M3/M4/M6b 增量**：M3 服务 API/协议兼容/槽位/交接/单元枚举与 API/格式常量、M4 绑定/模式/认证 API/格式/能力位、M6b 存储/恢复/制品/发布清单/签名引用常量与魔数静态断言，以及 M3/M4/M6b ops 符号、魔数与诊断 token 运行期字符串检查（合计 **143 checks**）；**M5/M6a 增量**：M5 deps/views/revocation/compensation 与 M6a effect/outbox/disposal/faults 的 API/格式/上界/枚举/默认动作静态断言及 ops 符号/魔数/detail token 字符串检查（合计 **163 checks**）；**M6c 增量**：update/process/host/trust API/记录/上界/枚举/状态/信任与隔离静态断言及 boot_update/control ops 符号、xproc 魔数、代表 detail token 检查（合计 **172 checks**）；**M10 增量**：update API=2/type API=3 版本断言、fault observer/minimal projection、assembly verifier 五维与状态、ownership owner/state/obligation/transfer/END 枚举、A1 exec 状态、manifest 类/flags/loaded flags、snapshot diff、WP-13 auth parent depth/unit cycle chain 断言，以及 ownership ops/诊断 token 检查（合计 **179 checks**）。不调用未实现的机制/M1–M10 服务符号，不伪造通过。 |
| `check-headers.sh` | 每个 `include/lvmps/**/*.h`（共 53 个）单独以 C17 `-Werror` 做语法检查；拒绝公共头中的引号/内部 include；校验必需头集合（M0–M2 26 + M3 10 + M4 2 + M5 4 + M6a 3 + M6b 3 + M6c 4 + M10 1 = 53）；M6c `kernel/{update,process,host,trust}.h` 与 M10 `kernel/ownership.h` 为 kernel-only，不加入 user-surface；强制 user-facing 头（`common.h`/`abi.h`/`type.h`/`bridge.h`/`control.h`/`protocol.h`/`plugin/*.h`，含 M3 `plugin/protocol.h`/`plugin/meta.h`、M5 `plugin/dependencies.h`、M6a `plugin/disposal.h`）不得包含 `kernel/` 或暴露机制表/内部插件环境。M2 `kernel/cic.h`、M3/M4/M6b 内核头为内核层，不暴露 lz2_*。 |
| `run-build-checks.sh` | 31 项构建系统检查（含入口矩阵一致性）：`V111_SRC` 自动发现（仅 `src/v111/**/*.c`，**排除 `src/v111/plugins/**`**，不含 external CIC）与磁盘一致；M1 必需 7 个 `kplug_*` wrapper 齐全；独立自定义 `BUILD` 下 `v111-build`/`v111-check`；v111 库只含发现到的对象、不混入 legacy、不含 external CIC 对象、不含 kplug wrapper 对象；`v111-cic` 只用 C11 flags 编 20 个 external 源到 `obj/cic/*.o` → `libcic.a`（对象列表精确）；缺 `CIC_ROOT` 以 CIC-001 明确失败且不产空库；`v111-plugins` 把每个 `kplug_*.c` 编为 ELF shared `.so`（无 `liblvmps`/`libcic` NEEDED；导出 `lvmps_kernel_plugin_v1`）；`v111-examples` 编 `examples/v111/*.c` 与 `examples/v111/python/*.c`（含 M7 `c_business.so`，检查其未定义 `lvmps_bridge_value_*` 由宿主解析）；**CPython（M7）**：`python3-config --includes` 非空、`scripts/py-check.sh` 校验 `Python.h`/`structmember.h` 与 `--embed --ldflags`、`v111-build` 用 `PY_INC` 编译 `bridge_python*.c`、缺 `PY_CONFIG` 在编译前以 `[py] ERROR`+`PY_CONFIG` 失败且不产归档；样例测试二进制链接 `-Wl,--whole-archive liblvmps_v111.a libcic.a -Wl,--no-whole-archive -rdynamic PY_LIB(-lpython) -ldl -lm -pthread`、动态符号表含 `lvmps_*`/`lz2_*`、NEEDED `libpython`、内嵌 `LVMPS_V111_KPLUG_DIR`/`LVMPS_M7_EXAMPLE_DIR`；`contract_check` 链接 whole-archive + `PY_LIB`；legacy 库不含 v111 对象；自定义 `BUILD` 的 `clean` 只删对应目录；`clean` 拒绝仓库根与仓库内非 `build/` 路径；裸产物/内部目标拒绝；`v111-unit/negative/adversarial/test/plugins/examples` 目标存在；`tests/v111/independent/config/entrypoints.conf` 入口矩阵覆盖全部公开 v111 入口（`v111-build/v111/check/cic/plugins/examples/harness/unit/negative/adversarial/test`）；v111 Makefile 行不引用旧 runner/oracle；调用运行器自检。 |
| `runner-selftest.py` | 在临时 root 中验证 `scripts/run-v111-tests.py` 协议：正例通过/失败、信号/超时、负例精确退出码/具名原因/单结果行/零副作用、缺/坏指令、缺二进制、空套件、`suite=all` 缺套件、混合通过/失败。只验证运行器，不声称机制通过。 |

## 复跑

```sh
make BUILD=/var/tmp/lv-mps-m0 v111-check
make BUILD=/var/tmp/lv-mps-m0 v111-build
make BUILD=/var/tmp/lv-mps-m0 v111-cic
make BUILD=/var/tmp/lv-mps-m0 v111-plugins
make BUILD=/var/tmp/lv-mps-m0 v111-examples
make BUILD=/var/tmp/lv-mps-m0 v111-harness
make BUILD=/var/tmp/lv-mps-m0 v111-test
make lock-test
```

`v111-check`/`v111-harness`/`v111-test` 经构建锁运行；`v111-harness` 内的子 `make` 依赖继承的锁重入（不会与自身死锁）；`runner-selftest.py` 只使用临时 root/build，不触碰仓库 `BUILD`。锁互斥自测独立为 `make lock-test`（不能在持锁的外层 make 内运行，否则等待自身）。

## 与 v111 测试的关系

- `tests/v111/{unit,negative,adversarial}/*.c` 自动发现；`tests/v111/fixtures/*.c` 自动编为 `.so`。约定见 [tests/v111/README.md](../README.md)。
- `v111-test` = `v111-check` + 三个套件；空套件返回 2（不是通过）。实现 lane 尚未落测试时，`v111-unit/negative/adversarial/test` 会显式失败，不会假绿。
- 运行器不读取旧 `tests/negative/expected.json`，不调用 `scripts/run-tests.py`；旧 `make test` 的 309 项是 v1.2 历史回归，不计入 v1.11/M0 证据。

## 边界

- **CPython 3.10（M7）**：`PY_CONFIG ?= python3-config`；`PY_INC/PY_LIB` 来自 `--includes`/`--embed --ldflags`（可由 `make PY_CONFIG=<path> ...` 覆盖）。`V111_SRC_INC`/`V111_TEST_INC` 带 `PY_INC`（桥源与 m7 测试 `#include <Python.h>/<structmember.h>`）；测试与 `contract_check` 的链接在 whole-archive 后带 `PY_LIB`（`-lpython3.10 ...`），fixtures/kplug/examples `.so` 不链 `PY_LIB`。`scripts/py-check.sh` 只读校验 CPython 配置；缺配置在首个 v111 对象编译前失败（`[py] ERROR` + `PY_CONFIG`，无归档）。公共头与 `check-headers.sh` 不使用 CPython include。M7 `c_business.so` 位于 `$(BUILD)/v111/examples/`，Python 示例源在 `examples/v111/python/`（宏 `LVMPS_M7_EXAMPLE_DIR`）。
- 外部 CIC（`external/level-cic-kernel`，只读；CIC-001）由 `scripts/cic-check.sh` 校验存在性，以独立 C11 flags 编为 `$(BUILD)/v111/libcic.a`；`obj/cic/*.o` 仅属于 external CIC，lv-MPS adapter `src/v111/cic/*.c` 编到 `obj/cic_adapter/*.o`。CIC 源不进入 `V111_SRC`/liblvmps 归档；v111 测试与 contract_check 以 `-Wl,--whole-archive liblvmps_v111.a libcic.a -Wl,--no-whole-archive -rdynamic -ldl -lm -pthread` 链接（whole-archive 使全部 `lvmps_*`/`lz2_*` 进入动态符号表）。harness 与 `v111-check`/`v111-harness` 在缺 external 时以 CIC-001 报错退出；构建从不写入 `external/`。
- 初材 wrapper：`src/v111/plugins/initial/kplug_*.c` 被 `V111_SRC` 排除，由 `v111-plugins` 编为 `$(BUILD)/v111/kplug/kplug_<name>.so`（`-fPIC -shared`，不链宿主库；undefined `lvmps_*` 由宿主 `-rdynamic` 动态符号表解析）；M1 必需 7 个（meta_loader/kernel_auth/type_system/decider_cic/base_checkers/base_types/constraint）。harness 会检查完整性；未齐时 harness 报缺失（实现 lane 落盘后自动覆盖）。`examples/v111/*.c` 由 `v111-examples`（及 `v111-plugins`）编为 `$(BUILD)/v111/examples/*.so`（`-fPIC -shared -Iinclude`，不链宿主库）。
- 机制符号（`lvmps_arena_*`、`lvmps_handle_*`、`lvmps_gate_*`、`lvmps_fault_*`、`lvmps_plugin_loader_*` 等）由对应实现 lane 落地；M1 新增声明（`lvmps_base_type_catalog`、`lvmps_initial_catalog`、`lvmps_initial_plan_validate`、`lvmps_boot_load_initial_group`、`lvmps_plugin_loader_resolve` 与各初材服务 ops）由 M1 实现 lane 落地；在此之前独立探针可编译头/做静态断言，链接这些符号会失败，属预期，**不得**以桩函数补齐。
- M1 契约口径（详见 `include/lvmps/README.md` 与 `audit/implementation/v111-m1-contract-report.md`）：`plugin/*`、`type.h`、`kernel/{type,constraint,auth,meta,initial}.h` 为 M1 冻结面；用户 auth/disposal 插件接线分别 M4/M6a；M1 最小闭环使用 `LV_EFFECT_NONE`，默认处置为 gate 拒绝写 BLOCKED 故障事实 + 阻断；7 个初材 .so 与示例 C 用户插件构建规则见 M1 契约报告（由 build owner 承接）。
- M2 契约口径（详见 `include/lvmps/README.md` 与 `audit/implementation/v111-m2-contract-report.md`）：`type.h`/`kernel/type.h` 为追加式增量（M2 ownership 扩展、快照容器、TypePin、编译检查视图、9 个新 ops；`LVMPS_TYPE_SYSTEM_API_VERSION=2`），`kernel/cic.h` 为 M2 新内核层头（CIC 判定池/缓存/配置/边界能力观察面；M1 `lvmps_decider_cic_v1` 不变）；`constraint/auth/meta/initial` 的 M1 字段与语义不变（meta/constraint 仅注释澄清）。M2/M3/M4/M6b 服务实现与独立验证尚未由本 harness 调用或证明；本 harness 只做编译期/符号名/头自包含/构建/链接检查，不调用未实现服务符号，不伪造通过。M3/M4/M5/M6a/M6b 头冻结与裁定见 `audit/implementation/v111-{m3,m4,m5,m6a,m6b}-contract-{report,review}.md`；统一登记见 `audit/implementation/v111-m3m4m6b-integration-report.md`、`audit/implementation/v111-m5m6a-integration-report.md`、`audit/implementation/v111-m6c-integration-report.md` 与 `audit/implementation/v111-m10-integration-report.md`。
- 测试运行器/负例协议只保证“正常启动 + 精确退出码 + 具名原因 + 零副作用声明”；真实零副作用与契约行为由测试断言及独立验证另行核对。
