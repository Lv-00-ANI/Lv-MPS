# O2 — 句柄/身份表独立 oracle

- 条款：架构 §3.4.2、§4.4；D13 I2（§16）；P-013 D1/D4；MPS-35/51 的 M0 基础。
- 观察面：handle 端口（token 视作不透明 64 位；target 为探针自有哨兵对象）；不读内部槽表。
- 独立模型：句柄 =（表身份, 槽位, 代际, kind, mode）；释放使旧 token 永久失效；槽复用必须使旧 token 失效（ABA 防护）；失效解析不得访问/返回目标。

| 断言 | 预期 |
|---|---|
| 创建/解析 | create 成功返回非零 token；resolve 以相同 kind/mode 返回原 target |
| 容量 | capacity=1 时第二 create 失败（容量类），首个仍有效；live≤capacity |
| 释放 | release 后 resolve 旧 token 失败（失效类）；`out_target` 哨兵不被改写（失效不访问目标） |
| ABA | capacity=1：create A→release→create B：B 成功且 token≠A；A 失败、B 有效；64 轮 churn 所有旧 token 均失效 |
| kind | 期望 kind 不匹配 → 类型类错误，不写 out、不访问 target |
| mode | 受限句柄按非受限期望解析（或反向）→ 模式类错误；模式标签不可由解析方静默放宽/收紧 |
| 跨表 | 表 2 解析表 1 token 失败；即使两表同槽位也不得命中 |
| 非法 token | 0、全 1、任意位篡改 token 被拒；不写 out、不访问 target |
| 重复释放 | 二次 release 失败；其他句柄不受影响 |

错误分类要求：失效（stale/foreign/forged）、容量、类型、模式必须可区分；不要求与实现数值相同（适配层映射到端口枚举），但必须源自公开具名错误码。若公开 ABI 不区分某两类，在 evidence 记录为可验证性缺口，不静默合并。

并发（H11）：仅在公共契约声明句柄表线程安全时执行；以多线程 churn + 原子屏障记录实际交错数；若未声明，标“不适用/待契约”，不计通过。未覆盖：代际位宽回绕（需超大循环，单列）、跨进程校验（属 M8）、父链（M0 未要求）。

变异对照（模型）：`handle_aba`、`handle_stale_access`、`handle_mode_ignore`、`handle_kind_ignore`、`handle_capacity_over`、`handle_cross_table`。要求每个变异被至少一个 case 检出。

## 公共契约对齐（2026-12-18）

- 真实 ABI（`abi.h` + `fixed_point.h`）：`lv_handle` 48 字节，所有字段参与校验（字段篡改→stale）；`lvmps_handle_issue` 接受 `lv_handle_spec{owner,type,mode,flags}`（type!=0、mode 受限/非受限、flags=0、owner 三字段非零），表分配 resource_id/generation；`lvmps_handle_derive` 记录父链并设 DERIVED，受限父不得派生非受限（`LV_E_OUT_OF_SCOPE`），父退役级联失效；`lvmps_handle_require` 校验 expected_type（0=any）、expected_mode（`LVMPS_MODE_ANY` 跳过）、actor（NULL 跳过，须为 owner）；错误：stale/mutated→`LV_E_STALE_HANDLE`、type→`LV_E_TYPE_MISMATCH`、actor→`LV_E_OWNER_MISMATCH`、mode/升级→`LV_E_OUT_OF_SCOPE`、满→`LV_E_ARENA_FULL`、非法入参→`LV_E_INTERNAL`。表声明线性化、回调不在锁内。
- 真实 P02 增补用例（适配时）：derive 正常与受限父→非受限拒绝；父退役后子孙失效；owner 不匹配；token 任一字段篡改；跨 issuance_domain/boot_generation/pool_epoch 拒绝；容量满 `LV_E_ARENA_FULL` 且既有句柄有效；多线程 churn（记录交错数）与“失效不访问目标”（out 哨兵不变）。
- 模型 H1–H10 覆盖抽象代际/ABA/模式/类型/容量/跨表；模型无 derive/owner 维度，属抽象端口边界，不得据此判真实句柄完整。
