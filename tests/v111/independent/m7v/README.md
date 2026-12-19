# tests/v111/independent/m7v — M7 独立验收探针（M7.V / task-51）

本目录是 M7 独立验证代理（m7-verifier）自建的探针/夹具/运行器，独立于：

- 实现方测试 `tests/v111/{unit,negative,adversarial}/m7_bridge_*` 及其预期表；
- m7-bridge 自建的 `tests/v111/independent/m7/**`（本任务不复用、不读取作为 oracle）；
- 旧 309 项与旧 `tests/negative/expected.json`。

观察面：冻结公共头 `include/lvmps/**`、M7 文档化服务面
`src/v111/internal/bridge/bridge_service.h`（非公共头；契约注释声明供 kplug
包装/测试/独立探针使用）、探针本地头、真实 `liblvmps_v111.a`、真实
CPython 3.10、探针自建 Python/C 夹具、进程级事实（GIL/初始化/退出码/trace）。

## 运行

```sh
# 规划/静态自检（非验收；仅 M7-P10/P11）
python3 tests/v111/independent/m7v/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m7v-plan

# 真实 ABI（实现 lane 停写、lead 冻结快照后；以新 run-id 生成证据）
make -s -j8 BUILD=/var/tmp/lv-mps-m7v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m7v/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m7v
```

`run_all.py` 只在 `audit/verification/v111/M7/runs/` 新建独占 run 目录（不覆盖），
构建在 `--build-root` 指定的独立 ext4 目录；探针运行时仅写 `/var/tmp` 与 run
目录，不改仓库。

## 探针

| 探针 | 独立判据（oracle） | 主 EU |
|---|---|---|
| `probes/m7v_p01_lifecycle.c` | 自有解释器单例/多会话/非属主 finalize 拒绝/close 拒绝/重复 fini/重 init/静态默认入口（O1） | EU1 |
| `probes/m7v_p02_borrowed.c` | 宿主已初始化→借入不 finalize；宿主已有 `lv_mps`→init 失败关闭不覆盖；移除后可借入；桥 fini 后宿主仍可用（O1） | EU1 |
| `probes/m7v_p03_gil_refs.c` | 调前/调后无 GIL、Python 内持 GIL、sleep 期间他线程进入；哨兵引用/GC 有界；异常/KI/SystemExit 失败关闭且可恢复；缺失入口未执行；超时 budget_kind；清理（O2） | EU2 |
| `probes/m7v_p04_value_handle.c` | 独立编码器逐字节对照；kind 0..7、UTF-8、MAP 规范序/畸形/超限；48B 句柄逐字段身份；重复/暂存/未持有输出拒绝；Handle 只读不可构造；C 恒等桥 FAST 不初始化 CPython（O3） | EU3 |
| `probes/m7v_p05_writeback_mode.c` | 写回不足 required/零写入/无部分输出/EFFECT_UNKNOWN/业务效果确已发生；恰好容量成功；模式违规拒绝且 Python trace=0；对照（O4） | EU4 |
| `probes/m7v_p06_crosslang.c` | C 直接插件与 Python 插件基线一致；C→Python/Python→C 交接 commit；import/export/prepare 失败零半状态可恢复；abort 失败不谎报；retire 失败 committed/retire_pending；零未记录效果（O5） | EU5 |
| `probes/m7v_p07_roles.c` | 业务 outcome/异常；checker/auth/disposal 强制 SLOW、fast 声明拒绝、三态与失败关闭（绝不 LEGAL/ALLOW，非法 outcome→FAILED）、预算/超时；无 allow/exempt/delete（O7） | EU6 |
| `probes/m7v_p08_detach_unload.c` | init 失败仍 fini；fini 失败 UNLOAD_FAILED 可重试且期间拒绝调用；在途 unload E_DRAINING 不丢状态；会话 fini 活动插件 E_NOT_READY/在途 E_DRAINING；stale（O6） | EU7 |
| `probes/m7v_p09_strict_hot_fork.c` | 真实 gate STRICT_HOT 慢 checker/auth hook 拒绝且 Python trace=0/包装=0；非 strict 对照 trace=1；快 hook 通过；准入前拒绝不触达 Python 业务目标；fork 子进程 os._exit 后父进程桥独立可用（O8） | EU8 |
| `scripts/static_surface_probe.py`（M7-P10） | 静态面/独立性/唯一解释器调用点/FAST 无分配/公共头 Python-free/SLOW 强制/范围诚实（O9） | EU9 |
| `scripts/runner_selftest.py`（M7-P11） | 运行器/计数公式/负例四条件/超时信号/假 pass 后置校验/run 只增/变异对照（O10） | EU10 |

探针注册表：`config/probes.conf`（11 项）；探针清单/证据口径见
`audit/verification/v111/M7/acceptance-plan.md`，当前结果与缺陷见同目录 `report.md`。

## 当前结果（2026-12-19）

- 正式 signoff run：`audit/verification/v111/M7/runs/20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01/`；
  冻结树 tree_hash `897efd7422287c78`、lib SHA `88cdd725…`；**11/11 探针、363/363 case 全 pass**（EU1–EU10 全通过；`legacy_309=false`）。
- 验证期间独立发现并闭环：D-M7-01（`lv_mps.Handle` 可从 Python 构造）、D-M7-02（Python checker 依赖丢失）、D-M7-03/04（failures/writeback_short 统计）、D-M7-05（C 恒等桥 entry 文档缺口）；详见 `report.md` §5。
- M7 切片不关闭 MPS-13/17/29 整项或 G6/G7/G3 门；不宣称生产可用。

## 夹具（探针自建，不用 examples）

- `fixtures/m7v_py_calls.py`：raw invoke 入口（echo、GIL 观测、sleep、异常/KI/SystemExit、ref 哨兵、句柄暂存/重复/交换/别名/只读探针、os._exit 崩溃）。
- `fixtures/m7v_py_business.py`：业务插件（8 字节 LE 计数状态；init/fini/call/export/import/prepare/drain/commit/abort/retire 故障旋钮）。
- `fixtures/m7v_py_checker.py`、`m7v_py_auth.py`、`m7v_py_disposal.py`：慢路径角色（合法/拒绝/异常/非 OK/矛盾组合/预算/超时）。
- `fixtures/m7v_py_*_fast.py`：声明 `path_class="fast"` 的负例角色（装载必须被拒）。
- `fixtures/m7v_c_business.c`：公开 user plugin ABI 的 C 直接业务插件（8 字节 LE 状态；供 C↔Python 交接）。

测试旋钮（`M7V_KNOB_FILE`）与 trace（`M7V_TRACE_FILE`）仅测试注入，不是权限/
信任来源；探针在解释器启动前设置环境变量，夹具每次调用读取文件。

## 边界

- 不替代 M3 槽位/生命周期/服务代、M4 auth host、M6a 处置 host、M6b 持久化/恢复、M8 隔离/性能；不宣称 MPS-13/17/29 整项通过，不宣称生产可用。
- 详见 `audit/verification/v111/M7/acceptance-plan.md` 与 `report.md`。
