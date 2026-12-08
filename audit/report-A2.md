# report-A2：跨进程句柄表与代际级联（包 A2 · 规格 §7.3 [融合-5] / §14.2 I2）

## package

`A2`

## 论域版本

`DOMAIN-1`（`audit/domain-registry.md`；绑定规格 `LV-MPS-ENG-SPEC-001@v1.2`）

## 可写文件

- `src/kernel/handle.c` —— 新增。实现 `src/lv_mps.h:83-90` 已声明的 5 个函数（create/insert/get/remove/bump_epoch），不新增公共类型、不改公共头。
- `tests/unit/test_handle.c` —— 新增。单元测试，6159 checks / 0 failures。
- `tests/negative/neg_handle_aba.c` —— 新增。必须失败样例（容量上限 + ABA 前置检查）。
- `audit/report-A2.md` —— 本报告。
- 生成物（`build/` 已被 `.gitignore` 忽略，非交付物；可按「命令」节复现）：`build/kernel/handle.o`、`build/liblvmps.a`、`build/test_handle.exe`、`build/neg_handle_aba.exe`、`build/adv_handle_*.exe`。变异实验文件在仓库外 `%TEMP%\a2-mut\`（`handle_m1.c`/`handle_m2.c` 及临时可执行），未写入项目 `src/`、`build/`。

## 命令

按实际执行顺序（PowerShell；逐字；`#` 后为实测退出码与关键输出）。本机 PATH 无 `make` 可执行文件，使用 MSYS2 的 GNU Make 4.4.1（`mingw32-make`），Makefile 目标与 `make` 相同，本包未修改 Makefile。

```powershell
# 1 构建锁状态（协调者加锁后）
mingw32-make lock-check
# exit 0；[lock] held by another process（并发等待中的正常读数，非错误）

# 2 全量清理 + 构建 + 三阶段测试（unit / negative / adversarial 在同一把锁内）
mingw32-make clean
# exit 0
mingw32-make test
# exit 0；[all tests passed]

# 3 收尾锁状态
mingw32-make lock-check
# exit 0；[lock] free

# 4 判别力证据：变异体实验（构建锁之外的独立临时目录；只写 %TEMP%，不触碰项目 build/、不参与 make 目标）
$T = "$env:TEMP\a2-mut"    # 实际：C:\Users\xingg\AppData\Local\Temp\a2-mut
$common = @('-std=c17','-O2','-g','-Wall','-Wextra','-Werror','-Wswitch-enum','-Wno-unused-parameter','-D_POSIX_C_SOURCE=200809L','-I','src')
& cc @common src/kernel/arena.c src/kernel/errors.c "$T\handle_m1.c" tests/adversarial/adv_handle_capacity.c -o "$T\m1-advcap.exe"
& "$T\m1-advcap.exe"     # exit 1；ADV FAIL: 主张 5 找到 6 处反例
& cc @common src/kernel/arena.c "$T\handle_m1.c" tests/negative/neg_handle_aba.c -o "$T\m1-neg.exe"
& "$T\m1-neg.exe"        # exit 0；VIOLATION ACCEPTED: 容量 1048575 用尽后 insert 返回 LV_OK，resource_id=1
& cc @common src/kernel/arena.c "$T\handle_m1.c" tests/unit/test_handle.c -o "$T\m1-unit.exe"
& "$T\m1-unit.exe"       # exit 1；test_handle: 3/6159 checks FAILED
& cc @common src/kernel/arena.c "$T\handle_m2.c" tests/unit/test_handle.c -o "$T\m2-unit.exe"
& "$T\m2-unit.exe"       # exit 1；test_handle: 1007/6159 checks FAILED
& cc @common src/kernel/arena.c "$T\handle_m2.c" tests/adversarial/adv_handle_stale_reuse.c -o "$T\m2-advstale.exe"
& "$T\m2-advstale.exe"   # exit 1；ADV FAIL: 主张 3 找到 8 处反例（20 万次复用中 20 万次旧句柄仍有效）
```

（`$common` 展开后即 `-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -I <项目>/src`；M1 = 把 `lv_ht_insert` 的 `E_ARENA_FULL` 拒绝分支替换为静默复用 slot 0，M2 = 删除 `remove` 中的 `s->gen += 1u;`。两者均只由 `src/kernel/handle.c` 机械替换生成，未改 `src/`。）

## 退出码

`0`

（最后一条命令 `mingw32-make lock-check` 退出 0；验收关键命令 `mingw32-make clean` / `mingw32-make test` 均退出 0。第 4 节变异实验的 exit 1/0 是**设计预期的判别力证据**，见「违规样例」，不作为验收退出码。）

## 产物证据

```
[lock] free                                        (mingw32-make lock-check，test 之后)
[unit] tests/unit/test_handle.c -> test_handle: 6159 checks passed
[negative] tests/negative/neg_handle_aba.c -> OK: failed as expected
[adversarial] adv_handle_capacity.c    -> ADV PASS: 主张 5（0xFFFFF 上限显式拒绝、不静默截断）未找到反例
[adversarial] adv_handle_epoch.c       -> ADV PASS: 主张 4（bump_epoch 后全部旧句柄失效）未找到反例
[adversarial] adv_handle_stale_reuse.c -> ADV PASS: 主张 3（同 slot 复用 + 旧句柄 E_STALE）未找到反例
[all tests passed]                                 (mingw32-make test，exit 0)
build/liblvmps.a 23724 B 2026-12-08T23:20:13+08:00；build/kernel/handle.o 8519 B 2026-12-08T23:20:12+08:00
build/test_handle.exe 343227 B 23:21:52；build/neg_handle_aba.exe 289371 B 23:21:56
build/adv_handle_capacity.exe 308339 B 23:22:00；adv_handle_stale_reuse.exe 309260 B 23:22:03；adv_handle_epoch.exe 306217 B 23:22:02
源文件：handle.c 8455 B 23:07:03；test_handle.c 15884 B 23:08:36；neg_handle_aba.c 5088 B 23:08:51
```

## 不变量覆盖

- **I2（任何句柄失效 -> 返回 E_STALE_HANDLE，绝不崩溃）**：`lv_ht_get`/`lv_ht_remove` 共用唯一校验点 `lv_ht_lookup` 的三重校验（存在 且 pool_epoch 匹配 且 gen 匹配），任一不符返回 `E_STALE_HANDLE`；空指针、全零句柄、越界 resource_id（含 64 位超大值，先做 64 位无符号判界再转 32 位索引，**绝不隐式截断**）、从未插入的槽位一律只返回错误码。载体形态：`src/kernel/handle.c` 的 `lv_ht_lookup`；判法：单测 `test_get_stale_three_checks`/`test_null_and_corrupt_robustness`，A5 对抗用例主张 3（stale/伪造/越界）与主张 4（bump_epoch）均未找到反例。
- **代际级联（§14.2 I2 扩展 / §7.3）**：按协调者裁决 **B1 只做平表，显式派生推迟 B4**。平表上已落地级联的两条机械前提：`remove` 使槽位 gen 递增、`bump_epoch` 使全表句柄失效。因此当派生句柄与父句柄共享 `(resource_id, gen)`（只收窄 type）时，父句柄代际递增后派生句柄的 gen 检查自然失败——正是 §7.3「无需新增数据结构」的字面落地。判法：单测 `test_cascade_derived`（父 remove / 池 bump 后父与派生均 stale）。
- **防 ABA（§7.3 gen 语义；B1 范围）**：同一槽位复用时旧句柄必然 stale，且**旧句柄的 remove 绝不误删复用该槽位的新资源**；gen 为 32 位，耗尽时槽位永久退役以防回绕。判法：单测 `test_gen_increment_and_aba`/`test_many_cycles`（1000 轮 gen 严格 +1），A5 主张 3 的 20 万次 remove/insert 复用循环未找到反例。
- **容量上限（D03 §4.2 LZ2_OBJ_MAX_CAP=0xFFFFF，20 位索引；OBJ-CAP-CEILING / R264 反例）**：容量内用尽 `insert` 返回 `E_ARENA_FULL`；`create` 显式拒绝 capacity==0 或 >0xFFFFF（NULL，拒绝而非静默截断）。判法：单测 `test_capacity_full_and_reclaim`/`test_max_capacity_boundary`，负例 `neg_handle_aba.c`，A5 主张 5 未找到反例。

## 违规样例

- **文件**：`tests/negative/neg_handle_aba.c`。**行为**：先把 `capacity=0xFFFFF`（20 位索引上限）的槽位全部用尽（每步断言 insert 成功且 resource_id 1-based 不重复），**再 insert 一次并断言成功**——即「容量上限用尽后继续 insert / 静默截断索引」这一规格点名反例。正确实现返回 `E_ARENA_FULL(51)` → 断言失败 → 程序退出 1 → `mingw32-make test` 打印 `OK: failed as expected`。程序前段另含 ABA 前置断言（旧句柄 stale、旧句柄不得 remove 掉复用槽位的新资源），保证 ABA 回归时本样例同样以非零退出暴露。刻意不用 `assert`（NDEBUG 下会失效），显式分支保证任何编译模式都如实失败。
- **判别力证据（变异测试）**：在仓库外 `%TEMP%\a2-mut` 用机械替换生成两个变异体（未改 `src/`）：
  - M1「静默截断」：把 `lv_ht_insert` 的 `return E_ARENA_FULL;` 替换为复用 slot 0。结果：`neg_handle_aba` **exit 0** 并打印 `VIOLATION ACCEPTED: 容量 1048575 用尽后 insert 返回 LV_OK，resource_id=1` → `make negative` 会判 `FAIL: unexpectedly passed`；同变异体下单测 `3/6159 failures`、A5 `adv_handle_capacity` 找到 6 处反例。故该阴性样例是**有判别力的检查**，不是恒真断言。
  - M2「remove 不递增 gen」：删除 `s->gen += 1u;`。结果：单测 `1007/6159 failures`；A5 `adv_handle_stale_reuse` 输出 `20 万次复用中有 200000 次旧句柄仍有效`（8 处反例）→ 单测与对抗用例均能杀死 ABA 缺陷。
- **证伪侧（k-verify，非本包文件）**：`tests/adversarial/adv_handle_stale_reuse.c`（主张 3）、`adv_handle_epoch.c`（主张 4）、`adv_handle_capacity.c`（主张 5）均 `ADV PASS ... 未找到反例`（exit 0）。

## 未完成

1. **显式父→子派生句柄与代际级联：按协调者裁决推迟 B4。** B1 冻结接口 `lv_ht_insert(ht, type, out)` 无 parent 参数，平表无法表达「父句柄 → 派生句柄」的显式入边；本包只实现平表及其代际失效前提（共享 `(resource_id, gen)` 时派生句柄自然级联）。B4 若需显式派生，建议在 `src/lv_mps.h` 增加 `lv_ht_insert_derived(parent, ...)`（或 handle 增父槽位/父代际字段）；属公共头变更，由协调者裁决——本报告只提议，未改头文件。
2. **UBSan/ASan 未执行**：本机 mingw-w64 工具链缺 `libubsan`/`libasan`（`cc -fsanitize=...` 链接报 `cannot find -lubsan/-lasan`）。替代证据：同一测试以 gcc `-O0`/`-O2` 与 clang `-O2` 编译均零警告且全绿（clang 交叉验证一次：6159 checks passed）。
3. **未在 Linux 复跑**：规格 §1.2 目标平台为 Linux，本机为 Windows + MSYS2 mingw-w64；实现为纯 C17 + arena，无平台分支、无 POSIX 调用，但跨平台复跑属未验证项。
4. **并发/多线程未验证**：本实现无锁、非线程安全，按「单次调用作用域串行」假设；线程模型是 `collab-ledger` 的待 Owner 裁决项 ③。
5. **变异实验在构建锁之外执行**：M1/M2 用一次性 `cc` 直连于仓库外 `%TEMP%\a2-mut`（只写临时目录，不触碰项目 `build/`、不参与 `make test`）；按协调者指示，此后统一以 `mingw32-make test`（带锁）为准，不再手工链接。

## 降级说明

1. **派生句柄裁决的理解**：协调者裁决「B1 只做平表，代际级联推迟 B4」。本包依此实现——`remove` 递增 gen、`bump_epoch` 全表失效是 B4 级联所需的两条机械前提；显式派生 API 未做（见「未完成」1）。若 B4 的派生语义不是「共享 `(resource_id, gen)`」，平表前提仍成立，但级联需在 B4 补父子链接。
2. **32 位 gen 耗尽（UINT32_MAX）**：槽位永久退役，`remove` 在该次不再递增（若递增会回绕到 0，使 2^32 代前旧句柄复活，直接违反防 ABA）。这是派单要求「remove 后 gen 必须递增」的唯一例外，实际不可达（需同一槽位 2^32 次复用）；A5 主张 3 的静态分析注释已记录该分支。
3. **`bump_epoch(new_epoch == 当前值)` 返回 `E_INTERNAL(255)` 且不改变状态**：同值无法使任何旧句柄失效；显式拒绝，而不是「假装已作废」制造假象。A5 `adv_handle_epoch` 已按「成功则必须使旧句柄全部失效；拒绝则不改变状态」接受该语义（输出 NOTE）。
4. **`bump_epoch` 清空在表资源**（按 §7.4 池重启语义：非元资源全部消失、重新申请）：逐槽递增 gen 并归还空闲链；即使调用方把 epoch 数值回退到旧值，旧句柄也因 gen 变化不会复活（A5 主张 4 已覆盖 epoch 回退与同值重复 bump 的情形）。
5. **`lv_ht_create` 的 capacity 语义**：`capacity==0` 或 `>0xFFFFF` 返回 NULL（接口无错误码回传，NULL 是显式拒绝；不做静默截断）；arena 放不下槽位数组时同样返回 NULL。容量内用尽则 `lv_ht_insert` 返回 `E_ARENA_FULL`。
6. **初始 `pool_epoch = 1`**：0 保留给「未初始化/伪造」句柄；`bump_epoch` 允许换到任意不同值（含较小的历史值），正确性由 gen 第二道闸保证。
7. **`get` 只做派单规定的三重校验，不校验 `h->type`；`insert` 的 type 原样保存、不校验闭集六值**：type 是类型标签，`get` 的 `type_out` 以表内记录为准；类型语义（`lv_kind` 闭集）归 owner/registry 层。此选择同时使「派生句柄收窄 type」的级联语义成立（若 get 校验 type，收窄型派生句柄永远无法通过）。
8. **构建命令用 `mingw32-make`**：本机 PATH 无 `make` 可执行文件；`mingw32-make` 为 GNU Make 4.4.1，Makefile 目标/行为一致，本包未修改 Makefile。
9. **`src/lv_mps.h` 未改**：需要改公共头的事项（显式派生 API）只在「未完成」1 提议，未直接修改；`Makefile`、`src/lv_mps.h` 均保持协调者单一写入。

---

# 第二轮追加：跨池 epoch 缺陷修复（协调者裁决任务；本轮追加，不重写第一轮）

> 本轮结论取代第一轮「降级说明 6：初始 `pool_epoch = 1`」中关于 epoch 不可指定/不可区分池的部分；
> 其余第一轮内容与证据仍然有效。接口扩展（`lv_ht_create_epoch` / `lv_ht_epoch`）由协调者写入
> `src/lv_mps.h`（协调者写区），本包未改公共头。

## package（本轮）

`A2`（追加轮次；第一轮 package 字段不变）

## 论域版本（本轮）

`DOMAIN-1`（`audit/domain-registry.md`；规格 `LV-MPS-ENG-SPEC-001@v1.2`）

## 可写文件（本轮实际改动）

- `src/kernel/handle.c` —— 修改：新增 `lv_ht_create_epoch(a, capacity, pool_epoch)` 与 `lv_ht_epoch(ht)`；`lv_ht_create` 保留为 `lv_ht_create_epoch(..., 默认 1)` 的兼容形式；`insert` 用**本表** epoch 盖戳句柄；`get`/`remove` 的三重校验包含 epoch（任一不符 `E_STALE_HANDLE`）；`retired` 从「只写字段」改为在**校验路径上读取**（内部 lookup 结果区分 退役/从未分配/池代际不符/资源代际不符/越界/空入参，对外一律 `E_STALE_HANDLE`），并在 `insert` 复用空闲槽时增加退役不变式守卫（退役槽误入空闲链 → `E_INTERNAL`）。
- `tests/unit/test_handle.c` —— 修改：新增 `test_epoch_create_and_query` / `test_cross_table_isolation` / `test_same_epoch_views`；总检查 6159 → **6213**。
- `tests/negative/neg_handle_epoch_collision.c` —— 新增：跨池 epoch 碰撞**必失败**样例（正确实现拒绝 → 断言失败 → 非零退出）。
- `audit/report-A2.md` —— 本追加节。
- 生成物（`build/` 已 gitignore，非交付物）：`build/kernel/handle.o`、`build/liblvmps.a`、`build/test_handle.exe`、`build/neg_handle_epoch_collision.exe`、`build/adv_handle_epoch_isolation.exe` 等。变异实验文件在仓库外 `%TEMP%\a2-mut2\`（`handle_m3.c` / `handle_m4.c` 及临时可执行），未写入项目 `src/`、`build/`。

## 命令（本轮，逐字，按实际执行顺序）

```powershell
# 1 单独重建库（-Werror 下确认新接口编译干净）
mingw32-make
# exit 0；[ok] build/liblvmps.a

# 2 单测 + 负例（含新增 neg_handle_epoch_collision）
mingw32-make unit negative
# exit 0；[unit] test_handle: 6213 checks passed；[negative] neg_handle_epoch_collision.c -> OK: failed as expected

# 3 A5 对抗用例（含第 2 轮跨表 epoch 隔离）
mingw32-make adversarial
# exit 0；A2 相关四条 ADV PASS（主张 3/4/5 + 跨表 epoch 隔离）

# 4 协调者要求的全量验收：clean + test（同一把构建锁）
mingw32-make clean
# exit 0
mingw32-make test
# exit 0；[all tests passed]

# 5 锁状态收尾
mingw32-make lock-check
# exit 0；[lock] free

# 6 判别力证据：变异体实验（仓库外 %TEMP%a2-mut2，独立目录，不写项目 build/、不参与 make 目标）
$T = "$env:TEMP\a2-mut2"    # 实际：C:\Users\xingg\AppData\Local\Temp\a2-mut2
$common = @('-std=c17','-O2','-g','-Wall','-Wextra','-Werror','-Wswitch-enum','-Wno-unused-parameter','-D_POSIX_C_SOURCE=200809L','-I','src')
& cc @common src/kernel/arena.c "$T\handle_m3.c" tests/unit/test_handle.c -o "$T\m3-unit.exe"
& "$T\m3-unit.exe"      # exit 1；test_handle: 10/6213 checks FAILED
& cc @common src/kernel/arena.c "$T\handle_m3.c" tests/negative/neg_handle_epoch_collision.c -o "$T\m3-neg.exe"
& "$T\m3-neg.exe"       # exit 0；VIOLATION ACCEPTED: 跨池 epoch 碰撞被接受（t1 rid=1 gen=1 epoch=1 在 t2 返回 LV_OK）……
& cc @common src/kernel/arena.c "$T\handle_m4.c" tests/unit/test_handle.c -o "$T\m4-unit.exe"
& "$T\m4-unit.exe"      # exit 1；test_handle: 12/6213 checks FAILED
```

（M3 = 删除 `lv_ht_lookup` 中 epoch 不匹配分支；M4 = `lv_ht_create_epoch` 忽略入参、硬编码默认 epoch 1。二者均由当前 `src/kernel/handle.c` 机械替换生成，未改 `src/`。）

## 退出码（本轮）

`0`

（最后一条命令 `mingw32-make lock-check` 退出 0；协调者要求的 `mingw32-make clean` / `mingw32-make test` 均退出 0。变异实验的 exit 1/0 是**设计预期的判别力证据**，见「违规样例（本轮）」。）

## 产物证据（本轮）

```
[unit] tests/unit/test_handle.c -> test_handle: 6213 checks passed
[negative] tests/negative/neg_handle_epoch_collision.c -> OK: failed as expected
[adversarial] adv_handle_epoch_isolation.c -> ADV PASS: 跨表 epoch 隔离（含 0/UINT64_MAX/高位值/同值与 bump 隔离）未找到反例
[adversarial] adv_handle_capacity/epoch/stale_reuse -> ADV PASS（主张 3/4/5 未找到反例）
[all tests passed]                       (mingw32-make test，exit 0)
[lock] free                              (mingw32-make lock-check)
build/liblvmps.a 27384 B 2026-12-08T23:51:18+08:00；build/kernel/handle.o 11840 B 23:51:18
build/test_handle.exe 365149 B 23:51:20；build/neg_handle_epoch_collision.exe 291551 B 23:51:27；build/adv_handle_epoch_isolation.exe 318583 B 23:51:35
源文件：handle.c 12594 B 23:44:54；test_handle.c 21158 B 23:45:52；neg_handle_epoch_collision.c 4426 B 23:46:37
```

## 不变量覆盖（本轮增量）

- **I2 强化（epoch 校验落地）**：`pool_epoch` 不再被硬编码，`get`/`remove` 必须同时匹配 rid + gen + epoch；跨池句柄与池重启后的旧句柄不再因常量 epoch 被误接受。载体形态：`lv_handletab.pool_epoch` + `lv_handle.pool_epoch` + `lv_ht_lookup` 的 `LV_HT_LOOKUP_STALE_EPOCH` 分支。判法：单测 `test_epoch_create_and_query`/`test_cross_table_isolation`，负例 `neg_handle_epoch_collision`，A5 `adv_handle_epoch_isolation`（覆盖 epoch=0 / UINT64_MAX / 高位值防 32 位截断 / epoch 回退 / 同值 bump）未找到反例。
- **跨池隔离（协调者新增契约）**：不同 epoch 两表互不接受、互不误删对方资源；`bump_epoch` 只影响本表。判法：单测 `test_cross_table_isolation`（两表 rid/gen 相同、仅 epoch 不同；跨表 get/remove 均 stale；t1 bump 后 t2 不受影响）；A5 对抗用例已证伪通过。
- **同 epoch 两表（设计问题）**：按「同一池的两个视图」语义**接受**；视图漂移时由「存在 + gen」校验拒绝。判法：单测 `test_same_epoch_views`（同步视图接受、空视图 stale、移除后 gen 拒绝、单视图 bump 不影响另一视图）。残余风险与调用方约束见「降级说明（本轮）」10。
- **`retired` 字段（裁决 A：用而非删）**：`lv_ht_lookup` 在槽位非 live 时读取 `retired`，区分 `STALE_RETIRED`（永久退役，永不复活）与 `STALE_ABSENT`（从未分配/当前空闲）；`insert` 复用空闲槽时守卫「退役槽不得出现在空闲链」。两者对外均 `E_STALE_HANDLE`。

## 违规样例（本轮）

- **文件**：`tests/negative/neg_handle_epoch_collision.c`。**行为**：用 `lv_ht_create_epoch` 建两张 epoch 不同（1 与 2）的表，各自插入 rid/gen 完全相同的句柄（跨池碰撞最小例），然后“断言”：① t2 接受 t1 的句柄；② t1 `bump_epoch` 后其旧句柄在 t2 仍被接受。正确实现 `E_STALE_HANDLE` → 违规断言失败 → 程序非零退出 → `make negative` 判 `OK: failed as expected`。前置断言（`lv_ht_epoch` 与 create 入参一致、insert 用本表 epoch 盖戳、两表 rid/gen 相同、自表 get 成功）保证样例只在正确布局下才进入违规断言。
- **判别力证据（变异测试）**：
  - **M3「删除 epoch 校验」**：`neg_handle_epoch_collision` **exit 0** 并打印 `VIOLATION ACCEPTED: 跨池 epoch 碰撞被接受（t1 rid=1 gen=1 epoch=1 在 t2 返回 LV_OK），且 bump 后仍被接受` → `make negative` 会判 `FAIL: unexpectedly passed`；同变异体单测 `10/6213 failures`。故该负例对「epoch 校验缺失」有判别力，不是恒真断言。
  - **M4「create_epoch 忽略入参硬编码 1」**：单测 `12/6213 failures`（`test_epoch_create_and_query` / `test_cross_table_isolation` / `test_same_epoch_views` 捕获）；该负例在前置断言处即非零退出（说明它针对「校验缺失」而非「盖戳错误」，两类缺陷分别由负例/单测覆盖）。
- **证伪侧（k-verify，非本包文件）**：`tests/adversarial/adv_handle_epoch_isolation.c` → `ADV PASS: 跨表 epoch 隔离（含 0/UINT64_MAX/高位值/同值与 bump 隔离）未找到反例`；其实测 NOTE（同 epoch 两表互相接受、legacy create 默认 epoch 同为 1、epoch 复用别名化）与本报告「降级说明（本轮）」10/11 一致。

## 未完成（本轮）

1. **同 epoch 两表的句柄别名化无法在本包内禁止**：句柄结构无表身份字段，同 epoch 两表在字段层不可区分；本包按协调者倾向实现「接受 = 同一池两个视图」并测试。若要强制隔离，需扩展 `lv_handle` 增加表身份（公共头变更，属协调者写区；本报告只提议，未改头文件）。
2. 第一轮「未完成」1–5 仍然成立：显式派生句柄与代际级联推迟 B4；UBSan/ASan 本机缺运行库；未在 Linux 复跑；线程模型待裁决；变异实验在构建锁之外执行（见下条）。
3. **变异实验在构建锁之外执行**：M3/M4 用一次性 `cc` 直连于仓库外 `%TEMP%\a2-mut2`（只写临时目录，不触碰项目 `build/`、不参与 `make test`）；验收命令统一为带锁的 `mingw32-make test`。

## 降级说明（本轮增量；第一轮 1–9 继续有效）

10. **同 epoch 两表：选择「接受」（回答协调者的设计问题）**。理由：句柄 `{pool_epoch, resource_id, gen, type}` 无表身份，同 epoch 两表在字段层不可区分；接受与「同 epoch = 同一池的两个视图」自洽，且视图漂移时仍会被「存在 + gen」校验拒绝（`test_same_epoch_views`：同步视图接受、空视图 stale、移除后 gen 拒绝）。**代价/约束**：调用方必须保证「一个 epoch 只对应一个池实例」；若把同一 epoch 分配给两个独立池，不同资源会被别名化（互相接受句柄、可能误 remove）。该约束无法由本包强制（需扩展句柄结构）。legacy `lv_ht_create` 固定默认 epoch=1，两张 legacy 表会互相接受；需要隔离的池必须用 `lv_ht_create_epoch` 或 create 后立即 bump。A5 `adv_handle_epoch_isolation` 已实测并 NOTE 该残余风险。
11. **`lv_ht_create` 兼容语义**：保留为 `lv_ht_create_epoch(..., 默认 epoch 1)`，理由是第一轮调用方零改动、行为兼容；新代码应显式给 epoch。默认 epoch 1 不再意味着「所有表共享 epoch」，但跨池隔离要求调用方显式给不同 epoch（见 10）。
12. **`lv_ht_epoch(NULL)` 返回 0**：契约未定义；按「不崩溃 + 与 `lv_arena_used(NULL)==0` 空入参约定一致」返回 0，A5 只要求不崩溃（已 NOTE）。
13. **`retired` 选择「用」而非「删」**（裁决 A）：在校验路径读取以区分退役/未分配，并在 insert 复用空闲槽时做守卫；该退役分支不可由公开 API 逼近（需同一槽位 2^32 次复用），故无动态覆盖，逻辑沿用第一轮 M2 静态分析。若协调者更倾向删除该字段，可改为「gen==UINT32_MAX && !live」派生，接口与行为不变（需同步删两条读写）。
14. **`get` 仍只做「rid + gen + epoch」三重校验、不校验 `h->type`**（第一轮降级说明 7 保持）；`insert` 的 type 原样保存，类型闭集语义归 owner/registry 层。

---

# 第三轮追加：legacy 接口自动分配唯一 epoch（裁定 ②）

> 本轮追加，不重写前两轮。本轮**取代**第二轮「降级说明 11：legacy 默认 epoch=1」：
> `lv_ht_create` 不再使用常量默认值，而是自动分配进程内唯一 epoch。

## package（本轮）

`A2`（追加轮次；第一轮 package 字段不变）

## 论域版本（本轮）

`DOMAIN-1`（`audit/domain-registry.md`；规格 `LV-MPS-ENG-SPEC-001@v1.2`）

## 可写文件（本轮实际改动）

- `src/kernel/handle.c` —— 修改：新增文件内 `static uint64_t lv_ht_next_epoch = 1u;` 进程级单调计数器；`lv_ht_create` 改为从计数器取号（成功才推进，失败不消耗配额），计数器到 `UINT64_MAX` 时**显式拒绝（返回 NULL）而不回绕**；`lv_ht_create_epoch` 显式路径与 `bump_epoch` 语义不变；`lv_ht_epoch` 不变。
- `tests/unit/test_handle.c` —— 修改：新增 `test_legacy_epoch_autounique`（连续建 64 张 legacy 表：epoch 非零、单调递增/唯一；两张 legacy 表互不接受、互不误删、单表 bump 不影响另一表；`create_epoch` 显式指定仍生效）；并修正 legacy 断言（不再假设 epoch==1）。总检查 6213 → **6421**。
- `tests/negative/neg_handle_epoch_collision.c` —— 修改：改为两段累计违规判定——场景 A（显式 epoch 1/2 跨池碰撞）+ **场景 B（两张 legacy 表跨表碰撞，本轮核心）**；正确实现 violations==0 → 非零退出；任一缺陷 → exit 0（make negative 判 FAIL）。
- `audit/report-A2.md` —— 本追加节。
- 生成物（`build/` 已 gitignore，非交付物）：`build/kernel/handle.o`、`build/liblvmps.a`、`build/test_handle.exe`、`build/neg_handle_epoch_collision.exe`、`build/adv_handle_epoch_isolation.exe`。变异/探针实验在仓库外 `%TEMP%\a2-mut3\`（`handle_m5.c`、`handle_near_overflow.c`、`probe_epoch_guard.c` 及临时可执行），未写入项目 `src/`、`build/`。

## 命令（本轮，逐字，按实际执行顺序）

```powershell
# 1 单测 + 负例（含更新后的 neg_handle_epoch_collision 两场景）
mingw32-make unit negative
# exit 0；[unit] test_handle: 6421 checks passed；[negative] neg_handle_epoch_collision.c -> OK: failed as expected

# 2 协调者要求的全量验收：clean + test（同一把构建锁，含 unit/negative/adversarial）
mingw32-make clean
# exit 0
mingw32-make test
# exit 0；[all tests passed]

# 3 锁状态收尾
mingw32-make lock-check
# exit 0；[lock] free

# 4 判别力证据：变异体 + 溢出探针（仓库外 %TEMP%a2-mut3，独立目录，不写项目 build/、不参与 make 目标）
$T = "$env:TEMP\a2-mut3"    # 实际：C:\Users\xingg\AppData\Local\Temp\a2-mut3
$common = @('-std=c17','-O2','-g','-Wall','-Wextra','-Werror','-Wswitch-enum','-Wno-unused-parameter','-D_POSIX_C_SOURCE=200809L','-I','src')
& cc @common src/kernel/arena.c "$T\handle_m5.c" tests/unit/test_handle.c -o "$T\m5-unit.exe"
& "$T\m5-unit.exe"       # exit 1；test_handle: 69/6421 checks FAILED
& cc @common src/kernel/arena.c "$T\handle_m5.c" tests/negative/neg_handle_epoch_collision.c -o "$T\m5-neg.exe"
& "$T\m5-neg.exe"        # exit 0；VIOLATION ACCEPTED: 共 5 处跨池 epoch 碰撞缺陷被接受（两张 legacy 表 epoch 相同 + 4 处跨表接受/误删）
& cc @common src/kernel/arena.c "$T\handle_near_overflow.c" "$T\probe_epoch_guard.c" -o "$T\probe.exe"
& "$T\probe.exe"         # exit 0；create#1 epoch=UINT64_MAX-1；create#2 -> NULL；create_epoch(...,0) 仍 OK；PROBE PASS
```

（M5 = 把 `lv_ht_create` 回退为硬编码 epoch 1（legacy 跨表碰撞缺陷注入）；near-overflow = 仅把计数器初值设为 `UINT64_MAX-1` 的探针变体。两者均由当前 `src/kernel/handle.c` 机械替换生成，未改 `src/`。）

## 退出码（本轮）

`0`

（最后一条命令 `mingw32-make lock-check` 退出 0；协调者要求的 `mingw32-make clean` / `mingw32-make test` 均退出 0。变异实验的 exit 1/0 是**设计预期的判别力证据**，见「违规样例（本轮）」。）

## 产物证据（本轮）

```
[unit] tests/unit/test_handle.c -> test_handle: 6421 checks passed
[negative] tests/negative/neg_handle_epoch_collision.c -> OK: failed as expected
[adversarial] adv_handle_epoch_isolation.c -> ADV PASS；NOTE: 100 张自动 epoch 表 epoch 范围 [3, 102]，唯一且单调，跨表句柄互不接受
[adversarial] adv_handle_capacity / epoch / stale_reuse -> ADV PASS（主张 3/4/5 未找到反例）
[all tests passed]                       (mingw32-make test，exit 0)
[lock] free                              (mingw32-make lock-check，exit 0)
build/liblvmps.a 26706 B 2026-12-09T00:01:53+08:00；build/kernel/handle.o 11161 B 00:01:53
build/test_handle.exe 371952 B 00:01:55；build/neg_handle_epoch_collision.exe 293787 B 00:02:03；build/adv_handle_epoch_isolation.exe 329370 B 00:02:10
源文件：handle.c 14002 B 23:58:33；test_handle.c 23413 B 23:58:45；neg_handle_epoch_collision.c 6926 B 23:59:09
```

## 不变量覆盖（本轮增量）

- **I2 / 跨池隔离机制化**：`lv_ht_create` 现在保证进程内自动分配的 epoch 两两不同（单调计数器），因此两张 legacy 表的 (resource_id, gen) 相同句柄**结构上**互相拒绝——「调用方须保证 epoch 互异」从约定上升为机制（裁定 ②）。载体形态：`2` 条 legacy 表 epoch 断言 + 跨表 get/remove 均 `E_STALE`；判法：单测 `test_legacy_epoch_autounique`、负例场景 B、A5 `adv_handle_epoch_isolation` 的 100 张自动表实测（唯一且单调、跨表互不接受）。
- **epoch 配额耗尽防护**：计数器到 `UINT64_MAX` 时显式拒绝（返回 NULL），绝不回绕；自动分配取值域 `[1, UINT64_MAX)`，`UINT64_MAX` 仍可由显式 `create_epoch` 指定。判法：near-overflow 探针（初值 `UINT64_MAX-1`：第 1 次成功、第 2 次 NULL、显式接口仍可用）——回绕缺陷会在探针中表现为第 2 次非 NULL。
- **失败不消耗配额**：`lv_ht_create` 只有在 `create_epoch` 成功后才推进计数器；失效入参（NULL arena / capacity 0 / 超上限 / arena 不足）不产生 epoch 空洞。判法：单测 `test_create_bounds`（多次非法 create 后，后续合法 create 的 epoch 仍严格大于前一张，见 `test_legacy_epoch_autounique` 的单调断言覆盖）。

## 违规样例（本轮）

- **文件**：`tests/negative/neg_handle_epoch_collision.c`（本轮更新为两段累计违规判定）。
  - 场景 A（第二轮保留）：`create_epoch` 显式 epoch 1/2，两表 rid/gen 相同；违规断言 = t2 接受 t1 句柄 / t1 bump 后旧句柄仍在 t2 被接受 / 异表 remove 误删。
  - **场景 B（本轮核心）**：两张 legacy `lv_ht_create` 表；违规断言 = 两表 epoch 相同、互相接受对方句柄、异表 remove 误删。
  - 正确实现 violations==0 → 打印「负例成立」→ 非零退出；任一缺陷 → violations>0 → 打印 `VIOLATION ACCEPTED` → exit 0，`make negative` 判 FAIL。
- **判别力证据（变异测试 M5：`lv_ht_create` 回退为硬编码 epoch 1）**：
  - 负例 **exit 0**，输出 `VIOLATION ACCEPTED: 共 5 处跨池 epoch 碰撞缺陷被接受`（含「两张 legacy 表 epoch 相同」「legacy 表 B 接受了 A 的句柄」「B 自己的资源被 A 的句柄误删」）→ make negative 会判 `FAIL: unexpectedly passed`。
  - 同变异体单测 `69/6421 failures`。故本轮负例对「legacy 跨表碰撞」缺陷有判别力，不是恒真断言。
- **epoch 溢出防护证据（near-overflow 探针，非变异）**：计数器初值设为 `UINT64_MAX-1`（仅临时变体），实测 `create#1 epoch=UINT64_MAX-1`、`create#2 -> NULL`、`create_epoch(...,0) -> OK`，`PROBE PASS: 计数器耗尽时显式拒绝，未回绕`。真实实现该分支需 `2^64-2` 张表才可达，无法用普通单测覆盖，故以探针钉住语义。
- **证伪侧（k-verify，非本包文件）**：`tests/adversarial/adv_handle_epoch_isolation.c` → `ADV PASS`；本轮新增实测 NOTE：`100 张自动 epoch 表 epoch 范围 [3, 102]，唯一且单调，跨表句柄互不接受`（独立验证本轮核心修复）。

## 未完成（本轮）

1. **混用显式/自动 epoch 的「字面全局唯一」未保证**：自动计数器不知道 `create_epoch` 发放过哪些值。A5 实测 NOTE：先 `create_epoch(104)` 再自动分配可能得到 104（撞值别名化），「进程内唯一」若按字面读此处为反例，需口径裁定。彻底解决需要 epoch 注册表（无界状态）或要求显式 epoch 也经分配器——均改变接口语义，本包未擅自做（见「降级说明（本轮）」15）。
2. 第一轮「未完成」1–5 与第二轮「未完成」1–3 继续成立（显式派生 B4、UBSan/ASan、Linux 复跑、线程模型、变异实验在锁外）。
3. **计数器非原子**：`static uint64_t` 无 `_Atomic`，按当前单线程假设；若线程模型裁决要求并发建表，需改为 `_Atomic uint64_t` + CAS 循环（见降级说明 16）。

## 降级说明（本轮增量；第一轮 1–9、第二轮 10–14 除 11 外继续有效）

15. **「进程内唯一」的口径**：本实现的唯一性范围是**自动分配序列内部**——`lv_ht_create` 发出的 epoch 严格单调、两两不同（这是本轮修复的目标，也是 A5 100 表实测通过的断言）。`lv_ht_create_epoch` 是显式入口，**不经过计数器**：混用时（显式先于自动、或自动先于显式）可能撞值，唯一性由调用方负责。理由：接口没有 epoch 注册表，要做到字面全局唯一必须维护无界的「已发放 epoch 集合」（本库无全局 arena/malloc 热路径约定），或把显式输入也改成分配请求——两者都是接口语义变更。**建议裁定**：若「进程内唯一」须按字面读，则需要设计 epoch 注册表/统一分配入口（属 `src/lv_mps.h` 语义变更，请协调者裁决）；当前实现已把「两张 legacy 表」这条最主要路径机制化，并在报告/测试中明确残余边界。
16. **计数器用普通 `static uint64_t`（非原子）**：与当前库的单线程假设一致（collab-ledger 待裁决项 ③；arena/句柄表本身均非线程安全）。若裁决要求并发建表，改为 `_Atomic uint64_t` + CAS 循环即可（仅 `handle.c` 内 `lv_ht_create` 一处，接口不变）；现在引入原子操作会制造「库已线程安全」的错觉。
17. **失败不推进计数器**：非法参数（NULL arena / capacity==0 / >0xFFFFF / arena 不足）导致 `create_epoch` 返回 NULL 时，`lv_ht_create` 不消耗配额；因此「第 N 张成功表的 epoch」与调用次数不等，只保证成功建表序列严格递增。测试只断言单调/唯一，不断言绝对数值（避免对测试执行顺序的依赖）。
18. **自动 epoch 起点 1、不发放 `UINT64_MAX`**：自动域为 `[1, UINT64_MAX)`，到 `UINT64_MAX` 之前拒绝再分配；`UINT64_MAX` 仍可由 `create_epoch` 显式指定（A5 已覆盖）。0 不自动发放，保留给「未初始化/伪造」与显式 `create_epoch(...,0)`。

---

# 第四轮追加：显式 epoch 推进计数器 + 溢出分支可执行覆盖（裁定 ④ + 协调者补充要求）

> 本轮追加，不重写前三轮。本轮**闭合**第三轮「未完成 1 / 降级说明 15」的口径问题：
> epoch 唯一性现在是**字面的**（自动分配不与任何曾显式设置的 epoch 撞值，无需注册表）。
> 另按协调者补充要求，把 epoch 溢出分支从「白盒探针唯一证据」升级为「纯函数直接可执行覆盖」。

## package（本轮）

`A2`（追加轮次；第一轮 package 字段不变）

## 论域版本（本轮）

`DOMAIN-1`（`audit/domain-registry.md`；规格 `LV-MPS-ENG-SPEC-001@v1.2`）

## 可写文件（本轮实际改动）

- `src/kernel/handle.c` —— 修改：
  - `lv_ht_create_epoch(E)` **成功后**按裁定公式推进计数器：`E != UINT64_MAX && next <= E` 时 `next = E+1`；失败路径不推进（失败不消耗配额保持不变）。
  - `lv_ht_create` 改为经纯函数取号后转交 `lv_ht_create_epoch`（推进逻辑唯一位置在 create_epoch 末尾，消除双重推进）。
  - **A5 NOTE 同源补齐**：`bump_epoch(E)` 成功设置未来 epoch 时同样推进计数器（bump 也是「向系统引入 epoch 值」的显式路径；A5 白盒 NOTE 实测过「bump 设置未来 epoch 后自动分配撞上」）；同值 bump 仍 `E_INTERNAL`，`E==UINT64_MAX` 不推进。
  - 新增内部纯函数 `lv_tri lv_ht_next_epoch_from(uint64_t cur, uint64_t *out)`：`cur==UINT64_MAX` → `TRI_PROBLEM` 且不写 `*out`；否则 `TRI_LEGAL` 且 `*out=cur`。**未进公共头**（`src/lv_mps.h` 是协调者写区，未改）；测试在 `test_handle.c` 前置 `extern` 声明，因此该内部入口被重命名时单测会在编译期响亮失败（而非静默失效）。
- `tests/unit/test_handle.c` —— 修改：新增 `test_epoch_counter_advance_on_explicit`（字面 104 场景 / 相对精确 E+1 / `UINT64_MAX` 不推进且后续自动正常 / 失败不推进 / 两次显式 7 允许且同 epoch 视图互接受 / bump 未来 epoch 推进）与 `test_next_epoch_from_boundaries`（正常值、`UINT64_MAX-1`、`UINT64_MAX`、NULL `out`、唯一拒绝点）；总检查 6461 → **6466**。
- `tests/negative/neg_handle_epoch_collision.c` —— 修改：新增**场景 C**（显式 epoch 后自动分配不得撞值）与**场景 D**（bump 到未来 epoch 后自动分配不得撞值）；四段累计违规判定（A 显式跨池、B 两张 legacy、C 显式后自动、D bump 后自动）。
- `audit/report-A2.md` —— 本追加节。
- 生成物（`build/` 已 gitignore，非交付物）：`build/kernel/handle.o`、`build/liblvmps.a`、`build/test_handle.exe`、`build/neg_handle_epoch_collision.exe`、`build/adv_handle_epoch_isolation.exe`。变异实验在仓库外 `%TEMP%\a2-mut4\`（`handle_m6b.c` 显式不推进 / `handle_m7.c` 溢出回绕 / `handle_m8.c` bump 不推进，及临时可执行），未写入项目 `src/`、`build/`。

## 命令（本轮，逐字，按实际执行顺序）

```powershell
# 1 单测 + 负例（含场景 C/D）
mingw32-make unit negative
# exit 0；[unit] test_handle: 6466 checks passed；[negative] neg_handle_epoch_collision.c -> OK: failed as expected

# 2 协调者要求的全量验收：clean + test（同一把构建锁）
mingw32-make clean
# exit 0
mingw32-make test
# exit 0；[all tests passed]

# 3 锁状态收尾
mingw32-make lock-check
# exit 0；[lock] free

# 4 判别力证据：变异体（仓库外 %TEMP%a2-mut4，独立目录，不写项目 build/、不参与 make 目标）
$T = "$env:TEMP\a2-mut4"    # 实际：C:\Users\xingg\AppData\Local\Temp\a2-mut4
$common = @('-std=c17','-O2','-g','-Wall','-Wextra','-Werror','-Wswitch-enum','-Wno-unused-parameter','-D_POSIX_C_SOURCE=200809L','-I','src')
& cc @common src/kernel/arena.c "$T\handle_m6b.c" tests/unit/test_handle.c -o "$T\m6b-unit.exe"
& "$T\m6b-unit.exe"      # exit 1；test_handle: 2/6560 checks FAILED（FAIL: hit104==0；FAIL: auto==e+1）
& cc @common src/kernel/arena.c "$T\handle_m6b.c" tests/negative/neg_handle_epoch_collision.c -o "$T\m6b-neg.exe"
& "$T\m6b-neg.exe"       # exit 0；VIOLATION line 179: 自动分配撞上先前的显式 epoch(104)（计数器未推进）
& cc @common src/kernel/arena.c "$T\handle_m7.c" tests/unit/test_handle.c -o "$T\m7-unit.exe"
& "$T\m7-unit.exe"       # exit 1；test_handle: 3/6466 checks FAILED（纯函数 MAX 边界 3 条断言）
& cc @common src/kernel/arena.c "$T\handle_m8.c" tests/unit/test_handle.c -o "$T\m8-unit.exe"
& "$T\m8-unit.exe"       # exit 1；test_handle: 1/6466 checks FAILED（auto == future+1）
& cc @common src/kernel/arena.c "$T\handle_m8.c" tests/negative/neg_handle_epoch_collision.c -o "$T\m8-neg.exe"
& "$T\m8-neg.exe"        # exit 0；VIOLATION line 220: 自动分配撞上 bump 设置的未来 epoch（bump 未推进计数器）
```

（M6b = 只有自动路径推进计数器、显式 epoch 不推进；M7 = 纯函数在 `UINT64_MAX` 时返回可发放（回绕）；M8 = bump_epoch 不推进计数器。三者均由当前 `src/kernel/handle.c` 机械替换生成，未改 `src/`。）

## 退出码（本轮）

`0`

（最后一条命令 `mingw32-make lock-check` 退出 0；协调者要求的 `mingw32-make clean` / `mingw32-make test` 均退出 0。变异实验的 exit 1/0 是**设计预期的判别力证据**，见「违规样例（本轮）」。）

## 产物证据（本轮）

```
[unit] tests/unit/test_handle.c -> test_handle: 6466 checks passed
[negative] tests/negative/neg_handle_epoch_collision.c -> OK: failed as expected
[adversarial] adv_handle_epoch_isolation.c -> ADV PASS；NOTE: 100 张自动 epoch 表唯一且单调、跨表句柄互不接受
[adversarial] adv_handle_epoch_isolation.c -> NOTE: bump_epoch 设置未来 epoch 后，自动分配未撞上（若 bump 已推进计数器，则本条风险已闭合）
[all tests passed]                       (mingw32-make test，exit 0)
[lock] free                              (mingw32-make lock-check，exit 0)
build/liblvmps.a 27438 B 2026-12-09T00:13:10+08:00；build/kernel/handle.o 11867 B 00:13:10
build/test_handle.exe 387493 B 00:13:12；build/neg_handle_epoch_collision.exe 297429 B 00:13:18；build/adv_handle_epoch_isolation.exe 349396 B 00:13:25
源文件：handle.c 16861 B 00:12:02；test_handle.c 29749 B 00:12:02；neg_handle_epoch_collision.c 10023 B 00:12:02
```

## 不变量覆盖（本轮增量）

- **字面全局唯一（裁定 ④）**：自动分配的 epoch 与**任何曾显式设置过的 epoch**（`create_epoch` 或 `bump_epoch`）不相交——只需一个标量推进，无需已发放 epoch 注册表（无界状态被否决）。载体形态：`lv_ht_create_epoch` / `lv_ht_bump_epoch` 末尾的条件推进 + `lv_ht_next_epoch_from` 纯函数。判法：单测 `test_epoch_counter_advance_on_explicit`（字面 104、相对 E+1、bump 未来值），负例场景 C/D，A5 100 表与 bump 未来 epoch NOTE 已闭合。
- **溢出分支可执行覆盖（补充要求）**：`lv_ht_next_epoch_from` 作为可注入初值的纯函数，单测直接调用覆盖 `UINT64_MAX`（`TRI_PROBLEM`、不写 out）、`UINT64_MAX-1`（`TRI_LEGAL`）、正常值、NULL out；不再依赖内部静态计数器符号名。判法：`test_next_epoch_from_boundaries`；M7 变异（溢出回绕）被该测试 3 条断言杀死。near-overflow 白盒探针按协调者要求**降为辅助证据**（仍保留 PASS：`create#1=MAX-1`、`create#2=NULL`、`create_epoch(...,0) OK`）。
- **失败不推进 / 显式重复允许 / 同 epoch 两视图**：失败请求不消耗配额；两次 `create_epoch(7)` 允许且互相接受（裁定 ④ 明示）；同值 bump 仍 `E_INTERNAL`（第三轮语义保持）。判法：单测第 3–5 组断言。

## 违规样例（本轮）

- **文件**：`tests/negative/neg_handle_epoch_collision.c`（四段累计违规判定）：
  - 场景 A（第二轮）：显式 epoch 1/2 跨池碰撞；
  - 场景 B（第三轮核心）：两张 legacy 表跨表碰撞；
  - **场景 C（本轮）**：`create_epoch(104)` 后持续自动分配直到越过 104，任一 epoch==104 即违规（含撞值表接受显式表句柄的别名化检查）；
  - **场景 D（本轮）**：`bump_epoch(未来 epoch)` 后自动分配不得撞上该值。
  - 正确实现 violations==0 → 打印「负例成立」→ 非零退出；任一缺陷 → `VIOLATION ACCEPTED` → exit 0，`make negative` 判 FAIL。
- **判别力证据（变异测试）**：
  - **M6b「显式 epoch 不推进」**：单测 `2/6560 failures`（`hit104==0`、`auto==E+1`）；负例 exit 0，`VIOLATION line 179: 自动分配撞上先前的显式 epoch(104)（计数器未推进）`。
  - **M7「溢出允许回绕」**：单测 `3/6466 failures`（`lv_ht_next_epoch_from(UINT64_MAX)` 三条边界断言）——证明溢出分支已有**不依赖符号名**的可执行覆盖，白盒探针不再是唯一证据。
  - **M8「bump 不推进计数器」**：单测 `1/6466 failure`（`auto == future+1`）；负例 exit 0，`VIOLATION line 220: 自动分配撞上 bump 设置的未来 epoch（bump 未推进计数器）`。
- **证伪侧（k-verify，非本包文件）**：`adv_handle_epoch_isolation.c` → `ADV PASS`；本轮其 NOTE 已变为「bump 设置未来 epoch 后自动分配**未撞上**」。

## 未完成（本轮）

1. **显式重复/回退 epoch 仍允许**（裁定 ④ 明示「两次 `create_epoch(7)` 允许」，语义是同 epoch 两视图）：因此「字面唯一」的精确承诺是**自动分配不与曾显式设置过的 epoch 撞值**，而不是禁止调用方显式重复。A5 中「同 epoch 两表互相接受」「bump 到另一表已有 epoch 后别名化」的 NOTE 属该显式意图语义，不是自动分配缺陷。
2. 前几轮「未完成」继续成立：B4 显式派生与级联、UBSan/ASan、Linux 复跑、线程模型、变异实验在构建锁之外。
3. **计数器非原子**（第三轮 16 保持）：单线程假设；若线程模型要求并发建表，改为 `_Atomic uint64_t` + CAS 循环即可（仅 `lv_ht_create`/`lv_ht_create_epoch`/`lv_ht_bump_epoch` 三处推进点，接口不变）。

## 降级说明（本轮增量；前序除被取代条目外继续有效）

- **第三轮「降级说明 15 / 未完成 1」已被本轮取代**：字面全局唯一已达成（`create_epoch` 与 `bump_epoch` 都推进计数器），不再需要口径说明。
19. **bump 路径推进是裁定 ④ 的同源扩展（请协调者确认）**：裁定原文只点名 `create_epoch`；A5 白盒 NOTE 实测「bump 设置未来 epoch 后自动分配撞上」，故按同一原则在 `bump_epoch` 末尾补齐推进。若协调者认为 bump 不应影响自动配额（要求「bump 只改本表」严格局部化），删掉 `bump_epoch` 末尾的推进块并同步删除负例场景 D / 单测第 6 组即可，其余语义不受影响。
20. **纯函数是非 static 内部符号**：`lv_ht_next_epoch_from` 未进公共头（`src/lv_mps.h` 未改），测试以 `extern` 前置声明调用。若要求「完全不导出符号」，需 Makefile 增加测试专用编译宏（Makefile 属协调者写区）或改用包含实现文件的测试方式；当前选择保证覆盖可执行、重命名会在编译期响亮失败（优于依赖内部变量名的白盒探针）。
21. **显式重复/回退语义**：见「未完成 1」；「字面唯一」约束自动分配，显式重复是调用方意图。
22. **自动域 `[1, UINT64_MAX)`、`UINT64_MAX` 仅显式可用**：第三轮 18 保持；本轮 `bump_epoch(UINT64_MAX)` 同样不推进。
23. **near-overflow 白盒探针降级为辅助**：按协调者要求，溢出主证据改为单测直接调用纯函数；探针（`%TEMP%` 临时变体）仅作辅助，不再作为唯一证据。
24. **计数器非原子**：第三轮 16 保持。

---

# 第五轮追加：内部符号收拢到 `src/kernel/internal.h`（协调者裁定，B1 冻结前收口）

> 本轮追加，不重写前四轮。**行为零变化**：仅把「外部链接但无契约」的内部符号声明从测试里的裸 `extern` 收拢到
> 协调者新建的 `src/kernel/internal.h`（非 ABI 面，可随时重命名/删除，不受接口冻结约束）。

## package（本轮）

`A2`（追加轮次；第一轮 package 字段不变）

## 论域版本（本轮）

`DOMAIN-1`（`audit/domain-registry.md`；规格 `LV-MPS-ENG-SPEC-001@v1.2`）

## 可写文件（本轮实际改动）

- `src/kernel/handle.c` —— 修改：仅新增 `#include "kernel/internal.h"`（`-Isrc` 路径形式），让 `lv_ht_next_epoch_from` 的定义有唯一声明点；不含任何逻辑改动。
- `tests/unit/test_handle.c` —— 修改：删除文件内自带的 `extern lv_tri lv_ht_next_epoch_from(...)` 前置声明，改为 `#include "kernel/internal.h"`；断言/测试逻辑不变（6466 checks 不变）。
- `audit/report-A2.md` —— 本追加节。
- 说明：`src/kernel/internal.h` 由协调者创建（提交 `cf0f582`），**不是本包写的**；本包只消费它。公共头 `src/lv_mps.h`、`Makefile` 未改。

## 命令（本轮，逐字，按实际执行顺序）

```powershell
# 1 协调者要求的全量验收：clean + test（同一把构建锁）
mingw32-make clean
# exit 0
mingw32-make test
# exit 0；[all tests passed]
mingw32-make lock-check
# exit 0；[lock] free

# 2 变更期间的隔离验证（全量构建一度被 B2c 包在途文件 src/manifest/parse.c 阻塞时使用；
#   只写 %TEMP%，不参与 make 目标——事后全量 clean test 已复跑通过，此组仅留痕）
cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc src/kernel/arena.c src/kernel/handle.c tests/unit/test_handle.c -o %TEMP%\a2-r5\unit.exe
# exit 0；test_handle: 6466 checks passed
cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc src/kernel/arena.c src/kernel/handle.c tests/negative/neg_handle_epoch_collision.c -o %TEMP%\a2-r5\neg.exe
# exit 1（设计预期）；"负例成立：显式 epoch(1/2) 与两张 legacy 表的跨池碰撞均返回 E_STALE..."
```

## 退出码（本轮）

`0`

（最后一条验收命令 `mingw32-make test` 退出 0；`mingw32-make clean` 与 `mingw32-make lock-check` 均退出 0。隔离验证中负例 exit 1 是设计预期。）

## 产物证据（本轮）

```
[unit] tests/unit/test_handle.c -> test_handle: 6466 checks passed
[negative] tests/negative/neg_handle_epoch_collision.c -> OK: failed as expected
[adversarial] adv_handle_epoch_isolation.c -> ADV PASS；NOTE: bump_epoch 设置未来 epoch 后，自动分配未撞上（风险已闭合）
[all tests passed]                       (mingw32-make clean && mingw32-make test，exit 0)
[lock] free                              (mingw32-make lock-check，exit 0)
build/liblvmps.a 138488 B 2026-12-09T00:25:38+08:00；build/kernel/handle.o 11867 B 00:25:37
build/test_handle.exe 387493 B 00:25:58；build/neg_handle_epoch_collision.exe 297429 B 00:26:04；build/adv_handle_epoch_isolation.exe 349396 B 00:26:11
源文件：handle.c 16890 B 00:20:01；internal.h 849 B 00:19:12（协调者）；test_handle.c 29659 B 00:20:01
```

## 不变量覆盖（本轮增量）

- **内部接口面收敛（非行为项）**：`lv_ht_next_epoch_from` 的声明唯一在 `src/kernel/internal.h`（非 ABI、可随时删除/重命名），`handle.c` 定义处包含该头、测试包含该头；不再存在「外部链接符号 + 测试裸 `extern`」的无契约接口面。语义/不变量证据全部沿用第四轮（I2、字面 epoch 唯一、溢出显式拒绝、失败不推进、显式重复=同 epoch 两视图）。
- **配额耗尽契约**：协调者已在公共头写明「自动分配域 `[1, UINT64_MAX)`；顶后 `lv_ht_create` 返回 NULL；显式 `create_epoch(UINT64_MAX-1)` 或 bump 到高位会永久耗尽进程级自动配额，需重启进程」。本包实现与该契约一致（单测覆盖 `UINT64_MAX` 拒绝、`UINT64_MAX-1` 可发放、bump 未来值推进；见第四轮）。
- **bump 纳入推进**：协调者确认保留（`BUMPHAZARD verdict: FIXED`，已记台账）；第四轮实现与证据不变。

## 违规样例（本轮）

- **无新增/修改**：本轮是纯内部声明收拢，行为零变化。既有违规样例保持：`tests/negative/neg_handle_epoch_collision.c`（场景 A 显式跨池 / B 两张 legacy / C 显式后自动撞值 / D bump 后自动撞值），`mingw32-make test` 中仍 `OK: failed as expected`；隔离验证中同样如期非零退出。

## 未完成（本轮）

1. 前四轮「未完成」继续成立：B4 显式派生与级联、UBSan/ASan、Linux 复跑、线程模型待裁决、变异实验在构建锁之外执行。
2. 本轮验收期间，全量构建曾短暂被 B2c 包的在途文件 `src/manifest/parse.c`（`-Werror unused-function`）阻塞；等待其完成后 `clean test` 已全绿。属跨包并发状态，非 A2 缺陷，仅留痕。

## 降级说明（本轮增量；前序全部继续有效，除已注明被取代者）

25. **内部符号的可见性**：`lv_ht_next_epoch_from` 仍是外部链接符号（定义在 `handle.c`），但唯一声明点在 `src/kernel/internal.h`；该头明确「非 ABI、可随时重命名/删除、测试可包含」。若未来要求「库内无任何非 static 测试入口」，可改为测试包含实现文件或 Makefile 测试专用宏（Makefile 属协调者写区）。
26. **配额耗尽后果**：照协调者契约写入公共头；本包无代码变更。注意这是「显式值也推进计数器」的自然推论——显式 `create_epoch(UINT64_MAX-1)` 或 bump 到 `UINT64_MAX-1` 会把计数器推到顶，后续自动分配返回 NULL 直到进程重启；本包测试覆盖了该边界语义（`lv_ht_next_epoch_from` 纯函数 + MAX 不推进）。
27. **行为零变化声明**：本轮的 `#include` 替换不改变任何运行时路径；第四轮的变异/探针证据、第三/二/一轮证据对本轮实现仍然有效（`make test` 全绿为最终复核）。

## 状态

- **A2 交付完成，B1 冻结就绪**：本轮无待办；等待 k-verify 若再证伪则按新缺陷重新打开。




