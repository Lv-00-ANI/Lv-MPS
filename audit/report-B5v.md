# report-B5v · 证伪包：B5 交接（handover.c）+ 自举（boot.c）

> 方法论 §16.5 第 2 条：**证明与反例不得同源**。本报告只找反例，不写业务代码、不改实现。
> 格式依据 `audit/report-schema.md` §3（证伪包：被证伪主张 / 主张者 / 反例 / 搜索范围 / 独立工具）。

| 项 | 值 |
|---|---|
| 论域版本 | **DOMAIN-1**（`audit/domain-registry.md`；规格 LV-MPS-ENG-SPEC-001@v1.2） |
| 被证伪包 | **B5-a 交接** `src/meta/handover.c`（主张者 h-handover） / **B5-b 自举** `src/meta/boot.c`（主张者 h-boot） |
| 证伪者 | v-b5（独立证伪会话；不写业务代码） |
| 可写文件（实际改动，逐个列出） | tests/adversarial/adv_handover_serving_corrupt.c<br>tests/adversarial/adv_handover_snapshot_tamper.c<br>tests/adversarial/adv_handover_corrupt_phase.c<br>tests/adversarial/adv_handover_fuzz.c<br>tests/adversarial/adv_boot_illegal_step.c<br>tests/adversarial/adv_boot_a2_version_independence.c<br>tests/adversarial/adv_boot_fuzz.c<br>audit/report-B5v.md |
| 命令 | `mingw32-make clean test`（工作目录 C:\Users\xingg\Desktop\lv-MPS；构建锁 scripts/build-lock.sh；最终日志 %TEMP%\b5v-final.log，另 %TEMP%\b5v-clean-test.log 同结果） |
| 退出码 | **2**（GNU make 在 recipe 失败时的进程退出码；失败用例自身 exit 1）— 唯一红点 = 本包发现的缺陷 **F1**（§3）；其余全绿：unit 13 个 0 failures、negative 114 个全部 `OK: failed as expected`、adversarial 18 个中 17 个 PASS |
| 产物证据 | `test_handover: 1011 checks, 0 failures` / `test_boot: 302 checks, 0 failed` / `test_headers: 0 failures`；<br>`[adversarial] .../adv_handover_fuzz.c` -> `ADV PASS: 2500 条随机交错序列（每条约 48 步）未找到 I-D/I-E/I-F/I-G 反例`；<br>`[adversarial] .../adv_boot_fuzz.c` -> `ADV PASS: 2500 条随机序列（每条 40 步）与独立影子模型一致，未找到反例`；<br>`[adversarial] .../adv_handover_corrupt_phase.c` -> `BUG FOUND`（预期红点，见 §3） |

**结论一览**

| # | 主张 | 结论 | 反例 / 证据 |
|---|---|---|---|
| H-1 | I-D 任一时刻恰有一个服务者 | 未找到反例 | adv_handover_fuzz / adv_handover_serving_corrupt |
| H-2 | I-E abort 后状态与开始前一致（规范字节 + 摘要 + 版本） | 未找到反例 | adv_handover_snapshot_tamper / adv_handover_fuzz |
| H-3 | I-F 提交前旧实例状态不可销毁 | 未找到反例 | adv_handover_fuzz + 定向矩阵 |
| H-4 | I-G 排空完成后不得再写（DRAINING 可写） | 未找到反例 | adv_handover_fuzz + 定向矩阵 |
| H-5 | 安全点三本账各有载体，缺一条不可判 | 未找到反例 | adv_handover_fuzz + 定向矩阵 |
| H-6 | serving 不夹逼（损坏时如实返回、不修正） | 未找到反例 | adv_handover_serving_corrupt |
| H-7 | 内部状态损坏 -> E_INTERNAL；损坏对象不冒名、不静默修复 | **找到反例（F1）** | adv_handover_corrupt_phase |
| B-1 | 四判据证据不足必须 UNDECIDABLE（假绿重点） | 未找到反例 | adv_boot_fuzz + adv_boot_illegal_step |
| B-2 | A2 必须用旧版规格 | **未找到（不可构造：载体缺失）** | adv_boot_a2_version_independence |
| B-3 | A3 逐字复制必须被拒（artifact==old_digest -> PROBLEM） | 未找到反例 | adv_boot_fuzz + 定向 |
| B-4 | 六步不得跳步/回退/重复，非法步形不推进 | 未找到反例 | adv_boot_illegal_step + adv_boot_fuzz |
| B-5 | committed 后 abort 必须被拒，不假装可逆 | 未找到反例 | adv_boot_fuzz + 定向 |
| B-6 | D-15：确定的假支配缺证据（PROBLEM > UNDECIDABLE） | 未找到反例 | adv_boot_fuzz + 定向 |

> **「未找到反例」不等于「主张成立」**：它只说明下文的搜索范围内没有反例。
> 本包实际反例 1 个（H-7 / F1）；另有 1 条主张在本层**不可判定**（B-2，载体缺失）。

---

## 1 交接（B5-a，主张者 h-handover）

### H-1 I-D：任一时刻恰有一个服务者

- **被证伪主张**：`handover.h` / 规格 §14.3 I-D「切换前后，任一时刻恰有一个实例服务同一槽位（fence 是唯一转移点）」；`lv_ho_serving` 对合法对象恒为 1，fence 前后服务者转移只在 fence 函数体内发生。
- **主张者**：h-handover（B5-a 实现包）；裁定 F4（协调者）。
- **反例**：**未找到**。0 处反例。
- **搜索范围**：
  1. `adv_handover_fuzz.c`：2500 条确定性 PRNG 序列 × 48 步，随机交错 enter/leave(old|new)、drain、old_write、note_pending_write、note_background、fence、commit、abort、destroy_old 与只读观测（含失败重试、终态后继续调用）。**每一步**断言 `lv_ho_serving()==1`、规范字节与相位一致、被拒调用无副作用、相位只在合法边上变化。
  2. `adv_handover_serving_corrupt.c`：注入 old_serving/new_serving ∈ {0/0, 1/1, 2/1}，断言观测面如实返回 0/2/3 且 `safe_point` 判 PROBLEM。
  3. 定向：fence 前 enter(new) 被拒 / fence 后 enter(old) 被拒；abort 后服务者切回旧实例；commit/destroy 后服务者仍是新实例；两个交接对象互不影响（单对象作用域内）。
- **独立工具**：自建确定性 PRNG 随机序列生成器 + 独立不变量检查器（未复用 `tests/unit/test_handover.c` 的任何辅助函数）；白盒镜像结构注入器（见 H-6/H-7）。主张者使用的是手写单测 + 11 组「删检查」变异，与本包工具不同源。

### H-2 I-E：abort 后状态与开始前一致

- **被证伪主张**：`handover.h` / 规格 §14.3 I-E / §8.11「中止后任务状态与开始前一致（状态须被快照覆盖；规范字节等价；摘要算法与序列化版本必须一同记录）」；`lv_ho_abort` 先 LIFO 执行逆记录、再用「当前字节 vs 快照字节 + 摘要 + 两个版本」验证，不一致返回 E_INTERNAL，**绝不把失败报成成功**。
- **主张者**：h-handover；规格 §14.3 / §8.11。
- **反例**：**未找到**。8 种快照/状态面篡改全部被 `E_INTERNAL` 检出，且 abort 不「顺手修正」快照。
- **搜索范围**：
  1. `adv_handover_snapshot_tamper.c`：8 种注入 —— 快照首字节、末字节、摘要、序列化版本、摘要算法版本、`snap_len`、当前服务者状态（快照不变）、当前 `old_alive`（快照不变）。每种独立对象，断言 `abort()==E_INTERNAL`、快照字节/摘要未被 abort 改写、非状态面篡改时 abort 后规范字节仍等于 begin。
  2. `adv_handover_fuzz.c`：每次 abort 成功都比对 12 字节规范 == begin 快照，并断言 begin 快照在整条序列中从未被改写。
  3. abort 起点覆盖：INIT / DRAINING（在途、待写、后台非零）/ DRAINED / FENCED（含 new 在途非零）；重复 abort 被拒且状态不变；提交后 abort 被拒且状态冻结。
- **独立工具**：白盒镜像结构注入（8 种）+ 随机序列不变量检查；主张者的 I-E 验证是单测里「按剧本」的规范字节比对与变异 M6/M7/M10，本包用「篡改快照后要求检测」的反向攻击，两者不同源。

### H-3 I-F：提交前旧状态不可销毁

- **被证伪主张**：`handover.h` / 规格 §14.3 I-F「提交前，旧实例的状态不可被销毁」；`lv_ho_destroy_old` 只在 COMMITTED 后允许，其余相位一律 E_NOT_READY，已销毁再销毁 E_DESTROYED。
- **主张者**：h-handover。
- **反例**：**未找到**。
- **搜索范围**：`adv_handover_fuzz.c` 每步按相位断言 —— 非 COMMITTED 时 `destroy_old` 必须 E_NOT_READY；COMMITTED 未销毁时必须成功；已销毁时必须 E_DESTROYED。定向矩阵覆盖 INIT/DRAINING/DRAINED/FENCED/ABORTED 五相位 + 「fence 后但未 commit」；被拒 destroy 后 `old_write` 仍返回 E_DRAINING（不是 E_DESTROYED），证明被拒销毁无副作用。
- **独立工具**：随机序列 + 定向相位矩阵（自建）。

### H-4 I-G：排空完成后不得再写

- **被证伪主张**：`handover.h` / 规格 §14.3 I-G + 裁定 D-014「旧实例声明『排空完成』后，不得再发起任何写」；触发点是 DRAINED（不是 DRAINING 起点）：INIT/DRAINING 可写，DRAINED/FENCED/COMMITTED 拒写，销毁后 E_DESTROYED；排空完成后再报告待写缓冲/后台任务也被拒。
- **主张者**：h-handover；裁定 D-014（协调者）。
- **反例**：**未找到**。
- **搜索范围**：6 相位 × {old_write, note_pending_write, note_background} 全矩阵；DRAINING 且 inflight>0 时 old_write==LV_OK（防止把 D-014 修正过头）；随机序列每一步断言 old_write 相位语义与「排空完成后记账被拒」「销毁后 E_DESTROYED」。
- **独立工具**：随机序列 + 定向矩阵（自建）。

### H-5 安全移交点三条载体

- **被证伪主张**：`handover.h` / 规格 §8.5 / 裁定 D-013「三条条件各有自己的记账载体，缺一条不可判：在途归零、无待写缓冲、无后台任务；任一条非零不得判 LEGAL（延迟写入陷阱）」。
- **主张者**：h-handover；裁定 D-013（协调者）。
- **反例**：**未找到**。
- **搜索范围**：在途/待写/后台三本账的 2^3 种零/非零组合（随机序列覆盖 + 定向「只清一条」「只留一条」「逐条清零，最后一条归零才 DRAINED」）；每步断言 `safe_point` 与三本账一致、三本账全零才 LEGAL 且必须已 DRAINED、相位不对时必须非 LEGAL。
- **独立工具**：随机序列不变量检查 + 定向组合（自建）。

### H-6 serving 不夹逼

- **被证伪主张**：`handover.h` 观测面注释（F4 裁定）「I-D 要求合法对象恰好为 1；实现契约：损坏时如实返回实际值、不做夹逼 —— 夹逼会让 I-D 的违反者看起来合法。0 或 2 都是 I-D 被违反的证据，调用方应当报警而不是修正」。
- **主张者**：h-handover；裁定 F4（协调者）。
- **反例**：**未找到**。
- **搜索范围**：`adv_handover_serving_corrupt.c`：注入 serving = 0（0/0）、2（1/1）、3（2/1）；连续读取不得被夹逼成 1 或被「读一次就修好」；fence/commit/enter/leave/old_write/note/abort 被拒后损坏值仍可见；`safe_point` 判 PROBLEM；只读观测反复调用不改状态。
- **独立工具**：白盒镜像结构注入 + 观测面断言（主张者的 M11 变异是删实现检查，本包是直接构造损坏对象，两者不同源）。

### H-7 内部状态损坏处置 —— **找到反例 F1**

- **被证伪主张**：`src/meta/handover.c` 文件头「错误码」段（第 65-68 行）「非法入参（NULL 指针 / 非法 class / 槽位名非法）-> E_INTERNAL；……**内部状态损坏 -> E_INTERNAL**」；`lv_ho_phase_of` 实现注释「非法对象：返回闭集外哨兵，**不冒名某个相位**；内部状态损坏」。
- **主张者**：h-handover（B5-a 实现包）。
- **反例**：**找到（6 处断言，同一根因）**。把 `lv_ho` 的 `phase` 字段置为闭集 {0..5} 之外的 7 / 99 / 0xFFFFFFFF 后调用 `lv_ho_abort`：**返回 LV_OK**，并把损坏相位改写成 ABORTED（损坏证据消失）；同文件其它修改入口（enter/leave/old_write/note_pending_write/note_background/destroy_old）对同一对象均返回 E_INTERNAL/E_NOT_READY，`lv_ho_phase_of` 返回哨兵 `HO_PHASE__COUNT`（承认无法命名相位）；而 `phase == 6（HO_PHASE__COUNT）` 时 abort 返回 E_INTERNAL —— 同一类损坏按具体数值被区别对待，其中越界值被静默「修好」并报成功。
  最小复现：`tests/adversarial/adv_handover_corrupt_phase.c`（失败即证据；本包不修实现）。失败输出（逐字）：

    COUNTEREXAMPLE tests/adversarial/adv_handover_corrupt_phase.c:180: phase=7（闭集外）：abort 返回 LV_OK —— 把内部状态损坏当作可回滚的未提交相位，静默成功（同文件其它入口此时返回 E_INTERNAL）
    COUNTEREXAMPLE tests/adversarial/adv_handover_corrupt_phase.c:184: phase=7：abort 之后损坏相位被静默改写为可命名相位（损坏证据消失）
    COUNTEREXAMPLE ... phase=99 ... / phase=4294967295 ...（同形，共 6 条）
    ADV FAIL: 闭集外相位在 abort 路径上找到 6 处反例

  根因（代码位置，未修改）：`src/meta/handover.c:605-617` 的 `switch (h->phase)` 只枚举了 0..5 与 HO_PHASE__COUNT，**没有 default**；6 走 `case HO_PHASE__COUNT: return E_INTERNAL`，7/99/UINT32_MAX 不匹配任何 case，落出 switch 后继续执行逆记录 + `new_alive=0` + `phase=ABORTED`（第 621-636 行），快照验证通过后返回 LV_OK。
- **搜索范围**：`phase` ∈ {0..5 全部合法值（对照：无异常）、6、7、99、0xFFFFFFFF}；每个值执行「begin -> 注入 -> phase_of -> safe_point -> 10 个修改入口 -> abort」，断言观测哨兵、入口拒绝、损坏相位不被改写、abort 不得返回 LV_OK。
- **独立工具**：白盒镜像结构注入（按 `src/meta/handover.c` 字段序复制镜像，先做布局自检，不符则 SKIP）；与主张者的单测/负例/变异测试无共享代码。

---

## 2 自举（B5-b，主张者 h-boot）

### B-1 四判据证据不足必须 UNDECIDABLE（假绿重点）

- **被证伪主张**：`boot.h` / 规格 §1.4 / §13.0 / §8.11 细节一：A0 未 LOAD -> UNDECIDABLE、LOAD 后 LEGAL；A1 无自检证据 -> UNDECIDABLE、false -> PROBLEM；A2 无产物证据 -> UNDECIDABLE、conforms=false -> PROBLEM；A3 缺 state_key/artifact/old_digest -> UNDECIDABLE、逐字复制 -> PROBLEM；证据不足不得判 LEGAL，能确定时必须确定。
- **主张者**：h-boot（B5-b 实现包）。
- **反例**：**未找到**。四判据未取证时全部 UNDECIDABLE，未见假绿。
- **搜索范围**：
  1. `adv_boot_fuzz.c`：2500 条确定性 PRNG 序列 × 40 步，每步与独立影子模型比对 A0-A3 三态、step_of、state_key；覆盖证据乱序写入（A 起点即取证）、覆盖更正、提交后冻结、每步 abort 后证据全清、NULL/空串/300 字节超长串、非法步形混入。
  2. `adv_boot_illegal_step.c`：NULL 对象四判据一律非 LEGAL；A 起点未 LOAD 时 A0 UNDECIDABLE。
  3. 定向：abort 在 LOAD/SERIALIZE/TAKEOVER/SERVE 各步之后，四判据全部回 UNDECIDABLE；提交后四判据保持冻结值。
- **独立工具**：独立三态影子模型（由 boot.h 公开契约 + 报告公开的三态规则推导，不复用 `tests/unit/test_boot.c` 的 helper）+ 随机差分；主张者用的是手写单测/负例/8 组变异，工具不同源。

### B-2 A2 必须用旧版规格 —— **未找到（不可构造：载体缺失）**

- **被证伪主张**：规格 §1.4「A2 新版产出的产物**符合旧版规格**（不是符合它自己刚定的规格）」；`report-B5b` 核对表 #9 声称一致。
- **主张者**：规格 §1.4；h-boot（承载外部 `conforms_old_spec`）。
- **反例**：**未找到，且本层不可构造**。原因（可执行证据见下）：本层 A2 判决 = f(conforms_old_spec)，是外部布尔的**纯函数**；`old_ver/new_ver` 两串不参与任何判据、无观测器（`audit/spec-gaps.md` G36 已登记）。把 artifact 摘要设成 new_ver 字符串、「新版本自定期望」或 old_digest，都不改变 A2 判决；接口也没有任何「判定所用规格版本」的输入通道。因此「A2 用的是旧版规格」在本层**既不能被证明、也不能被证伪** —— 它是调用方的信任边界，不是本层可检验命题。若要可检验，需要扩接口（例如登记「用旧版规格校验通过」的带版本证据），本包不发明。
- **搜索范围**：`adv_boot_a2_version_independence.c`：同一组证据在 `old_ver/new_ver` 对调后 A2 结论不变；`artifact_digest == "2.0.0"（new_ver）+ conforms=false` -> PROBLEM（摘要蒙混被堵）；`artifact==old_digest + conforms=true` -> A2 LEGAL 而 A3 PROBLEM（不合流）；翻转外部布尔三态翻转。`adv_boot_fuzz.c` 对 A2 的纯函数性建模。
- **独立工具**：定向契约推演 + 独立影子模型（自建）。

### B-3 A3 逐字复制必须被拒

- **被证伪主张**：规格 §1.4 A3 / §8.11 / D-15「产出不是对旧版的逐字复制」：`artifact_digest == old_digest` 必须 PROBLEM（即使缺 state_key 也不得降格为 UNDECIDABLE）；缺证据不得 LEGAL；A3 不得用 conforms 代替 digest。
- **主张者**：h-boot；裁定 D-15（协调者）。
- **反例**：**未找到**。
- **搜索范围**：摘要相同 + 缺 state_key（D-15）、摘要相同 + state_key 在场、摘要不同 + 缺 state_key（UNDECIDABLE）、缺 artifact、缺 old_digest、全缺、覆盖为不同摘要后恢复 LEGAL、abort 后清空；`adv_boot_fuzz.c` 每步按影子模型断言（PROBLEM 优先规则独立实现）。
- **独立工具**：独立影子模型 + 定向（自建）。

### B-4 六步不得跳步/回退

- **被证伪主张**：`boot.h` / 规格 §8.9 / report-B5b R1/R2「步与步之间不得跳跃（E_NOT_READY）」；只允许 +1 顺序推进；重复/回退被拒；F 之后没有下一步；非法步形（>= BOOT__COUNT 或负值）-> E_INTERNAL 且不推进。
- **主张者**：h-boot。
- **反例**：**未找到**。
- **搜索范围**：`adv_boot_illegal_step.c`：非法步形 {BOOT__COUNT(5), 6, 42, -1, INT32_MIN} 在 A 起点、LOAD 之后、COMMIT 之后逐处调用（断言非 LV_OK 且游标不变）；合法但乱序的 SERIALIZE/TAKEOVER/SERVE/COMMIT 在 A 起点；重复 LOAD；SERIALIZE 后回退 LOAD；提交后重复提交/回退；`adv_boot_fuzz.c` 每步随机 advance 与影子模型对照（含 A 起点只收 LOAD）。
- **独立工具**：定向非法输入矩阵 + 独立影子模型（自建）。

### B-5 committed 后 abort 必须被拒（不能假装可逆）

- **被证伪主张**：`boot.h` / 规格 §8.9 六步表 + report-B5b 降级说明 1「F（提交）的逆是反向提交（不在上下文内）；committed 后 abort 返回 E_NOT_READY —— 不假装可逆」，且被拒 abort 无副作用、提交后事务关闭（推进/证据写入全拒）。
- **主张者**：h-boot。
- **反例**：**未找到**。
- **搜索范围**：`adv_boot_fuzz.c` 随机序列中提交后 abort/推进/四类证据写入全部断言 E_NOT_READY 且可观测状态冻结；定向：提交后连续两次 abort 均拒绝、step 仍 COMMIT、A0-A3 保持记录值、state_key 不变；提交前 abort 幂等（连续两次 LV_OK 且回 A 起点）。
- **独立工具**：独立影子模型 + 定向（自建）。

### B-6 D-15 优先级（确定的假支配缺证据）

- **被证伪主张**：`audit/spec-gaps.md` G25 / 裁定 D-15「缺键（未覆盖）与明确违反同时出现时，PROBLEM 支配 UNDECIDABLE；确定的假不该被不确定藏起来」。
- **主张者**：裁定 D-15（协调者）；h-boot 落地。
- **反例**：**未找到**。
- **搜索范围**：A3 的「artifact==old_digest 且缺 state_key」必须 PROBLEM（定向 + 随机）；另测缺 artifact、缺 old_digest、全缺、只缺 state_key 等组合；A1/A2 的确定假（false）一律 PROBLEM 不降格。`adv_boot_fuzz.c` 的影子模型把 D-15 作为独立规则实现后逐帧比对。
- **独立工具**：独立影子模型（自建）。

---

## 3 缺陷 F1（本包唯一反例）—— 记录，不修

| 项 | 内容 |
|---|---|
| 编号 | **F1（B5v-1）** |
| 位置 | `src/meta/handover.c:605-617`（`lv_ho_abort` 的相位 switch 缺 default） |
| 现象 | 相位字段为闭集外值（7/99/0xFFFFFFFF）时，`lv_ho_abort` 返回 LV_OK，并把相位改写为 ABORTED；同文件其它修改入口对同一对象均返回 E_INTERNAL/E_NOT_READY；`phase==6` 时 abort 返回 E_INTERNAL。 |
| 违反的主张 | handover.c 文件头错误码段「内部状态损坏 -> E_INTERNAL」；phase_of 注释「不冒名某个相位」；规格 §13.0 三态纪律「能确定时必须确定」「不把失败报成成功」 |
| 最小复现 | `tests/adversarial/adv_handover_corrupt_phase.c`（`mingw32-make adversarial` 时 `BUG FOUND`；6 条 COUNTEREXAMPLE） |
| 严重度 | **低**：需要对象内存被破坏（公开 API 无法产生闭集外相位），不改变 I-D/I-E/I-F/I-G 四条不变量的任何结论。但后果是损坏证据被静默抹掉 —— 监控面无法报警，属于本项目明确反对的「假绿」类。 |
| 建议处置（本包不实施） | 在 `lv_ho_abort` 的相位 switch 补 `default: return E_INTERNAL;`（与 enter/leave/old_write/note_*/destroy_old 的处置一致），或入口统一做「相位闭集自检」。若协调者裁定「损坏对象的相位处置不在本层契约内」，则本条降级为加固建议：四条不变量反例仍为 0，本用例可作为该加固的回归钉（实现修改后应转绿）。 |
| 同族检查 | 同文件其余 switch（enter/leave/old_write/note_*/destroy_old/phase_of/safe_point）均有哨兵/默认分支，未发现同类洞；`lv_ho_drain`/`fence`/`commit` 用 `phase != X` 前置门，不会执行效果。 |

---

## 4 未判定项与不计入反例的边界（诚实登记）

| # | 项 | 原因 / 处置 |
|---|---|---|
| U-1 | 并发进入/离开（多线程交错） | 线程模型未定（`audit/collab-ledger.md` 开放决策 ③）；接口未承诺线程安全，实现无锁。**未判定**（单线程定序交错已由 H-1 随机序列覆盖）。 |
| U-2 | 两个交接对象用同一 slot 名（全局 I-D） | `handover.h` 明确写入调用方义务、登记 G31，B8 经槽位表强制；本层无法观测别的对象。**按已裁定边界不计反例，未判定**。 |
| U-3 | `handover_class` 的运行时动作（stateless 直切 / 序列化传递 / 重新初始化） | 只记录策略，动作无接口入口（G34/F8/F9）。**未判定**；stateless 仍须 drain 是 F8 已裁定设计。 |
| U-4 | A0 的 PROBLEM 不可达 | boot.h 无 A0 证据录入通道（G35）；「清单缺字段」由 schema 层判。**已登记缺口，非本包反例**。 |
| U-5 | `old_ver`/`new_ver` 不参与判据 | G36 已登记；见 B-2，**A2 主张在本层不可判定**。 |
| U-6 | 提交门是否要求 A0-A3 全绿 | 规格未写（G39 待补），本层不发明；随机序列确认「提交只检查顺序」，不作为反例。**未判定**。 |
| U-7 | 提交前「洗证据」（先记 false 再记 true / 记一个不在受治理域的 key） | 证据是外部输入，层内无可信复核通道；报告 B5b 已自认（破坏情况 1/2）。**无法构造与主张相反的可执行反例（信任边界）**。 |
| U-8 | boot 对象被内存损坏后的行为 | `lv_boot` 为不透明类型且报告未声明损坏契约；静态观察 `src/meta/boot.c:340` 只检查 `step == COMMIT`、`step_of` 对闭集外 step 原样返回，与 F1 同类但本层无「损坏 -> E_INTERNAL」主张，故**不作为反例，仅登记同类风险**。 |
| U-9 | 接口注释与实现的一处措辞不一致（非不变量） | `handover.h:61-63` 写「DRAINED 及之后 -> E_DRAINING」，实现对 COMMITTED+已销毁返回 E_DESTROYED（`handover.c:440-444`；单测 `test_old_write_matrix` 也钉 E_DESTROYED）。I-G 的实质（拒写）成立，仅错误码与头注释字面不符。**不计反例**，建议协调者二选一：改头注释或统一错误码。 |
| U-10 | 快照与当前状态被「一致地」伪造（快照字节与摘要一并重算） | 执行观察（`adv_handover_snapshot_tamper.c` 末尾 NOTE）：`abort` 返回 `E_OK`。这是**无密钥完整性校验的固有边界** —— 摘要算法公开、可由攻击者重算，本层只能检测「不一致篡改」，不声称抗不可否认性；规格 §14.3 I-E 只要求「一致用规范字节等价 + 摘要/版本一同记录」，未要求带密钥的不可否认。**不计反例**；若要求抗一致伪造，需引入密钥/外部锚点（规格未给，不在 B5 范围）。 |
| U-11 | `struct lv_ho` 内两处只写不读字段（代码观察，非不变量反例） | `new_alive`（begin 置 1、abort 置 0，**无任何读取点**）与 `arena`（begin 赋值，无读取点）。`new_alive` 的注释称它承载「新实例被创建 / abort 丢弃」，但实际可观测行为（abort 后 enter(new) 被拒）由 `phase==ABORTED` 驱动 —— 「丢弃新实例」在本层没有独立载体。与 B1 裁决 5「只写不读的字段：要么用，要么删」不一致。建议删除或纳入某条自检；不影响 I-D..I-G 结论。 |

---

## 5 独立性与可复现声明

| 项 | 内容 |
|---|---|
| 反例来源独立 | 本包不写业务代码、不改 `src/` 与任何 `.h`、不改他人测试；7 个 `adv_*.c` 全部自建，未复用 B5 单测/负例的辅助函数。 |
| 与主张者的工具差异 | 主张者：手写单测（1011 + 302 条断言）+ 手写负例 + 「删一条检查」变异测试。本包：白盒镜像结构注入（损坏对象）、确定性 PRNG 随机交错序列、独立不变量检查器、独立三态影子模型差分、非法输入矩阵。 |
| 可复现 | 固定 PRNG 种子（handover `0x9E3779B97F4A7C15`、boot `0xD1B54A32D192ED03`）；`mingw32-make clean test` 即可复跑；白盒用例带布局自检，实现布局变化时 SKIP 而非假失败。 |
| 未找到 ≠ 成立 | 本报告的「未找到」只覆盖 §1/§2 各条「搜索范围」列出的输入/路径；范围之外（尤其 U-1..U-11）未判定。**未找到反例不等于主张成立。** |
| 失败用例的处置 | `adv_handover_corrupt_phase.c` 的失败是**预期反例**（实现正确时 exit 0）；在 F1 修复前 `make test` 因它而失败（失败用例 exit 1；GNU make 进程 exit 2）。本包只报告、不修（派回 h-handover 或由协调者裁定降级）。 |
