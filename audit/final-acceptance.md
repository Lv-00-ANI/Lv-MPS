# 总验收核对表

> 依据：规格 §10.2 八条验收判据 + 三份上位规范一致性。
> 状态：**进行中**（B8 证伪未完成前不得勾选）。

## 一、规格 §10.2 八条验收判据

| # | 判据 | 证据来源 | 状态 |
|---:|---|---|---|
| 1 | 规格第 3–14 章的每个「必须」条款都有对应代码路径 | 见下表逐章映射 | 待核 |
| 2 | 第 14 章全部不变量各有测试 | 不变量→测试映射表 | 待核 |
| 3 | 第 18 章全部错误码都有发射点（无死码） | **实测见 §五** | ⚠️ **部分达成（15/17，T1-b 后）** |
| 4 | 每条检查配一个必须失败的违规样例 | **实测 187 个 negative** | ✅ 达成 |
| 5 | 元协议七块全部可执行，自举可跑通（A0–A3） | meta/blocks.c + boot.c | 待核 |
| 6 | C 插件与 Python 插件都能装、能跑、能卸、能被交接 | plugin/ + bridge/ | 待核 |
| 7 | 三态在全部校验器上落实；无法判定不得降格 | 各层 validate 函数 | 待核 |
| 8 | 崩溃恢复可从日志重放到一致状态 | journal.c + effect.c | 待核 |

## 二、不变量覆盖（规格 §14）

| 组 | 编号 | 实现位置 | 测试 | 状态 |
|---|---|---|---|---|
| 所有权 | I0 | boot/handover 逆登记 | — | 待核 |
| 所有权 | I1 | arena per-call | test_arena | 待核 |
| 所有权 | I2 | handle 代际 | test_handle | 待核 |
| 所有权 | I3 | 桥三约束 | test_bridge | 待核 |
| 交接 | I-D | handover serving | test_handover | 待核 |
| 交接 | I-E | handover abort 快照 | test_handover | 待核 |
| 交接 | I-F | destroy_old 门 | test_handover | 待核 |
| 交接 | I-G | old_write 写屏障 | test_handover | 待核 |
| 约束集 | I-C1 | subset ∈ | test_constraint | 待核 |
| 约束集 | I-C2 | 子系统类型 | — | 待核 |
| 约束集 | I-C3 | 租约到期 | test_constraint | 待核 |
| 结果 | I-R1/R2 | report 投影 | test_report | 待核 |
| 结果 | I-R3 | checked == sum | test_report | 待核 |
| 存储 | I-S1 | git 只增 | 未实现（磁盘层） | 待核 |
| 存储 | I-S2 | 日志只追加 | journal | 待核 |
| 存储 | I-S3 | 段锚点 | 未实现（磁盘层） | 待核 |
| 存储 | I-S4 | 缓存重建等价 | 未实现（磁盘层） | 待核 |

## 三、三份上位规范的一致性

| 规范 | 要求 | 本项目的落实 | 状态 |
|---|---|---|---|
| 设计哲学 | 三层分工不越位 | 问题/设计/创造三层在 PROJECT.md 与派单中区分 | 待核 |
| 设计哲学 | 构造责任决定合法性（必要性 + 极小性） | 每条原则须答「删掉它哪个性质推不出」 | 待核 |
| 设计哲学 | 原则陈述面不设限、实例面必须构造性 | 每条判据配负例 | 待核 |
| 设计哲学 | 证明与反例不得同源 | 每批派独立证伪者 | 待核 |
| 分层表述 | 引用只经面孔 | 各层只 include 公共头 | 待核 |
| 分层表述 | 层号由引用关系导出 | 目录结构 + 依赖方向 | 待核 |
| 分层表述 | 结构上做不到 > 约定不要做 | 锁判据/头冒烟/类型上不可能 | 待核 |
| 分层抽象 | 单元 = 入口编排 + 编排对象 + 面孔 | 各 .c 的职责边界 | 待核 |

## 四、已知未完成（不得算作通过）

| 项 | 登记处 | 归属 |
|---|---|---|
| 磁盘持久化层（I-S1/S3/S4） | spec-gaps | 超出「纯内存内核」范围 |
| 类型系统前端（CIC 判定器） | PROJECT.md | **Owner 明确移出范围** |
| 线程模型（单线程假设） | collab-ledger D-009 | 已裁定单线程 + 多进程 |
| 跨对象唯一性（槽位、epoch） | G31 / G9 | 调用方义务 / B8 层无法强制 |
| 逐效果逆登记在内核 | G64 | 需内核处置登记表 |

---

## 五、判据 3 的实测（2026-12-09 14:05）

**方法**：在 `src/**/*.c`（排除 `errors.c` 名称表）中统计 `return E_X` 形式的真实发射点。

| 码 | return 发射点 | 首次出现 |
|---|---|---|
| E_STALE_HANDLE | 30 | host.c:383 |
| E_TYPE_MISMATCH | 28 | host.c:299 |
| E_OUT_OF_SCOPE | 7 | effect.c:127 |
| E_UNJUDGED | 1 | constraint.c:513 |
| E_LEASE_EXPIRED | 3 | constraint.c:535 |
| E_NOT_READY | 51 | host.c:325 |
| E_DRAINING | 3 | handover.c:496 |
| E_DESTROYED | 4 | handover.c:500 |
| E_POOL_GONE | 3 | pool.c:181 |
| E_POOL_EPOCH | 1 | pool.c:183 |
| E_POOL_FULL | 1 | pool.c:362 |
| E_NOT_POOLABLE | 1 | pool.c:339 |
| E_ARENA_FULL | 35 | host.c:345 |
| E_INTERNAL | 154 | host.c:320 |
| E_OWNER_MISMATCH | **4** | handle.c（T1-b 后） |
| **E_CONSTRAINT_CHANGED** | **0** | — |
| **E_DEPTH_EXCEEDED** | **0** | — |

**结论：14/17 有真实发射点，3 个没有。**

这违反我们自己的规格 §14.7：「每个码必须有发射点与判据。未被发射的码不加 —— 那是装饰。」

### 三个无发射点的码，各自的真实原因

| 码 | 为什么没有 | 性质 |
|---|---|---|
| `E_OWNER_MISMATCH` | 所有权层未实现「所有者校验」（规格说资源所有权归对象自己，内核只登记，所以没有校验点） | **真实缺口** |
| `E_CONSTRAINT_CHANGED` | 约束集变更事件无载体（B4 时已登记，改排 B7，B7 也没做） | **真实缺口** |
| `E_DEPTH_EXCEEDED` | 解析器有深度上限 64，但它返回 `TRI_PROBLEM` 而非 `lv_err` —— **接口类型不匹配** | **接口设计问题** |

### 处置（二选一，未决）

| 方案 | 代价 | 后果 |
|---|---|---|
| A 删除这 3 个码 | 需改 `lv_mps.h`、`errors.c`、`host.c`、`bridge.c`、`test_report.c`、`adv_report_err_name.c` 及少量审计文档 | 与规格 §14.7 一致 |
| B 保留但登记为「预留码」 | 零改动 | **仍在违反 §14.7**，需在总验收报告里明写 |

**倾向 A**：规格自己说「那就是装饰」，而本项目的纪律是「无判据的主张不得以陈述句出现」——
预留码同理：**没有发射点的码不得出现在闭集里**。

---

## 六、判据 5 的实测

| 项 | 证据 | 状态 |
|---|---|---|
| 元协议七块可执行 | `src/meta/blocks.c` 78 KB，`test_blocks` 515 checks | ✅ |
| 自举 A0–A3 | `src/meta/boot.c`，`test_boot` 302 checks | ✅ |
| 卸载是加载的逆 | D 块，10 项差异比对 | ✅ |

## 七、判据 6 的实测

| 项 | 证据 | 状态 |
|---|---|---|
| C 插件能装/跑/卸 | `src/plugin/host.c` 573 行，`test_plugin` 330 checks，18 负例 | ✅ |
| Python 桥能装/跑/卸 | `src/bridge/bridge.c` 372 行，`test_bridge` 350 checks，25 负例 | ✅（协议层；语言侧 5 函数为可替换实现） |
| 能被交接 | handover 层与 plugin/bridge 未集成 | ⚠️ **未验证集成** |
