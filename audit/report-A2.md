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
