# O1 唯一 CPython 解释器生命周期与属主

- 来源：D13 v1.11 §11（跨语言）、§14；P-013 D3/D6/D9；架构报告 §12.3（T1 F4 唯一解释器生命周期）；T5 MPS-13（观察载体：解释器持有者、GIL 状态；负例：借用解释器被实例关闭、解释器所有权被抢、解释器启动失败被当成功）；冻结 `include/lvmps/bridge.h`（"Python owns a single CPython interpreter lifecycle (one bridge, one interpreter)"）；M7 契约 `src/v111/kernel/bridge/README.md` §2.1 与 `bridge_service.h`（会话/统计/属主说明）。
- 探针：M7-P01（自有/多会话/属主）、M7-P02（借入/init 失败关闭）、M7-P10（静态调用点）。

## 不变量

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | 整个 `src/v111` 实现中 `Py_Initialize*` 调用点恰为 1、`Py_FinalizeEx` 调用点恰为 1，且均在 `bridge_python.c`；其他桥/C 内核源无 CPython API | P10 静态（去注释后扫描全部 src/v111/**/*.c） |
| I2 | 首个会话初始化时若进程未初始化 CPython，则由桥初始化并**拥有**；`interpreter_owned()==1`、`sessions()==1` | P01：进程初始 Py_IsInitialized()==0；init 后 owned/sessions/stats |
| I3 | 若宿主已初始化 CPython，桥**借入**且绝不 finalize：`owned()==0`；桥 fini 后宿主解释器仍初始化且可执行 Python | P02 |
| I4 | 多个会话共享同一解释器；仅最后一个拥有会话的释放才 finalize；会话计数随 init/fini 正确增减 | P01：s1+s2 双会话；s1 fini 后 sessions=1、s2 仍可用 |
| I5 | 仅**最后一个**拥有会话的释放会 finalize 解释器，且只能由其初始化线程执行；非属主线程对最后会话 fini 返回 `E_OWNER_MISMATCH`，会话保持 ACTIVE、可继续调用、sessions 不变。非最后会话从任意线程 fini 只减少会话计数（share release），不 finalize、不关闭解释器 | P01：sessions=2 时 worker fini s1（OK、sessions=1、解释器仍活）；sessions=1 时 worker fini s2（E_OWNER_MISMATCH、ACTIVE、可调用） |
| I6 | 失败清理可达：激活态会话 close 被拒 `E_NOT_READY`；`fini` 仅 NEW/FINISHED 幂等、ACTIVE 且无在途/插件/句柄才 FINISHED；FINISHED 后可重 init 重建解释器 | P01：close(ACTIVE)、重复 fini、重 init、再 fini |
| I7 | 借入路径若宿主已存在 `lv_mps` 模块，init 失败关闭（不覆盖宿主）且不改变 owned/sessions；移除冲突后同会话可重试成功 | P02：伪模块→E_NOT_READY；删除后重试借入成功 |
| I8 | 静默/默认入口（`lvmps_bridge_v1`）报告 language=PYTHON、path_class=SLOW，init/invoke/fini 与统计一致 | P01 静态默认入口 |
| I9 | 调用方不持 GIL 进入/离开桥（桥自取 GIL）；借用时宿主线程状态不被破坏 | P03 调前/调后 `PyGILState_Check()==0`；P02 借入后宿主仍可用 |

## 反例/对照

- 反例：非属主线程 fini 后仍调用（会话必须仍 ACTIVE，调用必须成功——若会话被误置 FINISHED 或解释器被抢关，调用失败/崩溃即违例）。
- 反例：借入解释器后桥 fini 导致 `Py_IsInitialized()==0` 或宿主代码无法执行 → 违例（借用被实例关闭）。
- 反例：宿主已有 `lv_mps` 时桥 init 成功或覆盖宿主模块 → 违例（所有权被抢）。
- 对照：自有路径 init→invoke→fini 后进程 `Py_IsInitialized()==0`；重 init 后恢复可用。
- 超时/信号/崩溃不算成功拒绝；进程级 `Py_IsInitialized` 是外部可观察事实，不依赖实现内部表。

## 边界

- CPython 3.10 finalize 后重建仅验证桥自身 helper + 简单夹具模块；不保证任意第三方扩展。
- 非属主 fini 只验证返回码/状态/后续可用性；不要求非属主能强行 finalize。
- 静态调用点计数仅针对 `src/v111`；`examples`/测试/旧树不计入实现实现面（旧树本身不使用 CPython）。
