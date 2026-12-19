# O7 CIC 前端：IND/CONSTRUCT/CASE/FIX、规范编码、三态与预算

- 依据：D13 §5.4（类型由 CIC 模型+检查插件构成；CIC 近似+范围）、§7.2/7.3/7.7（CIC 能力边界、三值不折叠、预算分项、INC 不折叠）、§6.3；P-013 D2（CIC 能力边界：Fix/indexed 显式限制，不假装接受）；T5 MPS-41/42/43；架构 §7.2/§7.7；M1 CIC 报告/README（lvcic-model v1 与 M1 覆盖）与 M2 契约（CIC 公共面/池/缓存以冻结头为准）。

## 不变量

1. 规范编码：IND/CONSTRUCT/CASE/FIX 的字节格式与 M1 兼容（codec/schema 版本/节点 kind 表按公开规范）；编码确定性、去重、可达性、后序；解码严格（重复/不可达/乱序/trailing/坏 magic/超上限拒绝）；哈希与规范字节一致；无进程指针/句柄。
2. 判定三态：合法模型/证明→LEGAL；确定类型/证明错误→PROBLEM（具体错误码按契约，不是内部错误）；预算/缺覆盖/不支持→UNDECIDABLE 且 reason/budget_kind 区分 STEPS/DEPTH/BYTES/能力缺失；错误/内部缺陷→不 LEGAL（judge 强制 UNDECIDABLE）；PROBLEM/UNDECIDABLE 不折叠为 LEGAL。
3. 能力边界：FIX 与带索引归纳等 CIC 当前不支持项，前端/适配必须明确 UNDECIDABLE（具名 MISSING_COVERAGE/不支持）或 OUT_OF_SCOPE，绝不 LEGAL、不假装支持；IND/CONSTRUCT/CASE 的支持范围以 M2 契约/CIC 报告为准，支持项有正例、不支持项有明确失败。
4. 预算：steps/bytes/depth 分项可观察/证据可区分；耗尽不重试放大、不默认通过；深度/步数/字节三类耗尽至少各一例（若 M2 能力允许分别触发）。
5. M1 兼容：M1 样例（minimal LEGAL、bad obligation PROBLEM、deep DEPTH_EXCEEDED、坏 magic/noncanonical）行为保持；M1 独立编码器字节仍被接受。
6. CIC 不执行约束/不证明行为；模型范围/残留随类型记录（O1）。

## 可观察面

- 真实 decider（经 type registration/type 判定或契约公开的 judge/decider 入口）返回的 lv_verdict/status/reason/budget_kind/evidence；stats（legal/problem/undecidable/errors/budget 信息）；模型编码/解码/哈希（若契约公开）；type stats（cic_problem/cic_undecidable）；gate 行为（LEGAL 才可准入，PROBLEM/UNDECIDABLE 零回调）。

## 正例/对照

- 独立编码器构造：M1 minimal（107B 等）→LEGAL；合法 IND/CONSTRUCT/CASE 模型（按 M2 支持范围）→LEGAL；同一模型的合法/非法证明对照（合法证明 LEGAL，替换/篡改证明后 PROBLEM 或具名 UNDECIDABLE）；步数/深度/字节预算分别耗尽→UNDECIDABLE+对应 budget_kind；M2 新构造编码经独立解码语义验证（字节往返/哈希/拒绝变体）。

## 负例

- 坏构造（构造子参数类型不符/分支未覆盖或类型不符/非良基/错误自引用/未绑定变量/错误 de Bruijn）→PROBLEM 或契约具名 UNDECIDABLE，不 LEGAL；FIX/indexed→明确不支持（非 LEGAL）；重复/不可达/乱序/trailing/坏 magic/超上限→解码/注册拒绝；非法/空事实、错误 codec→拒绝；超预算→不通过；用未知 reason/错误码冒充通过。

## 故障/并发

- 损坏模型/构造导致错误不崩溃/不超时（超时判失败）；CIC 不可用/初始化失败→失败关闭（O8）；并发判定互不串扰（O8）。

## 判定

- 以“同一模型合法/非法变体对照”证明三态活性；不支持项必须明确失败，若 FIX/indexed 返回 LEGAL 即失败；契约未定义的新构造支持范围按 M2 CIC 报告/头并登记；M1 兼容样例是硬性回归。
