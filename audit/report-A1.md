# report-A1：per-call arena（包 A1 · 规格 §7.7 [融合-6]）

## package

`A1`

## 论域版本

`DOMAIN-1`

## 可写文件

- `src/kernel/arena.c` —— 新增。实现 `src/lv_mps.h:77-81` 已声明的 5 个函数（create/destroy/alloc/reset/used），不新增公共类型。
- `tests/unit/test_arena.c` —— 新增。单元测试，4708 checks / 0 failures。
- `tests/negative/neg_arena_overrun.c` —— 新增。必须失败样例。
- `audit/report-A1.md` —— 本报告。
- 生成物（`build/` 已被 `.gitignore` 忽略，非交付物；临时验证产物已随后续 `make clean` 清理，按「命令」节可复现）：`build/mutant-arena.c`（变异体验证用；由 `src/kernel/arena.c` 机械删除两处容量检查生成）、`build/mutant-unit.exe`、`build/mutant-neg.exe`、`build/matrix-*.exe`。

## 命令

按实际执行顺序（逐字；PowerShell 中执行，`#` 后为实测退出码与关键输出）：

```powershell
# 1 构建锁状态检查（协调者加锁后）
C:\msys64\mingw64\bin\mingw32-make.exe lock-check
# exit 0；输出 [lock] free

# 2 全量构建 + 三阶段测试：unit / negative / adversarial
C:\msys64\mingw64\bin\mingw32-make.exe clean test
# exit 0；输出 [all tests passed]

# 3 六组矩阵：cc|clang × -O0|-O2|-O3，逐组编译并运行 arena 单测
$base = @('-std=c17','-g','-Wall','-Wextra','-Werror','-Wswitch-enum','-Wno-unused-parameter','-D_POSIX_C_SOURCE=200809L','-Isrc')
foreach ($cc in @('cc','clang')) {
  foreach ($opt in @('-O0','-O2','-O3')) {
    & $cc @base $opt tests/unit/test_arena.c src/kernel/arena.c -o ("build/matrix-" + $cc + $opt + ".exe")
    & ("build/matrix-" + $cc + $opt + ".exe")
  }
}
# 每项 exit 0；输出 test_arena: 4708 checks, 0 failures（六组同）

# 4 变异体验证（判别力）：由当前 arena.c 机械删除两处容量检查生成 build/mutant-arena.c
& cc @base tests/unit/test_arena.c build/mutant-arena.c -o build/mutant-unit.exe
# exit 0
& build/mutant-unit.exe
# exit 1；输出 test_arena: 4708 checks, 9 failures
& cc @base tests/negative/neg_arena_overrun.c build/mutant-arena.c -o build/mutant-neg.exe
# exit 0
& build/mutant-neg.exe
# exit 0；输出 VIOLATION: 耗尽行为异常 granted=8192 capacity=64，alloc 未在容量边界返回 NULL

# 5 静态证据：热路径没有分配器调用
nm -u build/kernel/arena.o
# 仅 U malloc / U free
objdump -r build/kernel/arena.o
# .text 仅两条重定位：malloc@0x15、free@0x41
objdump -d build/kernel/arena.o
# create 内 1 条 call（malloc）；destroy 为尾跳转（free）；alloc/reset/used 无 call/jmp

# 6 Makefile ASCII 纪律机械检查
C:\msys64\usr\bin\sh.exe scripts/check-ascii.sh
# exit 0；输出 OK ascii: Makefile
```

## 退出码

`0`

（最后一条命令 `sh scripts/check-ascii.sh` 退出 0；同批 `mingw32-make clean test` 退出 0、六组矩阵退出 0。阴性样例 `neg_arena_overrun` 自身退出 1 属设计预期；变异体上「单测 1 / 阴性样例 0」亦是设计预期，见「违规样例」。）

## 产物证据

```
[unit] tests/unit/test_arena.c -> test_arena: 4708 checks, 0 failures
[negative] tests/negative/neg_arena_overrun.c -> OK: failed as expected
[all tests passed]                                (mingw32-make clean test, exit 0)
mutant(删两处容量检查) x unit      -> test_arena: 4708 checks, 9 failures (exit 1)
mutant(同上) x neg_arena_overrun   -> VIOLATION: 耗尽行为异常 granted=8192 capacity=64 (exit 0)
nm -u build/kernel/arena.o         -> U malloc / U free（仅此两个未定义符号）
objdump -r .text                   -> malloc@0x15（create）、free@0x41（destroy），仅两条
objdump -d                         -> create 1x call；destroy 尾跳 free；alloc/reset/used 0x call
build/liblvmps.a 24026 B 2026-12-08 23:44:28；build/kernel/arena.o 5669 B 23:44:27
build/test_arena.exe 324785 B 2026-12-08 23:44:28；build/neg_arena_overrun.exe 278455 B 23:44:33；源文件：arena.c 4640 B 23:44:18、test_arena.c 14291 B 23:44:18、neg_arena_overrun.c 2878 B 23:07:25
```

## 不变量覆盖

- **I1（交付给插件的缓冲区，生命周期不超出单次调用）**：arena 是单次调用缓冲区的唯一载体，`reset` 在调用返回时 O(1) 整块回收；API 中不存在 per-block `free`，`free` 只出现在 `destroy`（整块）。载体形态：`nm -u` 只有 `malloc`/`free`，`objdump -r` 的 `.text` 仅两条重定位（malloc@0x15 在 create、free@0x41 在 destroy），`objdump -d` 显示 alloc/reset/used 零 call/jmp。判法：单测 `test_reset_is_rewind`（首块地址复用）、`test_reset_cycles_no_drift`（1000 周期每轮回到同一地址、used 精确 256→0）、`test_arena_isolation`。
- **I3（桥不得分配交还给内核的内存；只能填充内核给的缓冲区）**：arena 只发放内核自己持有的整块内存，桥侧没有任何分配器接口；一块内存只属于一个 arena。载体形态：`lv_arena` 不透明（`lv_mps.h:75`），分配器入口只有 `lv_arena_alloc`。判法：`test_arena_isolation`（两块不重叠；reset A / destroy A 均不影响 B 的内容与继续分配）。
- 实现载体补充：单块 = 头部 32 B + 对齐余量 15 B + capacity；数据区起点按 16 B 向上取整，因此即使 `malloc` 只保证 8 B 对齐，闭集 {1,2,4,8,16} 的全部对齐也不依赖平台 malloc 的对齐承诺（`test_alignment_closure` 用奇数偏移强制填充后逐值验证）。
- 与 L-1（提升原理）对应：逐对象可达锥有限 → 逐对象分配/释放结论提升为整次调用；本包以「整块分配 + 整块回收」落实该提升。

## 违规样例

- 样例文件：`tests/negative/neg_arena_overrun.c`。行为：`capacity=64` 的 arena 用 1 字节请求逐次耗尽后，**继续 `alloc(1,1)` 并断言返回非 NULL**（即被禁止的「arena 满仍发放」）。正确实现返回 NULL，程序退出 1，`mingw32-make test` 打印 `[negative] tests/negative/neg_arena_overrun.c -> OK: failed as expected`。刻意不用 `assert`（NDEBUG 下会失效），用显式分支保证任何编译模式下都如实失败。
- **判别力证据（变异测试，协调者要求纳入）**：用当前 `src/kernel/arena.c` 机械删除两处容量检查（`aligned > capacity`、`n > capacity - aligned`）生成 `build/mutant-arena.c`，在同一编译参数下：
  - 变异体 × 单测：`test_arena: 4708 checks, 9 failures`，exit 1 → 单测能杀死变异体（不是恒真）；
  - 变异体 × 阴性样例：exit 0，输出 `VIOLATION: 耗尽行为异常 granted=8192 capacity=64，alloc 未在容量边界返回 NULL` → 阴性样例在实现退化为「满仍发放」时确实"通过"，`make negative` 会判 `FAIL: unexpectedly passed`。故该样例是**有判别力的检查**，不是恒真断言。
- 证伪侧（k-verify，非本包文件）：`tests/adversarial/adv_arena_alloc_fail.c` → `ADV PASS: 主张 1（alloc 失败返回 NULL、不崩溃）未找到反例`；`tests/adversarial/adv_arena_reset.c` → `ADV PASS: 主张 2（reset 后 used 归零且可重新分配）未找到反例`；`tests/adversarial/adv_arena_zero_len.c` → `ADV PASS: 零长度分配的对齐填充边界（失败→NULL 且 used 不变）未找到反例`（均 exit 0；第三条正是 A5 触发本次勘误并回归验证的攻击用例）。

## 未完成

1. **UBSan / ASan 未执行**：本机 mingw-w64 工具链缺 `libubsan`/`libasan`（`cc -fsanitize=undefined` 链接报 `cannot find -lubsan`）。替代证据：gcc/clang × -O0/-O2/-O3 六组矩阵全绿。
2. **未在 Linux 复跑**：规格 §1.2 目标平台为 Linux；本机为 Windows + MSYS2 mingw-w64。实现为纯 C17 + 标准 malloc/free，无平台分支、无 POSIX 调用，但跨平台复跑属未验证项。
3. **并发/多线程未验证**：本实现无锁、非线程安全，依赖「单次调用作用域串行」假设（规格 §7.7 未要求 arena 跨线程共享）。
4. **per-instance arena 无独立 API**：规格 §7.7 表中「per-instance arena」复用同一 `lv_arena` 类型；公共头只声明 per-call 的 5 个函数，本包未扩公共类型（定义权归协调者）。
5. **手工直连验证不在构建锁内**：六组矩阵与变异体用一次性 `cc` 直连，执行于协调者加锁之前/之外（只写 `build/` 下独立文件，不参与 `liblvmps.a`，不影响 `make test`）。按协调者指示，此后不再手工链接，统一以 `mingw32-make test` 为准。

## 降级说明

1. **`n == 0` 语义（规格未定义）**：不推进 bump 指针，返回按 `align` 对齐的有效指针；`NULL` 严格等价于「无法满足请求」，故零长度永不判失败（否则调用方用 `alloc(count*sizeof(T))` 且 count=0 时会把成功误判为失败）。若协调者要求「零长度返回 NULL」，需改实现一处分支并同步单测与报告。
2. **`capacity == 0` 语义（规格未定义）**：`create(0)` 成功并返回可用 arena（仅头部内存），任何 `n > 0` 返回 NULL；取「0 容量是合法空 arena」。
3. **`lv_arena_used` 语义**：返回 bump 偏移（含对齐填充），不是各请求 `n` 之和；零长度请求不计入。单测固定了精确数值（0→1→2→9→13→19→64）。
4. **`NULL` 与错误码**：冻结头文件只允许返回指针，「arena 满」以 `NULL` 表达；`E_ARENA_FULL = 51` 的映射由调用方（如 A2 句柄表）完成，本包不引入全局 errno、不新增公共类型。
5. **对齐闭集**：只接受 {1,2,4,8,16}；32/64 等虽是 2 的幂但不在闭集内，一律返回 NULL（显式拒绝，不静默降级到最近对齐）。非法对齐失败时不消耗容量（单测 `test_invalid_alignment` 用 12 个非法值验证）。
6. **非线程安全**：无原子、无锁；与「per-call 单次调用作用域」一致。若后续引入共享 arena，需重新裁决并登记条目债。
7. **容量上界**：`capacity > SIZE_MAX - 47` 直接返回 NULL（头部 32 B + 对齐余量 15 B 会溢出 size_t）；属防静默截断的显式拒绝，不是静默丢弃。
8. **平台与工具链**：本机无 `make`（PATH 中只有 `mingw32-make`，MSYS2 mingw-w64），所有构建命令经 `mingw32-make` 执行；规格目标平台 Linux 不受影响（实现无平台相关代码）。
9. **`n == 0` 勘误（A5 证伪触发，2026-12-08，追加）**：上面第 1 条中「故零长度永不判失败」表述不精确——**行为本身正确**（零长度不推进已用字节），但因对齐填充的需要，零长度请求**仍可能失败**（返回 NULL）。最小反例：`capacity=15` 上 `alloc(12,1)` 后用 `alloc(0,16)`，`align_up(12,16)=16 > 15`，故返回 NULL 且 `used` 保持 12（失败不消耗容量）。已更正 `src/kernel/arena.c:15-17` 注释；并在 `tests/unit/test_arena.c::test_zero_length` 增补一正一反两个边界用例（`cap=15` 失败、`cap=17` 成功，均不推进 `used`）钉住该语义。**实现行为未改**——没有为了「让注释成立」去改行为。单测由 4698 增至 4708 checks（本报告其余证据已同步为 4708 / 变异体 9 failures）。
10. **行内注释勘误（A5 第二轮触发，2026-12-08，追加）**：上一轮只更正了文件头（第 15–17 行）的说明；`lv_arena_alloc` 第 107 行的行内注释仍写着「零长度请求永远可满足：不推进 bump 指针」，与同一函数上方 `aligned > a->capacity -> NULL` 的检查矛盾。已改为「零长度请求不推进 bump 指针；但上面的对齐填充检查仍可能让它失败（返回 NULL）」。`git diff -U0 -- src/kernel/arena.c` 确认此处仅 1 行注释变化（1 insertion / 1 deletion），**行为未改**；`mingw32-make clean test` 复跑 exit 0（unit 4708/0、negative OK、adversarial ADV PASS、[all tests passed]）。
