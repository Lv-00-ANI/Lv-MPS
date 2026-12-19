# O2 所有权描述、基础类型目录与不可替换边界

- 依据：D13 §7.5、§17.2、§19；P-013 D2/D4；T5 MPS-41/29/35/45；架构 §7.5；M2 契约（ownership 补全字段/基础目录 required，以冻结头为准）。

## 不变量

1. 类型声明 ownership 五维（resource/effect/lifecycle/definition/domain）：dimensions 非零且仅五维位；default_owner 非空；至少一条 transfer/end/obligation/derivation 规则；字符串项非空；flags/reserved=0。
2. 基础类型目录：11 项稳定 ID/tag/名/required 标记（M2 可有契约扩展，但不得删 M1 项或改 ID）；必需根集按 M2 契约全部注册；未实现/无环境项（GPU 等）不得以用户类型冒充；GPU 可用性按部署声明。
3. 基础类型/基础检查器/内核授权属内核材料：用户不能用同 ID/tag/基名/base-root 标志替换或覆盖；更新只走内核路径（M2 只验证“用户不可替换”；内核更新/回滚归 M6c）。
4. 所有权随类型版本固定：记录/快照/旧 pin 读到旧版本 ownership；变更 ownership 必须新版本（O3）。
5. 所有权描述是声明性数据；类型层只判允许性，不声称运行时转移/END 执行（归 M4/资源机制）。探针只验证字段完整、校验、可追溯、随版本/快照一致。

## 可观察面

- `lvmps_base_type_catalog`（条目/required/名）；get_type 返回的 ownership 字段与 composition/model/scope；注册拒绝/成功；resolve_root；快照往返后 ownership 一致；基础记录在用户注册尝试前后的不变性。

## 正例/对照

- 各维度组合合法注册并回读一致；基础 11 项注册（required 全在）；基础记录 ownership 五维/规则非空；用户类型带完整 ownership 派生规则；同内容重复幂等。

## 负例

- dimensions=0、未知位、default_owner 空/NULL、transfer+end+obligation+derivation 全空、规则数组含空串/NULL、flags 非零；用户以 base ID/tag/名/FLAG 注册；用户尝试覆盖基础类型记录；base checker 替换（按 M2 替换/卸载面）；所有权字段在旧版本注册后被静默更改（前后对比）；目录 required 缺失仍 seal 成功（若 M2 扩展根集）。

## 故障/并发

- 快照导入恢复 ownership（O5）；并发注册不改写已有记录；基础注册在 seal 后失败。

## 判定

- 合法描述全部可读且稳定；非法描述全部具名拒绝（零注册）；基础目录/必需根/不可替换性成立；M2 契约若未提供某观察面（如运行时所有权执行），明确登记未覆盖，不冒充。
