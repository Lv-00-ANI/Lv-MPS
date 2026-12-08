# 协作台账

| 项 | 值 |
|---|---|
| 论域版本 | DOMAIN-1 |
| 规格版本 | LV-MPS-ENG-SPEC-001@v1.2 |

## 批次 B1：机制内核骨架

| 包 | 负责人 | 可写文件 | 依赖 | 状态 |
|---|---|---|---|---|
| A1 arena | k-arena | `src/kernel/arena.c` + 测试 | 无 | 已派单 |
| A2 句柄表 | k-handle | `src/kernel/handle.c` + 测试 | A1 接口（不阻塞） | 已派单 |
| A3 报告与错误码 | k-report | `src/kernel/report.c` `errors.c` + 测试 | 无 | 已派单 |
| A5 证伪 | k-verify | `tests/negative/adv_*.c` | A1–A3 代码 | 已派单 |

**协调者（lead）独占写入**：`Makefile`、`src/lv_mps.h`、`audit/*.md`（除各包自己的 report-A*.md）、`docs/`。

## 已定的技术基线（协调者裁决，代理不得置疑）

| # | 决策 | 选择 | 理由 |
|---:|---|---|---|
| 1 | 语言 | C17，零第三方依赖 | 规格 §1.2 硬约束 |
| 2 | 内存 | per-call arena，热路径零 malloc | 规格 §7.7 |
| 3 | 错误 | 返回 `lv_err`，无全局 errno | 规格 §14.7 |
| 4 | 三态 | `lv_tri`，无法判定不降格 | 规格 §13.0 |
| 5 | 类型声明 | 唯一在 `src/lv_mps.h` | 规格 §15.9 定义权 |

## 待 Owner 裁决（不阻塞 B1）

| # | 决策 | 影响 | 何时必须定 |
|---:|---|---|---|
| ① | 类型判定器从哪来 | 5–10k 行 | B6 之前 |
| ② | Python 桥嵌入模型 | 3–5k 行 | B8 之前 |
| ③ | 线程模型 | 影响全部模块 | B3 之前 |
| ④ | 配置格式 | 2–3k 行 | B2 之前 |

## 复核纪律

1. 每个包交报告后，协调者**复核产物本身**（不看自述）：`make` 重跑、负例重跑、文件时间戳。
2. k-verify 的报告单独复核；它找到的反例派回原作者修，**不自己改**。
3. 每批结束更新 `audit/debt.md` 三项计数。

---

## B1 阻塞与裁决（第 2 轮）

**三个包独立报告同一个阻塞** —— 说明阻塞在共享文件而非各包代码。

| 阻塞 | 报告者 | 根因 | 裁决 |
|---|---|---|---|
| 链接缺 `main`（`undefined reference to WinMain`） | k-arena / k-handle | 原 Makefile 有 selftest 可执行目标，但无人被分配写 main；且 unit 链接 `test.c + $(OBJ)` 会与测试的 main 冲突 | **改为静态库** `liblvmps.a`（库内无 main），测试各自带 main 链接库 |
| negative 目标 `unexpected EOF while looking for matching` | k-arena / k-report | recipe 内中文按 GBK 写入，**尾字节可能落在 0x5C**，被 make/sh 当转义符吞掉续行 | **Makefile 全文强制 ASCII**（含注释），加 `scripts/check-ascii.sh` 机械检查 |

### 一条方法论层面的教训

**两个阻塞都是「单一写入者」制度的正常运作**：三个 Agent 都发现了问题、都给出了建议、**都没有直接改 Makefile**，
由我裁决并落地。如果它们自己改了，就会出现三个版本的 Makefile —— 那才是真正的踩踏。

**另一条**：k-arena 用 **变异测试**（去掉容量检查 → unit 8 failures + 阴性样例 exit 0）证明负例有判别力。
这是「违规样例必须真能失败」的可执行证据，比「我写了负例」强得多。后续每个包都应做一次变异验证。

### 待办

| # | 事项 | 负责 |
|---:|---|---|
| 1 | 三包重新跑 `mingw32-make clean test` 确认全绿 | 各包 |
| 2 | 三包按 schema 收尾报告 | 各包 |
| 3 | k-verify 对 A1–A3 的八条主张逐条构造反例 | k-verify |
| 4 | 变异测试纳入每个包的必做项 | 协调者（改派单模板） |

---

## B1 第 3 轮：构建锁（我的失职）

**症状**：\( clean test \) 偶发失败，报 \`cannot open output file build/test_handle.exe\` / \`cannot find build/liblvmps.a\`。

**根因（我的）**：四个 Agent + 协调者共用同一个 \`build/\`，任何人跑 \`mingw32-make clean\` 都会删掉别人正在用的目录。

> **我建了 I2（文件归属唯一），却漏了 I1（昂贵资源串行化）。**
> 文件归属管的是「谁能改这个文件」，管不了「这个目录会不会被别人删掉」。

**修复**：Makefile 加 \`build/.buildlock\`，四个目标先 \`mkdir\` 抢锁、\`rmdir\` 释放，抢不到等 180 秒。
\`test\` 目标把三阶段包在同一把锁里。

**同轮另修两处**：

| 问题 | 修复 |
|---|---|
| \`adv_*.c\` 被写进 \`tests/negative/\`，被当成「应当失败」 | 全部移入 \`tests/adversarial/\`；新建 \`adversarial\` 目标（**必须 PASS**） |
| negative 复用同一输出名 \`build/neg-test.exe\`，Windows 文件锁报 Permission denied | 每用例输出到 \`build/<用例名>\` |

**当前产出**：\`make test\` exit 0 —— unit 3 个（12113 checks 合计）、negative 4 个、adversarial 4 个。

### 一条可复用的教训

| 层 | 管什么 | 漏了会怎样 |
|---|---|---|
| 文件归属（I2） | 谁可以**改**这个文件 | 内容被覆盖 |
| **资源串行化（I1）** | 谁可以**占用/删除**这个目录 | **整个构建目录消失** |

两者都要有。只做 I2 会在多 Agent 共享构建目录时翻车。

---

## B1 第 4 轮：接受证伪者挖出的接口缺口

### 缺口

k-verify 在 `adv_report_warnings.c` 中发现：

> `lv_report` 只有 fail / unknown / warn 三个计数器，**没有「记一次通过」的 API**。
> 调用方要表达「检查了 5 项、全过」，只能手写 `r->checked += 5`。
> 而 `checked` 是导出量，不该让调用方直接写。

**后果**：没有 `lv_report_pass`，「全过」这个最常见的结局**无法通过 API 表达** ——
只能得到 `checked=0, expected=5` → 投影为 UNDECIDABLE（假告警）。

### 裁决：加字段 + 加 API + 加不变量

| 改动 | 内容 |
|---|---|
| 字段 | `lv_report` 新增 `uint32_t passes` |
| API | 新增 `void lv_report_pass(lv_report *r)` |
| 不变量 | **I-R3**：`checked == passes + failures + unknowns` |

**这是本次第一个「被采纳的证伪结果」。** 值得记的是流程本身：

| 步 | 谁 | 做了什么 |
|---|---|---|
| 1 | k-report | 实现了 `lv_report`，三个计数器齐全，测试通过 |
| 2 | k-verify | **独立**构造攻击，发现「无法表达全过」这个设计缺口 |
| 3 | lead（我） | 裁决：这是真缺口，不是风格问题；改公共头 |
| 4 | k-report | 按新头重实现 + 补测试 + 补阴性样例 |
| 5 | k-verify | 对新不变量 I-R3 再构造攻击 |

**如果让 k-report 自己兼做证伪，第 2 步不会发生** —— 因为它验的是自己写的东西。
这是「证明与反例不得同源」的可执行证据。

### 需要登记的

| 项 | 状态 |
|---|---|
| `lv_mps.h` 接口变更 | 已改（协调者写区）；k-report 必须同步重实现 |
| I-R3 | 新增；k-report 实现、k-verify 攻击 |
| `neg_report_checked_drift.c` | 已指派 k-report 补 |
| `adv_report_checked_drift.c` | 已指派 k-verify 补 |

---

## B1 第 5 轮：构建系统缺陷（头文件依赖缺失）

**症状**：k-verify 报告 `ADV FAIL: 主张 6 找到 32 处反例`、`主张 7 找到 1 处反例`，
但直接用当前源码编译同样用例却全部 `ADV PASS`。

**根因（我的 Makefile）**：

```
$(BUILD)/%.o: src/%.c        <- 只依赖 .c，不依赖 .h
```

改了 `src/lv_mps.h`（`lv_report` 插入 `passes` 字段，**布局变了**）后，对象文件不重编；
于是测试按**新结构布局**读**旧库**的内存 → 读到垃圾计数（`warnings=32758`）→ 假阳性。

**最阴险的地方**：这类失败看起来像「被测代码有 bug」，会把责任错误地推给 k-report。
而 k-verify 自己用「直接用当前源码编译」做了对照 —— 才定位到是构建问题。**这是对的证伪方法。**

**修复**：

| 改动 | 作用 |
|---|---|
| `CFLAGS += -MMD -MP` | 编译时生成 `.d` 依赖文件 |
| `$(BUILD)/%.o: src/%.c src/lv_mps.h` | 显式依赖公共头（`.d` 缺失时也安全） |
| `-include $(LIB_OBJ:.o=.d)` | 把 `.d` 纳入 make 图 |

**验证**：`touch src/lv_mps.h && make` → 四个 `.o` 全部重编；`make test` exit 0。

### 三条可复用的教训

| # | 教训 | 后果 |
|---:|---|---|
| 1 | **对象规则必须依赖头文件** | 否则改了头不重编，产生 ABI 不一致的假阳性 |
| 2 | **假阳性比假阴性更贵** | 它把责任推给无辜的包，浪费整轮排查 |
| 3 | **证伪者要会做对照实验** | k-verify「直接用源码编译」的对照，是定位构建问题的关键手段 |

### 当前状态

| 项 | 状态 |
|---|---|
| `make test` | **exit 0**，全绿 |
| I-R3 | 已实现（k-report）且已攻击通过（k-verify） |
| `adv_report_checked_drift.c` | 新增，`ADV PASS: I-R3 未找到反例` |
| `lv_report_pass` | 已实现，接口缺口闭合 |

---

## B1 第 6 轮：构建锁补洞 + A3 降级项裁决

### 构建锁的两个洞（k-report 报告，已修）

| 洞 | 后果 | 修法 |
|---|---|---|
| `clean` 未入锁 | 并发 `clean` 能在 test 中途删掉 `build/` | `clean` 先抢锁 |
| `test: $(LIB)` 在抢锁**之前**构建库 | 库在锁外被建，仍可能被并发 `clean` 删掉 → 误报 BUG FOUND | 入口目标改为「先抢锁 → 递归 make 建库 → 干活 → 释放」 |
| 锁目录在 `build/` 内 | `clean` 会把锁删掉，锁形同虚设 | **锁移到仓库根 `.buildlock/`**，并加进 `.gitignore` |

**新结构**：所有入口（`all` / `unit` / `negative` / `adversarial` / `test` / `clean`）都是：

```
抢锁 -> 递归 make lib-only -> 执行 -> 释放
```

库构建目标 `lib-only` 自身不抢锁（否则递归死锁），它只在被持有锁的父目标里运行。

### A3 四项降级说明的裁决

| # | 事项 | 裁决 | 理由 |
|---:|---|---|---|
| 1 | `lv_err_name(LV_OK)` 返回 `"E_OK"`（规范名），而头文件枚举符是 `LV_OK` | **保持现状** | 规范名是契约，枚举符是实现细节；改枚举符会动所有调用点 |
| 2 | `lv_tri_name` 非法造型返回 `"INVALID_TRI"`，未知码返回 `"E_UNKNOWN_CODE"` | **保持现状** | 与「不返回 NULL、不崩溃」一致（主张 8 已验证） |
| 3 | I-R3 漂移判 **PROBLEM** 而非 UNDECIDABLE | **保持 PROBLEM** | 漂移是「可判定的明确违反」（checked 与导出量不符），不是「判不了」 |
| 4 | `0<checked<expected` 与 `checked>expected` 按字面投影 | **保持字面** | 规格 §13.0 只规定了「checked==0 且 expected>0」必须非 LEGAL；其余未覆盖，强行加约束属于「投射增义」，须走 ADR |

**第 4 条值得记**：k-verify 扫描出 24 组「checked > expected」的畸形输入。规格没规定它，
**正确做法是登记为开放问题，不是悄悄加一条约束** —— 否则就是方法论禁止的「投射增义」。

### 关于「build-a3* 被误提交」

k-report 报告 `build-a3*/` 被 commit 收进版本库。**实测 `git ls-files` 里没有** —— 
它看到的是工作区目录，不是已跟踪文件。已加 `.gitignore: build-*/` 防止将来误入。

**这条要记**：Agent 的「我观察到 X」也可能是误判。协调者必须自己复核，不能转述。
