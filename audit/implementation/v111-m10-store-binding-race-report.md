# lv-MPS M10.FLAKE-3B 报告：store 绑定路径并发竞态根因修复（task-100）

| 项 | 内容 |
|---|---|
| 任务 | task-100：M10.FLAKE-3B store 根因——`lvmps_store_get_binding`/`binding_bufs_clear` 并发不线程安全 |
| 执行者 | m6b-store（M6b store lane） |
| 日期 | 2026-12-20 |
| 写区（实际改动） | `src/v111/kernel/store/store_bindings.c`、`src/v111/internal/store/store_internal.h`（仅注释）；新增 `tests/v111/unit/m10_a1_store_binding_concurrency_test.c`；本报告 |
| 未改 | 公共头 `include/lvmps/**`、`src/v111/kernel/update/**`（update 层现有 guard 原样保留）、旧树、`external/`、D13/提案、Makefile/scripts；未 commit/push/reset |
| 关联 | m10-a1 report §6（TSan 定位）；M10 WP-15 A1 双写者并发 commit；M6b store 绑定语义（`v111-m6b-store-report.md`） |

## 0 结论

- **根因**：`src/v111/kernel/store/store_bindings.c` 的 `get_binding`/`list_bindings` 未持有 store 锁，并且每次调用 `binding_bufs_clear(store)` 释放/重建每句柄共享的借用缓冲 `store->binding_bufs`。当多个调用者共享同一 `lv_store` 句柄并发调用时（如两个 update 句柄共享同一真实 store 句柄并发 commit，都经 `upd_check_kernel_auth_current` → `get_binding`），线程 A 的 `binding_bufs_clear` 释放线程 B 正在读/写/释放的 payload 缓冲与指针数组 → 数据竞争 + double free/realloc 竞争，表现为 `Segfault` / `malloc(): unaligned tcache chunk detected`。`put_binding` 同样未加锁。
- **修复（最小、根因）**：
  1. **加锁**：`put_binding`/`get_binding`/`list_bindings` 三个入口在整个操作期间持有每句柄递归互斥锁 `store->lock`（`lvmps_store_lock/unlock`；该锁在 `store_core.c` 以 `PTHREAD_MUTEX_RECURSIVE` 初始化，已用于对象/日志/缓存/归档）。原实现改为 `binding_{put,get,list}_unlocked` 内部函数，末尾新增公共包装；所有返回路径都会释放锁。持锁期间不调用任何用户回调（仅 git 子进程/pure codec/文件读，均为 store 内部控制路径）。
  2. **生命周期**：删除每调用 `binding_bufs_clear`（只保留 `binding_bufs_add` 追加）；返回记录借用的 payload 缓冲改为**每句柄 append-only，仅在 `lvmps_store_close()` 释放**。因此一个调用者拿到的 `lv_binding_record` 字符串/证据指针在其它线程继续 get/list/put 期间保持有效（强于原契约“next call 或 close 前有效”，向后兼容）；`close` 仍按原实现释放全部缓冲。
  3. 更新 `store_internal.h` 的 `binding_bufs` 字段注释；`store_bindings.c` 文件头/块注释说明线程安全与生命周期。公共头未动。
- **验证（详见 §3）**：
  - 新回归测试 `tests/v111/unit/m10_a1_store_binding_concurrency_test.c`：4 读者 + 2 写者（同 key 代际推进/两 key 并发、`list_bindings` 并发），**30 轮** barrier 同步；每读者在 `get_binding` 后让出 CPU 再解引用借用的 `authority_proof.data`，并校验 list 返回记录的借用指针；最后验证“早先返回的记录经 30+ 次后续调用后仍有效”。修复前（HEAD 旧 `store_bindings.c`）TSan 报 `binding_bufs_clear` 数据竞争（exit 66）；修复后 TSan **0 条 `WARNING: ThreadSanitizer`**、测试 PASS。
  - TSan（`setarch x86_64 -R`，`-O1 -g -fsanitize=thread -fno-omit-frame-pointer`）：`m10_a1_store_binding_concurrency_test`、真实 A1 双写者 `m10_a1_unknown_test`、`m6b_store_planes` 全部 PASS 且 0 warnings。
  - 真实压力：新并发测试 30 轮×6 线程 PASS（runner 7.4s）；`m10_a1_unknown_test`（含 dual_writer 分支）在 `MALLOC_CHECK_=3 MALLOC_PERTURB_=165` 下连续 **30/30** PASS。
  - 全量 `make BUILD=/var/tmp/lv-mps-m10-store v111-test`：**unit 133/133, negative 224/224, adversarial 67/67 = 424/424 PASS, RC=0**（含 M6b cartesian 全套与新增测试）。

## 1 根因分析（证据链）

1. **现象（m10-a1 报告 §6）**：`m10_a1_unknown_test` 串行 30 次第 4 次 Segfault；`MALLOC_CHECK_=3 MALLOC_PERTURB_=165` 第 1 次 Aborted，glibc `malloc(): unaligned tcache chunk detected`；拆测确认仅并发双写者（dual_writer）分支复现。
2. **TSan 定位**：5 条 data race 全在 `store_bindings.c:216/217 binding_bufs_clear`，栈为 `lvmps_store_get_binding`（当时无 store 锁）。`binding_bufs_clear` 每调用遍历 `store->binding_bufs[0..count)` 逐个 `free`，再 `free(store->binding_bufs)`、`binding_bufs=NULL; count=0`；`binding_bufs_add` 对同一数组 `realloc`。两个线程同时进入 → 对同一指针数组/同一 payload 的 double free 与 realloc UAF → 堆元数据破坏。
3. **为何之前未暴露**：M6b 单测均为单线程；A1 双写者测试首次让两个 update 句柄共享同一个真实 `lv_store` 并并发 commit。update 层随后加的 `upd_binding_read_lock` 仅包 `upd_check_kernel_auth_current` 的 `get_binding` + 标量快照，是临时缓解，未修 store 本身；其他共享 store 句柄的并发调用者（以及 `list_bindings`/`put_binding`）仍暴露。
4. **修复判定**：仅给 `binding_bufs_clear/add` 加锁不够——即使互斥保护了内部数组，返回给调用方的借用指针仍会被另一线程的“下一次 get/list”释放（UAF 在调用方使用期）。故必须同时取消每调用释放（append-only 到 close），并让所有绑定入口持锁。单改生命周期不修无锁数组竞争；单加锁不修跨线程借用失效：两者都做才根除。

## 2 改动清单

| 文件 | 改动 |
|---|---|
| `src/v111/kernel/store/store_bindings.c` | 删除 `binding_bufs_clear` 及全部调用（get/list 入口、list corrupt/oom 清理路径）；`put/get/list` 主体改名为 `binding_{put,get,list}_unlocked`（static）；新增 3 个公共包装：store NULL → `store.args`；`lvmps_store_lock` 失败返回；调用内部实现后 `lvmps_store_unlock`。补线程安全/生命周期注释。 |
| `src/v111/internal/store/store_internal.h` | 仅注释：`binding_bufs` 为 append-only，仅 close 释放；绑定操作持 `lock`。结构体/ABI 未变。 |
| `tests/v111/unit/m10_a1_store_binding_concurrency_test.c` | 新增（仅公共 store.h/binding.h + 外部 `lvmps_store_ops_v1` 声明，无内部依赖）：30 轮 barrier 同步并发 stress，4 读者+2 写者，同 store 句柄，校验 get/list 记录及借用 proof 指针在让出后仍正确，校验最终代际与记录跨多次后续调用仍有效；失败时打印诊断并以非零退出。 |

未改 `update_service.c`（其 `upd_binding_read_lock` 保留，现已冗余但无害；可由 update lane 后续决定是否回退，不属本任务写区）；未改公共头。

## 3 验证（命令、结果、日志）

环境：WSL2 Ubuntu 22.04（Linux 6.18.33.2-microsoft-standard-WSL2），GCC 11.4.0，git 2.34.1；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；所有临时根在 `/var/tmp/lvmps-m10-*`、测试自清理。

### 3.1 修复前复现（新测试确实能抓住原 bug）
- 将 `git show HEAD:src/v111/kernel/store/store_bindings.c`（修复前版本，仍含 `binding_bufs_clear`、无锁 wrapper）以 TSan flags 编译为 `store_bindings.o`，替换 TSan 归档中的同名成员，链接同一新测试：
  - `setarch x86_64 -R env TSAN_OPTIONS="halt_on_error=1 exitcode=66" /var/tmp/m10-tsan-bindrace-old`
  - 结果：**exit 66，1 条 `WARNING: ThreadSanitizer: data race`**，栈：`binding_bufs_clear store_bindings.c:216` ← `lvmps_store_get_binding ...:558`；日志 `/var/tmp/m10-tsan-bindrace-old.log`。
  - 这复现了 m10-a1 报告的同一根因（行号一致：216/217 与 558）。

### 3.2 TSan 构建与运行（修复后）
- TSan 构建目录：`/var/tmp/lv-mps-m10-store-tsan`；命令：
  `make -j4 BUILD=/var/tmp/lv-mps-m10-store-tsan V111_CFLAGS='-std=c17 -O1 -g -fsanitize=thread -fno-omit-frame-pointer -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread' v111-build v111-cic`
  测试以同样 TSan flags 编译/链接（`... -fsanitize=thread`），运行加 `setarch x86_64 -R env TSAN_OPTIONS="halt_on_error=1 exitcode=66"`。
- 结果：
  | 测试 | 结果 | TSan warnings | 日志 |
  |---|---|---:|---|
  | `m10_a1_store_binding_concurrency_test`（新，共享 store 30 轮×4 读者×2 写者） | PASS：`M10 A1 STORE BINDING CONCURRENCY: PASS (rounds=30 readers=4 writers=2 gets=120 lists=120 puts=10)` | **0** | `/var/tmp/m10-tsan-bindrace.log` |
  | `m10_a1_unknown_test`（真实 A1 双写者，双 update 句柄共享同一 store 句柄） | PASS：`m10_a1_unknown_test: PASS`（rc=0） | **0** | `/var/tmp/m10-tsan-a1unknown.log` |
  | `m6b_store_planes`（M6b 绑定/快照/日志/缓存/归档回归） | PASS：`M6B STORE PLANES: PASS` | **0** | `/var/tmp/m10-tsan-planes.log` |
- 说明：TSan 仅用于本任务定向运行（`setarch -R` 规避 WSL ASLR 映射限制）；未在 TSan 下跑全量 424 项（非本任务要求；正常全量见 3.3）。

### 3.3 正常构建 / 压力 / 全量
- **全量**：`make -j4 BUILD=/var/tmp/lv-mps-m10-store v111-test` → `summary suites=unit:133/133,negative:224/224,adversarial:67/67 total=424 passed=424 failed=0`，`RC=0`；日志 `/var/tmp/m10-store-v111-test2.log`。首次运行因新测试初版 192 次真实 git 绑定写入过慢触发 60s runner 超时（423/424，`/var/tmp/m10-store-v111-test.log`）；随后把写者频率调为每 6 轮 1 次（仍为 30 轮×6 线程、120 次 get + 120 次 list + 10 次 put 的真实并发），重跑 424/424 PASS；新测试在 runner 中耗时 7.4s。
- **全量中本 lane 相关 PASS 行**（节选）：`unit/m10_a1_store_binding_concurrency_test`(7432ms)、`unit/m10_a1_unknown_test`(5421ms)、`unit/m6b_store_core`(522ms)、`unit/m6b_store_planes`(1544ms)、`negative/neg_m6b_store_*`（exit=1 + 具名 reason + side_effect=0）、`adversarial/adv_m6b_store_tamper` 等。
- **A1 双写者压力**：`MALLOC_CHECK_=3 MALLOC_PERTURB_=165` 下 `m10_a1_unknown_test` 连续 **30/30 PASS**（rc=0、无 Abort/Segfault；日志 `/var/tmp/m10-store-a1-stress.log`，无 fail 日志）；TSan 单次运行 0 warnings（3.2）。先前 A1 报告记录修复前同测试第 4 次 Segfault / 第 1 次 Aborted。
- **新并发测试独立直跑**（正常库）：`timeout 50 .../m10_a1_store_binding_concurrency_test` → PASS（30 轮，6 线程，见 3.2 同输出）；runner 记录 7432ms。

## 4 语义与兼容性

- 公共 API/结构/错误码不变：`put_binding` 返回码/写结果、`get_binding` 的 ACTIVE/EXPIRED/REVOKED/ABSENT/CORRUPT、`list_bindings` 的 cap/E_ARENA_FULL/排序均未改；单测（`m6b_store_planes`、`m6b_store_core`、`neg_m6b_store_binding_gen`、全量 424）验证无回归。
- 借用指针生命周期**增强**：原报告/注释“valid until next binding call or close”；现在有效至 `lvmps_store_close()`。这不会破坏既有调用者（它们本来只保证 within next call/close），并使并发读者各自持有的记录互不失效。
- 锁：复用 store 既有的递归锁（同一把锁也保护 publish_object/sync/log/cache/archive 等），因此绑定读写与其它 store 操作在同一 store 句柄上也被串行化。锁内只做 git 预读/提交、codec、内存拷贝；不调用用户回调，不持锁调用外部插件；不改变单线程结果与错误映射；冷控制路径（非门热路径），并发代价为序列化 git 操作；未测量吞吐（非本任务目标）。
- `store->binding_bufs` 仍为 `lv_store` 内部字段，结构体布局未变（仅注释改动）；无 ABI 影响。

## 5 残余 / 未覆盖

1. **close 与并发操作**：调用者必须在 join 所有使用该 `lv_store` 的线程后再 `lvmps_store_close()`；close 会释放 append-only 缓冲与销毁锁，close 与在途 get/list/put 并发仍属调用者错误（公共契约亦未承诺 close 可与调用并发）。本任务未使 close 可并发化。
2. **内存增长**：借用 payload 缓冲 append-only 至 close；长期存活 store 上绑定 get/list 次数很大会累积相应 payload 内存（每次 get ≈ 记录 payload + 64B header + 指针；每次 list ≈ 每个 key 一份）。为线程安全生命周期所作的权衡；若需回收，需引入显式“释放已返回记录”的契约/API（公共头变更，另行提案）。
3. **其它 store 入口**：本任务仅按缺陷范围让 binding 三入口全部持锁并修复其借用生命周期；`put_type_snapshot/get_type_snapshot/list_type_snapshots` 等结构快照入口未在本缺陷报告范围内做并发审计/加锁（全量测试未并发调用它们）。建议后续按同一模式审计/补锁（不在本任务声明已线程安全）。
4. **update 层 guard**：`update_service.c` 的 `upd_binding_read_lock` 未改（写区）；现在冗余但无害。是否移除由 update lane 决定。
5. **TSan 范围**：TSan 运行仅 3 个定向测试（共享 store 并发 stress、A1 双写者、M6b store planes），未在 TSan 下跑全量 424 项；TSan 无警告不等同于证明所有路径/所有平台无竞争。未做 ASan/Valgrind/内存泄漏统计（append-only 到 close 的峰值内存未量化）。
6. **非目标**：未改恢复/类型/gate/update 语义；未改公共头/D13；未提交。

## 6 文件 SHA-256（本次改动）

| 文件 | sha256 | 行数 |
|---|---|---:|
| `src/v111/kernel/store/store_bindings.c` | `e891132f9208cc60a3711053e22db9e7ea39f602c2d522c68609ad57ed794d21` | 926 |
| `src/v111/internal/store/store_internal.h` | `aaa8c4dce32f6192a00d46c05e298b43fdee46c8a25895feb4485529d5031f04` | — |
| `tests/v111/unit/m10_a1_store_binding_concurrency_test.c` | `3a6d4477e30d6b9d7221f9e405cefdb5993570c1e1b4187e2eba0f04b422eb98` | — |
| `audit/implementation/v111-m10-store-binding-race-report.md` | （见最终消息/落盘后计算） | — |

## 7 复跑命令

```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
# 正常全量（含新并发测试 + A1 双写者 + M6b 全套）
make -j4 BUILD=/var/tmp/lv-mps-m10-store v111-test
# 单测直跑
/var/tmp/lv-mps-m10-store/v111/tests/unit/m10_a1_store_binding_concurrency_test
/var/tmp/lv-mps-m10-store/v111/tests/unit/m10_a1_unknown_test
# TSan 构建（见 §3.2；测试用同样 -fsanitize=thread 编译链接）
setarch x86_64 -R env TSAN_OPTIONS="halt_on_error=1 exitcode=66" /var/tmp/m10-tsan-bindrace
setarch x86_64 -R env TSAN_OPTIONS="halt_on_error=1 exitcode=66" /var/tmp/m10-tsan-a1unknown
# A1 双写者 30 轮 malloc 检查
for i in $(seq 1 30); do MALLOC_CHECK_=3 MALLOC_PERTURB_=165 /var/tmp/lv-mps-m10-store/v111/tests/unit/m10_a1_unknown_test || exit 1; done
```

## 8 登记

- bug 根因：绑定每句柄借用缓冲 `binding_bufs` 的 `clear/add` 无锁 + 每调用释放，跨线程共享 store 句柄并发 get/list → UAF/double-free 堆破坏。
- 修复：binding put/get/list 全部持每句柄递归锁；借用缓冲 append-only 至 close。
- 回归测试：`tests/v111/unit/m10_a1_store_binding_concurrency_test.c`（30 轮 × 4 读者 + 2 写者；修复前 TSan race，修复后 0 warning PASS）。
- 引入时间：M6b store 实现（`binding_bufs` 每调用 clear 设计）；本次修复 2026-12-20。
