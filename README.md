# level-Meta Plugin System（lv-MPS）

| 项 | 内容 |
|---|---|
| 项目名 | **level-Meta Plugin System** |
| 缩写 | **lv-MPS** |
| 工程设计编号 | `LV-MPS-DESIGN-013` |
| 版本 | 1.11（历史规范 `LV-MPS-ENG-SPEC-001` v1.2 已归档，仅追溯） |
| 状态 | 设计迭代中（P-001–P-008、P-010–P-011 已并入 v1.3–v1.11；P-009 已撤回） |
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
    spec/                       历史规范指针（旧规格已归档）
      README.md                 指向 archive/pre-d13-design 的旧规格与收口记录
    design/                     当前工程设计
      D13-engineering-design.md 系统工程设计说明书 v1.11
    theory/                     系统设计理论
      SDG-001.md                系统设计纲领
  archive/                      前代设计、考古与提取材料（仅追溯；含旧规格 v1.2 与收口记录）
    pre-d13-design/             D01-D12、extracts、LV-MPS-ENG-SPEC-001、RECONCILIATION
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
| **要评审** | `docs/design/D13-engineering-design.md` | `docs/theory/SDG-001.md` |
| **要实现** | D13 第 3–5、11、17–20 章 + 附录 C（54 项验证要求） | `src/runtime/` 与 `examples/` |
| **要研究** | `docs/theory/SDG-001.md` | 理论附录 A–L |
| **要接手** | 本文件 | `PROJECT.md` + `docs/log/L01-discussion-log.md` + `audit/verification/` |

---

## 文档权威顺序

当前处于设计与实现迭代阶段，设计入口与历史关系如下：

| 层次 | 文档 | 说明 |
|---|---|---|
| 理论 | `docs/theory/SDG-001.md` | 工具性理论，不是强制规范 |
| 当前工程设计 | `docs/design/D13-engineering-design.md` v1.11 | 当前工程实现依据（已并入 P-001–P-008、P-010–P-011；P-009 撤回）；后续修改以提案形式待所有者审核 |
| 历史规范 | `archive/pre-d13-design/LV-MPS-ENG-SPEC-001.md`（[收口记录](archive/pre-d13-design/LV-MPS-ENG-SPEC-001-RECONCILIATION.md)） | 已归档；历史参考，替代关系与旧开放问题关闭见收口记录 |
| 决策与审计 | `docs/log/`、`audit/` | 追溯材料，不作当前设计依据 |
| 归档 | `archive/` | 仅作追溯，不作设计依据 |

---

## 状态

| 部分 | 状态 |
|---|---|
| 工程设计 v1.11 | 已落盘；并入统一执行域、git 底层/C 插件化、授权插件化、依赖视图与选择性撤销、类型注册、生命周期/交接/元进程重建、约束覆盖模式/故障事实/outbox/关键绑定、语言/信任/部署对齐、自举/装配/验证收口；PDF 75 页 |
| 历史规范 v1.2 | 已归档（`archive/pre-d13-design/`）；仅追溯 |
| 形式化模型 | 未开始 |
| 清单校验器 | 已有解析和 Schema 测试；完整装配集成待补 |
| C 实现 | Linux运行时阶段实现，见上方运行说明 |

**旧规格冻结项**：已由 P-012 收口关闭（11.4 第 18–20 键、8.4 交接决策表、6.7 `on_expiry`、11.5 协议标识双形式、14.6 I-S4、1.5.1 机制内核固定点边界）；当前无继承自旧规格的待评审冻结项，详见 [收口记录](archive/pre-d13-design/LV-MPS-ENG-SPEC-001-RECONCILIATION.md)。
