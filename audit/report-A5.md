# report-A5 —— 证伪包（B1 机制内核骨架）

| 项 | 值 |
|---|---|
| package | **A5 证伪**（k-verify） |
| 论域版本 | **DOMAIN-1**（audit/domain-registry.md；绑定 LV-MPS-ENG-SPEC-001@v1.2） |
| 主张者 | A1（k-arena）/ A2（k-handle）/ A3（k-report） |
| 被证伪主张 | 派单表 8 条 + lead 于 2026-12-08T23:22 采纳的追加不变量 I-R3（共 9 组） |
| 结论摘要 | **9/9 组均未找到反例**（搜索范围与独立工具逐条给出）；另报 **5 项范围外发现/风险** 与 **5 项待裁定语义**（§5、§6），均需协调者派回作者或裁决 |
| 可写文件 | `tests/adversarial/adv_arena_alloc_fail.c`、`adv_arena_reset.c`、`adv_handle_capacity.c`、`adv_handle_epoch.c`、`adv_handle_stale_reuse.c`、`adv_report_checked_drift.c`、`adv_report_err_name.c`、`adv_report_projection.c`、`adv_report_warnings.c`、`audit/report-A5.md` |
| 命令 | 见 §8.1（逐字）；最后一条为 `mingw32-make test` |
| 退出码 | **0**（`mingw32-make test` 末条；`[all tests passed]`） |
| 产物证据 | §8.2：`make test` 尾部 + 3 工具链 27/27 PASS + 变异 17/17 CAUGHT + 深度探针输出 + 源文件/用例哈希 |
| 不变量覆盖 | §7.3（存在+epoch+gen 三重校验、代际级联）、§7.4（池重启失效）、§13.0（三态投影/失败吸收未知/警告不改状态）、§13.1（expected 基数/空结果）、§14.7（错误码闭集）、D03 §4.2（OBJ-CAP-CEILING 0xFFFFF）、**I-R3**（checked 记账） |
| 未完成 | §9.1 逐项列（无 32 位/多平台执行、无 ASan、未做并发/多线程、未复审 A1–A3 的 unit/neg 用例） |
| 降级说明 | §9.2：ASan/UBSan 在本环境不可用（MinGW 缺运行时），以 `-ftrapv` + `-fanalyzer` + 17 变异 + 2^32 深度探针替代；未因此降低任何结论档位 |

> 本包**未写入**任何业务代码：`src/kernel/*.c`、`src/lv_mps.h`、`Makefile` 的变更均来自 A3/lead（时间戳 23:24–23:29），与 A5 无关。
> 本包对每条主张的判定标准严格限定为**派单表原句**；规格未定义的行为不擅自判违规，一律进 §6「待裁定」。

---

## 1. 八条主张的结论总表

| # | 主张（派单表原文） | 主张者 | 结论 | 反例 | 攻击用例（必须 PASS） |
|---:|---|---|---|---|---|
| 1 | arena 的 alloc 失败时返回 NULL，不崩溃 | A1 k-arena | **未找到反例** | 未找到 | `adv_arena_alloc_fail.c` |
| 2 | arena reset 后 used 归零且可重新分配 | A1 k-arena | **未找到反例** | 未找到 | `adv_arena_reset.c` |
| 3 | 句柄表 remove 后同 slot 复用，旧句柄返回 E_STALE | A2 k-handle | **未找到反例** | 未找到 | `adv_handle_stale_reuse.c` |
| 4 | bump_epoch 后**全部**旧句柄失效 | A2 k-handle | **未找到反例**（单表语义）；多池读法见 §5.1 范围外发现 | 未找到 | `adv_handle_epoch.c` |
| 5 | 容量上限 0xFFFFF 处显式拒绝，不静默截断 | A2 k-handle | **未找到反例** | 未找到 | `adv_handle_capacity.c` |
| 6 | 报告：expected>0 且 checked==0 投影不得为 LEGAL | A3 k-report | **未找到反例** | 未找到 | `adv_report_projection.c` |
| 7 | 警告不改变投影 | A3 k-report | **未找到反例** | 未找到 | `adv_report_warnings.c` |
| 8 | lv_err_name 对未知码不返回 NULL、不崩溃 | A3 k-report | **未找到反例** | 未找到 | `adv_report_err_name.c` |
| **I-R3** | checked == passes + failures + unknowns；warnings 不计入；每项恰调 pass/fail/unknown 之一 | A3 k-report + lead（采纳 A5 提议） | **未找到反例** | 未找到 | `adv_report_checked_drift.c` |

**目录语义**：`tests/adversarial/` 的约定是「必须 PASS」；每个用例退出码 0 = 全部断言成立（未找到反例），非 0 = 找到反例（`make adversarial` 报 `BUG FOUND`）。`tests/negative/` 的负例是另一语义（必须 FAIL），两者已由 lead 分离。

---

## 2. 逐条证伪记录（schema：被证伪主张 / 主张者 / 反例 / 搜索范围 / 独立工具）

### 2.1 主张 1 —— arena alloc 失败返回 NULL、不崩溃

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「arena 的 `alloc` 失败时返回 NULL，不崩溃」 |
| 主张者 | A1（k-arena）；依据规格 §7.7 判据 2 |
| 反例 | **未找到** |
| 搜索范围 | ① 非法对齐 `align ∈ {0,3,5,6,7,9,15,17,31,32,64,SIZE_MAX}`（NULL 或真对齐二选一，不得错对齐）；② 合法对齐 `{1,2,4,8,16}` 必须成功且地址对齐；③ `n ∈ {0,1,8,37,64,65,100000, SIZE_MAX-7, SIZE_MAX/2+1, SIZE_MAX}`；④ 容量 `{0,16,37,64,100,512}`；⑤ 容量恰好用尽（逐字节 37/37、64/64）；⑥ 失败请求不得消耗 `used`；⑦ 失败请求不得破坏已发放块（8 块混合尺寸/对齐 + 全区重叠检测 + 内容回验）；⑧ `create(SIZE_MAX / SIZE_MAX-46 / -47 / -100)` 必须 NULL；⑨ `alloc(NULL,…)`、`destroy(NULL)`、`reset(NULL)`、`used(NULL)`；⑩ 20 000 步随机 alloc/reset 序列（LCG，含 0/3/5 对齐与 0 长度）只断言不崩溃且 `used ≤ capacity` |
| 独立工具 | 与主张者共用工具集**不同**：直接 `cc`/`clang` 三工具链（gcc 16.1.0 `-O2`、gcc `-O0 -ftrapv`、clang 22.1.7 `-O2`），不依赖 `make unit`；另用 17 变异体（见 §8.4）证明断言有判别力；`gcc -fanalyzer` 对 `arena.c` 0 warning |
| 证据 | `make test` → `ADV PASS: 主张 1（alloc 失败返回 NULL、不崩溃）未找到反例`；三工具链 27/27 PASS（§8.3）；变异 M01/M02/M03 均被该用例捕获（§8.4） |

**附：A1 自述语义与实现不一致（非主张 1 反例，登记于 §5.4）**
`arena.c:15-19` 自述「`n == 0`：…零长度永远不被判为失败」，但实测
`create(100); alloc(97,1); alloc(0,16) → NULL`（`used` 不变）：
当对齐填充放不下时零长度请求被判失败。主张 1 只要求「失败 → NULL」，故不构成反例；但 A1 报告的自述需更正边界。

### 2.2 主张 2 —— reset 后 used 归零且可重新分配

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「arena `reset` 后 `used` 归零且可重新分配」 |
| 主张者 | A1（k-arena）；依据规格 §7.7（常数时间回收、回绕 bump 指针） |
| 反例 | **未找到** |
| 搜索范围 | ① 空 arena reset；② 分配 10 块后 reset（`used>0 → 0`）；③ reset 后逐字节分配满 64/64、再请求 NULL；④ `alloc(SIZE_MAX)` 失败后 reset 仍可分配整容量且可写满；⑤ 连续 100 轮 reset（每 10 轮满容量重分配）；⑥ `reset(NULL)` 不崩溃。旧指针在 reset 后使用属调用方错误，按主张原文**不纳**断言 |
| 独立工具 | 同上三工具链 + 变异（本目标无专属变异；内存序由 M01/M02 覆盖同文件） |
| 证据 | `ADV PASS: 主张 2（reset 后 used 归零且可重新分配）未找到反例`；三工具链 PASS |

### 2.3 主张 3 —— remove 后同 slot 复用，旧句柄 E_STALE

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「句柄表 `remove` 后同 slot 复用，旧句柄返回 `E_STALE`」 |
| 主张者 | A2（k-handle）；依据规格 §7.3（存在 + epoch + gen 三重校验，否则 `E_STALE`）与代际级联 |
| 反例 | **未找到** |
| 搜索范围 | ① cap=1 最小复用（同 `resource_id`、旧 get/remove 均 `E_STALE`、旧句柄不得误删新资源）；② **200 000 次**同 slot remove/insert 循环（无失败、旧句柄恒 stale、rid 恒定）；③ cap=4 中间槽位复用且其余 3 句柄不受影响；④ 伪造/越界/未插入过的句柄：`gen±1`、`gen=0`、`gen=UINT32_MAX`、`rid=0`、`rid=cap`（slot 未用）、`rid=cap+1`、`rid=2^32`、`rid=2^32+1`、全零句柄 → 全 `E_STALE`；⑤ `get/remove/insert` 的 NULL 入参 → 非 `LV_OK` 且不崩溃；⑥ cap=2、一个长期句柄 + 另一槽位 100 000 次换手（槽位不泄漏、长期句柄始终有效）；⑦ gen 回绕：**以一次性深度探针实际执行 2^32-2 次复用**（§8.5），槽位在 `gen==UINT32_MAX` 时永久退役，`insert` 返回 `E_ARENA_FULL(51)`，旧句柄 `get=E_STALE_HANDLE(10)`，无 ABA 复活；静态对应 `handle.c:184-189`（remove）与 `handle.c:219-222`（bump_epoch） |
| 独立工具 | 三工具链 + 变异 M04/M05（分别删 gen 校验、删 remove 的 gen 自增，均捕获）+ 独立深度探针（非 unit 测试，2^32 次复用，75.40 s）+ `-fanalyzer` 0 warning |
| 证据 | `ADV PASS: 主张 3（同 slot 复用 + 旧句柄 E_STALE）未找到反例`；深度探针输出见 §8.5 |

### 2.4 主张 4 —— bump_epoch 后全部旧句柄失效

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「`bump_epoch` 后**全部**旧句柄失效」 |
| 主张者 | A2（k-handle）；依据规格 §7.3 与 §7.4（池重启 → 非元资源句柄全部失效） |
| 反例 | **单表语义：未找到**。多池读法存在范围外缺陷（§5.1）：两张表的默认 `pool_epoch` 都是 1，导致 A 表签发的句柄可被 B 表接受；A 表 bump 后，其旧句柄在 B 表仍被接受 |
| 搜索范围 | ① 8 槽全满后删 2 个再补 2 个（覆盖「bump 前已删除」与「在表」两类旧句柄），bump(2) 后 10 个曾签发句柄全部 `E_STALE`（get 与 remove 双查）；② 连续 bump(3)：上一代全部失效；③ **epoch 数值回退** bump(1)：旧 epoch=1 句柄不得因数值相同复活（gen 级联第二道闸）；④ 空表 bump 后新句柄 epoch 生效；⑤ 同值 bump：拒绝（`E_INTERNAL=255`）且不改变状态——实现选择，已按「成功即须全部失效、拒绝即不得有副作用」双分支断言；⑥ 未插入/伪造句柄 9 类（含 `rid=2^32+1` 不得截断命中）全 `E_STALE`；⑦ `bump_epoch(NULL,…)` 非 `LV_OK` |
| 独立工具 | 三工具链 + 变异 M06（bump 改为 no-op，捕获：8 个旧句柄仍有效）+ `-fanalyzer` |
| 证据 | `ADV PASS: 主张 4（bump_epoch 后全部旧句柄失效）未找到反例`；范围外多池复现见 §5.1 |

### 2.5 主张 5 —— 0xFFFFF 容量上限显式拒绝、不静默截断

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「容量上限 0xFFFFF 处**显式拒绝**，不静默截断」 |
| 主张者 | A2（k-handle）；依据 D03 §4.2（LZ2_OBJ_MAX_CAP=0xFFFFF、20 位索引；OBJ-CAP-CEILING/R264 教训）与规格 §14.7 |
| 反例 | **未找到** |
| 搜索范围 | ① `create(cap ∈ {0x100000, 0x100001, 0x80000000, 0xFFFFFFFF})` 在 64 KiB arena **与** 64 MiB arena（足够容纳 0x100000 槽位）上均必须 NULL——后者专防「忽略上限但恰好因 arena 太小而 NULL」的假阴性；② **恰好 0xFFFFF 次 insert 全部成功**（16 MiB 槽位），每一次 `resource_id ∈ [1,0xFFFFF]` 且位图无重复（截断的典型症状是两活对象共享 rid）；③ 第 0xFFFFF+1 次 insert 显式拒绝且 `out` 不被写半成品，重复请求持续拒绝；④ 全部 0xFFFFF 个句柄可 get、type_out 不串；⑤ 满表 remove 后同槽复用；⑥ rid 截断攻击：`rid=0x100000 / 2^32 / 2^32+1 / 0` 全 `E_STALE` |
| 独立工具 | 三工具链 + 变异 M07（`capacity > 0xFFFFF` 检查删除；若测试只在 64 KiB arena 上跑会**漏检**，已用 64 MiB arena 判别性检查补强）+ `-fanalyzer` |
| 证据 | `ADV PASS: 主张 5（0xFFFFF 上限显式拒绝、不静默截断）未找到反例`；实际错误码 `E_ARENA_FULL(51)`（见 §6.2 码选择问题） |

### 2.6 主张 6 —— expected>0 且 checked==0 不得 LEGAL

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「报告：`expected>0` 且 `checked==0` 投影不得为 `LEGAL`」 |
| 主张者 | A3（k-report）；依据规格 §13.1（执行 0 项/预期非零 → 失败）与 §14.5 I-R1 |
| 反例 | **未找到** |
| 搜索范围 | ① 1280 组 API 可构造组合（`expected ∈ {0,1,2,5,UINT32_MAX}` × `passes/failures/unknowns/warnings ∈ {0,1,2,5}`），逐组核对：失败非空→`PROBLEM`；否则未知非空→`UNDECIDABLE`（不得降格）；否则 expected>0 且 checked==0→非 `LEGAL`（16 组覆盖 claim 6）；否则→`LEGAL`；② 投影不得修改报告对象（逐字节快照比对）；③ §13.1 三行空结果表：`expected=0,checked=0→LEGAL`、`expected=5/checked=0→PROBLEM`、`expected=UINT32_MAX/checked=0→非 LEGAL`；④ 失败+未知并存保留原始项（投影层吸收）；⑤ NULL 入参不崩溃且 `project(NULL)=UNDECIDABLE`；⑥ `checked>expected` 的畸形输入按 §13.0 字面投影（规格未覆盖，见 §6.5） |
| 独立工具 | 三工具链 + 变异 M08/M09/M17（分别删空检查分支、给空检查加 warnings 例外、破坏失败吸收顺序，均捕获）+ `-fanalyzer` |
| 证据 | `ADV PASS: 主张 6（expected>0 且 checked==0 不得 LEGAL）未找到反例`；变异后首条反例行：`expected=1 且 checked=0 投影为 LEGAL` |

### 2.7 主张 7 —— 警告不改变投影

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「警告不改变投影」（规格 §13.0：警告永不改变状态） |
| 主张者 | A3（k-report）；依据 §13.0 三条投影纪律第 3 条、C-原则与裁定 §7 |
| 反例 | **未找到** |
| 搜索范围 | ① 不变性枚举：`expected ∈ {0,1,2,5,UINT32_MAX}` × `passes/failures/unknowns ∈ {0,1,2,5}` × 警告 `{0,1,2,5}`，共 960 次「加警告前后投影相同」检查；② 边界：`warnings=UINT32_MAX`（等价 2^32 次 warn 的计数终态）投影不变；③ 显式组合：只有警告（`expected=0` 与 `expected=checked=2` 两形）→ `LEGAL`；警告+未知→`UNDECIDABLE`；警告+失败→`PROBLEM`；警告+失败+未知→`PROBLEM` 且原始项保留；零检查+警告→非 `LEGAL`（警告不得掩盖空结果）；④ API 路径：`warn` 只递增 `warnings`，不改 `checked/passes/failures/unknowns`，投影不变；⑤ `warnings` 回绕（`UINT32_MAX → 0`）投影不变 |
| 独立工具 | 三工具链 + 变异 M10（把 warnings 计入未知分支，捕获：仅警告组合投影被改成 `UNDECIDABLE`）+ `-fanalyzer` |
| 证据 | `ADV PASS: 主张 7（警告不改变投影）未找到反例` |

### 2.8 主张 8 —— lv_err_name 未知码不返回 NULL、不崩溃

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「`lv_err_name` 对未知码不返回 NULL、不崩溃」 |
| 主张者 | A3（k-report）；依据规格 §14.7（错误码闭集）与 §15.9（名称取论域名） |
| 反例 | **未找到** |
| 搜索范围 | ① 闭集 18 个码的**精确名称**逐字比对（`E_OK`、`E_STALE_HANDLE`…`E_INTERNAL`，按规格 §14.7 拼写）；② 全部非闭集值：`[-1024, 4096]` 区间逐值 + `INT_MIN/INT_MIN+1/-2/-1/1/2/9/13/19/24/29/33/39/44/49/52/99/254/256/1000/65535/65536/0xDEADBEEF/INT_MAX-1/INT_MAX`，全部非 NULL 非空；③ 100 000 次伪随机 `int` 抽样（LCG 可复现）全非 NULL 非空；④ 扩展：`lv_tri_name` 对 `{0,1,2}` 精确为 `LEGAL/PROBLEM/UNDECIDABLE`，对 `{3,4,99,-1,INT_MIN,INT_MAX}` 非 NULL 非空 |
| 独立工具 | 三工具链 + 变异 M11（未知码分支 `return NULL`，捕获：首个未知码 `-1024` 返回 NULL）+ `-fanalyzer` |
| 证据 | `ADV PASS: 主张 8（未知错误码不返回 NULL、不崩溃）未找到反例` |

### 2.9 追加主张 I-R3 —— checked 记账不变量

| 字段 | 值 |
|---|---|
| 被证伪主张 | 「I-R3：`checked == passes + failures + unknowns`；`warnings` 不得计入 `checked`；每个被检查项恰调用 `pass/fail/unknown` 之一」（lead 采纳 A5 接口缺口提议后新增，`src/lv_mps.h` 23:26:42） |
| 主张者 | A3（k-report 实现方）+ lead（规格化） |
| 反例 | **未找到** |
| 搜索范围 | ① `init` 必须清零四个计数器（先以 0xA5 污染再 init，含 `passes`）；② 逐函数增量：`pass/fail/unknown` 各自 +1 且 `checked` +1，`warn` 不动 `checked`；③ 只有警告 1000 次 → `checked=0`；④ 5 轮混算 + 20 000 次随机 `{pass,fail,unknown,warn}` 序列，每一步后核 I-R3；⑤ **2^32 回绕边界**：直接构造等价终态（`passes=UINT32_MAX-2, failures=1, unknowns=1, checked=UINT32_MAX`）后再调 `pass()` 三次、`failures=UINT32_MAX` 再 `fail()`、`unknowns=UINT32_MAX` 再 `unknown()`、`warnings=UINT32_MAX` 再 `warn()`——`checked` 必须与三者和同回绕；⑥ 与主张 6 联动：`init(3)` 后 `project != LEGAL`，3 次 `pass` 后 `checked=3` 且 `LEGAL`；⑦ **篡改检测**：直写 `checked=0` 或 `passes=0` 破坏 I-R3 后投影不得 `LEGAL`（实测 `PROBLEM`）；⑧ NULL 入参不崩溃 |
| 独立工具 | 三工具链 + 变异 M12–M16（分别删 `pass` 的 checked 自增、让 `warn` 自增 checked、删 I-R3 投影拦截、删 init 的 passes 清零、删 fail 的 checked 自增——5 个全部捕获）+ `-fanalyzer` |
| 证据 | `ADV PASS: I-R3（checked == passes+failures+unknowns、warnings 不计入）未找到反例`；`neg_report_checked_drift.c`（k-report 负例）同批 `make test` OK |

---

## 3. 对 A5 首轮接口缺口提议的回归确认

首轮（23:1x）在 `adv_report_warnings.c` 中登记的缺口「没有『记一次通过』的 API，`checked` 只能由调用方直写」已被 lead 采纳并落地：

| 项 | 落地证据 |
|---|---|
| `lv_report` 新增 `uint32_t passes` | `src/lv_mps.h` `typedef struct { … passes; … } lv_report;`（23:26:42，SHA256 前 16 位 `1CAE6DBD49B55642`） |
| 新增 `void lv_report_pass(lv_report *r)` | 头文件声明 + `report.c:45-53` 实现（`++passes; ++checked;`） |
| I-R3 | `report.c:100-113` 投影前拦截 `checked != passes+failures+unknowns → PROBLEM`；A5 攻击 `adv_report_checked_drift.c` PASS |
| 本轮新用例 | `neg_report_checked_drift.c`（k-report 负例）与 `adv_report_checked_drift.c`（A5 正面攻击）同批通过 |

---

## 4. 结论边界（「未找到反例」≠「主张成立」）

按 `audit/report-schema.md` §3：**「未找到反例」不等于主张成立，只说明搜索范围内没反例。**
本报告所有「未找到反例」仅覆盖 §2 各条列出的输入/路径；未覆盖项见 §9.1。

---

## 5. 主张范围外发现（需协调者派回作者或裁决，A5 不修改业务代码）

### 5.1 跨表（跨池）句柄混淆：默认 `pool_epoch` 恒为 1（主张 4 的多池读法缺口）

- 位置：`src/kernel/handle.c:37`（`LV_HT_EPOCH_INIT 1`）+ `lv_ht_create` 无 epoch 入参（`src/lv_mps.h:86`，共享冻结头）。
- 最小复现（A5 独立探针，逐语句求值，非 printf 参数序依赖）：

```c
lv_arena *a1 = lv_arena_create(4096), *a2 = lv_arena_create(4096);
lv_handletab *t1 = lv_ht_create(a1, 4), *t2 = lv_ht_create(a2, 4);
lv_handle x1, x2; uint32_t ty = 0xDEADBEEF;
lv_ht_insert(t1, KIND_READ, &x1);   /* x1 = {epoch=1, rid=1, gen=1} */
lv_ht_insert(t2, KIND_PERM, &x2);   /* x2 = {epoch=1, rid=1, gen=1} */
lv_ht_get(t2, &x1, &ty);            /* -> LV_OK(0)：A 表句柄被 B 表接受 */
lv_ht_bump_epoch(t1, 2);            /* -> LV_OK */
lv_ht_get(t1, &x1, &ty);            /* -> E_STALE_HANDLE(10)：本表已失效 */
lv_ht_get(t2, &x1, &ty);            /* -> LV_OK(0)：旧句柄在另一张表仍有效 */
```

- 实测输出：`A cross: get(t1-handle) on t2 -> 0 (0=accepted; 10=stale)`；`A bump(t1,2)=0 ; get(old x1) on t1 -> 10 ; on t2 -> 0`。
- 判定：**不判为主张 4 反例**（主张 4 只谈「该次 bump 的表」；该表内 10 个旧句柄全部失效已实测）。但规格 §7.3 的 `pool_epoch` 设计目的（「防池重启后旧句柄指向新资源」）在多池/新表重启路径上**未被满足**。根因是公共头没有 create 时 epoch 入口，A2 无法从 `lv_ht_create` 获得唯一 epoch。
- 处置建议：见 §7.3（ADR / DOMAIN 升版讨论，不由 A5 改共享文件）。

### 5.2 类型闭集未在句柄表强制（`KIND__COUNT` 及以上被接受）

- 位置：`handle.c:122-157`（`lv_ht_insert` 不校验 `type ∈ lv_kind` 六值闭集）。
- 实测：`insert(type=6/7/99/0xFFFFFFFF) → LV_OK`，`get` 原样返回 `type_out=6/7/99/0xFFFFFFFF`。
- 判定：**不判违规**——规格 §3.7.1 只说「种类必须闭集」，未规定由句柄表还是类型层强制；且 §5.2 类型定义权威在类型系统。需协调者裁定归属；若归属 A2，则这是缺口（并有 `E_TYPE_MISMATCH(11)` 无发射点的连带问题，见 §5.3）。

### 5.3 错误码发射点缺口（§18 未来判据的预登记，不属本批主张）

- 统计命令：`Select-String -Path src/kernel/*.c -Pattern 'return <CODE>'`。
- 结果：`E_TYPE_MISMATCH=0`、`E_POOL_FULL=0`、`E_POOL_EPOCH=0`、`E_ARENA_FULL=1`、`E_STALE_HANDLE=2`。
- 判定：PROJECT.md §10.2 判据 3「规格第 18 章全部错误码都有发射点（无死码）」是**后续批次**判据；本批不判违规，仅预登记，避免到期才发现。
- 关联裁决：句柄表满用 `E_ARENA_FULL(51)`（实测），而 §14.7 的 `E_POOL_FULL(42)` 字面是「池容量已满」——码选择需协调者裁定（见 §6.2）。

### 5.4 A1 自述语义与实现的边界不一致（文档级问题）

- `arena.c:15-19` 自述「`n == 0`：不推进 bump 指针，返回按 align 对齐的有效指针；NULL 严格等价于『无法满足请求』，因此零长度永远不被判为失败」。
- 实测（A5 探针，逐语句求值）：`create(100); p=alloc(97,1); used=97; alloc(0,16) → NULL; used_after=97`。
- 判定：主张 1 不要求零长度必成功，故**不是主张 1 反例**；但 A1 报告/report 的自述需修正为「零长度在可用对齐填充足够时成功，否则返回 NULL」。

### 5.5 `retired` 字段只写不读（维护性风险，非缺陷）

- `handle.c:44` 定义、`handle.c:187` 与 `handle.c:220` 写入；全文件无读取点（`grep retired` 仅 3 处）。
- 当前退役语义由「退役槽位不归还空闲链」实现，字段本身是死存储。功能正确（§2.3 深度探针已验证 2^32 路径），但未来若改空闲链重建逻辑，该字段可能给出错误的安全感。建议 A2 在注释/报告中显式登记，或删除该字段。

---

## 6. 未判定项（判不了的，写明原因；空 = 声称全判）

| # | 未判定项 | 原因 | 影响的判定 |
|---:|---|---|---|
| 6.1 | `align` 参数的定义域 | 规格 §7.7 与头文件均未定义 align 域。A1 选择闭集 `{1,2,4,8,16}`，其余（含题面点名的 3、7）返回 NULL | 若契约要求任意对齐则 A1 属降级；按主张 1 原文（失败→NULL）不违规。**未判定**，需协调者裁定 |
| 6.2 | 句柄表满的错误码 | `E_ARENA_FULL(51)` 与 §14.7 `E_POOL_FULL(42)`「池容量已满」都可解释 | 主张 5 只要求「显式拒绝」，故不判违规；码选择**未判定**，需裁定（见 §5.3） |
| 6.3 | 「全部旧句柄失效」的作用域（单表 vs 全局/多池） | 主张 4 未限定作用域；单表读法全过，全局读法被 §5.1 反例击穿 | **未判定**，需协调者给作用域定义（建议：ADR 明确「bump 只保证本表句柄失效」或引入唯一 epoch 机制） |
| 6.4 | 类型闭集校验的归属（句柄表 vs 类型层） | 规格未指明强制点（§3.7.1 vs §5.2 权威） | **未判定**（见 §5.2）；若归 A2 则为缺口 |
| 6.5 | `checked > expected`（检查数超过预期基数） | 规格 §13.1 只覆盖「执行 0 项」；API 路径在 I-R3 下无法自然构造（需直写），构造后按 §13.0 字面投影为 LEGAL | **未判定**：规格未定义该畸形输入；已登记不判违规 |

---

## 7. 提议（写进报告，不修改共享文件）

| # | 提议 | 类别 | 需要谁 |
|---:|---|---|---|
| 7.1 | Makefile 对象依赖头文件（`-MMD -MP` + `$(BUILD)/%.o: src/%.c src/lv_mps.h` + `-include`）——**lead 已采纳并落地**（commit `1289476`，验证 `touch src/lv_mps.h && make` 全重编） | 构建 | lead（已完成） |
| 7.2 | 修正 A1 报告中「零长度永远不被判为失败」的措辞（§5.4） | 文档 | A1 / lead |
| 7.3 | 跨池 epoch 唯一性：二选一——① 调用规约「每次 create 后立即 `bump_epoch` 到全局唯一 epoch」并写入规格；② 未来 DOMAIN 升版时给 `lv_ht_create` 加 epoch 入参。**不得单方改共享头** | 设计/ADR | lead + Owner |
| 7.4 | 统一句柄表满的错误码（建议 `E_POOL_FULL(42)`；若保留 `E_ARENA_FULL` 需在 §14.7 判据里登记发射点语义） | 规格/裁定 | lead |
| 7.5 | 裁定类型闭集校验归属；若归句柄表，则补 `E_TYPE_MISMATCH` 发射点与负例 | 规格/裁定 | lead + A2 |
| 7.6 | 已按 lead 要求将 I-R3 攻击用例纳入 `tests/adversarial/`；建议把「变异测试」纳入各包复核必做项（A5 本轮 17/17 捕获，见 §8.4） | 流程 | lead |
| 7.7 | `retired` 死字段处置（注释登记或删除），避免后续改空闲链时回归（§5.5） | 代码 | A2 |

---

## 8. 证据附录（命令与输出，可复核）

### 8.1 实际执行的命令（逐字）

```text
mingw32-make test                                   # 最后一条，exit 0，[all tests passed]
cc  -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Isrc \
    tests/adversarial/adv_<X>.c src/kernel/arena.c src/kernel/handle.c src/kernel/report.c src/kernel/errors.c \
    -o <tmp>/adv_<X>.exe && <tmp>/adv_<X>.exe        # 三工具链矩阵（§8.3），逐用例编译运行
cc  -std=c17 -O0 -g -ftrapv -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Isrc ...  # gcc 变体
clang -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Isrc ...      # clang 变体
mingw32-make BUILD=<私有目录> adversarial            # 避免与共享 build/ 交叉；exit 0
cc  ... -fanalyzer -c src/kernel/{arena,handle,report,errors}.c                               # 静态分析 0 warning
cc  ... deep_genwrap.c src/kernel/arena.c src/kernel/handle.c src/kernel/report.c src/kernel/errors.c \
    -o deep_genwrap.exe && deep_genwrap.exe                                                   # 2^32 复用深度探针
```
（变异测试为一次性脚本：对 `src/kernel/*.c` 副本逐条注入变异后按上述 cc 命令重编重跑；变异清单与结果见 §8.4。）

### 8.2 `mingw32-make test` 尾部（本报告为 DOMAIN-1 下的最终证据，源文件哈希见 §8.6）

```text
[unit] tests/unit/test_arena.c      test_arena: 4698 checks, 0 failures
[unit] tests/unit/test_handle.c     test_handle: 6159 checks passed
[unit] tests/unit/test_report.c     unit test_report: 2933 checks, 0 failed      RESULT: PASS
[negative] neg_arena_overrun.c      OK: failed as expected
[negative] neg_handle_aba.c         OK: failed as expected
[negative] neg_report_checked_drift.c  OK: failed as expected
[negative] neg_report_downgrade.c   OK: failed as expected
[negative] neg_report_zero_checked.c   OK: failed as expected
[adversarial] adv_arena_alloc_fail.c      ADV PASS: 主张 1 未找到反例
[adversarial] adv_arena_reset.c           ADV PASS: 主张 2 未找到反例
[adversarial] adv_handle_capacity.c       ADV PASS: 主张 5 未找到反例
[adversarial] adv_handle_epoch.c          ADV PASS: 主张 4 未找到反例
[adversarial] adv_handle_stale_reuse.c    ADV PASS: 主张 3 未找到反例
[adversarial] adv_report_checked_drift.c  ADV PASS: I-R3 未找到反例
[adversarial] adv_report_err_name.c       ADV PASS: 主张 8 未找到反例
[adversarial] adv_report_projection.c     ADV PASS: 主张 6 未找到反例（组合 1280，claim6 覆盖 16）
[adversarial] adv_report_warnings.c       ADV PASS: 主张 7 未找到反例
[all tests passed]
```

### 8.3 独立工具链矩阵（三工具链 × 9 用例 = 27 次，全部 PASS）

| 工具链 | 版本 | 结果 |
|---|---|---|
| gcc `-O2`（官方 CFLAGS） | cc.exe Rev5（MSYS2 gcc 16.1.0） | 9/9 PASS |
| gcc `-O0 -ftrapv`（溢出陷阱） | 同上 | 9/9 PASS |
| clang `-O2` | clang 22.1.7（x86_64-w64-windows-gnu） | 9/9 PASS |

### 8.4 变异测试（判别力证据：17 个注入缺陷，17 个被对应攻击捕获）

| 变异 | 注入的缺陷 | 被哪个用例捕获 | 首条反例输出（节选） |
|---|---|---|---|
| M01 | arena payload 边界 `>` 改 `>=`（少发最后一字节） | adv_arena_alloc_fail | 容量 37 的 arena 逐字节发放数应为 37，实际 36 |
| M02 | alloc 成功不推进 `used`（只记对齐偏移） | adv_arena_alloc_fail | 逐字节发放数应为 37，实际 65 |
| M03 | 对齐闭集放宽为「非 0 即接受」（错对齐） | adv_arena_alloc_fail | alloc(8, align=5) 返回非 NULL 但地址未满足请求对齐 |
| M04 | 删 gen 校验（ABA） | adv_handle_stale_reuse | 复用后旧句柄 get 必须返回 E_STALE_HANDLE(10)，实际 0 |
| M05 | 删 remove 的 gen 自增 | adv_handle_stale_reuse | 同上 |
| M06 | `bump_epoch` 变 no-op | adv_handle_epoch | bump_epoch(2) 后仍有 8 个旧句柄有效 |
| M07 | 删容量上限检查（静默接受 0x100000） | adv_handle_capacity | 在 64 MiB arena 上 create(cap=0x100000) 必须显式拒绝 |
| M08 | 删 `expected>0 && checked==0` 分支 | adv_report_projection | expected=1 且 checked=0 投影为 LEGAL |
| M09 | 空检查分支加 `warnings==0` 例外 | adv_report_projection | 同上 |
| M10 | `warnings` 并入未知分支 | adv_report_warnings | 警告改变投影：w=1 -> 2，无警告时 0 |
| M11 | 未知错误码返回 NULL | adv_report_err_name | 未知错误码 -1024 的 name 返回 NULL |
| M12 | `pass()` 忘记 `++checked` | adv_report_checked_drift | pass 一次后 checked 必须为 1，实际 0 |
| M13 | `warn()` 误增 `checked` | adv_report_checked_drift | warn 不得改变 checked（warnings 不计入 checked） |
| M14 | 删 I-R3 投影拦截 | adv_report_checked_drift | 直写篡改后投影仍 LEGAL（假绿） |
| M15 | `init` 漏清 `passes` | adv_report_checked_drift | init 后 passes=2779096485（污染残留） |
| M16 | `fail()` 忘记 `++checked` | adv_report_checked_drift | fail 一次后 checked 必须为 2，实际 1 |
| M17 | 失败不再吸收未知（顺序破坏） | adv_report_projection | failures=1 时投影必须 PROBLEM，实际 2 |

> 方法论意义（规格 §0.2）：这 17 条证明攻击用例**不是恒真断言**——每个断言都对应一个能把它打红的真实缺陷。

### 8.5 深度探针：2^32 次同槽复用（gen 回绕，主张 3 的可执行证据）

- 一次性探针（非 unit 测试；cap=1，insert 后循环 remove+insert 直到退化或达到 2^32+64 上限）：

```text
GENWRAP cycles=4294967294 last_err=51 h0_get=10 h0_gen=1 cur_gen=4294967295 elapsed=75.40s limit=4294967360
GENWRAP verdict: TERMINATED(retirement/rejection branch)
```

- 解读：第 `2^32-2` 次复用后 `gen=4294967295(UINT32_MAX)`；下一次 remove 走退役分支（`handle.c:184-189`），insert 返回 `E_ARENA_FULL(51)`，首代句柄 `get=E_STALE_HANDLE(10)` —— **无 ABA 复活**。静态对应 `handle.c:219-222`（bump_epoch 的退役分支）。

### 8.6 证据钉扎（源文件/用例哈希与时间戳）

| 文件 | 字节 | LastWriteTime（本地 UTC+8） | SHA256 前 16 位 |
|---|---:|---|---|
| `src/lv_mps.h` | 3659 | 2026-12-08 23:26:42 | `1CAE6DBD49B55642` |
| `src/kernel/arena.c` | 4671 | 2026-12-08 23:05:13 | `E5D913A7525791FC` |
| `src/kernel/handle.c` | 8455 | 2026-12-08 23:07:03 | `95B134D9C8C2F84D` |
| `src/kernel/report.c` | 4134 | 2026-12-08 23:29:17 | `6DEF75BCA9101546` |
| `src/kernel/errors.c` | 2566 | 2026-12-08 23:07:25 | `B1C59527AC0DD843` |
| `build/liblvmps.a` | 24026 | 2026-12-08 23:29:19 | （由上述源码构建） |

攻击用例哈希（`tests/adversarial/`）：

```text
B604FC170F670AFB adv_arena_alloc_fail.c     7A7728D93066F836 adv_arena_reset.c
0A27AED80F6189CC adv_handle_capacity.c      FA4624ED31485661 adv_handle_epoch.c
BC82BE52BAECCF66 adv_handle_stale_reuse.c   F9BB0C8E0288B3C5 adv_report_checked_drift.c
B3C5BD8C12578BF1 adv_report_err_name.c      D8DE608DBA5D5AAA adv_report_projection.c
316E6A4809330846 adv_report_warnings.c
```

### 8.7 「假阳性」事件的对照实验（构建系统缺陷，已由 lead 修复）

| 步 | 观测 |
|---|---|
| 1 | `mingw32-make adversarial` 报 `adv_report_projection/warnings` BUG FOUND，输出 `warnings=32758` 之类垃圾计数 |
| 2 | **对照**：同一测试直接用当前 `src/kernel/*.c` 编译运行 → 两个用例 `ADV PASS`、exit 0 |
| 3 | 根因：`src/lv_mps.h` 23:22:19 改了 `lv_report` 布局，`build/liblvmps.a` 仍是 23:20:13 旧 ABI；Makefile 对象规则只依赖 `.c` |
| 4 | `nm build/liblvmps.a` 无 `lv_report_pass` 符号（旧库），加 `-MMD -MP` 后重建即含 |
| 5 | lead 修复（commit `1289476`），`make test` 全绿；本报告 §8.2 为修复后证据 |

> 该事件同时验证了 A5 的「独立工具/对照实验」方法：**证伪者必须能用另一条路径复现或否定自己的结论**，否则假阳性会被误判成被测代码的 bug。

---

## 9. 未完成与降级说明（schema 必填；空 = 声称全做）

### 9.1 未完成（明确列出没做的部分）

| # | 未做项 | 原因 | 影响 |
|---:|---|---|---|
| 1 | 32 位/ARM/Linux 原生执行 | 本机仅 x86_64 MSYS2（mingw64 gcc/clang）；项目目标平台 Linux 内核 ≥5.10 无法在本会话验证 | 平台相关的数宽/对齐边界（如 32 位 `size_t`、`char` 有符号性）未实测；已用 `SIZE_MAX`/`size_t` 显式边界测试部分缓解 |
| 2 | ASan/UBSan/Valgrind 级内存检测 | MinGW 缺 `-lasan`/`-lubsan` 运行时（链接失败已实测）；Valgrind 无 Windows 端口 | 未做真正的越界/UB 运行时检测；以 `-ftrapv`、`-fanalyzer`、17 变异、2^32 深度探针替代（§9.2） |
| 3 | 并发/多线程 | `collab-ledger.md` 的线程模型仍待 Owner 裁决（B3 之前），本批 API 无并发契约 | 线程安全未测也未声称 |
| 4 | 复审 A1–A3 的 unit/negative 用例本身 | 属协调者复核范围（台账「复核纪律」）；A5 只证伪主张、不复算对方测试 | 对方用例的判别力由各自报告与 lead 复核负责 |
| 5 | 其余 7 条主张之外的全规格条款 | 本包只对派单表 8 条 + I-R3 负责 | 全量规格（第 3–19 章）的证伪不在 A5 本批范围 |
| 6 | `align` 任意值、跨池 epoch、类型闭集、错误码选择 | 规格/头文件未定义或属共享文件（§6、§5） | 已登记未判定/提议，不擅自判违规 |

### 9.2 降级说明（任何偏离规格的做法与理由；空 = 声称无偏离）

| # | 偏离 | 理由 | 是否降低结论档位 |
|---:|---|---|---|
| 1 | 用 `-ftrapv`/`-fanalyzer`/变异测试替代 ASan/UBSan | 环境不可用（§9.1-2） | **否**：结论是「未找到反例」，未声称内存安全已证明 |
| 2 | gen 回绕用一次性深度探针（75.4 s）而非纳入 `make test` | `make test` 需保持可重复且快速；2^32 次调用不适合常规回归 | **否**：证据可复现（命令与输出见 §8.5），常规用例保留 200 000 次循环 |
| 3 | 主张 4 的「全部」按单表语义判定，多池读法单列 §5.1/§6.3 | 主张原文未限定作用域，存在两种合法读法 | **否**：两种读法都写明；未判定项不降格为「通过」或「违规」 |
| 4 | 测试实现从 `tests/negative/` 迁至 `tests/adversarial/` | lead 裁决的目录语义分离（`tests/negative/` 必须 FAIL，`tests/adversarial/` 必须 PASS） | **否**：仅目录归属变化，断言内容不变 |

---

# 附录 · 第 2 轮证伪（2026-12-08T23:44–23:55，lead 第 2 轮派单；**追加，不重写第 1 轮结论**）

> 第 1 轮 §1–§9 的 **9/9 未找到反例**结论原样保留。本附录只登记第 2 轮「对修复的证伪」。
> 本包仍只写 `tests/adversarial/adv_*.c` 与本报告；未修改任何业务代码/共享文件。

| 项 | 值 |
|---|---|
| 轮次触发 | lead 裁决 1（跨池 epoch 真缺陷→扩接口）、裁决 4（A1 注释）、裁决 5（retired 只写不读）落地后 |
| 论域版本 | **DOMAIN-1** |
| 源文件钉扎 | `src/lv_mps.h` `AD5DD479149A7EB3`（23:39:19）；`src/kernel/arena.c` `444BD67CBD09D041`（23:44:18）；`src/kernel/handle.c` `EE983767B60AA4E6`（23:44:54）；`report.c`/`errors.c` 未变（`6DEF75BC…`/`B1C59527…`） |
| 新增用例 | `tests/adversarial/adv_handle_epoch_isolation.c`（`312F6E6906C3AA90`）、`tests/adversarial/adv_arena_zero_len.c`（`4CC214899721AF9A`） |
| 命令 | `mingw32-make clean test`（等其它 agent 构建空闲后执行，避免抢 build/） |
| 退出码 | **0**（`[all tests passed]`） |
| 结论 | epoch 隔离契约**未找到反例**；零长度边界**未找到反例**；retired 修复**验收通过**；**残余风险 2 条**（legacy 默认 epoch、同 epoch 复用/别名化，均属合同「调用方保证 epoch 唯一」范围内）与 **1 条文档残留**（`arena.c:107` 行内注释），见 §10.5 |

## 10.1 `mingw32-make clean test` 证据（本轮最终状态）

```text
[unit] test_arena: 4708 checks, 0 failures
[unit] test_handle: 6213 checks passed
[unit] test_report: 2933 checks, 0 failed      RESULT: PASS
[negative] neg_arena_overrun / neg_handle_aba / neg_handle_epoch_collision /
           neg_report_checked_drift / neg_report_downgrade / neg_report_zero_checked
           -> 全部 OK: failed as expected
[adversarial] adv_arena_alloc_fail / adv_arena_reset / adv_arena_zero_len /
              adv_handle_capacity / adv_handle_epoch / adv_handle_epoch_isolation /
              adv_handle_stale_reuse / adv_report_checked_drift / adv_report_err_name /
              adv_report_projection / adv_report_warnings
              -> 11/11 ADV PASS（主张 1–8 + I-R3 + epoch 隔离 + 零长度边界）
[all tests passed]
```

## 10.2 裁决 1（跨表 epoch 隔离）—— 修复证伪结果

新增契约（`src/lv_mps.h:86-94`）：每张表携带自己的 `pool_epoch`，`insert` 用本表 epoch 盖戳，
`get/remove` 必须同时匹配 rid + gen + **epoch**；`lv_ht_create_epoch(a, cap, epoch)` 显式给定，
`lv_ht_create` 是 `epoch=1` 的兼容等价形式。攻击文件：`adv_handle_epoch_isolation.c`。

| 攻击面 | 实测 | 结论 |
|---|---|---|
| 不同 epoch 两表互不接受（`0` vs `UINT64_MAX`、`0x100000007` vs `0x100000009`） | 交叉 `get == E_STALE_HANDLE`；本表 get OK | **契约成立** |
| 高位 epoch 防 32 位截断 | 句柄 `pool_epoch == 0x100000007`；forge 低 32 位值 `7` → `E_STALE_HANDLE` | **契约成立** |
| 句柄 epoch 盖戳 == `lv_ht_epoch(ht)`（create_epoch 与 legacy 均验） | 一致 | **契约成立** |
| `bump_epoch` 只影响本表 | A bump(7→11)：A 旧句柄 stale；B `lv_ht_epoch==9` 不变、B 句柄仍 OK、B 拒绝 A 新句柄 | **契约成立** |
| epoch / resource_id / gen 混淆伪造 | `epoch=rid`、`rid=epoch`、`epoch±1`、`epoch=0/UINT64_MAX`、`gen+1` → 全 `E_STALE_HANDLE`；异表 remove 不误删 | **契约成立** |
| create_epoch 容量上限与 NULL 入参 | cap=0 / 0x100000 → NULL；arena=NULL → NULL；`lv_ht_epoch(NULL)==0` 不崩溃 | **契约成立** |
| 同值 bump | 拒绝（`E_INTERNAL=255`）且状态不变（条件分支断言） | 与第 1 轮一致 |
| **两表同 epoch**（lead 点名） | 实测**互相接受**（`get -> LV_OK`）——与 k-handle 定义「同一池的两个视图」一致；**不判缺陷**，但见 §10.5-① | **按设计** |
| **epoch 复用别名化**（极限演示） | A `bump` 到 B 的 epoch(9) 且 rid/gen 对齐后，A 新句柄被 B 接受（`get -> LV_OK`） | 合同要求「一 epoch 一池实例」；见 §10.5-① |
| **legacy 默认 epoch** | 两张 `lv_ht_create` 表 epoch 同为 1，实测互相接受（`get -> LV_OK`）——第 1 轮 §5.1 的残余路径仍在，只有改用 `create_epoch`（或 create 后立即 bump）才隔离 | **残余风险**，见 §10.5-② |

**结论：在 lead 裁决的契约下未找到反例。** 另两条为「调用方必须保证 epoch 唯一」这一前提未成立时的残余风险（已由 k-handle 在 `handle.c:21-27` 注释中书面登记），不降格为缺陷也不降格为通过 —— 登记为 §10.5 待裁定项。

## 10.3 裁决 4（A1 零长度边界）—— 修复证伪结果

攻击文件 `adv_arena_zero_len.c`（A1 只改了注释与自述，行为未变）：

| 攻击面 | 实测 | 结论 |
|---|---|---|
| `cap ∈ [0,40]` × `used ∈ [0,cap]` 全格子 + `align ∈ {1,2,4,8,16}` | `align_up(used,align) > cap` ⇒ **必须 NULL 且 used 不变**；否则 ⇒ 非 NULL、对齐成立、used 不变 | **未找到反例** |
| lead 点名格子 `cap=100, used=97, alloc(0,16)` | `NULL`，`used==97` 不变 | 符合要求 |
| 边界等号 `cap=112, used=97, alloc(0,16)` | 非 NULL、16 对齐、`used==97` 不变 | 符合自述 |
| 1000 次 `alloc(0,1)` | `used` 不累积 | 符合自述 |
| 失败/成功后状态可继续用 | 普通 `alloc(1,1)` 仍成功且 used 正确 | 未损坏 |
| **残留**：`arena.c:107` 行内注释 | 仍写「零长度请求永远可满足」，与同函数 4 行前的 `aligned > capacity → NULL` 矛盾（文件头注释 16-17 已改对） | **仅文档残留**（见 §10.5-③） |

## 10.4 裁决 5（retired）—— 修复验收

k-handle 选择「让 `retired` 参与校验 + 区分失效原因」，验收方式：静态 + 2^32 实测。

| 项 | 证据 |
|---|---|
| 字段定义 | `handle.c:55` |
| 写入点 | `handle.c:260`（remove 到 `gen==UINT32_MAX` 时退役）、`handle.c:294`（bump_epoch 同条件） |
| 读取点（参与校验） | `handle.c:104`（lookup：退役槽 → `LV_HT_LOOKUP_STALE_RETIRED`，否则 `…_ABSENT`）；`handle.c:181`（insert 空闲链不变式守卫：退役槽出现在空闲链 → `E_INTERNAL`） |
| 失效原因枚举可诊断 | `handle.c:71-78` 六值：ARG / BOUNDS / ABSENT / RETIRED / EPOCH / GEN；`get/remove` 对外统一映射 `E_STALE_HANDLE`（I2 要求对外码唯一） |
| 2^32 退役路径实测（重跑，新 handle.c） | `GENWRAP cycles=4294967294 last_err=51 h0_get=10 cur_gen=4294967295 elapsed=81.43s` → 退役槽不复用（insert `E_ARENA_FULL(51)`）、首代句柄 `E_STALE_HANDLE(10)`、无 ABA 复活 |
| 「已退役 vs 从未分配」可诊断性 | **内部分列** RETIRED / ABSENT 两条路径；**外部不可区分**（都返回 `E_STALE_HANDLE`）——这是 I2 的强制要求（调用方不得依赖失效种类）。若需要外部诊断，只能另加显式诊断接口（见 §10.5-④） |

**验收结论：修复通过；未找到反例。** 注：`retired` 状态无法通过公开 API 在有限步内构造（需 2^32 次复用），故「可诊断」以静态分支 + 2^32 深度探针双证，未做成 `make test` 内的常规用例（理由同第 1 轮 §9.2-2）。

## 10.5 第 2 轮待裁定项与提议（不降低任何「未找到反例」结论）

| # | 项 | 现状/原因 | 建议 |
|---:|---|---|---|
| ① | 同 epoch 两表互接受：是否可接受为设计语义？ | 句柄无表身份，同 epoch 在同一 (rid,gen) 上不可区分；k-handle 定义「同一池的两个视图」。实测接受 | **建议维持**，但在规格/报告写死「一 epoch 一池实例」的调用方义务；若要求更强隔离，需在句柄加表身份（DOMAIN 升版） |
| ② | legacy `lv_ht_create` 默认 epoch=1 的残余风险 | 两张 legacy 表默认同 epoch，实测仍互相接受（第 1 轮 §5.1 路径仍可复现） | 在新代码调用规约中标注：**跨池隔离必须用 `lv_ht_create_epoch`**，或 create 后立即 bump；是否给 legacy 唯一 epoch（需全局计数器，可能破坏确定性测试）待裁定 |
| ③ | `arena.c:107` 行内注释残留 | 文件头注释已改对，函数内注释仍写「永远可满足」 | 派回 A1 **只改注释** |
| ④ | 「已退役/不存在/跨池/ABA」外部可诊断需求 | 现被 I2 统一为 `E_STALE_HANDLE`（内部枚举已分列） | 若运维/测试需要区分，另加显式诊断接口（如 `lv_ht_why` 返回枚举）；属 B 批次接口决策，本轮未做 |

## 10.6 第 2 轮未完成（不影响本轮结论）

| # | 未做项 | 原因 |
|---:|---|---|
| 1 | 32 位/ARM/Linux 原生执行、并发/多线程 | 同第 1 轮 §9.1（平台限制、线程模型待 Owner 裁决） |
| 2 | 对 k-handle/k-arena 新增 unit 测试的独立复算 | 属协调者复核范围；A5 只对公开行为做黑盒攻击 |
| 3 | 同 epoch 隔离的更强语义（表身份） | 需 DOMAIN 升版与共享头变更，A5 不得单方改；已列入 §10.5-① |
| 4 | `retired` 的常规回归用例 | 公开 API 有限步不可达（需 2^32 次复用）；以一次性深度探针 + 静态分支验收（§10.4） |

---

# 附录 · 第 3 轮证伪（自动 epoch 机制；**追加，不重写第 1/2 轮结论**）

> 第 1 轮 9/9、第 2 轮 epoch 隔离/零长度/retired 的结论原样保留（§1–§10）。本附录只登记第 3 轮。
> 本包仍只写 `tests/adversarial/adv_*.c` 与本报告；未修改任何业务代码/共享文件。

| 项 | 值 |
|---|---|
| 轮次触发 | lead 裁决 ②「legacy 默认 epoch=1 残余风险 → 改机制：`lv_ht_create` 自动分配唯一 epoch」落地后（commit `95c6f0f`） |
| 论域版本 | **DOMAIN-1** |
| 源文件钉扎 | `src/lv_mps.h` `47041035944F6A61`（23:56:30，4294 B）；`src/kernel/arena.c` `4B247D9F329DE240`（23:57:14，4693 B）；`src/kernel/handle.c` `DA70631B51E844D2`（23:58:33，14002 B）；`report.c`/`errors.c` 未变（`6DEF75BC…`/`B1C59527…`） |
| 用例变更 | 扩展 `tests/adversarial/adv_handle_epoch_isolation.c`（`F562ECD32A385816`，28561 B）：新增 G/H/I 三组（100 表唯一性、混用隔离、配额不消耗） |
| 命令 | `mingw32-make clean test`（等其它 agent 构建空闲后执行） |
| 退出码 | **0**（`[all tests passed]`） |
| 结论 | 自动 epoch 主路径**未找到反例**（100 表唯一/严格单调/互不接受；失败创建不消耗配额）；计数器溢出为**静态 + 白盒可执行探针**验收（显式拒绝、无回绕；公开 API 需 2^64 次创建故不可达，白盒探针见 §11.3）；**发现 1 项新缺陷候选：显式 epoch 与自动分配撞值**（§11.4，需 lead 裁定口径）；第 1 轮 §5.1 复测 **FIXED**（§11.5）；裁决 ③ 已验证落地（§11.6） |

## 11.1 `mingw32-make clean test` 证据（本轮最终状态）

```text
[unit] test_arena: 4708 checks, 0 failures
[unit] test_handle: 6421 checks passed
[unit] test_report: 2933 checks, 0 failed      RESULT: PASS
[negative] 6 个用例（含 neg_handle_epoch_collision）-> 全部 OK: failed as expected
[adversarial] 11/11 ADV PASS（主张 1–8 + I-R3 + epoch 隔离扩展 + 零长度边界）
[all tests passed]
```

## 11.2 攻击 1：连续 100 张 legacy 表（自动 epoch）

用 `lv_ht_create` 连续建 100 张表，每张各自 insert 一个句柄（各表首槽 rid=1/gen=1，**字段完全同形**，只要有 epoch 相同就会互相接受）：

| 断言 | 实测 |
|---|---|
| epoch 两两不同 | 通过（0 对重复） |
| epoch **严格单调递增**（header：单调递增计数器） | 通过（本进程范围 `[3, 102]`，前序用例已消费 2 个 epoch） |
| 自动 epoch 不为 0（0 保留给未初始化/伪造） | 通过 |
| 9900 次跨表 `get`（i≠j）全部 `E_STALE_HANDLE` | 通过（0 次接受） |
| 每张表本表 `get` 全部 `LV_OK` | 通过 |

**结论：未找到反例。** 第 1 轮 §5.1 的「两张 legacy 表互相接受」在 n=2 时已修复，n=100 时依然成立。

## 11.3 攻击 2：epoch 计数器溢出到 `UINT64_MAX`

实现（`handle.c`）：`static uint64_t lv_ht_next_epoch = 1u`（:50）；`if (lv_ht_next_epoch == UINT64_MAX) return NULL;`（:136-138）；
成功后才 `lv_ht_next_epoch = epoch + 1u`（:139-144）。

| 项 | 判定 |
|---|---|
| 溢出行为 | **显式拒绝**（计数器到 `UINT64_MAX` 时 `lv_ht_create` 返回 NULL，永久拒绝），**无回绕路径** |
| 自动分配取值域 | `[1, UINT64_MAX-1]`；`UINT64_MAX` 与 0 不分配给自动表（显式 `create_epoch` 仍可指定，含 0 / UINT64_MAX，属调用方显式行为） |
| 可执行性（公开 API） | 到达该分支需 **2^64-2 次成功建表**，不可在常规测试内执行（黑盒不可达） |
| 白盒可执行验证（补强） | 一次性白盒探针：先包含系统头，再 `#define static` 后包含 `handle.c`，直接把文件作用域计数器置到边界（**不进入 tests/adversarial**：依赖内部符号名，不适合作为黑盒回归） |
| 反例 | **未找到（静态 + 白盒执行）**；若未来删掉 :136 的保护，将回绕并使旧 epoch 复活（I2 跨池隔离载体失效），本次已登记该行属「不可删」保护 |

白盒探针真实输出（本机执行，exit 0）：

```text
initial counter=1
counter=UINT64_MAX -> create=NULL counter_after=18446744073709551615
counter=UINT64_MAX-1 -> create OK epoch=18446744073709551614 counter_after=18446744073709551615
next after top -> create=NULL (expect NULL; no wrap)
explicit create_epoch(UINT64_MAX)=OK epoch=18446744073709551615
OVERFLOW-PROBE verdict: PASS (explicit reject, no wrap)
```

解读：计数器到顶后拒绝且**不消耗、不回绕**；顶值前一次成功分配后计数器精确变为 `UINT64_MAX`，下一次即拒绝；显式 `create_epoch(UINT64_MAX)` 仍允许（自动域不含该值）。

> 提议（§11.7-②）：该分支公开 API 不可达，建议 k-handle 用变异测试或把保护抽成可测的纯函数，钉住判别力。

## 11.4 攻击 3：`create_epoch` 显式指定 vs 自动分配混用（**新缺陷候选**）

| 场景 | 实测 | 判定 |
|---|---|---|
| 显式 epoch ≠ 自动 epoch（如 `e_auto+1000`） | 双向 `get == E_STALE_HANDLE` | **隔离成立，未找到反例** |
| 显式 epoch 落入自动分配未来值（构造 `e_auto+1`，再自动 create） | 自动分配到同一值（用例 NOTE：显式 104 / 自动 104），跨表 `get -> 0`（接受/别名化） | **缺陷候选** |
| **最小复现（独立进程）**：先 `create_epoch(..., 1)`，再本进程第一张 `lv_ht_create` | `explicit_epoch=1 auto_epoch=1 cross_x=0 cross_a=0` → 两表同 epoch、跨表句柄互接受 | **缺陷候选** |
| 失败创建是否消耗配额 | 失败（arena 不足 / cap=0）后下一张自动表 epoch 恰为 `前值+1` | **未找到反例**（不消耗，单调连续） |

**缺陷候选说明（§11.4 最小复现原文）**：

```text
MIXCOLLIDE explicit_epoch=1 auto_epoch=1 ins=0/0 cross_x=0 cross_a=0 (0=accepted/alias)
MIXCOLLIDE verdict: COLLISION: auto did not avoid explicit epoch -> two tables share epoch and alias resources
```

- 机制边界：自动计数器只保证「**自动分配的表之间**唯一」，不避让 `create_epoch` 的显式值（也无已用 epoch 注册表）。
- 与 header 的张力：`lv_mps.h` 写「`lv_ht_create` 自动分配一个**进程内唯一**的 `pool_epoch`」。按字面读，进程内出现两张同 epoch 表即**反例**；按「自动分配之间唯一、混用由调用方保证」读，则属调用方义务。
- **本包不擅自判违规**（规格 §13.0：未判定不得降格），登记为缺陷候选，请 lead 裁定口径：
  ① **收紧措辞**：header 改为「自动分配的表之间唯一；与 `create_epoch` / `bump_epoch` 的显式值混用时，由调用方保证不撞值」；
  ② **实现避让**：维护「已用 epoch 集合」并在自动分配时跳过（UINT64 全域集合不可行，可改为自动/显式**分域**：如自动取低段、显式取高段，或反之）；
  ③ **禁止混用**：文档规定「同一进程内不得混用 `lv_ht_create` 与 `lv_ht_create_epoch`」，并在 `create_epoch` 处显式登记风险。
- 影响：撞值后跨表句柄在 rid/gen 相同时互接受 → 别名化、过期删除可能杀错对象（与 D03 §4.2 R264 同类）；触发需调用方混用，严重度中。
- 同族风险：`bump_epoch(ht, N)` 也可把表 epoch 改成未来自动分配值，撞值机理相同；裁定应一并覆盖。

## 11.5 「修干净了没有」复测：第 1 轮 §5.1 最小复现原样重跑

```text
REPRO51 e1=1 e2=2 ins=0/0 cross_get=10 (10=stale) bump=0 own_after=10 cross_after=10
REPRO51 verdict: FIXED (legacy tables no longer cross-accept)
```

- 两张 legacy 表现在自动拿到 epoch 1 / 2；初始交叉 `get=E_STALE_HANDLE(10)`；bump t1 后旧句柄在本表与另一表都 stale。
- **第 1 轮 §5.1 洞已闭合**；旁证：`adv_handle_stale_reuse.c` 的 NOTE 中表 epoch 已变为自动值（7），行为不变。

## 11.6 裁决 ③ 验证（`arena.c:107` 行内注释）

- `arena.c` 已于 23:57:14 更新（`4B247D9F…`）；旧「零长度请求永远可满足」行已删除，语义边界统一为「零长度请求仍可能因对齐填充失败（返回 NULL）」（文件头 :16-17）。
- 本包 `adv_arena_zero_len.c` 在 `clean test` 中 PASS。**该项关闭，无需再派回。**

## 11.7 第 3 轮未判定项与提议

| # | 项 | 现状 | 建议 |
|---:|---|---|---|
| ① | 混用撞值口径（§11.4） | 自动分配不避让显式 epoch；header「进程内唯一」存在字面反例 | lead 三选一裁定（收紧措辞 / 实现避让 / 禁止混用），并覆盖 `bump_epoch` 同族风险 |
| ② | 溢出分支公开 API 不可达 | 需 2^64-2 次创建；本轮已用白盒探针执行边界分支（§11.3），黑盒回归仍无法覆盖 | k-handle 用变异测试或纯函数化钉住 :136-138，避免未来删保护后无测试报警 |
| ③ | 自动计数器线程安全 | `handle.c:44-47` 已书面假设「单次调用作用域串行」；线程模型仍待 Owner 裁决（collab-ledger ③） | 不改；线程模型裁决后再评估 `_Atomic + CAS` |
| ④ | 显式 epoch 取值域（0 / UINT64_MAX） | 自动不分配 0/UINT64_MAX；显式可指定任意值（含 0、UINT64_MAX） | 维持；若未来要求「0 严禁作 epoch」需裁定并影响显式接口 |
| ⑤ | 本报告口径 | 「未找到反例」仅指搜索范围；§11.3 溢出为静态验收，非运行验证 | 与第 1/2 轮同纪律：不降格、不升格 |

## 11.8 第 3 轮未完成

| # | 未做项 | 原因 |
|---:|---|---|
| 1 | 32 位/ARM/Linux 原生执行、并发/多线程 | 同第 1 轮 §9.1（平台限制、线程模型待 Owner 裁决） |
| 2 | 以公开 API 运行验证溢出分支 | 2^64-2 次创建不可执行；已用白盒探针执行该分支（§11.3），黑盒路径仍然不可达 |
| 3 | 已用 epoch 注册表实现冲突规避 | 属业务代码（k-handle 写区），A5 只报缺陷候选与三方案 |
| 4 | 对 k-handle 新增 unit 测试的独立复算 | 属协调者复核范围；A5 只对公开行为做黑盒攻击 |

---

# 附录 · 第 4 轮证伪（裁定 ④ 验收：显式指定也推进 epoch 计数器；**追加，不重写第 1–3 轮结论**）

> 第 1–3 轮结论原样保留。本附录只登记 lead 裁定 ④（`lv_ht_create_epoch(E)` 成功后推进计数器）落地后的验收。
> 本包仍只写 `tests/adversarial/adv_*.c` 与本报告；未修改任何业务代码/共享文件。

| 项 | 值 |
|---|---|
| 轮次触发 | lead 裁定 ④：`create_epoch` 成功后若 `E != UINT64_MAX` 且计数器 `<= E`，则计数器置 `E+1`（k-handle 落地，工作区 00:12:02） |
| 论域版本 | **DOMAIN-1** |
| 源文件钉扎 | `src/lv_mps.h` `47041035944F6A61`（23:56:30，4294 B）；`src/kernel/arena.c` `4B247D9F329DE240`（23:57:14）；`src/kernel/handle.c` **`3D01749E7E30EBC1`**（00:12:02，16861 B）；`report.c`/`errors.c` 未变（`6DEF75BC…`/`B1C59527…`） |
| 用例变更 | 扩展 `tests/adversarial/adv_handle_epoch_isolation.c`（**`EEA626F1FF4859A2`**，42485 B）：新增 J（撞值修复）、K（MAX 边界）、L（显式重复）、N（bump 同源补齐探针）、M（配额耗尽收尾） |
| 命令 | `mingw32-make clean test`（等其它 agent 构建空闲后执行） |
| 退出码 | **0**（`[all tests passed]`） |
| 结论 | **三个验收目标全部「未找到反例」**：① 混用撞值已修（§12.2）；② `create_epoch(UINT64_MAX)` 后自动分配不卡死（§12.3）；③ 显式重复仍允许且同 epoch 两视图互相接受（§12.4）。另验证 k-handle 的同源补齐（bump 也推进计数器，§12.5）与内部纯函数溢出覆盖（§12.5）。**无新缺陷**；2 条观察/待确认见 §12.6（内部符号外链、bump 扩展是否获准） |

## 12.1 `mingw32-make clean test` 证据（本轮最终状态，源文件稳定后重跑）

```text
[unit] test_arena: 4708 checks, 0 failures
[unit] test_handle: 6466 checks passed
[unit] test_report: 2933 checks, 0 failed      RESULT: PASS
[negative] 6 个用例（含更新后的 neg_handle_epoch_collision）-> 全部 OK: failed as expected
[adversarial] 11/11 ADV PASS
[all tests passed]
```

> 证据卫生：首轮 clean test 在 k-handle **仍在改文件**时执行，出现过一次 neg_handle_epoch_collision.c 的 FAIL: unexpectedly passed（负例源码比库新，场景 D 尚未生效）。等源文件稳定（`handle.c` 哈希 25 s 不变、无编译进程）后重跑，得到上表**全绿**结果；该瞬时失败不是实现缺陷。

## 12.2 目标 1：§11.4 混用撞值最小复现原样重跑 -> FIXED

独立进程探针（与 §11.4 同一段代码）：

```text
MIXCOLLIDE explicit_epoch=1 auto_epoch=2 ins=0/0 cross_x=10 cross_a=10 (0=accepted/alias)
MIXCOLLIDE verdict: FIXED (auto skips explicit epoch; no alias)
```

- 显式 `create_epoch(1)` 后，首张自动表拿到 **2**（旧实现会拿 1）；双向跨表 `get == E_STALE_HANDLE(10)`，别名化消失。
- 进程内构造（用例 J 硬断言）：观测自动 epoch `e` -> 显式 `create_epoch(e+1)` -> 下一张自动表 == `e+2`（**跳过 e+1**），两表跨表 `get` 均 stale；显式回退到旧值 `e` 后计数器不回退（下一张自动表 == `e+3`）。全部通过。

## 12.3 目标 2：`create_epoch(UINT64_MAX)` 后自动分配不卡死

独立进程探针：

```text
MAX-then-auto: explicit=18446744073709551615 (OK=1) ; auto_epoch=1 (OK=1)
MAX-again: explicit=18446744073709551615 (OK=1) ; auto_epoch=2 (期望 2)
DUP-7: both_ok=1 epochs=7/7 cross=0/0 (0=accepted/views)
AUTO-after-DUP7: epoch=8 (期望 8)
ADVANCE-PROBE verdict: PASS

after-failed-explicit: auto_epoch=1 (期望 1：失败不推进)
exhausted: auto1=NULL auto2=NULL (期望 NULL/NULL)
explicit-MAX-after-exhaust: OK
EXHAUST-PROBE verdict: PASS
```

- `create_epoch(UINT64_MAX)` 成功且**不推进**计数器；后续自动分配照常（1、2…），不卡死、不溢出。
- 显式 MAX 重复创建仍允许；失败创建（cap=0 / arena 不足）不推进计数器。
- 边界：显式 `UINT64_MAX-1` 会把计数器推到顶，此后自动分配 **显式拒绝 NULL/NULL（不回绕）**；显式 `create_epoch(UINT64_MAX)` 在自动配额耗尽后仍允许。用例 K/M 以硬断言覆盖。

## 12.4 目标 3：显式重复仍允许（同 epoch 两视图语义未被唯一性误伤）

- `create_epoch(7)` **两次都成功**、两表 epoch 均为 7、句柄互相接受（`cross=0/0`）——「唯一性」没有修成「禁止重复」。
- 显式 7 低于当前计数器 -> 计数器不回退，后续自动分配继续向前（用例 L 硬断言 `auto == e_obs+1`）。
- 显式重复/回退属 lead 明确允许的调用方意图（“可能就是想做同 epoch 两视图”），不是缺陷。

## 12.5 附加验证：同源补齐（bump 路径）与溢出分支可执行覆盖

**(a) `bump_epoch` 也推进计数器（k-handle 在裁定 ④ 之外的“同源补齐”，A5 §11.7 残留风险）**

```text
BUMPHAZARD eA=1 eB=2 bump->5 bump_err=0 auto=[6,7,8,9]
BUMPHAZARD verdict: FIXED (bump 推进计数器，自动分配跳过未来值)
```

用例 N（NOTE）同步显示：`bump_epoch` 设置未来 epoch 后，自动分配未撞上。§11.4 的 bump 同族风险已闭合。
**待确认**：lead 裁定原文只写了 `create_epoch`；bump 推进计数器是 k-handle 的同源扩展，请 lead 确认采纳（我按“同源、不违裁定”验收通过，不判缺陷）。

**(b) 溢出分支的可执行覆盖（回应 lead 对 k-handle 的要求）**

k-handle 新增内部纯函数 `lv_ht_next_epoch_from(cur, out)`，把溢出边界变成可注入初值的单测点。A5 独立手写原型调用（**非公共头声明**，不进入黑盒回归）：

```text
PUREOVF cur=MAX   -> tri=1(TRI_PROBLEM) out_still_sentinel=1
PUREOVF cur=MAX-1 -> tri=0(TRI_LEGAL)  out=18446744073709551614
PUREOVF cur=0     -> tri=0(TRI_LEGAL)  out=0
PUREOVF cur=42,out=NULL -> tri=0(TRI_LEGAL)
PUREOVF verdict: PASS
```

- `cur==UINT64_MAX` -> `TRI_PROBLEM` 且**不写 out**（显式拒绝、不回绕）；`cur<MAX` -> `TRI_LEGAL` 且 `out=cur`；`out==NULL` 不崩溃。
- 这满足 lead 第 3 轮要求「溢出分支必须有可执行覆盖」；A5 第 3 轮白盒探针仍保留为独立第二证据。

## 12.6 第 4 轮观察 / 待确认（不降低任何「未找到反例」结论）

| # | 项 | 现状 | 建议 |
|---:|---|---|---|
| ① | `lv_ht_next_epoch_from` 是**外部链接**符号但未在 `src/lv_mps.h` 声明（头文件声称唯一声明点） | 库内多一个未声明导出符号；单测靠手写原型调用 | 放入内部头（如 `src/kernel/handle_internal.h`）或加内部前缀；避免成为事实 ABI 面。非本批主张反例，登记观察 |
| ② | bump 推进计数器是否为裁定 ④ 的一部分 | k-handle 主动同源补齐；lead 裁定原文只提 `create_epoch` | 请 lead 确认；确认后 §11.7-① 可关闭 |
| ③ | 显式/回填到 `UINT64_MAX-1` 会永久耗尽自动配额 | 自动域 `[1, UINT64_MAX)` 被“显式指定过的值及以下不再自动分配”推出；之后 `lv_ht_create` 永久 NULL | **未判定**：属裁定 ④ 的自然推论；建议 header 注释写明该后果 |
| ④ | 线程安全 | `handle.c:48-51` 仍书面假设单线程（线程模型待 Owner 裁决 ③） | 维持；裁决后再评估原子化 |
| ⑤ | 显式值主动撞上**已自动分配**的 epoch | 显式重复 = 调用方意图（同 epoch 两视图），lead 已允许 | 不算缺陷；维持 |

## 12.7 第 4 轮未完成

| # | 未做项 | 原因 |
|---:|---|---|
| 1 | 32 位/ARM/Linux 原生执行、并发/多线程 | 同前几轮（平台限制、线程模型待 Owner 裁决） |
| 2 | 以公开 API 运行验证自动配额耗尽（2^64-2 次创建） | 不可执行；本轮以内部纯函数独立验证 + 第 3 轮白盒探针双证 |
| 3 | 对 k-handle 新增 unit 测试的独立复算 | 属协调者复核范围；A5 只对公开行为做黑盒攻击 + 对内部纯函数做一次独立探针 |
| 4 | 显式/ bump 到 `UINT64_MAX-1` 的配额耗尽是否需设计变更 | 属裁定事项（§12.6-③），非缺陷 |
