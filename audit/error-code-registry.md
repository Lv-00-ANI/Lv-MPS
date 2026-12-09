# 错误码发射点登记表

> 规格 §14.7：「每个码必须有发射点与判据。**未被发射的码不加 —— 那是装饰。**」
> 本表逐码登记「发射点 / 计划批次 / 状态」，B9 判据时逐条核对。

| 项 | 值 |
|---|---|
| 论域版本 | DOMAIN-1 |
| 核对批次 | **B9（判据补全）** |
| 判据 | 每个码若状态为「未发射」且无已排批次，则违反 §14.7 |

---

## 发射点登记

| 码 | 值 | 发射点 | 计划批次 | 状态 |
|---|---|---|---|---|
| `LV_OK` | 0 | 处处（成功返回） | B1 | **已发射** |
| `E_STALE_HANDLE` | 10 | `handle.c` get（rid/gen/epoch 不匹配）；`registry.c` lookup/transition/end（未登记 id） | B1 / B3 | **已发射** |
| `E_TYPE_MISMATCH` | 11 | `registry.c` insert（type==0 / 同 id 重复登记）；`registry.c` mg_add_protocol（重复协议 id） | **B3** | **已发射** |
| `E_OWNER_MISMATCH` | 12 | handle.c 4 处（非 owner 线程调用表操作） | T1-b | **已发射** |
| `E_OUT_OF_SCOPE` | 20 | constraint.c `lv_cs_judge`（键存在但掩码不足） | B4 | **已发射** |
| `E_UNJUDGED` | 21 | constraint.c `lv_cs_judge`（键不存在 = 未覆盖） | B4 | **已发射** |
| `E_CONSTRAINT_CHANGED` | 22 | **无**（约束集变更事件无载体；B4 改排 B7，B7 未做） | —（原 B7 未落地） | **已删除（依据 spec-gaps G79，2026-12-10）** |
| `E_LEASE_EXPIRED` | 23 | constraint.c `lv_lease_issue`（拒绝签发过期租约） | B4 | **已发射** |
| `E_NOT_READY` | 30 | `registry.c` transition（合法闭集之外的转移） | **B3** | **已发射** |
| `E_DRAINING` | 31 | handover.c 排空完成后的 old_write 写屏障 | B5 | **已发射** |
| `E_DESTROYED` | 32 | `registry.c` transition（终止态 DESTROYED / FAILED 出发的非法转移） | **B3** | **已发射** |
| `E_POOL_GONE` | 40 | pool.c 四项操作的池可达判定 | B4 | **已发射** |
| `E_POOL_EPOCH` | 41 | pool.c lookup 的 epoch 分支 | B4 | **已发射** |
| `E_POOL_FULL` | 42 | pool.c acquire 容量门 | B4 | **已发射** |
| `E_NOT_POOLABLE` | 43 | pool.c acquire 类型门 | B4 | **已发射** |
| `E_DEPTH_EXCEEDED` | 50 | **无**（类型递归深度检查属 CIC 前端，Owner 已移出范围；解析器深度上限返回 `TRI_PROBLEM` 而非 `lv_err`） | —（原 B3 未落地） | **已删除（依据 spec-gaps G79，2026-12-10）** |
| `E_ARENA_FULL` | 51 | handover.c begin 互斥量分配； `arena.c` alloc 满 / `handle.c` insert 满 / `registry.c` create（arena 不足）/ insert（登记表容量满）/ mg_add_protocol（>64 条或 arena 不足） | B1 / B3 | **已发射** |
| `E_INTERNAL` | 255 | `registry.c` 非法入参 / id 过长 / 非法 END kind / 非法目标态 / 内部状态损坏 | **B3** | **已发射** |

---

## 两条已裁决的码选择

| 情形 | 用哪个码 | 理由 |
|---|---|---|
| 句柄表 / 登记表容量耗尽 | **`E_ARENA_FULL(51)`** | 表的内存取自 arena，耗尽的是 arena 额度；登记表槽位用尽同属该层额度 |
| 资源池容量耗尽 | `E_POOL_FULL(42)`（B4 发射） | 池是独立机制，与 arena 不同层 |

**这两者必须分开。** 用同一个码会让「内核内存不够」与「资源池满」在账本上无法分辨 ——
与 `E_OUT_OF_SCOPE` / `E_UNJUDGED` 必须分开是同一条纪律。

---

## B9 核对判据

```
对每个码：
  若状态 = 已发射  -> 必须能在代码里找到 return 语句（可 grep）
  若状态 = 未发射  -> 计划批次必须非空，且该批次已完成或未过期
  若两者都不满足 -> 违规，该码必须删除或补发射点
```

**「已排期」不是免责。** B9 时若批次已过而仍未发射，按违规处理。

---

## 已删除码（收尾批次，2026-12-10）

| 码 | 值 | 删除依据 | 保留的痕迹 |
|---|---|---|---|
| `E_CONSTRAINT_CHANGED` | 22 | 约束集变更事件从未有载体（B4 登记改排 B7，B7 未做）；再保留就是 §14.7 点名的「装饰」 | 数值保留为空洞，不重排；`lv_err_name(22)` 回落 `E_UNKNOWN_CODE`（test_report / adv_report_err_name 钉住） |
| `E_DEPTH_EXCEEDED` | 50 | 类型递归深度检查属 CIC 前端，Owner 已明确移出范围；解析器深度上限返回 `TRI_PROBLEM`，与 `lv_err` 码闭集无发射关系（接口类型不匹配） | 数值保留为空洞；`lv_err_name(50)` 回落 `E_UNKNOWN_CODE`；`spec-gaps.md` G79 登记「将来落地时重新引入」 |

**删除后闭集规模**：错误码 17 个 -> **15 个**（`LV_OK` 不在该计数内；枚举项 18 -> 16）。全量发射点复核见 `audit/report-Closing.md`。

**空洞纪律**：删除**不得重排**其余枚举值 —— 历史日志/持久化记录里的旧码值仍按原值解释；
空洞是可追溯的「已删除」而不是「未定义」。判据：`test_report.c` 的
`test_lv_err_deleted_codes_keep_holes`（`E_UNJUDGED==21` / `E_LEASE_EXPIRED==23` / `E_POOL_EPOCH==41` / `E_ARENA_FULL==51` / `E_INTERNAL==255`）。
