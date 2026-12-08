# Agent SDK 设计要点（会话整理 · 一）

> 来源：多轮讨论的结论性内容。**这是决策记录，不是规格。**
> 未定项明确标 `[未定]`，不要当成已定。

---

> **最高约束**：本设计必须符合 [设计论](C:\Users\xingg\Desktop\系统设计\复杂系统的层化表述.md)。
> 冲突时以设计论为准。索引与判据见 [00-README](00-README.md)。

---


## 0. 项目定位

一个 **最小 agent harness 内核**，以 SDK 形态发布。

- 不是编排框架（不是 LangGraph/CrewAI 那种图编排）
- 不是某个产品的内部库
- 内核语义最小、边界清晰、policy 一等公民

**判据**：需要被**替换**的进 SDK；需要被**决定**的留给 host。

| 归 SDK | 归 host |
|---|---|
| 循环状态机、tool_use/result 配对 | 配置从哪读 |
| provider wire format 适配、流式拼装 | UI、审批弹窗、CLI |
| tool 契约 + fail-closed 构造 | 具体有哪些 tool |
| **policy 钩子**（网络/文件/命令） | 策略内容 |
| session / transcript / resume 的数据结构 | 存到哪 |
| compaction 的算法接口 | 触发阈值 |
| 事件模型 | 事件消费者 |

---

## 1. 语言与边界

**决定：SDK 用 Python。**

理由：
- 唯一现成消费者 ARTEX 是 Go，但 ARTEX 复用**已放弃**（跨语言太贵，见元系统文档）
- 旧实现 2,633 行 Python 可直接考古
- LLM 生态最成熟

**代价（必须承认）**：Python 对不变量无编译期约束，全靠测试守。

**守住的比例目标**：
```
docs 行数  ≤ 代码行数 / 3
测试行数  ≥ 代码行数 × 0.8
```
旧项目实测 4.7:1 和 0.28 —— 这是"写不完"的根因。

---

## 2. 模块划分（只做 6 个）

```
loop        唯一状态机（round → tool batch → result）
provider    只有 stream() + capabilities()
tool        契约 + fail-closed 构造器
policy      一等公民的 gate 钩子      ← norma 缺这块
state       session + transcript + resume
compaction  可插拔，先给最简实现
```

**明确不做（等内核稳了再说）**：
plan mode、subagent、coordinator、memory、skill。

> norma 的教训：19K 行摊 7 个子系统，每个都薄。

---

## 3. CLI 是一等交付物

**不是"方便"，是架构验证器。**

三个理由：
1. CLI 是第二个 host —— 只用 public API 能干完，说明边界干净
2. CLI 强迫实现 host 的全部职责（配置、会话存储、审批、事件渲染）
3. `--help` 比 README 更早被读

**结构约束（必须）**：
```
sdk/                ← 只允许 import 标准库
cmd/<name>/         ← 唯一允许 import sdk 的地方
examples/host/      ← 第二消费者（20 行）
```

**规则：sdk 绝不能 import cmd。**
CLI 需要 sdk 内部符号 → 是 API 缺东西 → 改 API。

CI 检查：
```bash
go list -deps ./sdk | grep -v '^internal/' | grep '\.' && exit 1
```

---

## 4. M1 验收标准

**"完整"= 边界闭环，不是功能齐全。**

```
M1 = Anthropic 流式 + 1 个 Bash 工具 + policy gate + 干净取消
```

CLI 四个子命令同时是验收标准 / e2e 测试 / 使用文档：

```bash
demo run "prompt"          # 走完一轮 tool loop
demo tools list            # 列出工具与 policy 默认
demo session resume <id>   # 证明 transcript 契约
demo policy show           # 证明 gate 可被宿主配置
```

**验收**：
- `demo run "列一下当前目录"` 成功
- policy 里 deny bash → 模型收到拒绝（synthetic tool_result）
- Ctrl-C 干净退出，不留 goroutine/协程

---

## 5. 从 norma 借鉴什么

**它做得好的（可抄形态，Apache-2.0）**：
- `agentcore` 只 533 行单文件 —— 入口极薄
- 依赖克制（只要 4 个包）
- 注释写"为什么"不写"是什么"
- 可测性内建（Archiver 用接口，测试用内存实现）
- fail-closed tool 工厂
- host owns the prompt（不塞预设 system prompt）

**它的结构性问题（要避开）**：
- `agentcore.Options` **55 字段的上帝结构体** ← 加能力就往里塞字段
- 缺网络目标策略的一等能力（WebFetch 只能靠 Proxy 间接约束）
- `noa` 占近 1/3 代码，场景相关实现混进"agnostic" SDK
- 测试跨平台不足

**替代方案**：配置按子系统分组，不要单一巨结构体。

---

## 6. 从 DSH / cordis 借鉴什么

**事实**：cordis 内核 `lib/index.js` 64KB，撑起 346 个插件包。

| cordis src | 作用 |
|---|---|
| `context.ts` 6KB | 上下文/依赖容器 |
| `registry.ts` 12KB | 插件注册表 |
| **`fiber.ts` 28KB** | **生命周期（最大，最难）** |
| `service.ts` 4KB | 服务 |
| `events.ts` 16KB | 事件 |
| `loader`（独立包） | **加载策略从内核剥离** |

**三个可直接采用的形态**：

1. `Disposable`：逆序释放、可异步
2. `Inject`：`(keyof M)[]`（只要服务）或 `{name: config}`（服务+配置）
3. `Plugin.Base`：`{name, Config, inject, provide, intercept}`，**Config 是 schema，启动前校验**

**关键启示**：
- "超出类型直接杀" 的正确落点是**启动期 schema 校验**，不是运行期杀
- 生命周期是最重的部分，不是循环

---

## 7. 待定

`[未定]` 事件模型的具体形态（是否采用 K10 的可回放事件）
`[未定]` compaction 的首版算法
`[未定]` 与元系统的接口（见文档二）