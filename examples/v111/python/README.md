# examples/v111/python — M7 Python 桥示例

本目录是 M7 Python 桥的真实示例（非桩）；`build_standalone.sh` 与仓库 `v111-examples` 均可构建其中的 C 插件。

| 文件 | 用途 |
|---|---|
| `py_calls.py` | raw invoke 入口函数：值/字符串/字节/容器/句柄往返、GIL 观测、异常/KeyboardInterrupt/SystemExit、预算吞异常、引用计数、`os._exit` 崩溃探针、`lv_mps.Handle()` 不可构造探针（D-M7-01） |
| `py_business.py` | 业务用户插件：`call(request)` 显式 outcome、状态导出/导入（8 字节 LE 计数器）、prepare/drain/commit/abort/retire |
| `py_echo_plugin.py` | 业务插件：回显参数（含 Handle）以验证插件调用路径的句柄身份账 |
| `py_checker.py` | 慢路径 Python checker（`CHECKER` 元数据、合法/问题/不可判定/异常/预算/畸形结果） |
| `py_checker_deps.py` | checker 声明 2 项依赖（`kplug.base_checkers`、`example.user.checker.extra`），验证依赖在 ops 中保留（D-M7-02） |
| `py_checker_bad_dep.py` | 负例：依赖 `min_version=0` 非法，装载在 init 前以 `E_TYPE_MISMATCH` 拒绝 |
| `py_checker_fast.py` | 负例：声明 `path_class="fast"`，桥在装载时拒绝（`E_TYPE_MISMATCH`） |
| `py_auth.py` | 慢路径授权插件（allow/deny/undecided/wait/rebind、非 OK ALLOW、矛盾组合、observe） |
| `py_disposal.py` | 慢路径处置插件（handled/deferred/failed、异常、非 OK、畸形） |
| `c_business.c` | C 直接业务插件（公开 user ABI；与 `py_business.py` 同一计数器协议与 8 字节状态）；供 C↔Python 替换对比 |

## 测试旋钮（仅示例/测试，不是权限或信任来源）

测试在 CPython 启动前设置 `LVMPS_M7_KNOB_FILE=<file>`（以及 `LVMPS_M7_TRACE_FILE`），之后通过重写文件注入失败/模式；原因是 `os.environ` 是启动快照，不反映 CPython 启动后的 C `setenv`。插件每次调用读取 knob 文件。旋钮包括：

- business：`LVMPS_M7_PY_INIT_FAIL`、`LVMPS_M7_PY_FINI_FAIL`、`LVMPS_M7_PY_CALL_RAISE`、`LVMPS_M7_PY_CALL_SLEEP`、`LVMPS_M7_PY_CALL_OUTCOME`、`LVMPS_M7_PY_CALL_STATUS`、`LVMPS_M7_PY_CALL_NO_DICT`、`LVMPS_M7_PY_CALL_NO_OUTCOME`、`LVMPS_M7_PY_CALL_BAD_OUTCOME`、`LVMPS_M7_PY_IMPORT_FAIL`、`LVMPS_M7_PY_COMMIT_FAIL`、`LVMPS_M7_PY_ABORT_FAIL`、`LVMPS_M7_PY_RETIRE_FAIL`
- checker：`LVMPS_M7_PY_CHECK_MODE`（legal/problem/undecidable/raise/malformed/bad_verdict/status_undecidable/budget_steps/budget_depth/slow）、`LVMPS_M7_PY_CHECK_SLEEP`
- auth：`LVMPS_M7_PY_AUTH_MODE`（allow/deny/undecided/raise/invalid/allow_nonok/problem_allow/legal_deny/wait/rebind/policy）、`LVMPS_M7_PY_AUTH_SLEEP`
- disposal：`LVMPS_M7_PY_DISP_MODE`（handled/deferred/failed/raise/invalid/nonok/legal）、`LVMPS_M7_PY_DISP_SLEEP`

## C 示例构建

```sh
gcc -std=c17 -O2 -g -Wall -Wextra -Werror -fPIC -shared -Iinclude \
    examples/v111/python/c_business.c -o /var/tmp/lv-mps-m7/v111/examples/c_business.so
```
`lvmps_bridge_value_encode_int/decode_int` 由宿主在 dlopen 时解析（whole-archive + -rdynamic / -rdynamic 宿主），`c_business.so` 不链接宿主库。状态导出/导入为 8 字节小端计数器（与 `py_business.py` 一致），是版本化序列化值而非指针。
