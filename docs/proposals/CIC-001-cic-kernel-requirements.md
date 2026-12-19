# CIC-001 对 CIC 内核的变更与决策需求（给 CIC 所有者）

| 项 | 内容 |
|---|---|
| 状态 | **待审（等 CIC 所有者确认/裁定）** |
| 日期 | 2026-12-18 |
| 对象 | `external/level-cic-kernel`（用户维护，lv-MPS 不修改）；lv-MPS 侧 CIC 前端/适配层（可重写，不属于 CIC 内核） |
| 依据 | `audit/implementation/v111-cic-plan.md`、`v111-env-baseline.md`、D13 v1.11 §5.1/§5.4、P-006/P-011、P-013 |
| 性质 | 文档提案；不要求立即改动；P0 是 Linux 集成可复现的最低需求；其余为决策/接口/能力边界 |

## 0 现状摘要

- `external/level-cic-kernel` HEAD `3f81a322b1881086e651fc4f9873e602d112b9a3`；Apache-2.0；无 NOTICE；C11；20 个生产 `.c` 在 WSL/GCC 11.4 严格编译 0 警告。
- 测试 132 项：131 通过、1 编译失败（`tests/test_obj_locate_scale_class.c:68` `CLOCK_MONOTONIC` 未声明，补 `-D_POSIX_C_SOURCE=200809L` 后该测试 14/14）；整套加宏后未重跑。
- 工作树为 CRLF，且是嵌套 git 仓库、被本仓库 `.gitignore` 忽略；WSL 不得对 external 执行 git 写操作或就地改文件。
- CIC 定位（T2）：只做类型/约束**模型**的数学可靠性判定内核，控制面/离线；不进热路径、不替代检查插件、不执行约束；不自动判定区间/额度/路径等约束命题。

## 1 P0：集成阻塞/需先明确

1. **Linux 测试可移植性与稳定性**：给 `test_obj_locate_scale_class.c` 加 `_POSIX_C_SOURCE=200809L`（或运行器 CFLAGS）；计时型违规对照改为稳定判据或隔离基准；增加 Linux CI（GCC/Clang，`-std=c11`，C17 兼容）；同步测试计数/“全绿”声明。
2. **干净固定版本**：请确认用于集成的干净 commit + 源码内容哈希（T4 记录 `ef1ea448...`）与 LF 分发（`.gitattributes` 或发布源码包）；lv-MPS 侧将固定 commit/内容哈希/构建 flags/config digest 纳入程序映像与证据。
3. **稳定 API/ABI/配置契约**：提供版本宏/语义化版本/变更记录；明确公开头 ABI 与 `config/limits.h` 常量对行为/布局的影响；发布时提供 config digest/构建配方；承诺不破坏性变更或升主版本。
4. **许可证/版权/NOTICE**：确认版权归属（T2 指出 `docs/05` Q1/Q2）、NOTICE/第三方声明模板、可嵌入/再分发条款；明确 lv-MPS 整体许可声明。
5. **模型交换责任**：CIC 提供规范项/声明序列化+内容哈希，或正式确认由 lv-MPS 适配层自建规范编码/哈希、CIC 不负责；当前 lv-MPS 倾向自建（lvcic-model 格式），需你确认责任边界与兼容版本。
6. **线程/实例共享契约**：明确单实例单线程、独立实例可并行、const pool 查询惰性写索引、不得并发共享；避免调用者误共享。
7. **对象层 save/load 与 kind 边界**：明确 `lz2_obj_save` 遇 kind 拒绝是永久限制还是后续扩展；lv-MPS 类型快照推荐路径（当前自建，不依赖 obj save/load）。

## 2 P1：影响模型能力/集成质量

8. `Fix`/良基递归：提供 WellFounded 环境/接口或明确最小良基递归支持；否则 lv-MPS 模型不得使用 Fix（或仅作不透明常量登记未建模，不建议）。
9. 带索引归纳/嵌套正性：支持或明确边界与参数一致性规则；避免“被拒绝但原因不明”。
10. 宇宙多态/累积性：明确计划；若无，lv-MPS 模型按具体层级/编码约束。
11. 证明无关性/R-PI 与预算：让 `lz2_kernel_conv` 可配置 R-PI 或明确推荐 `lz2_check`；统一 `conv` 的 spent 口径；明确 `fuel.depth` 在 infer/conv 无效的契约。
12. 结构化诊断：term/声明打印或结构化导出（不改判定语义），或明确由适配层维护位置映射。
13. 对象层 cid 保留区/容量：明确默认 kind 占用 cid 1..13 并导出宏/常量；确认 pool cap 1,048,576 与 pool bytes 的长期口径。
14. `kernel_flow` 能力：是否暴露 resolver/Θ/conv hooks 的正式低层入口；否则适配层依赖 `infer_r`/`check_fuel` 等非门面 API，需要稳定承诺。

## 3 P2：可选/优化

15. 时间/中断预算、资源扣账回调、可调深度（需重新审计）；更大 table cap/分块；`lz2_arena_rewind` 回滚语义扩展；池/arena 统计 API；更细错码（涉及闭集/ABI）。
16. 术语打印/规范化/η 扩展/累积性，按 lv-MPS 模型需求排期。

## 4 lv-MPS 侧对应策略（无需改 CIC）

- 规范模型编码/哈希：lv-MPS 自建 `lvcic-model`；CIC 只接收构造好的项；模型制品版本/内容地址进入类型版本与缓存键。
- 每判定独立 arena/pool/kernel；句柄 arena-local，适配层翻译；不持久化 CIC 句柄；不暴露 CIC 类型/内部结构到公共 ABI。
- CIC 适配/前端 + 判定池封装为内核材料判定插件 `kplug.decider_cic`，实现固定点判定器接口；只走注册/装配/交接/恢复/离线控制面，不进业务热路径；不替代检查插件、不执行约束。
- 三态 YES/NO/INC 原样保留；`lz2_v_err` 的 `INC+has_err` 先判 `has_err/cut`；`struct_eq` 0 可能没比完；`conv` spent 不可靠；`lz2_obj_save` 遇 kind 拒绝；`Fix`/indexed positivity 限制显式登记。
- CIC 不自动判定区间/额度/路径等约束命题：这些由类型/检查插件或离线证明义务承担；未建模/未证明项登记。
- 许可：lv-MPS 侧保留 Apache-2.0 声明/NOTICE/来源与构建记录；CIC 内核改动只由所有者执行。

## 5 需所有者裁定

1. 是否接受“CIC 不改、lv-MPS 自建前端/适配/规范模型；CIC+适配作为 kplug.decider_cic”的策略？
2. 嵌入/分发形态：vendored 源码到非 `external/` 的受控目录（经批准）还是 pin 源码/制品构建？固定 commit/升级策略？
3. 许可/NOTICE/版权归属与 lv-MPS 整体许可如何声明？
4. 基础类型集合与 CIC 模型范围/证明义务：哪些约束必须以 CIC 证明项为依据，哪些由受信检查插件计算/声明？由谁编写/批准基础模型与检查器？
5. 判定失败/未判定映射到 lv-MPS 错误/准入/故障事实的口径；检查插件缺失/超预算的登记（PROBLEM vs UNDECIDABLE，均阻断）。
6. 规范模型编码/哈希责任、CIC commit/config 是否进入版本或仅证据/缓存键。
7. 默认 fuel/深度（128）/最大重试/workspace 上限；CIC 更新是否重验/新版本/证据要求。
8. P0 中哪些由 CIC 侧修复、哪些由 lv-MPS 侧适配/CI 规避（例如 POSIX 宏、LF、clean commit）？

## 6 最低请求（如只做一件事）

- 请确认一个干净 CIC commit+内容哈希与 LF 分发；并在 CIC 运行器/测试补 `-D_POSIX_C_SOURCE=200809L`（或等价）以让 Linux 测试 132/132 可复跑；其余决策可在实现 M2 前逐项落定。
