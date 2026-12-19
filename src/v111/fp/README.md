# src/v111/fp/ — 骨架占位（M0.1 未实现）

- **状态**：仅目录与职责占位；M0.1 不包含本模块实现。禁止假桩/占位函数/假通过；实现落地时必须有真实行为与可复跑证据。
- **归属 lane**：A（以任务板写区为准；一文件一写者）。
- **职责**：固定点实现（arena / 句柄表 / 时钟 / 原子与最小调度原语）。
- **公共契约**：`kernel/fixed_point.h`（arena/handle/clock）；`kernel/channel.h`（M0 本地通道）。实现只包含 `include/lvmps/` 中的公共头；内部头放 `src/v111/internal/<module>/`。
- **边界与验收要点**：M0：arena 有界/强失败保证/调用期 mark-rewind；句柄代际/ABA/模式/父派生级联失效/容量失败；时钟 boot generation 与到期谓词；无堆、无锁回调。M0 的通道本地队列与最小调度原语按 A lane 任务实现。
- **构建**：新增源文件须由 L0 加入 `Makefile` 的 `V111_SRC` 显式列表；使用独立 `BUILD` 并经构建锁运行 `make BUILD=<dir> v111-...`。
