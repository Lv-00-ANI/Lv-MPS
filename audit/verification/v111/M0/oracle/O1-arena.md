# O1 — arena 固定点独立 oracle

- 条款：架构 §3.4.2（固定点 arena）、§4.1、§4.4、§14.4；P-013 D1；MPS-17/30 的 M0 基础。
- 观察面：仅 `lvmps_probe_port.h` 的 arena 端口（真实 ABI 由适配层映射公开头）；不读私有结构。
- 独立模型：容量为 C 的字节池；分配按 align 对齐且互不重叠；`used ≤ capacity` 恒成立；容量不足必须显式失败；reset 后 used=0；多实例状态隔离。

| 断言 | 预期 | 说明 |
|---|---|---|
| 初始 | create(C) 成功；used=0；capacity=C | 若实现把 capacity 解释为对齐后的可用量，需公共契约明确；探针按公开契约核对 |
| 对齐 | alloc(size, align) 成功时地址 % align == 0，满足 size 字节可写 | align 为 2 的幂；align=1 平凡成立 |
| 有界 | 任意成功分配后 used ≤ capacity；累计分配不超容量 | 分配前记录 used，失败后 used 不变 |
| 容量失败 | 超容量/极大值（如 SIZE_MAX/2）返回容量类错误，不写 out，不改变 used，既有字节不变 | 不允许回退堆分配或截断成功 |
| 零长度 | 不破坏 used/capacity；不崩溃；后续分配仍可用 | 零长度返回成功或 EINVAL 均可，但公共契约须唯一；探针只判安全不变量并在结果中记录实际行为 |
| reset | used=0；再次填满同容量成功；不复用容量外内存 | reset 后旧指针失效（不主动读旧指针，避免 UAF 测试污染） |
| 非法参数 | NULL out、align=0 或非 2 幂 → EINVAL；NULL arena 不崩溃 | 具体错误码以公开契约为准，探针要求"具名非法类" |
| 多实例 | A 耗尽不影响 B 的 used/capacity/分配 | 禁止共享全局 arena |
| 单点变异 | 每条变异至少令一个 case 失败 | 见下 |

变异对照（模型后端）：`arena_heap_fallback`（超容量仍成功）、`arena_reset_leak`（reset 不归零）、`arena_overlap`（分配区间重叠）、`arena_capacity_over`（used 超容量）。模型自检要求每个变异被至少一个 case 检出（退出码 1）。

判定：A1–A9 全通过且对应变异均被检出。未覆盖：缓存行/线程安全/跨进程 arena（M0 不要求）；容量语义边界值（若公共契约定义不同，需在契约冻结时更新本 oracle 并在 evidence 记录偏差）。

## 公共契约对齐（2026-12-18 骨架落盘后）

- 真实 ABI（`include/lvmps/kernel/fixed_point.h`）：`lvmps_arena_create(void *memory, size_t size, lv_arena **out)` 在**调用方提供的 64B 对齐、≥256B 存储**中建立 arena，永不回退堆；alloc 的 align 限 1..64 的 2 的幂；`size == 0` 返回**有效对齐指针且不消耗空间**；失败强保证（out 与 arena 状态不变）；`mark/rewind` 代替 reset；非法入参→`LV_E_INTERNAL`，容量不足→`LV_E_ARENA_FULL`。
- 端口映射（待 `real_adapter.c`）：`arena_create(capacity)` 由适配器分配调用方内存（`posix_memalign` 64B）；`arena_reset`→`lvmps_arena_rewind(a, 0)`；真实探针须额外断言：调用方存储/对齐约束、`mark/rewind` 语义、零长度成功返回对齐指针（模型 A5 接受 EINVAL 仅抽象端口自检，不能作为真实契约判据）、`LV_E_ARENA_FULL` 与 `LV_E_INTERNAL` 的区分。
- 模型 P01 的 A1–A9 仍作为抽象端口自检与变异对照；真实 P01 用例在适配时按上述契约细化并单独落证据。
