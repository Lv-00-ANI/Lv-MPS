# O3 桥值与完整 48B 句柄身份

- 来源：D13 v1.11 §11（值/句柄）、§12.2；架构报告 §12.2；T5 MPS-13（跨语言调用与所有权不变量；负例：超宽/负值往返）、MPS-29（句柄/能力完整）；冻结 `abi.h`（lv_handle 字段与语义、lv_value_kind）、`bridge.h`；M7 契约 README §2.3/§2.4/§3、`bridge_service.h` 值编解码/句柄账注释。
- 探针：M7-P04（值/句柄）、M7-P05（模式）、M7-P10（FAST 静态）。

## 线格式（独立 oracle，不复用实现编码器）

单值 `[kind:u8][payload]`，LE、无填充：

| kind | 名称 | payload |
|---|---|---|
| 0 | NONE | 无 |
| 1 | BYTES | u32 len + bytes |
| 2 | INT | int64 二补码 8B LE |
| 3 | BOOL | 1B 0/1 |
| 4 | HANDLE | 48B：issuance_domain u64, boot_generation u64, pool_epoch u64, resource_id u64, generation u32, type u32, mode u32, flags u32 |
| 5 | LIST | u32 count + 顺序元素 |
| 6 | MAP | u32 count + (STRING key, value) 对；键按 UTF-8 字节严格升序且唯一 |
| 7 | STRING | u32 len + 合法 UTF-8 |

上限：编码 ≤ 4 MiB、深度 32、LIST ≤ 4096、MAP ≤ 1024、节点 ≤ 16384、每值 HANDLE ≤ 256。

## 不变量

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | C 恒等桥与 Python 回显对合法值逐字节等于独立 oracle 编码；BYTES/STRING 不混淆；INT 64 位边界（INT64_MIN/MAX/-1/0）精确 | P04：探针独立构造字节并比较 |
| I2 | 容器嵌套/空容器/规范 MAP 逐字节往返；MAP 键按 UTF-8 字节序（含多字节键） | P04 |
| I3 | 畸形输入拒绝且零输出：尾随字节/截断/未知 kind/BOOL≠0,1/坏 UTF-8/非规范 MAP 序/重复键 → `E_TYPE_MISMATCH`；超限（LIST>4096、MAP>1024、>4MiB、HANDLE>256）→ `E_ARENA_FULL`；坏句柄字段 → `E_STALE_HANDLE` | P04 C 恒等桥 + Python |
| I4 | 句柄有效性（oracle 按 abi.h）：issuance_domain/boot_generation/resource_id/generation/type 非零；mode ∈ {RESTRICTED,UNRESTRICTED}；flags ⊆ DERIVED；否则结构非法 `E_STALE_HANDLE` | P04 坏句柄矩阵 |
| I5 | 句柄身份是 48B 全字段：8 个字段各自单独改变得到不同身份；身份不按 resource_id/type/mode 合并；`swap` 交换输出两身份均可（各自持有一次） | P04 H0..H8 逐字段 + swap |
| I6 | 入站每次出现预留一次；出站每次出现必须匹配**本次调用**已持有的一次出现；重复输出需重复入站；暂存/重放跨调用旧句柄、未持有输出 → `E_STALE_HANDLE + EFFECT_UNKNOWN`、零输出；调用结束前全部归还 | P04 duplicate/alias/stash/stash_return；stats.outstanding=0、handle_stale 增加 |
| I7 | Python 侧只见到值对象与 `lv_mps.Handle`：不可构造、不可设置属性、只读、按全字段相等/哈希、无指针或整数地址暴露 | P04 夹具断言位掩码 |
| I8 | 完整身份不授予信任/权限：语言、角色、句柄值本身不绕过模式/授权（模式违规 O4；角色 O7） | P04/P05/P07 |
| I9 | C 恒等桥 FAST：不初始化 CPython、函数体无 allocator/CPython 调用、不写 Python 全局 | P04 运行（Python init 前后）+ P10 静态 |

## 反例/对照

- 反例：仅 resource_id/generation 相同、type/domain/pool_epoch 不同的两个句柄被合并（alias 成功）→ 违例。
- 反例：入站 1 次却可输出 2 次；上一调用暂存的句柄在下一调用成功输出；伪造/未持有句柄被接受 → 违例。
- 反例：Python 能构造 Handle 或修改其字段/读取指针 → 违例。
- 反例：畸形值被接受或部分输出；坏句柄被当作普通值接受 → 违例。
- 对照：同一身份入站 2 次、出站 2 次成功；合法值与真实句柄往返成功。
- 反例验证均要求 canary 不变（零写入）与错误后句柄账归零。

## 边界

- **C 恒等桥 entry 名称**：实现只接受 `entry=="identity"` 或 `"c"`（`bridge_core.c` 内部常量）；该名称未在公共头或 M7 服务头/README 写明。探针对齐实现事实（"identity"），并把“C 恒等桥 entry 名未文档化”作为契约文档缺口报告 lead；不影响 FAST/恒等语义。
- 桥不持句柄表：不验证句柄语义有效性（存在/代际/所有者/派生），仅结构有效性与本次调用身份账；语义由 gate/handle table（M0/M3）负责。
- 不做 4MiB 全量边界压力（只验证刚好超限/合法的代表值）；节点数上限以代表值验证。
