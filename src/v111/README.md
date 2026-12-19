# src/v111 — D13 v1.11 新实现树（过渡期）

本目录是 v1.11 的新实现树，与旧 `src/` 只读树隔离；旧树在迁移期保留为 legacy 目标，不与新树混编。公共 ABI 只在 `include/lvmps/` 声明；本目录只放实现与内部头（`src/v111/internal/`，不进入公共 ABI）。

## 状态（M0.1 契约与构建骨架）

- 已落地：目录骨架 + 本 README + 各模块 README；`src/v111/abi/contract.c` 实现公共契约 helper（名称、三态合取、ID 有效性、FNV-1a、时间/到期、ABI 兼容、运行时信息、机制表能力位）；显式源码列表 `V111_SRC` 仅含该文件。
- **未落地**：机制内核与所有内核插件/桥/宿主实现。各模块 README 只是职责与边界占位，不是实现；没有假桩函数、没有假通过。M0.1 报告明确列出未完成项。
- 构建：`make BUILD=<dir> v111-check` / `v111-build` / `v111-harness`（WSL/Linux；C17；`-Werror`；显式源码列表；构建锁见 `scripts/build-lock.sh`）。旧 `make all|test|demo` 保留为 legacy。

## 目录与职责（对应 D13 v1.11 / P-013 / 架构报告 §3.4/§3.5）

| 目录 | 职责 | 公共契约 | 主要 lane |
|---|---|---|---|
| `abi/` | 公共契约纯 helper（L0 所有） | `common.h`、`abi.h`、`control.h`、`kernel/mechanism.h` | L0 |
| `fp/` | 固定点：arena、句柄表、时钟、原子/最小调度内部原语 | `kernel/fixed_point.h` | A |
| `kernel/cell/` | CellCore、门提交/票据、最小故障落盘内部接线 | `kernel/cell.h`、`kernel/gate.h`、`kernel/fault.h` | A |
| `kernel/sched/` | 最小调度/慢路径/线程原语（M0 最小面） | 内部 | A |
| `kernel/type/` | 类型注册、检查宿主、编译检查视图、所有权描述派生、基础类型/检查 | `plugin/checker.h`；类型记录 M1/M2 契约 | B |
| `cic/` | CIC 前端/适配、规范模型编码/哈希、判定池；实现固定点判定器接口（kplug.decider_cic） | `kernel/judge.h` | B |
| `boot/` | Stage-0、ProgramImage/制品定位、插件装载（loader）、git CLI 封装、自举 A0–A3 | `kernel/boot.h`、`kernel/plugin.h`、`kernel/image.h`、`kernel/git.h` | C + F |
| `kernel/protocol/` | 协议定义/实例/系统、元协议/装载内核插件、装配九阶段、模块组 | 待 M3 契约 | C |
| `kernel/lifecycle/` | 生命周期编排、任务/子 Cell、停止/排空/移交/END | 待 M3 契约 | C |
| `kernel/auth/` | 内核默认授权、授权宿主/绑定、模式授予、多来源 | `plugin/auth.h`；绑定记录 M1/M4 契约 | D |
| `kernel/constraint/` | 约束服务、P/T 合成、允许集合/区间/额度编译视图安装 | 待 M1/M2 契约 | B/D 协调 |
| `kernel/resource/` | 资源与所有权记录、额度/池、取得/派生/转移/回收 | 待 M1/M4 契约 | lead 分配 |
| `kernel/dep/` | 依赖边/解析绑定/视图、增量刷新、代理 | 待 M5 契约 | E |
| `kernel/effect/` | 贡献记录、效果域、处置模板/记录、逆/补偿、影子校验 | `plugin/disposal.h`；记录 M6a 契约 | E |
| `kernel/outbox/` | outbox 状态机、发送/重试/查询/待定/对账（内核 C 插件） | 待 M6a 契约 | E |
| `kernel/fault/` | 故障事实完整记录、默认处置、处置插件宿主、报告 | `kernel/fault.h`、`plugin/disposal.h` | E |
| `kernel/store/` | 对象/分段日志/缓存/归档/原子发布/同步、关键绑定持久化 | 待 M6b 契约 | F |
| `kernel/bridge/` | 语言桥核心、CPython 适配（单解释器生命周期） | `bridge.h` | G |
| `kernel/diag/` | 报告/错误/追踪/证据、独立观察面 | `control.h`；诊断记录 M6a/M9 | E/H 协调 |
| `host/` | lvmpsd/Stage-0 宿主、控制/工作进程、Unix 通道、控制代、隔离部署 | `control.h`、`kernel/channel.h`；跨进程 M6c/M8 | H |
| `internal/` | 仅内部头（按模块子目录），不得被公共头包含 | — | 各 lane |

## 规则

1. **公共 ABI 唯一声明点**：`include/lvmps/`；本目录不得另立公共头或对外暴露内部结构。内部头放 `src/v111/internal/<module>/`，只被实现包含。
2. **机制内核最小且不可绕过**：固定点（arena/句柄/判定器/通道/门/时钟）+ 供给原语（C 插件装载/git/初始引导）+ 最小执行核心（CellCore/门提交/最小故障/时钟/原子/最小调度/观测钩子）在 `fp/`、`kernel/cell/`、`kernel/sched/`、`boot/`；策略、类型、授权、协议、效果、存储、桥等均为内核插件或用户插件，不塞进固定点。
3. **无假桩/假通过**：不得写占位函数、静默降级、空循环通过、未接线测试；未实现就保持未实现并在报告登记。机制测试必须真实跑通并留证据；旧 309 项不计入 v1.11 证据。
4. **回调不在锁内**：门提交点只做版本复核、预留与票据；hook/目标回调在锁外；句柄表/判定器/CellCore 不持锁调用插件/解释器/桥。
5. **失败关闭**：缺失/损坏/不可用/超预算/版本不符不产生效果；错误路径与成功路径同样显式；未知不按零效果结算。
6. **构建**：`Makefile` 由 L0 单写；新增源文件向 L0 申请加入 `V111_SRC`（显式列表，无通配）；`v111-harness` 会检查 `src/v111/**/*.c` 与列表一致。所有构建入口经 `scripts/build-lock.sh run` 取锁；使用独立 `BUILD`（WSL ext4，如 `/var/tmp/lv-mps-<lane>`）。
7. **写区**：按任务板 lane 互斥；一文件一写者；公共头/Makefile/脚本/生效文档仅 L0。需要改公共契约先报 L0/lead，走显式契约变更。
8. **不提交**：实现期间子代理不 `git commit/push`；不修改 `external/`、旧 `src/tests/examples`、D13 正文。
