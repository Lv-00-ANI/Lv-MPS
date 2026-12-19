# O9 静态面、独立性与范围诚实

- 来源：AGENTS.md §8/§9（验证独立、反例/对照、证据范围、不把旧测试当当前证据）；D13 v1.11 §11（公共 ABI 边界、不暴露内部指针）；P-013 D9；T5 §1–§2（白盒仅结构/可达性；隔离/证据口径）；M3/M4 独立验证方法（探针只 include 公共头、不复用实现预期表/旧 309、planning 非验收）。
- 探针：M7-P10（静态）、M7-P11（运行器自检）。

## 检查项

| 编号 | 独立性/范围不变量 | 观察方式 |
|---|---|---|
| I1 | 探针源 include 面：仅 `include/lvmps/**`、`internal/bridge/bridge_service.h`（M7 文档化服务面）、本地探针头、标准/CPython 头；无其它 `src/v111/internal`、无实现 `.c` include | P10 源扫描 |
| I2 | 探针/夹具/运行器不读取实现方测试、旧 `tests/negative/expected.json`、旧 309、m7-bridge 自建 `tests/v111/independent/m7/**`；不把其断言当 oracle | P10 源扫描；P11 运行器自检 |
| I3 | 静态唯一解释器：`src/v111/**/*.c` 去注释后 `Py_Initialize*`=1、`Py_FinalizeEx`=1 且仅在 `bridge_python.c`；其它源无初始化调用 | P10 |
| I4 | C 恒等桥 FAST：`bridge_c_session_invoke` 函数体无 `malloc/calloc/realloc/free/Py_`；`bridge_core.c/bridge_value.c/bridge_handover.c` 无 CPython API；公共头 Python-free | P10 + P04 运行 |
| I5 | 角色适配源强制 SLOW 且 fast 声明被拒；`lv_disposal_ops` 无 allow/exempt/delete；公共头/句柄无 trust 字段或模式→信任推导 | P10 + P07 |
| I6 | 计划/oracle O1–O10 齐全且溯源 D13/P-013/T5/架构 §12；每个 case 注释 oracle 编号；oracle 不引实现预期表 | P10 |
| I7 | 范围诚实：结果/报告明确 M7 切片、不关闭 MPS-13/17/29 或 G6/G7/G3、未覆盖 U6/U9/M8、旧 309 不计；planning run 非验收；not run 不计通过 | P10 + result.json + report |
| I8 | 写区/运行时：探针与运行器只写 `/var/tmp` 与本 run 目录；不修改实现/公共头/Makefile/旧树/external/D13；不提交 | 运行器检查/报告；git 状态记录（不据其他 lane 的 dirty 推断） |
| I9 | 每次真实 run 记录 tree_hash、lib SHA、探针/夹具 SHA、命令、环境；run 目录只增不改 | P11 + result.json/env.md |

## 反例/对照

- 反例：探针读取实现内部表/实现测试预期作为判据；引用 m7 自建 independent → 违例（独立性缺陷，结果不可作 signoff）。
- 反例：公共头出现 Python.h/PyObject 或桥服务头进入 include/lvmps → 违例。
- 反例：出现第二个 Py_Initialize/Py_Finalize 调用点 → 违例。
- 反例：结果把 planning/未执行计为通过，或把 legacy 309 计入 v1.11 → 违例。
- 对照：静态扫描同时检查到已知合法模式（如 `bridge_python.c` 单点、角色 SLOW、C fast 无分配），证明检查器不是恒真/恒假；P11 变异对照验证假 pass 会被拒。

## 边界

- 静态扫描是结构/可达性辅助，不替代运行证据；不能证明任意未扫描文件路径无问题。
- 不通过 git 历史证明“未修改仓库”（其他 lane 并行修改同一工作树）；以本代理写区清单 + 运行器写路径 + 报告声明为准，并在 result.json 记录快照。
- 旧 309 不执行、不计入；不把其通过当任何证据。
