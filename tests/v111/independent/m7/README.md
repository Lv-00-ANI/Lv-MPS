# tests/v111/independent/m7 — M7 独立探针

本目录独立于实现方单元测试（`tests/v111/unit/m7_bridge_*` 等）与实现内部预期表，是 M7 的独立验证入口，仅针对 M7 切片；不关闭 MPS-13/17/29 整项，不把旧 309 项计入。

## 运行

```sh
bash tests/v111/independent/m7/scripts/build_standalone.sh /var/tmp/lv-mps-m7
python3 tests/v111/independent/m7/scripts/run_all.py /var/tmp/lv-mps-m7
# 或一键（含 M7 unit/negative/adversarial 与独立探针；不依赖 Makefile）
bash tests/v111/independent/m7/scripts/run_standalone.sh /var/tmp/lv-mps-m7
```
结果写入 `/var/tmp/lv-mps-m7/v111/independent/result.json`（每次运行覆盖；报告记录命令/结果）。独立构建仅编译桥所需切片（bridge + abi + fp + cell/gate），避免受其它 lane 未完成文件影响；仓库 Makefile 集成由 m0-contract/lead 复跑。

## 探针

| 探针 | 独立判据 |
|---|---|
| `probes/m7v_p01_public_bridge.c` | **只用冻结公共头**（bridge.h/abi.h/common.h/fixed_point.h）+ 文档化入口符号；自行按公开线格式构造 INT/HANDLE 字节。核验：C 恒等桥不初始化 CPython 且 INT 回显、Python 单解释器 init/fini、GIL 0/1/0、UTF-8/容器/完整 48B 句柄身份逐字节往返、`lv_mps.Handle` 不可构造（D-M7-01）、写回不足 required/零写入/EFFECT_UNKNOWN、异常与吞预算超时失败关闭、缺失入口 E_NOT_READY、fini 后拒绝调用 |
| `probes/m7v_p02_plugin_roles.c` | 经 M7 服务面 + 公开 plugin ABI：业务插件 outcome/状态导出导入/stale；checker 慢路径与异常/非 OK 失败关闭（不得 LEGAL）；checker 依赖保留（D-M7-02）；auth 非 OK ALLOW 绝不 ALLOW 且失败计入 session failures；disposal 异常/非 OK→FAILED；max_retries≤16 |
| `probes/m7v_p03_strict_hot_crash.c` | A) 真实 gate `STRICT_HOT` + 慢 Python checker hook：`E_NOT_READY/SLOW_PATH_DISALLOWED`，hook/Python trace 计数为 0；B) fork 子进程在 Python 回调中 `os._exit(7)`：子进程以 7 退出，父进程桥独立且仍可调用（证明崩溃隔离依赖进程边界，同进程不谎报恢复） |
| `scripts/run_all.py` 静态检查 | 源文本核验：`Py_Initialize*` 与 `Py_FinalizeEx` 各仅 1 个调用点且都在 bridge_python.c；C 恒等桥 fast path 函数体无 allocator/CPython；公共头无 Python 符号；角色适配强制 SLOW；Handle 显式拒绝 `tp_new`；checker 依赖计数独立保存并写回 ops；C 恒等桥 entry 名在服务头有文档 |

## 不覆盖 / 边界

- 不替代 M3 槽位/交接集成、M4 授权 host、M6a 处置 host、M8 进程隔离/性能；不宣称 MPS-13/17/29 通过。
- 不在探针内测试不可信 Python 的独立进程/最小 OS 权限（M8/user-evidence）；仅证明崩溃进程边界与慢路径分类。
- 原生信号/崩溃的同进程恢复不声称；见 P03-B。
- 探针使用真实 CPython 3.10.12 与真实库；无桩。M7 服务面（bridge_service.h）非公共头，P02/P03 使用之；P01 仅公共头。
