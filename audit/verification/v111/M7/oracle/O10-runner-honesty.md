# O10 运行器与诊断诚实自检

- 来源：AGENTS.md §8（负例精确、超时/信号不算成功拒绝、未执行不计通过）；T5 §1 (1.4)（负例四条件、退出码信封、零判据失败、证据缺失不掩盖）；M3/M4 独立验证运行器约定（run 只增、计数公式、后置校验、blocked-only）。
- 探针：M7-P11（Python；非验收）。

## 不变量

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | 零判据/空检查 → fail；expected==checked+blocked 且 checked==passes+failures+failures 不平 → fail；checked==0 → fail | 构造假 summary 调分类函数 |
| I2 | 负例四条件：非零退出**且**具名 reason **且**零副作用 **且** 非超时/信号/启动失败 才算成功拒绝；缺一即 fail | 单元自检各缺项 |
| I3 | 超时/信号/启动失败不判通过；探针 summary verdict=pass 但 timeout/signal/start_error/blocked/failures>0/expected≤0/checked≤0 时后置校验降级 fail | 合成 JSON 注入 |
| I4 | blocked-only → blocked；出现 fail → fail；全 pass → pass；退出码 0/1/2 语义一致 | 合成 |
| I5 | 未知/缺失探针源 → blocked（不静默跳过/不判 pass）；编译失败 → blocked；构建失败 → 全部真实探针 blocked | 运行器逻辑 + 自检 |
| I6 | run 目录独占创建、不覆盖既有 run（存在即退出 3）；证据 append-only | 自检（临时目录） |
| I7 | 变异对照：假 pass（计数字段一致但退出码非 0/信号/带 fail case）被后置校验拒绝；负例分类器对“仅非零退出”判 fail | 自检 |
| I8 | result.json 包含 run/backend/target(git commit/tree_hash/lib SHA)/probes/cases/exit_criteria/mps_slice/legacy_309_counted=false/uncovered；probes 排序稳定 | 自检检查键 |

## 反例/对照

- 反例：超时被记为拒绝成功；崩溃/信号被记为拒绝成功；空循环 0 检查报 pass → 运行器必须判 fail。
- 反例：重跑覆盖旧 run 目录 → 违反 append-only。
- 对照：合法完整 pass summary 被接受；真实探针正常输出被正确计数。

## 边界

- 自检只验证运行器/分类逻辑，不构成实现验收证据；planning run 仅跑 P10/P11。
- 运行器不修改探针输出；只做后置校验与归类。
