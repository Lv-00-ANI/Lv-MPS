# level-Meta Plugin System（lv-MPS）

| 项 | 内容 |
|---|---|
| 项目名 | **level-Meta Plugin System** |
| 缩写 | **lv-MPS** |
| 规范文档编号 | `LV-MPS-ENG-SPEC-001` |
| 版本 | 1.2 |
| 状态 | 可评审基线（接口冻结需评审委员会签署） |
| 实现语言 | C（C17） |
| 运行平台 | Linux（内核 ≥ 5.10） |
| 许可 | 待定 |

---

## Linux / WSL运行

安装 GCC、GNU make、Python3 和对应开发包（需 python3-config --embed）。从仓库根目录运行：

~~~sh
make -j8 test
make demo
~~~

可用 BUILD=/var/tmp/lv-mps-local 指定独立 Linux 构建目录。[示例](examples/run_ledger.c) 经 [运行时公共头](src/runtime/runtime.h) 装载 [C共享库](examples/ledger.c)，把同一任务的规范字节状态交给 [Python 实例](examples/ledger.py)，再交回 C，依次输出7、14、21。只装载受信代码，同进程不是沙箱。每实例最多一个执行回调，不持锁跨回调；不同实例可并行。调用方负责认证、排除并发销毁和保持静态插件描述符存活。

实例首代为1，授权按组从 previous=0、revision=1 开始；任务号非零并严格递增，权限键为方法 target，位号为方法顺序，过期时刻为 CLOCK_MONOTONIC 纳秒。宿主保留任务状态，插件返回待检查的新状态与输出。组合使用 [协议子系统](src/runtime/protocol.h) 的 open → publish → attach → bind/spawn/invoke；切换用 lv_protocols_switch，淘汰者用 lv_cell_retire。借用的实例只能通过协议子系统 detach。冷重建限制见 [recover.h](src/runtime/recover.h)。

这是有界值协议的阶段实现，不是 D13 全量交付；[实施记录](audit/implementation/progress-20261213.md) 列出回归口径、未验证外发增量和待补项。

## 这是什么

一个**通用的元插件系统**。用 C 实现，跑在 Linux 上，承载跨语言插件（C / Python / Lean / CUDA），
以超高频协作为目标，并为多个上层项目共用。

**它本身不是任何具体应用，不内置任何业务语义。**

**核心思想**：**一切皆插件，一切皆逆；逆提升至内核。**

| 半句 | 含义 |
|---|---|
| 一切皆插件 | 空间统一性：任何可撤销、可重分类的组件其形态必须是插件；内核自身可升级的部分（元协议）也不例外 |
| 一切皆逆，逆提升至内核 | 时间统一性：任何效果在发生前必须向内核查登记其处置方式；界内处置叫逆，界外处置叫补偿，两者都是内核登记的一等公民 |

---

## 为什么需要它

插件系统的根本问题可以拆成两个互不重叠的维度，**必须同时处理**：

| 维度 | 问题 | 本系统机制 |
|---|---|---|
| **时间可组合性** | 组件移除时能否完全撤销副作用 | 效果 + 逆（可逆） |
| **空间可组合性** | 组件依赖能否声明并响应式管理 | 余效果 + 重新分类（响应式） |

普通插件框架在三处失守：

| 问题 | 普通框架 | 本系统 |
|---|---|---|
| 撤销 | 卸载约等于不加载，状态残留无人负责 | 卸载后差异为空 |
| 依赖变化 | 启动时算一次 | 依赖中途出现或消失则自动激活或停用 |
| 改自己 | 改框架须重启 | **改协议**，插件因声明了依赖而自动响应 |

**第三条是关键：升级的对象不是插件，是协议。** 它把版本兼容从协调问题变成分类问题。

---

## 目录

```
lv-MPS/
  README.md                     本文件
  PROJECT.md                    项目章程：命名、编号、目录约定、纪律
  docs/
    spec/                       规范（规范性文档）
      LV-MPS-ENG-SPEC-001.md    工程规格（唯一权威）
    design/                     设计支撑（非规范）
      D01-agent-sdk.md          上层 SDK 设计
      D02-meta-plugin-system.md 元插件系统
      D03-type-system-cic.md    类型系统
      D05-storage.md            存储与资源
      D06-task-formalization.md 任务形式化
      D07-formal-model.md       形式化建模范围
      D09-archaeology.md        考古台账
      D10-methodology-audit.md  方法论审计
      extracts/                 旧设计与旧实现的全量提取
    refs/                       上位方法论（不是我们的设计）
      DESIGN-PHILOSOPHY.md      设计哲学原文
      LAYERED-PRESENTATION.md   层化形态纲领
      AGENT-DESIGN-RULES.md     Agent 必读摘要
    log/
      L01-discussion-log.md     决策流水（只追加）
  formal/                       形式化模型（Lean）
  validator/                    清单 Schema 校验器
  src/                          C 实现
  tests/                        测试
  audit/                        审计产物（判据缺口、状态机检查等）
  scripts/                      工具脚本
```

---

## 怎么读

| 你是 | 先读 | 再读 |
|---|---|---|
| **要评审** | `docs/spec/LV-MPS-ENG-SPEC-001.md` 第 0 章（阅读指南） | 第 13–16 章（判据与原则） |
| **要实现** | 规格第 3–4 章（概念与架构） | 附录 A（每章操作索引） |
| **要研究** | 规格第 1.0 节（四层来源） | 第 15 章（形式化）+ 第 16 章（设计原则） |
| **要接手** | 本文件 | `PROJECT.md` + `docs/log/L01-discussion-log.md`（末 5 轮） |

---

## 文档权威顺序

冲突时，上位覆盖下位：

1. **`docs/spec/`** —— 规范，唯一权威
2. **`PROJECT.md`** —— 项目纪律（命名、编号、目录）
3. `docs/design/` —— 设计支撑，可被规范推翻
4. `docs/log/` —— 历史记录，只作追溯，不作依据

**`extracts/` 是最低层**：它是考古材料，不是设计依据。

---

## 状态

| 部分 | 状态 |
|---|---|
| 规范 v1.2 | 已落盘，待评审 |
| 形式化模型 | 未开始 |
| 清单校验器 | 已有解析和 Schema 测试；完整装配集成待补 |
| C 实现 | Linux运行时阶段实现，见上方运行说明 |

**冻结项**（需评审委员会逐条签署）：规格 11.4 第 18–20 键、8.4 交接决策表、6.7 `on_expiry`、
11.5 协议标识双形式、14.6 I-S4、1.5.1 机制内核固定点边界。
