# O3 类型/检查器版本化、supersede 与旧实例固定

- 依据：D13 §5.4（版本化）、§7.1/7.4、§9.5（检查插件与类型版本绑定、多版本并存）、§11.1、§12；P-013 D2/D7；T5 MPS-42/45；架构 §7.4；M2 契约（supersede/current/查询面以冻结头为准）。

## 不变量

1. 任一实质变化（模型字节、scope/抽象/残留/义务、检查器绑定/版本/内容、构成成员、ownership、依赖）须新 type_version；旧版本内容逐字段不变、仍可 get_type/resolve_root。
2. 新版本注册后旧版本可标 SUPERSEDED 但保留；current/默认解析指向新版本（按契约）；旧 pin（按 type_version 查询/旧实例/旧视图/旧 gate 请求）仍解析旧绑定，不被静默升级。
3. 同 (type_id,type_version)：同内容幂等、异内容 TYPE_MISMATCH；新版本不追溯改写旧记录。
4. 检查器多版本：同一 checker_id 不同版本可并存；类型绑定固定到所注册版本/内容哈希；基础检查器不可被用户同名替换。
5. “模型/检查器变更须新版本”的检测：以同一 (id,version) 提交变更必拒绝；不同版本才成功；变更后旧版本记录与旧实例行为不变（gate 用旧 type_version 仍按旧 checker 结论）。

## 可观察面

- get_type/get_checker（record、status、content_hash、checker binding）；resolve_root；stats；gate 对旧/新 type_version 请求的判定与目标回调计数；若契约提供 current/latest/supersede 查询则用之；快照中 status/版本序列（O5）。

## 正例/对照

- 六类变更各自新版本注册成功；旧版本 SUPERSEDED 且字段不变；未变更同版本幂等；旧 pin 请求成功/按旧 checker 行为；新 pin 用新 checker 行为（构造旧 LEGAL/新 PROBLEM 或相反，证明固定绑定）；多版本 checker 并存；checker 新版本只影响新绑定类型。

## 负例

- 同版本改模型/scope/checker/构成/ownership/依赖→TYPE_MISMATCH；降级版本号/复用旧版本号；旧记录内容被后来注册改写（对比哈希/字段）；旧 pin 被静默改到新 checker；被引用检查器静默替换（O8）；用旧快照回退 current（O5）；基础类型/检查器用户替换。

## 故障/并发

- 并发注册同 type_id 不同版本（若可稳定观察）：记录完整、无半版本、旧 pin 不漂移；注册失败零副作用；快照恢复后 current/pin 与快照一致。

## 判定

- 任一类变更未升版本或旧记录/旧 pin 被改写即失败；旧/新绑定差异须由真实 gate/checker 行为证明（非仅字段相等）；契约未定义的 current 语义按冻结头并记录。
