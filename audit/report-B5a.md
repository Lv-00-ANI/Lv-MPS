# report-B5a 交接三阶段 + 安全移交点 + fence 唯一转移点

| 字段 | 值 |
|---|---|
| `package` | **B5-a：交接**。实现 `src/meta/handover.h` 声明的全部 18 个函数（阶段 1：begin；请求记账：enter/leave；阶段 2：drain/old_write/safe_point/note_pending_write/note_background/fence；阶段 3：commit/abort/destroy_old；观测：inflight/serving/phase_of/class_of/phase_name/class_name）。四条不变量 I-D / I-E / I-F / I-G 全部落地并各有可攻击判据；裁定 **D-013**（后台任务载体）、**D-014**（I-G 触发点 = DRAINED）、**v-b5 F1**（内部状态闭集自检）已同步实现。**F1 修复后**：10 个修改入口进入时先做 `ho_internals_ok` 自检（phase / cls / 服务者计数 / 逆记录 / 快照头 5 类闭集字段），闭集外或损坏 -> E_INTERNAL 且对象字节不变；`safe_point` 对损坏状态返回 TRI_PROBLEM。 |
| `论域版本` | `DOMAIN-1`（绑定 `LV-MPS-ENG-SPEC-001@v1.2`；引用 `audit/domain-registry.md` 的四构造二关系、八态生命周期与错误码闭集；未新增论域外类型，未改共享文件） |
| `可写文件` | 1. `src/meta/handover.c`（新建→修改，32243 B，786 行；实现 + 观测 + 内部诊断面 8 符号 + 统一闭集自检）<br>2. `tests/unit/test_handover.c`（新建→修改，52535 B，1616 行，**1014 检查**）<br>3. `tests/negative/neg_handover_abort_clear.c`（2663 B）<br>4. `tests/negative/neg_handover_abort_restore.c`（2919 B）<br>5. `tests/negative/neg_handover_background_task.c`（3137 B）<br>6. `tests/negative/neg_handover_destroy_before_commit.c`（2799 B）<br>7. `tests/negative/neg_handover_hot_path_alloc.c`（2257 B）<br>8. `tests/negative/neg_handover_inflight_safe.c`（2412 B）<br>9. `tests/negative/neg_handover_new_before_fence.c`（2809 B）<br>10. `tests/negative/neg_handover_old_write.c`（2723 B）<br>11. `tests/negative/neg_handover_out_of_phase.c`（2568 B）<br>12. `tests/negative/neg_handover_pending_write.c`（2394 B）<br>13. `tests/negative/neg_handover_serving_two.c`（2694 B）<br>14. `tests/unit/test_handover_corrupt.c`（新建，8310 B，205 行，**348 检查**；白盒闭集自检回归）<br>15. `tests/negative/neg_handover_phase_closed_set.c`（新建，4335 B，99 行；白盒损坏相位负例）<br>16. `audit/report-B5a.md`（本文件） |
| `命令` | 1. `cd C:/Users/xingg/Desktop/lv-MPS`<br>2. `mingw32-make clean test`（最终判据，exit 0）<br>3. 隔离单测（不依赖其他包在途文件）：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc src/meta/handover.c src/kernel/arena.c src/kernel/errors.c tests/unit/test_handover.c -o %TEMP%/ho_unit.exe` → exit 0<br>3b. 白盒闭集单测：`cc <同 CFLAGS> src/kernel/arena.c src/kernel/errors.c tests/unit/test_handover_corrupt.c`（该 TU 直接 include 实现，链接时不拉入 handover.o）→ exit 0<br>4. 12 个负例逐个隔离编译/运行（同 CFLAGS，只换 tests/negative 下的 .c；白盒负例同样 include 实现）：全部 exit 1（如期失败）<br>5. 符号检查：`nm -u build/meta/handover.o`<br>6. 变异测试：13 组变异体在 `%TEMP%/ho_mut/` 内由 `src/meta/handover.c` 字面替换生成（仓库文件未动），每组编译三个可执行：单测（期望红）、目标负例（期望 exit 0 = 检出）、对照负例（期望 exit 1 = 仍绿）；M12/M13 的白盒测试通过替换其 include 指向变异体实现<br>7. v-b5 F1 修复 + v-b5 同步其 fuzz oracle/白盒镜像后重跑 `mingw32-make clean test`（2026-12-09 04:53，exit 0） |
| `退出码` | `0`（最终判据命令 `mingw32-make clean test`，2026-12-09 04:53，`[all tests passed]`；本包隔离命名单测 1014 checks / 白盒 348 checks / 12 个负例全部如期 exit 1 / 变异 13 组收尾 exit 0） |
| `产物证据` | `cc ... -MMD -MP -Isrc -c src/meta/handover.c -o build/meta/handover.o`<br>`[unit] tests/unit/test_handover.c`<br>`test_handover: 1014 checks, 0 failures`<br>`[unit] tests/unit/test_handover_corrupt.c`<br>`test_handover_corrupt: 348 checks, 0 failures`<br>12 个 `[negative] tests/negative/neg_handover_*.c` 全部 `OK: failed as expected`<br>`[all tests passed]`<br>`nm -u build/meta/handover.o` = `U lv_arena_alloc / U strcmp / U strlen`（**无 malloc / free / calloc / realloc**；memcpy/memset 被内联为编译器内建，未成为未定义符号）<br>产物时间戳（2026-12-09，最终 `mingw32-make clean test` 04:53:42 结束）：`build/meta/handover.o` 26435 B 04:52:07；`build/liblvmps.a` 609756 B 04:52:07；`build/test_handover.exe` 528980 B 04:52:19；`build/test_handover_corrupt.exe` 335452 B 04:52:20；12 个 `build/neg_handover_*.exe` 04:52:2x–04:53:00 同批生成<br>对抗验证（v-b5 独立，`tests/adversarial/adv_handover_*`）：`ADV PASS: 闭集外相位在所有修改入口被一致拒绝且对象字节不变（F1 回归钉）`、`ADV PASS: 2500 条随机交错序列（每条约 48 步）未找到 I-D/I-E/I-F/I-G 反例`、`ADV PASS: serving 不夹逼/不静默修正契约未找到反例`、`ADV PASS: I-E 快照篡改检测未找到反例` |
| `不变量覆盖` | **I-D 恰有一个服务者**：载体 = 两个显式标志 `old_serving` / `new_serving`（不用单值 server 字段 —— 单值会让「serving 变 2」结构上不可能，使 I-D 成为恒真空断言）；判法 = `lv_ho_serving` 如实返回两者之和（不夹逼），begin/drain/fence/commit/destroy/abort 每一步都必须 == 1；fence 是唯一向前转移点（同一函数内两条相邻赋值，中间态不可观察）；abort 是 fence 的逆（§8.9 E「切回原服务者」），不是第二个转移点；fence 前 enter(new) 必须被拒、fence 后 enter(old) 必须被拒。负例 `neg_handover_serving_two` / `neg_handover_new_before_fence`；变异 M11（fence 只取不放 → serving==2）检出。<br>**I-E 中止后任务状态与开始前一致**：载体 = 受治理状态面 `{old_serving, new_serving, old_alive}` 的 12 字节规范小端字节 + begin 快照（字节 + FNV-1a 64 摘要 + 序列化版本 + 摘要算法版本）；判法 = abort 先 LIFO 执行逆记录（**绝不从快照回写**，回写会让比对恒真），再以「当前字节 vs 快照字节」逐字节 + 摘要比对，不一致返回 E_INTERNAL 不报成功；单测用内部诊断面在同一次运行里捕获 begin 字节、abort 后逐字节比较，并独立重算摘要；abort 不清空在途/待写/后台记账（清空 = 记账谎报，之后 leave 必然失配）。负例 `neg_handover_abort_restore` / `neg_handover_abort_clear`（正反两向：不恢复 / 清空）；变异 M6（不执行逆）/ M7（abort 清零服务者）/ M10（快照不覆盖状态）均检出。<br>**I-F 提交前旧实例状态不可销毁**：载体 = `lv_ho_destroy_old` 的相位门 + `old_alive` 标志；判法 = INIT / DRAINING / DRAINED / FENCED / ABORTED 一律 E_NOT_READY，COMMITTED 才置 `old_alive=0`，二次销毁 E_DESTROYED；销毁后 `old_write` 返回 E_DESTROYED。负例 `neg_handover_destroy_before_commit`（五相位逐个攻击）；变异 M4 检出。<br>**I-G 排空完成后不得再写**：载体 = `lv_ho_old_write` 的相位分支（D-014：触发点 = DRAINED 起）；判法 = INIT/DRAINING → LV_OK（在途任务必须能写完，否则排空永不完成）、DRAINED/FENCED → E_DRAINING、COMMITTED 起 → E_DESTROYED（终止态，写权永久终止）、ABORTED → LV_OK（旧实例重新服务）；排空完成后 `note_pending_write / note_background` 也返回 E_DRAINING（事后报告 = 延迟写陷阱，拒绝），COMMITTED 起返回 E_DESTROYED。负例 `neg_handover_old_write`（两向：DRAINING 拒写 / DRAINED 放写）；变异 M5 检出。<br>**安全移交点（§8.5，三条各有载体）**：在途（enter/leave）+ 待写缓冲（note_pending_write）+ 后台任务（note_background，D-013）；判法 = DRAINING/DRAINED 下任一条非零 → TRI_PROBLEM（明确不安全，不降格），三条全零 → TRI_LEGAL，相位不对 → TRI_UNDECIDABLE；负例 `neg_handover_inflight_safe` / `neg_handover_pending_write` / `neg_handover_background_task`；变异 M1（删缓冲检查）/ M2（删后台检查）/ M3（删 fence 的 safe 门）检出。<br>**统一前置约定（v-b5 F1）**：载体 = `ho_internals_ok`（phase / cls / 服务者计数 / 逆记录 / 快照头 5 类闭集字段）；判法 = 对 phase=6/7/99/0xFFFFFFFF、cls 越界、serving=0/2、inv_valid 越界、snap 头损坏、magic 损坏，**12 个修改入口全部返回 E_INTERNAL 且对象字节不变**；`safe_point` 判 TRI_PROBLEM（确定不安全，不判 LEGAL/UNDECIDABLE）；白盒回归 `test_handover_corrupt`（348 checks）、负例 `neg_handover_phase_closed_set`；变异 M12（删 abort 闭集自检）/ M13（删 fence 闭集自检）检出；v-b5 独立对抗 `adv_handover_*` 更新后报 `ADV PASS: 闭集外相位在所有修改入口被一致拒绝且对象字节不变（F1 回归钉）`，2500 条交错序列 fuzz 亦 PASS。 |
| `违规样例` | **12 个必失败样例，全部实测 `OK: failed as expected`（隔离运行 exit 1）**：<br>1. `neg_handover_pending_write.c`：在途归零但有待写缓冲时 safe_point 判 LEGAL / fence 放行（§8.5 关键设计点①）。<br>2. `neg_handover_background_task.c`：在途与缓冲归零但后台任务非零时 safe_point 判 LEGAL / fence 放行（D-013 第三条、延迟写入陷阱）。<br>3. `neg_handover_inflight_safe.c`：有在途请求时把「已停止接新请求」当作安全（§8.5 表格第一行）。<br>4. `neg_handover_new_before_fence.c`：fence 之前 new 接请求 / 未排空就 fence / fence 之后 old 仍接请求（fence 唯一转移点）。<br>5. `neg_handover_serving_two.c`：serving 变 2（old 与 new 同时服务）或变 0（无人服务）。<br>6. `neg_handover_old_write.c`：DRAINED 之后 old_write 返回 LV_OK（I-G）与 DRAINING 中拒写在途任务（D-014 反方向）。<br>7. `neg_handover_destroy_before_commit.c`：INIT/DRAINING/DRAINED/FENCED/ABORTED 任一相位 destroy_old 成功（I-F）。<br>8. `neg_handover_abort_restore.c`：abort 后旧实例接不了请求 / 新实例仍能接请求 / 在途记账被清空（I-E）。<br>9. `neg_handover_abort_clear.c`：abort 用「清空」代替「回滚」，serving 变 0（I-E / §8.11 细节二）。<br>10. `neg_handover_out_of_phase.c`：跳跃/重复阶段转移被接受（INIT fence、INIT commit、drain×2、fence×2、commit×2、提交后 abort）。<br>11. `neg_handover_hot_path_alloc.c`：begin 之后任一操作在 arena 上新增分配（热路径零 malloc）。<br>12. `neg_handover_phase_closed_set.c`（白盒注入）：闭集外 phase（6/7/99/0xFFFFFFFF）下任一修改入口返回非 E_INTERNAL 或对象字节被改写（v-b5 F1「成功的假回滚 + 抹掉损坏证据」）。 |
| `未完成` | 1. **`handover_class` 的策略未生效**：接口只接收并保存该值，没有「序列化传递 / 重新初始化」动作入口，也没有策略查询 API；S8.4 的「stateless 直接切换，不排空」在调用序列上仍需一次 `drain`（本实现在三条记账已为零时 drain 立即进入 DRAINED，实质无等待，但比「直接 fence」多一步；F8 裁定保持该形态 —— 「fence 是唯一转移点」比「少一次调用」更重要）。<br>2. **S8.4 的中断级别 r0–r2 未实现**：规格只在表头出现该词，未给语义定义（见缺口 G32）。<br>3. **跨交接对象的槽位唯一性无载体（已裁定 F5/G31）**：接口无槽位登记表/注册表参数，`begin` 无法判断同槽位是否已有服务者 —— 本层只保证单对象内 I-D；调用方义务已写入接口注释，B8 经槽位表强制（同 G9 一族），见「破坏情况①」。<br>4. **后台任务的「是否可能写状态」分类不在本层**：接口只提供记账入口与边界口径（D-013），分类判断属于上层/静态分析；本层不发明概念、不做交叉校验，见「破坏情况②」。<br>5. **并发保护未实现**：单线程假设（线程模型为 collab-ledger 待 Owner 裁决项③）。<br>6. **计数理论溢出未处理**：在途/待写/后台计数为 `uint32_t`；单槽超过 2^32 个并发请求/缓冲在可达状态外，未写检查（写了也无法用测试触达，不制造不可测分支）。<br>7. **`E_CONSTRAINT_CHANGED(22)` 在 B5 仍无发射点**：B4-a 报告称已由协调者改排 B5，但 handover/boot 两个接口均无「约束集变更事件」载体；**已裁定改排 B7**（协调者已登记）。<br>8. **独立证伪（`tests/adversarial/adv_*`）不在本包写区**（k-verify 职责）：本包只交付单测 + 负例 + 变异证据供其独立攻击。<br>9. **I-E 状态面只覆盖受治理任务状态**（服务者归属 + 旧状态持有），不覆盖在途/待写/后台记账（设计边界与理由见「降级说明 D-5a-6」与「破坏情况③」）。<br>10. **闭集自检的白盒覆盖只针对代表性字段**（phase / cls / serving 计数 / 逆记录 / 快照头 / magic），未穷举所有字节组合；判据以 handover.h 的闭集字段清单为准，新增字段必须同步 `ho_internals_ok`。<br>11. **全量 `mingw32-make clean test` 的一环依赖 v-b5 的 adversarial 测试同步**（A 裁定后由其更新 fuzz oracle 与 3 个白盒布局镜像）；v-b5 已同步，最终全量 `mingw32-make clean test` exit 0（04:53）。<br>**接口内**：`handover.h` 声明的 18 个函数全部实现，无占位、无 TODO、无桩；`nm -u` 无 malloc 族。 |
| `降级说明` | **D-5a-1（DRAINED 的进入点）**：接口没有「声明排空完成」的独立入口；裁定 D-014 只给出条件「三条记账全为 0」。实现选择：在能改变计数的四个入口（drain / leave / note_pending_write / note_background）之后检查，一旦三条全零立即进入 DRAINED。这不是「一段时间没写」的猜测 —— 每次转移都由一次显式记账归零触发。若上层需要「声明」这一事件用于审计留痕，需要补接口（见 G33）。<br>**D-5a-2（槽位名语法不发明）**：规格未定义槽位名的字符集/长度上界/唯一性。实现只拒绝空串与 ≥64 字节（定长缓冲含 NUL），接受大小写/空格/标点；不添加自造语法。<br>**D-5a-3（错误码选择）**：非法 `who`（含 NULL）→ E_NOT_READY（接口注释明确）；NULL 对象 / 非法 class / 槽位名非法 → E_INTERNAL（与 B3 登记表同口径）；DRAINED 起的新写与新记账 → E_DRAINING；COMMITTED 起 → E_DESTROYED（终止态：写权永久终止，不表示内存已释放，见 handover.h 语义段）；ABORTED 中的记账 → E_NOT_READY；闭集外/内部状态损坏 → E_INTERNAL（任何修改入口，对象字节不变）；arena 不足 → E_ARENA_FULL。<br>**D-5a-4（绝对值记账）**：`note_pending_write / note_background` 按接口头（D-013）是绝对值而非增量；接口没有「递减/消费」入口，归零即表示完成。这使「无待写缓冲 / 无后台任务」可达，否则安全移交点永远判不安全。<br>**D-5a-5（内部诊断面 8 个符号 + 1 个公共 getter）**：`lv_ho_state_bytes / lv_ho_snapshot_bytes / lv_ho_snapshot_digest / lv_ho_snapshot_ser_version / lv_ho_snapshot_digest_version / lv_ho_pending_writes / lv_ho_background_tasks / lv_ho_slot_name` 不进 handover.h（接口冻结）；`lv_ho_class_of` 已按 F7 进公共观测面，供单测把 I-E 的「规范字节等价」与三条记账变成可执行判据；B1 先例（`lv_ht_next_epoch_from`）已裁定接受此类非 static 内部符号，明确不是 ABI 面。<br>**D-5a-6（I-E 状态面边界）**：规范字节 12 字节 = `{old_serving, new_serving, old_alive}`（小端）；排除 phase（abort 终态就是 ABORTED，本来不等于开始前）、排除 inflight/pending/background（它们是真实存在的工作的记账量，抹回 0 是「清空」反模式）。摘要 = FNV-1a 64，与 B3-b 同族但本包自足实现（不依赖 blocks.h），摘要版本与序列化版本各自记录并参与比对。<br>**D-5a-7（fence 接受 DRAINING 或 DRAINED）**：正常路径总是 DRAINED（自动推进）；仍接受 DRAINING + safe_point==LEGAL，避免「记账归零与相位推进之间」任何边角让交接卡死。当前实现中该边角不存在，此接受分支只作为防御性宽口径。<br>**D-5a-8（v-b5 F1 修复：统一闭集自检）**：不是只补 abort 的 default，而是收成一个前置判定 `ho_internals_ok()`：5 类闭集字段（phase / cls / 服务者计数 / 逆记录 / 快照头），10 个修改入口进入时先检查；不通过 -> E_INTERNAL 且**对象字节不变**（不改写损坏证据）；`safe_point` 对损坏状态返回 TRI_PROBLEM（确定不安全）。选统一前置而不是逐函数补 default，是因为前者防的是同一类缺陷的所有实例。<br>**D-5a-9（② 只写字段处理）**：删除 `arena` / `new_alive`（无诊断价值，行为由相位与 `enter("new")` 拒绝表达）；`slot` 保留并加内部读点 `lv_ho_slot_name`（对象身份，B8 槽位表的键来源）。删除后全字段扫描无剩余只写字段。 |
| `本设计会破坏的三种情况` | **① 跨对象槽位唯一性：本层检测不到「同一槽位两个服务者」。** 触发：对同一槽位先后/并行创建两个交接对象（灰度批次重叠、重启时旧对象未结束、或调用方误用）。后果：两个对象各自 `serving==1`、各自 fence 成功 —— I-D 的**局部判据全绿，全局被破坏**；任务会被两个实例同时服务。判据：`lv_ho_begin` 没有槽位登记表/注册表参数，`lv_ho_serving` 是对象内计数；单测 `test_cross_object_scope` 把这条边界钉成已知行为，报告在此登记为调用方义务（同 G9）。<br>**② 后台任务与待写缓冲的记账诚实性：本层只能验自洽，验不了与事实一致。** 触发：调用方漏报新引入的「可能写状态」异步执行体（定时器/IO 泵/新插件后台线程），或把仍在 flush 的缓冲报成 0。后果：`safe_point` 判 LEGAL → fence → 交接完成后后台写回覆盖新实例数据 —— 与 §8.5 点名的延迟写入陷阱完全相同，但本层没有任何独立观测源可交叉验证（没有第三方台账、没有二次读、没有内容哈希）。判据：三条记账全部是调用方上报的绝对值，`safe_point` 只读本对象字段；这正是 D-013 把「后台任务」定义成「是否可能写状态」而不是「是不是异步」的原因 —— 判据可分类，但分类本身在调用方。<br>**③ abort 不回收真实工作，且对象终止后不再有安全点判定：坏账会静默残留。** 触发：abort 时 `new_inflight > 0`（新实例已接请求）或仍有未刷盘缓冲/后台执行体。后果：abort 回滚的是受治理任务状态（服务者归属 + 旧状态持有），**不**回滚这些记账（因为它们描述真实存在的工作，回滚 = 谎报）；但对象随即进入 ABORTED 终态，`safe_point` 恒返回 UNDECIDABLE，不再有任何路径会对残留记账报警。若调用方忘记把 `leave("new")` 结算到零，账实不符会永久留在对象里，只能靠 `lv_ho_inflight` / 内部诊断 getter 看见。判据：abort 只写 `{old_serving,new_serving,old_alive}` 与相位；ABORTED 相位只表示新实例被丢弃，不表示其请求已被结算。**协调者采纳为条目债：正确处置位置 = B7（崩溃恢复的收尾策略），不在本层。** |

---

## 1. 接口与规格逐条核对（硬纪律 6：不默认接口注释 = 规格）

| # | 位置 | 接口/规格原文对照 | 判定 | 状态 |
|---:|---|---|---|---|
| F1 | `handover.h` 两处 `HO__COUNT` | 两个枚举 `lv_ho_class / lv_ho_phase` 共用枚举符 `HO__COUNT`，C 的枚举符在同一普通标识符命名空间 → **头文件无法编译** | 硬缺陷（非规格冲突）。基线绿只因为当时无人 include 该头 | 已上报；协调者修（a63d6f9：`HO_CLASS__COUNT / HO_PHASE__COUNT`），并新增 `tests/unit/test_headers.c` 把「从未被 include 的头」纳入基线 |
| F2 | `lv_ho_old_write` 函数注释 vs 文件头 I-G / §14.3 | 函数注释写「排空**声明**之后必须返回 E_DRAINING」；文件头与规格 §14.3 I-G 写「旧实例声明**『排空完成』**后不得再写」。两者在本状态机差一个相位（DRAINING 起点 vs DRAINED） | **接口内部自相矛盾 + 与规格不一致**；更严的一侧会拒绝 DRAINING 中在途任务的写，按 §8.2 会让排空永远无法完成 | 已上报；裁定 **D-014**：按规格新增 `HO_PHASE_DRAINED`；实现同步（INIT/DRAINING → LV_OK，DRAINED/FENCED → E_DRAINING，COMMITTED 起 → E_DESTROYED；E_DESTROYED = 实例已终止（写权永久终止，不表示内存已释放） |
| F3 | `lv_ho_safe_point` 注释 vs §8.5 / A.6 #4 | 注释与规格都要求「在途归零 **且 无待写缓冲 且 无后台任务**」，但原接口只有在途与待写缓冲两个载体，**无任何后台任务记账入口** | **真缺口**（两条路都不可接受：判 LEGAL = 延迟写陷阱；判 UNDECIDABLE = fence 永不可达） | 已上报；裁定 **D-013**：新增 `lv_ho_note_background` 并给出「是否可能写状态」的边界口径；实现三条全判 |
| F4 | `lv_ho_serving` 注释 | 注释「不变式：恒为 0 或 1，永不为 2」弱于 §14.3 I-D「任一时刻**恰有一个**实例服务同一槽位」（0 是 I-D 的违反） | 注释弱于不变量 | 实现按 I-D：合法对象恒为 1（0 仅 NULL 对象）；且**不夹逼**，内部损坏时如实返回 2 以便攻击面可见。已裁定（F4）：注释弱于不变量 —— 协调者已改头为「合法对象恰好为 1；损坏时如实返回、不夹逼；0/2 都是 I-D 违反的证据，调用方应报警而非修正」。实现行为不变。 |
| F5 | `lv_ho_begin` 注释 | 注释「slot 是槽位名（同一槽位只能有一个服务者）」，但接口无槽位登记表/注册表参数，无法强制跨对象唯一性 | 声明了本层无法强制的约束（同 G9 类） | 实现只在单对象内保证 I-D；已裁定（F5）：本层只能保证对象内部；跨对象唯一性已写入 `begin` 注释为调用方义务，登记 **G31**，由 B8 经槽位表强制（见破坏情况①）。 |
| F6 | `lv_ho_note_pending_write` 原注释 | 未说明 n 是绝对值还是增量，且接口没有递减/消费入口 → 若按增量则「无待写缓冲」不可达 | 接口欠定义 | D-013 已把头改为「绝对值，不是增量」；实现按绝对值 |
| F7 | `lv_ho_class` 观测 | 接口有 class 入参与名称表，但没有 `lv_ho_class_of` 查询；值存入后外部不可见 | 只写不读的公共字段风险 | 本层保存；已裁定（F7）：补公共 getter —— `lv_ho_class_of` 已进 `handover.h` 观测面；实现从内部诊断面移入观测面，单测改用公共头。 |
| F8 | S8.4 `stateless`「直接切换，不排空」 | 接口阶段机要求 fence 前 safe_point==LEGAL，而 INIT 判 UNDECIDABLE → stateless 也必须先 drain | 接口形状与 §8.4 的差异；语义上无等待（drain 立即 DRAINED），不违反「不排空」的实质，但调用序列多一步 | 已裁定（F8）：保持现状 —— stateless 仍走 drain → drained → fence 同一转移点（drain 不等待，三条记账恒 0）；为 stateless 开 fence 直通会产生第二个转移点，I-D 的论证随之崩掉。注释已改。 |
| F9 | §8.4 `r0–r2` 中断级别 | 规格仅在该表表头出现，无定义 | 规格缺口 | 未实现（未完成②） |
| F10 | `E_CONSTRAINT_CHANGED` 改排 B5 | 登记表计划批次为 B5，但 B5 两个接口均无约束集变更载体 | 批次排期与实际载体不符 | 本包无发射点；请协调者改排并更新登记表 |
| F11 | v-b5 F1：`abort` 对闭集外相位缺 default | 接口注释承诺「内部状态损坏 -> E_INTERNAL」，实现未覆盖 abort，且静默改写损坏证据 | 真缺陷（把失败报成成功 + 抹掉证据） | 已修：统一前置约定 `ho_internals_ok` 覆盖 10 修改入口；头文件已写入该约定；白盒回归 + 负例 + 变异 M12/M13 |

### 缺口登记（协调者已登记为 G31–G34）

| 编号（建议） | 位置 | 缺口 | 本实现处置 |
|---|---|---|---|
| **G31**（原 G-B5a-1） | S8.1 / handover.h `slot` | 槽位名语法、长度上界、跨对象唯一性均未定义（跨对象唯一性并入本条） | 只拒绝空串与 ≥64；不发明字符集；唯一性归调用方义务，B8 经槽位表强制 |
| **G32**（原 G-B5a-2） | S8.4 | 中断级别 r0–r2 无语义定义 | 未实现 |
| **G33**（原 G-B5a-3） | S8.5 / D-014 | 「旧实例声明排空完成」这个事件没有接口入口；D-014 只给条件 | 实现按「三条记账全零即自动进入 DRAINED」，四个触发点见 D-5a-1；若审计需要显式声明时刻，需补接口 |
| **G34**（原 G-B5a-4） | S8.3 / S8.9 | `handover_class` 对应的运行时动作（序列化传递 / 重新初始化）无接口入口 | 只记录策略值；交接状态传递不在本层 |

---

## 2. 阶段机与关键设计决策

~~~text
INIT --drain--> DRAINING --三条记账全为 0--> DRAINED --fence--> FENCED --commit--> COMMITTED
  \               \                            \                 \
   \--abort--> ABORTED <-----------------------\------------------/
~~~

| 决策 | 内容 | 可检查理由 |
|---|---|---|
| P1 | DRAINING → DRAINED 的进入条件 = 在途、待写缓冲、后台任务三条全为 0；触发点 = drain / leave / note_pending_write / note_background 四个能改变计数的入口 | 每次转移都由显式记账归零触发，不是时间猜测；单测 `test_drained_transition_triggers` 逐个触发点覆盖，组合用例要求「最后一条归零才 DRAINED」 |
| P2 | I-D 用两个显式服务者标志承载，禁用单值字段 | 单值字段会让「serving 变 2」结构上不可能，I-D 成为恒真空断言；两标志可被 M11 变异攻击 |
| P3 | fence 是唯一向前转移点；abort 是 fence 的逆 | 任何「谁在服务」的前向变化只发生在 fence 函数体内；abort 的切回是 §8.9 E 步的逆，不是转移点 |
| P4 | I-E 快照只覆盖「任务归属状态」，abort 用逆记录恢复、用快照验证，绝不回写快照 | 回写会让比对恒真（B3-b 教训）；单测捕获 begin 字节后逐字节比对，abort 内部的验证是第二道防线 |
| P5 | 记账量（inflight/pending/background）不参与 I-E 快照、abort 不清空 | 它们是真实工作的计数；清空 = 记账谎报 + leave 失配；单测 `test_abort_ie_keeps_inflight / test_abort_ie_draining_drained` 钉住 |
| P6 | 安全移交点三条各有载体，任一非零 → PROBLEM（不降格） | §8.5 的「延迟写入陷阱」直接防线；三个负例各攻击一条 |
| P7 | 热路径零分配（唯一分配在 begin） | `nm -u` 无 malloc 族；单测每步断言 `lv_arena_used` 不变；负例 `neg_handover_hot_path_alloc` |
| P8 | 能确定时必须确定：DRAINING 下任一条非零 → PROBLEM；只有相位不对才 UNDECIDABLE | 三态纪律；PROBLEM 不被「部分未知」藏起来 |

---

## 3. 变异测试（13 组；全部「单测红 + 目标负例 exit 0 + 对照负例 exit 1」）

变异体由 `src/meta/handover.c` 字面替换生成到 `%TEMP%/ho_mut/`，**仓库文件未改动**。基线：单测 exit 0、目标负例 exit 1、对照负例 exit 1。

| # | 删除/破坏的检查 | 单测 | 目标负例（期望 exit 0） | 对照负例（期望 exit 1） |
|---:|---|---|---|---|
| M1 | safe_point 的待写缓冲检查 | 6 failures | `neg_handover_pending_write` exit 0 | `neg_handover_destroy_before_commit` exit 1 |
| M2 | safe_point 的后台任务检查 | 红 | `neg_handover_background_task` exit 0 | `neg_handover_old_write` exit 1 |
| M3 | fence 的 safe_point==LEGAL 门 | 15 failures | `neg_handover_inflight_safe` exit 0 | `neg_handover_abort_clear` exit 1 |
| M4 | I-F：提交前 destroy_old 的相位门 | 6 failures | `neg_handover_destroy_before_commit` exit 0 | `neg_handover_pending_write` exit 1 |
| M5 | I-G：DRAINED/FENCED 的 E_DRAINING | 3 failures | `neg_handover_old_write` exit 0 | `neg_handover_destroy_before_commit` exit 1 |
| M6 | I-E：abort 不执行逆（只清逆记录） | 红 | `neg_handover_abort_restore` exit 0 | `neg_handover_abort_clear` exit 1 |
| M7 | I-E：abort 清空服务者（「清空」反模式） | 45 failures | `neg_handover_abort_clear` exit 0 | `neg_handover_pending_write` exit 1 |
| M8 | DRAINING → DRAINED 自动推进 | 66 failures | `neg_handover_old_write` exit 0 | `neg_handover_abort_clear` exit 1 |
| M9 | enter(new) 的 fence 前相位门 | 12 failures | `neg_handover_new_before_fence` exit 0 | `neg_handover_old_write` exit 1 |
| M10 | I-E：begin 快照不覆盖状态（零填充） | 25 failures | `neg_handover_abort_restore` exit 0 | `neg_handover_pending_write` exit 1 |
| M11 | I-D：fence 只取不放（serving 变 2） | 红 | `neg_handover_serving_two` exit 0 | `neg_handover_pending_write` exit 1 |
| M12 | v-b5 F1：删除 abort 的闭集自检（原缺陷形态） | 白盒 43 failures | `neg_handover_phase_closed_set` exit 0 | `neg_handover_pending_write` exit 1 |
| M13 | 删除 fence 的闭集自检 | 白盒红 | `neg_handover_phase_closed_set` exit 0 | `neg_handover_pending_write` exit 1 |

**13/13 DETECTED，0 MISSED。** 三组变异（M3/M5/M7 等）另配「DRAINING 中在途任务可写」的反方向判据（`neg_handover_old_write`），防止把 D-014 修正过头。

---

## 4. 错误码发射点变更（请协调者登记到 audit/error-code-registry.md）

| 码 | 值 | 本包新增发射点 | 登记表建议状态 |
|---|---:|---|---|
| `E_DRAINING` | 31 | `lv_ho_old_write`（DRAINED / FENCED / COMMITTED 且旧实例未销毁）；`lv_ho_note_pending_write / lv_ho_note_background`（DRAINED / FENCED / COMMITTED 且未销毁） | 「未发射（已排期 B5）」→ **已发射** |
| `E_DESTROYED` | 32 | `lv_ho_old_write / lv_ho_note_pending_write / lv_ho_note_background`（COMMITTED 且 `old_alive==0`）；`lv_ho_destroy_old` 二次调用 | 已发射（新增发射点） |
| `E_ARENA_FULL` | 51 | `lv_ho_begin`（arena 不足以放下对象） | 已发射（新增发射点） |
| `E_NOT_READY` | 30 | 阶段不符 / 非法 `who` / ABORTED 中的记账 / 非法相位操作 | 已发射（新增发射点） |
| `E_INTERNAL` | 255 | NULL 入参 / 非法 class / 槽位名非法 / 内部状态损坏 / I-E 快照校验失败 | 已发射（新增发射点） |
| `E_CONSTRAINT_CHANGED` | 22 | **无**（B5 两个接口均无变更事件载体，见 F10） | 已裁定改排 **B7**（协调者已登记） |

---

## 5. 复测记录

| 项 | 结果 |
|---|---|
| 最终命令 | `mingw32-make clean test` **exit 0**（2026-12-09 04:53，`[all tests passed]`；v-b5 同步其 fuzz oracle 与 3 个白盒镜像后重跑） |
| 单测 | `test_handover: 1014 checks, 0 failures`；白盒 `test_handover_corrupt: 348 checks, 0 failures` |
| 负例 | 12 个 `neg_handover_*` 全部 `OK: failed as expected` |
| 零分配 | `nm -u build/meta/handover.o` = `U lv_arena_alloc / U strcmp / U strlen` |
| 变异 | 13/13 DETECTED（单测红 + 目标负例 exit 0 + 对照负例 exit 1） |
| 独立对抗（v-b5） | 闭集外相位全入口一致拒绝且字节不变（F1 回归钉）、2500×~48 步随机交错无 I-D/I-E/I-F/I-G 反例、serving 不夹逼契约、快照篡改检测 —— 全 PASS |
| 头文件缺陷防复发 | `test_headers.c` 已由协调者加入（本包实现时发现硬缺陷驱动） |

---

## 6. 裁定记录（追加）

| 项 | 裁定 | 落地 |
|---|---|---|
| **F4** | serving 注释弱于 I-D | 头已改：合法对象恰好为 1；损坏时如实返回、不夹逼；0/2 都是违反证据，调用方应报警不修正 |
| **F5** | 跨对象槽位唯一性无载体 | 登记 **G31**（并入原 G-B5a-1）；`begin` 注释写明调用方义务；B8 经槽位表强制 |
| **F7** | class 无公共 getter | 补 `lv_ho_class_of` 进 handover.h 观测面；实现移入观测段，单测改用公共头 |
| **F8** | stateless 与阶段机差一次 drain | 保持现状：stateless 仍走同一转移点（drain 不等待）；注释已改 |
| **E_DRAINING(31)** | 已登记为已发射 | audit/error-code-registry.md（协调者） |
| **E_CONSTRAINT_CHANGED(22)** | 改排 B7 | audit/error-code-registry.md（协调者） |
| **G-B5a-1..4** | 登记为 **G31–G34** | audit/spec-gaps.md（协调者） |
| **破坏情况③** | 采纳为条目债，处置位置 = B7 | 崩溃恢复收尾策略 |
| **终检（F4–F8）** | 头文件更新后 `mingw32-make clean test` **exit 0**（04:01） | 1011 checks / 11 负例 / nm 无 malloc 族 |
| **终检（v-b5 F1 后）** | `mingw32-make clean test` **exit 0**（04:53） | test_handover 1014 / test_handover_corrupt 348 / 12 负例 OK / 13 变异 DETECTED / nm 无 malloc 族 / `[all tests passed]` |
| **v-b5 F1** | abort 的 switch 缺 default：闭集外 phase 被静默改写成 ABORTED 并返回 LV_OK | 统一前置约定 `ho_internals_ok`（5 类闭集字段 × 10 修改入口）；白盒回归 348 checks；负例 `neg_handover_phase_closed_set`；变异 M12/M13 双检出 |
| **② 只写字段** | `arena` / `new_alive` 只写不读（同 B1 `retired` 问题） | 删除；`slot` 加内部读点 `lv_ho_slot_name`；全字段扫描无剩余 |
| **③ / A 裁定** | COMMITTED 起 old_write 语义冲突 | 裁定 A：`E_DESTROYED` = **实例已终止（写权永久终止，不表示内存已释放）**，与 registry 终止态一致；实现/单测/头注释同步；v-b5 更新其 fuzz oracle 与白盒镜像（协调者转派） |
| **A 的理由** | B（未销毁 -> E_DRAINING）会让调用方以为「等在途归零后还能写」 | 错误码的价值 = 告诉调用方该不该重试；B 诱导重试，A 不会 |
