# O5 关键绑定规范字节、状态与类型固定

- 依据：D13 §12.1/§12.5（关键绑定结构记录、恢复同绑定/不升级）、§19.3；T5 MPS-54/39/42；P-013 D7；架构 §8.5；冻结 `kernel/binding.h` 规范布局与错误映射。
- 论域：`lv_binding_record` 四类、规范字节、哈希、编解码/校验、状态与显式默认/缺失/损坏语义；持久化存储与恢复编排归 M6b。

## 不变量

1. **逻辑键与只增代际**：逻辑键 = `(kind, lv_binding_key)`；`record_generation` 按键单调（≥1）；同键仅一个当前代；旧代保留历史、不得覆盖/回退/复活；同代异内容拒绝（`binding.generation`）；`record_version=1`、`format=1`、`codec=1`；未知版本拒绝。
2. **规范字节**：小端、无填充、字段顺序如头；字符串/字节带 u32 长度；evidence/conditions 带长度；checker pins 按 `(checker_id bytes, checker_version)` 升序唯一；尾部 u64 `content_hash = FNV-1a64(前导全部字节)`（basis `0xcbf29ce484222325`，prime `0x100000001b3`）。
3. **编解码**：`encode` 接受 content_hash 0 或匹配值；不一致→`E_TYPE_MISMATCH/binding.corrupt` 且不写；短缓冲→零写、`out->len=required`、`E_ARENA_FULL/binding.capacity`；`decode` 校验格式/版本/长度/顺序/字段/哈希，失败 out 清零；`decode` 指针借用输入缓冲；截断/尾随/非规范→`binding.corrupt`，未知 format/version→`binding.version`。
4. **状态**：`validate` 自包含校验后，REVOKED flag→REVOKED；否则有期限且（`now->boot_generation != record.boot_generation` 或 `now->ns >= expires_at_ns`）→EXPIRED；否则 ACTIVE。合法但过期/撤销仍返回 LV_OK 并填 state；`now==NULL` 对有期限记录→`E_INTERNAL/binding.args`；无期限记录跨重启 ACTIVE。
5. **缺失/显式默认/损坏**：ABSENT 仅在查询/存储层产生，不是“未指定”，不合成默认；显式 kernel default 是 ACTIVE 记录（`binding.default`），与缺失（`binding.absent`）不同；损坏当前代不得静默选旧/新代；未知/损坏失败关闭（处置缺失的默认+记录语义属 M6a）。
6. **TypeBinding**：固定 `(type_id,type_version,type_content_hash)` + checker pins（1..16），永不取 latest；缺失/不符阻断；恢复同绑定不升级。
7. **权威自包含规则**：用户绑定内核组件→`binding.user_manages_kernel`；用户 provider 声称内核哈希→`binding.user_replaces_kernel`；域授权插件自绑/provider==issuer→`binding.self_binding`；checker/type 插件声明→`mode.plugin_declares`/`binding.authority`；外部状态相关权威（安装/绑定/父模式）由服务层失败关闭。

## 可观察面

- `lvmps_binding_content_hash/encode/decode/validate` 返回码、`diag.detail`、输出字节/记录/state；独立编码器逐字节对照；`binding_store`/`provider bind`（经由 P06）对缺失/显式默认/损坏/代际的观察。

## 正例/对照

- 四类记录（含显式默认、用户 provider、kernel-default disposal、domain/cell/kernel mode grant、1/16 pin TypeBinding）独立字节与实现逐字节一致；decode 往返逐字段一致；validate ACTIVE；短缓冲先查询后写入；无期限跨 boot 代仍 ACTIVE；同内容重复编码一致。

## 负例/反例

- 坏 format/kind/record_version/flags；键 scope 未用字段非零；非法 authority/kind 组合；用户绑内核组件；用户哈希冒充内核；自绑；checker/type 插件声明；proof/conditions 超限；codec 不一致；pin 空/降序/重复/超 16/哈希不匹配/未知 path_class；reserved 非零；截断/尾随/改字节/改哈希；`record_generation=0`；时间到界仍 ACTIVE；跨 boot 代仍有效；坏记录被当默认/回退旧代。

## 故障注入

- 编码缓冲边界（恰好/少 1 字节/0 缓冲）；decode 输入边界（每条长度字段 ±1）；损坏当前代与旧代并存；恢复时缺/损绑定（与 P06 对接）。

## 判定

- 规范字节/哈希与独立 oracle 一致；所有篡改与非法组合精确拒绝且无部分输出；状态转移精确；缺失≠显式默认；TypeBinding 严格固定不取 latest；恢复不升级。
