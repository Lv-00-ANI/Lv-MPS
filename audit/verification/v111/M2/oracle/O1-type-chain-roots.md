# O1 类型注册绑定、检查链根、无环/版本/构成对应与自证拒绝

- 依据：D13 §5.4（类型注册绑定 CIC 模型+检查插件、根/装配/版本化）、§7.1/7.3/7.4、§17、§19；P-013 D2/D3；T5 MPS-41（类型注册绑定 CIC 模型+检查插件）；架构 §7.1/7.3/7.4；M2 契约头（入口/错误映射以冻结头为准）。本 oracle 不读实现内部状态。

## 不变量

1. 注册成功 ⇔ 完整：模型字节（规范格式、非空、哈希一致）+ 模型范围/抽象/残留/义务（summary/residual_note 必填）+ 已注册且 rooted 的检查器绑定 + 非空构成（用户类型至少一成员，成员已注册且链到 base）+ ownership 描述 + 合法 type_id/tag/版本；任一缺失/不符不注册。
2. 用户检查器链：每个依赖必须已注册且版本 ≥ min_version、id 哈希一致；链无环、闭合、能解析到 base-root 检查器；检查器 type_id/type_version/content_hash 必须与所绑定类型版本一致。用户类型→rooted checker；类型构成成员链→base 类型。
3. 构成与检查器依赖对应：按 M2 冻结契约的可判定规则（依赖须落在类型构成可达集/登记面）；正反例各一。
4. 自证禁止：seal 前只准 BASE_ROOT；seal 后 base 注册/base ID/tag/名/BASE_ROOT 标志一律拒绝；用户类型不得占用 base ID 区间/tag<0x2000/基名；候选不得借自身新类型/新检查器完成自身注册；快照/导入同样不得注入根/环。
5. 同 (type_id,type_version) 不可变：同内容幂等，异内容 TYPE_MISMATCH；失败零注册、stats 拒绝计数增量、原状态不变。

## 可观察面

- `type_system_ops`: register_checker/get_checker/register_type/get_type/get_type_by_tag/resolve_root/seal/stats；返回码 + lv_diag.reason（契约钉住的具名原因）；stats 计数；root info（depth/root_type/root_checker）。
- gate 对注册后类型的检查行为（LEGAL/PROBLEM/UNDECIDABLE、零回调）。

## 正例/对照

- 基础目录项全注册（required 按 M2 契约）并 seal；USER checker 直连 base-root 检查器，USER type 绑定之并含 base 成员；多级用户检查器链（若 M2 支持）与构成对应合法；同内容重复注册幂等；resolve_root depth 与 root_* 正确；gate 合法请求执行一次。

## 负例（须具名拒绝、零注册、计数可观察）

- 缺模型/空模型/坏哈希/坏 magic/trailing；缺 summary/residual_note/空 abstractions/residuals/obligations 违反契约规定；缺 checker/未注册 checker/checker 版本不符；缺构成/空构成/成员未注册/成员链断根/自成员；base 标志与 origin 不符；用户 BASE_ROOT/base ID/base tag/base 名/tag<0x2000；checker 自依赖、依赖未注册、min_version 不满足、未知依赖、多根；构成-依赖不对应；seal 前 USER、seal 后 BASE；候选自批。
- 环：顺序注册使直接自引用/互证环不可表示；用快照导入构造的环（O5）验证导入拒绝，不以“无法构造”冒充已测。

## 故障/并发

- 注册中断/失败后原注册表不变；并发注册同 (id,version)（若契约可稳定观察）：至多一个成功、其余幂等或冲突，无重复/半记录（按实现可观察面，不稳定则登记）。

## 判定

- 正例全成功且字段/根一致；负例全部失败且具名 reason 与预期类别一致、零副作用、拒绝计数增加；无“缺检查器却注册成功/无法判定当通过”。契约未钉住的具体 reason 以头注释为准，探针参数化并在报告登记。
