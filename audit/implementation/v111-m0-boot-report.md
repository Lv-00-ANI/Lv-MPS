# lv-MPS M0.B0 装载 / Stage-0 / 映像 / git 实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-14：M0.B0 内核 C 插件 loader、ProgramImage/制品/开发发布规则、Stage-0 启动/选择/校验/初始材料装载/commit/abort、git CLI 只读封装 |
| 执行者 | m0-boot |
| 日期 | 2026-12-18 |
| 状态 | **实现与实现侧测试完成，待 lead 复跑与独立验证**；未提交、未推送；不声称 M0 出口/MPS 通过 |
| 依据 | AGENTS.md；P-013（D1/D5/D9）；D13 v1.11；架构报告 §3.4/§4/§5/§6/§15/§18/§19；`audit/implementation/v111-implementation-plan.md`；M0 契约与冻结审核记录；O5 装载 oracle 对齐注记；`tests/v111/README.md` |
| 写区 | `src/v111/boot/**`、`src/v111/internal/boot/**`、`tests/v111/unit/loader_*`、`image_*`、`boot_*`、`git_*`、`tests/v111/negative/{loader,boot,git,image}_*`、`tests/v111/adversarial/{loader,boot}_*`、`tests/v111/fixtures/loader_*`（按 m0-contract 的 fixtures 约定）、本报告 |
| 未改动 | `include/lvmps/**`（git.h 的 L0-01 契约变更由 lead 裁定、L0 落盘，本代理未改）、`Makefile`、`scripts/**`、`tests/v111/harness/**`、旧 `src/tests/examples`、`external/`、D13/提案正文；未执行 `git commit/push/reset/checkout` |

## 0 结论摘要

1. 已实现 4 个真实模块 + 1 个内部头：
   - `src/v111/boot/plugin_loader.c`：内核 C 插件 loader（dlopen、入口符号、描述符/ABI/id-hash/期望值/机制能力位校验、Cell CREATED→LOADING→READY、init 失败仍调用 fini、fini 失败可重试、装载记录/墓碑、用户角色 M0 拒绝、回调不在 loader 锁内、无假桩）。
   - `src/v111/boot/image.c`：ProgramImage 记录级校验（受信 commit 精确匹配、开发强制无签名/发布需签名引用且**不验签**、格式/ABI/codec/type-schema、制品相对名与 SHA-256 digest 值存在性）。
   - `src/v111/boot/boot.c`：Stage-0 状态机（SELECTED→VERIFYING→STAGING→CHECKED→COMMITTED→ACTIVE；REJECTED/FAILED/ABORTED），初始材料装载与清理、commit 仅计 ACTIVE 初始插件、commit 后拒绝 abort、M0 只记 A0。
   - `src/v111/boot/git_cli.c`：只读 git 供给原语（resolve/verify_commit/read_file/is_repo；系统 `git` CLI、无 shell、不读工作树、不改历史、不判签名/信任；SHA-1/SHA-256）。
   - `src/v111/internal/boot/boot_internal.h`：仅内部共享的 diag/错误归一/相对路径/映像校验声明。
2. 已落盘真实测试与夹具：7 个 unit（loader 4、image 1、boot 1、git 1）、4 个 negative、2 个 adversarial、21 个真实合成插件 `.c` 夹具（经 `tests/v111/fixtures/*.c` 自动编为 `.so`）。所有测试断言真实行为与精确错误/原因；负例遵循 `LVMPS-NEG` 协议。
3. WSL 实跑（独立 BUILD `/var/tmp/lv-mps-m0-boot-final`，2026-12-18）：`make v111-test` **43/43 PASS**（unit 17/17、negative 17/17、adversarial 9/9；含 A lane 与其它 lane 测试），`V111_TEST_EXIT=0`；`make v111-harness` 14/14 PASS；`make check-ascii` 45 文件 OK。本 lane 自有测试检查数：unit 1889 checks、adversarial 162 checks、negative 4 项精确拒绝。
4. 契约变更：实施中发现 `lvmps_git_read_file` 按值传 `lv_bytes_out` 与 common.h “cap 不足时回写 required len” 契约矛盾，已报 lead；lead 裁定 (b) 改为 `lv_bytes_out *out`，由 L0 落盘（git.h L0-01，登记于 `audit/implementation/v111-m0-contract-review.md`）。本实现与测试已同步为指针语义，并验证 cap 不足零写入、`out->len=required`、NULL out 拒绝。
5. 未完成/未覆盖（详见 §9）：A1–A3、旧代保留/回滚、git 写入/段归档、真实签名校验/制品内容 digest 校验、Stage-0 监督/重启/多进程、内核更新替换与依赖激活（M3/M6c）、完整初始材料（M1）、故障事实与 Stage-0 联动、断电耐久、TSan/ASan/性能、MPS 整项。**不宣称 M0 出口或任何 MPS 通过；独立验证由 m0-verifier 另行给出。**

## 1 契约与设计依据

- 公共 ABI 唯一声明点 `include/lvmps/` 已由 lead 冻结；本实现只用公共头，不暴露内部可变对象给插件。loader 向插件提供的 env 仅含公共字段（cell、instance arena、handles、cells、gate、faults、judge、只读机制表、身份/版本）。
- 本轮唯一公共头变更：`git.h` 的 `lvmps_git_read_file` 末段由 `lv_bytes_out out` 改为 `lv_bytes_out *out`（L0-01，lead 裁定）。本代理未改公共头；实现/测试/报告按新签名对齐。
- 设计红线对齐：
  - loader 是供给原语：不判授权/类型/业务顺序；不提供 M0 替换入口；依赖仅做形状校验，不激活（M3/M6c）。
  - 初始材料从受信映像经 loader 装载，kernel 角色；候选不自证不在 M0（A0 仅记录可加载）。
  - 开发版强制无签名、发布版需签名引用，但**不验证签名、不把签名存在当信任**；不读未提交工作树（boot 不访问仓库；git 只读 commit 对象）。
  - 失败关闭：缺失/损坏/不可用/预算/版本不符不产生效果；错误路径与成功路径同样显式；未知数值不解释为成功。
  - 回调不在锁内：loader 的 init/fini 不在 loader 互斥锁内；CellCore 操作使用其自身短临界区；boot 操作串行化（见 §4.5）。

## 2 交付文件

| 文件 | 行/字节 | 职责 |
|---|---:|---|
| `src/v111/boot/plugin_loader.c` | 1100 / 44466 | 内核插件 loader 与装载记录 |
| `src/v111/boot/boot.c` | 516 / 19304 | Stage-0 boot attempt 状态机与初始材料清理 |
| `src/v111/boot/git_cli.c` | 570 / 21273 | 只读 git CLI 供给原语 |
| `src/v111/boot/image.c` | 167 / 8170 | ProgramImage 校验（base + A0 artifacts） |
| `src/v111/internal/boot/boot_internal.h` | 164 / 5278 | 内部 diag/错误归一/相对路径/映像校验声明 |
| `tests/v111/unit/loader_basic.c` | 516 / 19566 | loader 正例、记录、Cell、重复 id、容量、用户角色、实存子 Cell 阻塞 unload |
| `tests/v111/unit/loader_failure.c` | 319 / 13092 | 描述符/ABI/元数据/符号/期望值/机制缺失/init 失败与 fini 清理 |
| `tests/v111/unit/loader_cleanup.c` | 206 / 8163 | init 失败 + fini 失败重试、unload fini 失败重试、失败 id 复用 |
| `tests/v111/unit/loader_nolock.c` | 222 / 7081 | init/fini 阻塞期间并发 loader 查询不阻塞（锁外回调） |
| `tests/v111/unit/image_rules.c` | 432 / 17266 | commit 钉定、开发/发布规则（不验签）、版本、制品/digest、阶段守卫 |
| `tests/v111/unit/boot_stage0.c` | 472 / 18262 | 正向状态机、A0-only、阶段守卫、load 失败清理、abort 重试、外部 unload 阻断 commit |
| `tests/v111/unit/git_readonly.c` | 498 / 17778 | 真实临时仓库（SHA-1/SHA-256）上的 resolve/verify/read/is_repo、路径逃逸、选项注入、工作树不可见 |
| `tests/v111/unit/boot_test_util.h` | 269 / 7479 | 测试断言、临时目录、文件/轨迹、无 shell 运行与输出捕获 |
| `tests/v111/unit/boot_env_util.h` | 138 / 4023 | 真实 arena/CellCore/handle 表/机制表/loader 测试环境与映像构造 |
| `tests/v111/negative/{loader_user_role,boot_untrusted_commit,git_path_escape,image_release_unsigned}.c` | 72/86/108/60 | 负例（LVMPS-NEG 协议，exit=1，精确 reason） |
| `tests/v111/adversarial/{loader_concurrency,boot_tamper_image}.c` | 392/324 | 并发/容量/单次 fini 竞争；select 后篡改与外部 unload |
| `tests/v111/fixtures/loader_*.c` + `loader_fixture_common.h` | 21 个 .c + 1 头 | 真实合成内核插件夹具（见 §6.2） |

> 注：`tests/v111/fixtures/loader_*` 是按 m0-contract 的 `tests/v111/fixtures/*.c → .so` 约定放置；任务书写区列出的是 unit 前缀，但 fixtures 目录是构建 owner 指定的夹具位置，命名带本 lane 前缀避免冲突。

## 3 内核 C 插件 loader

### 3.1 状态与记录语义

- loader 由 `lvmps_plugin_loader_create` 在调用方 arena 内创建；记录表固定 `max_plugins` 槽（含失败尝试），load id 单调非零。
- 每次 load 先在 loader 锁内**预留记录槽**，之后才调用任何外部代码；`dlopen`/入口函数/init/fini/`dlclose` 与 CellCore 调用均在 loader 锁外。
- 记录状态：`LOADING → ACTIVE`（成功）；失败为 `FAILED`；卸载路径 `UNLOADING → UNLOAD_FAILED → UNLOADED`（或直接 `UNLOADED`）。
- **失败记录**：预留槽之后的所有失败（USER 角色、dlopen/符号、元数据/ABI/期望值/机制、重复 id、arena 不足、Cell 创建/转换、init 失败）都会留下一条 `FAILED` 记录（表满除外），`last_error/reason` 精确记录原因；`count` 统计所有记录（含失败与已卸载），记录不因卸载删除。表满返回 `LV_E_POOL_FULL` 且不新增记录。
- **id 占用与复用**：仅 `LOADING/ACTIVE/UNLOADING/UNLOAD_FAILED` 占用 plugin_id；`FAILED`（清理完成或待清理）与 `UNLOADED` 不占用。重复活动 id 以 `LV_E_TYPE_MISMATCH` 拒绝，原记录保持不变；失败/已卸载 id 可再次装载。M0 不提供替换入口（`spec.flags` 必须为 0；替换属 M3/M6c）。
- 重复 id 的失败记录保留**被尝试的** plugin_id/version/kind（审计可观察），但 Cell 为零。
- **Cell 状态**：成功 = `CREATED→LOADING→READY`（loader 保持 READY；meta loader 在 M3 激活后转 RUNNING）；init 失败且 fini 成功 = `LOADING→FAILED→DESTROYED`；init 失败且 fini 失败 = 保持 `FAILED`（记录 `FAILED|FINI_FAILED`）；卸载时先 `READY/RUNNING→DRAINING→DRAINED`，fini 失败保持 `DRAINED`，重试成功再 `DESTROYED`。
- **实例 arena**：每次进入 init 前从 loader arena 划出 64 KiB 对齐块并 `lvmps_arena_create` 作为 `env.arena`；不回收（由 `max_plugins` 有界）。loader arena 的全部分配在 loader 锁内进行（arena 单属主）。
- **无锁回调**：init/fini 期间记录可被其他线程观察到 `LOADING/UNLOADING` 与 Cell 对应状态；`loader_count/get` 在回调阻塞时立即返回（见 `loader_nolock` 与 `loader_concurrency`）。init/fini 内可重入调用 loader 查询而不会自锁。
- **init/fini 清理**：init 返回非 OK 时仍以 init 留下的 `instance_state` 调用 fini；init 返回未知数值错误归一为 `LV_E_INTERNAL`（绝不成功）。fini 可空；fini 失败保留 `.so` 打开与实例状态以便重试；`unload` 按 load_id 重试，成功后才 `dlclose` 并转 `UNLOADED`。
- **卸载阻塞**：ACTIVE 卸载要求 Cell 无在途/预留且无**存活**子 Cell（历史 DESTROYED 子 Cell 不阻塞）；否则返回 `LV_E_DRAINING` 且记录恢复 ACTIVE、fini 不调用。子 Cell 在途/预留由 CellCore 快照观察（gate 联调由 A lane 覆盖）。
- **并发**：两个线程同时 unload 同一 load_id，只有一个能认领（`ACTIVE→UNLOADING`），另一个返回 `LV_E_NOT_READY`；若先者 fini 失败进入 `UNLOAD_FAILED`，后者可合法重试 fini 并完成清理（见 adversarial 测试的两种合法交错）。同一记录不会并发执行两次 fini。

### 3.2 错误/原因映射（实现契约，供独立验证对齐）

| 场景 | 返回 `lv_err` | `lv_diag.reason` / 记录 reason |
|---|---|---|
| 参数非法（NULL/空路径/spec flags/reserved/非法 role 枚举/max_inflight<1/畸形 parent） | `LV_E_INTERNAL` | `INTERNAL`；不产生记录 |
| role=USER（M0） | `LV_E_OUT_OF_SCOPE` | `OUT_OF_SCOPE`；FAILED 记录，无 Cell，不 dlopen/init |
| 记录表满 | `LV_E_POOL_FULL` | `CAPACITY`；无新记录 |
| dlopen 失败 / 入口符号缺失 | `LV_E_NOT_READY` | `NOT_READY`；FAILED 记录，无 Cell |
| 入口返回 NULL 描述符 | `LV_E_TYPE_MISMATCH` | `TYPE_MISMATCH` |
| api_version 不符 / ABI 不兼容 | `LV_E_TYPE_MISMATCH` | `ABI_INCOMPATIBLE` |
| kind 非法 / flags≠0 / version=0 / id 缺失或空 / id-hash 不符 / init 为空 / 依赖列表畸形 | `LV_E_TYPE_MISMATCH` | `TYPE_MISMATCH` |
| expected_id / expected_id_hash 不符 | `LV_E_TYPE_MISMATCH` | `TYPE_MISMATCH` |
| expected_version 不符 | `LV_E_TYPE_MISMATCH` | `VERSION_MISMATCH` |
| required_mechanisms 不被机制表满足 | `LV_E_NOT_READY` | `MISSING_COVERAGE` |
| 重复活动 plugin_id | `LV_E_TYPE_MISMATCH` | `TYPE_MISMATCH`；FAILED 记录保留被尝试身份；原记录不变 |
| loader arena 不足（id 拷贝/实例 arena） | `LV_E_ARENA_FULL` | `CAPACITY` |
| Cell 创建/转换失败 | 传播原错误 | `lvmps_boot_reason_for_err` 映射 |
| init 失败 | init 返回码（已知闭集；未知→`LV_E_INTERNAL`） | 对应 reason；仍调用 fini |
| 卸载未知 load_id | `LV_E_STALE_HANDLE` | `HANDLE_STALE` |
| 卸载 ACTIVE 但有在途/预留/存活子 Cell | `LV_E_DRAINING` | `NOT_READY`；记录恢复 ACTIVE，不调用 fini |
| 卸载 fini 失败 | fini 返回码（未知→`LV_E_INTERNAL`） | 对应 reason；`UNLOAD_FAILED|FINI_FAILED`，Cell DRAINED |
| 卸载 FAILED 且无 FINI_FAILED / UNLOADED / LOADING / UNLOADING | `LV_E_NOT_READY` | `NOT_READY` |
| FAILED|FINI_FAILED 重试成功 | `LV_OK` | 记录 UNLOADED、flags 清 0，保留原 init 错误于 `last_error` |
| get/count/loader 指针非法 | `LV_E_INTERNAL` | — |

### 3.3 未实现/边界

- 依赖激活、拓扑装载、替换/升级、内核授权绑定、类型/检查/处置绑定均不在 loader（M3/M6c 由 meta loader/内核授权/gate 负责）；`dependencies` 仅校验非空形状。
- 用户插件 ABI/用户 loader 不在 M0；USER 角色直接拒绝。
- 记录不持久化（loader 为进程内供给原语；M6c 自举记录另建）。

## 4 ProgramImage 与 Stage-0

### 4.1 映像规则（`image.c`，经 `boot_select/verify_image` 观察）

- **commit 钉定**：`image.commit` 必须非空且与 `trusted_commit` 逐字节相等；不匹配 → `LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE`。boot 在 create 时把 trusted_commit 复制进自身 arena，select 后篡改调用方缓冲不影响钉定；verify 时重新校验 commit 与全部 base 规则（防 select 后篡改借用字符串）。
- **开发/发布规则（只校验关系，不验签）**：
  - flags 只能恰为 `DEV_UNSIGNED` 或 `RELEASE_SIGNED` 之一；保留位必须为 0；
  - dev：`signature_ref` 必须为 NULL（强制无签名）；
  - release：`signature_ref` 必须非 NULL 且非空（只要求引用存在，**不读取/不校验签名内容**）；
  - 违反 → `LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE`。测试用无效签名引用仍通过 A0，证明不验签。
- **版本**：`image_format == LVMPS_IMAGE_FORMAT_VERSION`、`codec_version == LVMPS_CODEC_VERSION`、`type_schema_version == LVMPS_TYPE_SCHEMA_VERSION`（不符 → `LV_E_TYPE_MISMATCH/VERSION_MISMATCH`）；ABI 用 `lvmps_abi_compatible(host, image)`（同 major 且 host minor ≥ image minor；不符 → `LV_E_TYPE_MISMATCH/ABI_INCOMPATIBLE`）。不按版本号大小推定兼容。
- **A0 制品**（仅 `verify_image`）：制品列表非空；每个 name 非空、相对、无 `..` 分量（`a..b` 与空格允许；绝对/逃逸 → `LV_E_OUT_OF_SCOPE`）；digest.algorithm 必须为 SHA-256 且 reserved=0（否则 `LV_E_TYPE_MISMATCH`）；digest 全零视为缺失（`LV_E_NOT_READY/MISSING_COVERAGE`）。
- **明确未做**：不验证签名；不读取/比对制品字节与 digest（M0 无制品存储/定位器；A0 只校验清单与 digest 字段存在性）；不访问仓库/工作树（`image.repo` 可为不存在的路径）；`manifest_root/compat_manifest/repo` 允许为空（M0 不解释）；A1–A3 不运行、不置位。

### 4.2 Stage-0 状态机

```text
create → SELECTED
select: SELECTED → VERIFYING（失败 → REJECTED）
verify_image: VERIFYING → STAGING（成功置 A0；失败 → REJECTED，checks_failed|=A0）
load_initial: STAGING（成功保持 STAGING；失败 → FAILED）
commit: STAGING → CHECKED → COMMITTED → ACTIVE（需 ≥1 个 ACTIVE 初始插件且 A0 通过）
abort: 任意 COMMITTED 之前阶段 → ABORTED；COMMITTED/ACTIVE → E_NOT_READY
```

- `checks_passed` 只含 `LV_BOOT_CHECK_A0`；A1–A3 永不置位；commit 不改变 check 位。`checks_failed` 仅在 A0 校验失败时含 A0。
- 阶段不符的调用（如 verify 于 SELECTED、load_initial 于 VERIFYING、commit 于 ACTIVE）返回 `LV_E_NOT_READY` 且**不改变阶段**；参数非法（NULL boot/path/spec 等）返回 `LV_E_INTERNAL` 且不改变阶段（前置条件无副作用）。
- `select` 失败 → REJECTED；`verify` 失败 → REJECTED；`load_initial` 失败（角色/加载/arena）→ FAILED；STAGING 下零初始插件 commit → FAILED；commit 成功 → ACTIVE。
- `abort`：SELECTED/VERIFYING/STAGING/CHECKED/REJECTED/FAILED → ABORTED；ABORTED 幂等并重试未完成清理；COMMITTED/ACTIVE 返回 `LV_E_NOT_READY` 且不清理、不改阶段。
- `status` 返回快照：`image_commit` 指向借用的 image.commit（调用方须保持其存活，按 boot.h）；`old_image_commit/rules_ref/kernel_auth_ref` 为 NULL（M6c）；`evidence` 为空；`started_at` 于 create 记录，`updated_at` 随每次操作刷新。

### 4.3 初始材料装载与清理

- `load_initial` 只接受 `STAGING` 与 KERNEL 角色；USER/其它角色 → `LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE`、阶段 FAILED、不触碰 loader（无记录、无 Cell）、清理已装载项。
- 成功装载的插件以 load_id 记入 boot 的 arena 链表（节点在调用 loader 之前预留，避免“装载成功却记不下”的泄漏）；初始插件可多个，按装载顺序入栈，清理按 LIFO。
- **装载失败**：阶段 → FAILED，返回 loader 原错误与 diag；尝试卸载此前已装载的初始插件（逆序）；卸载失败的保留在链表，供后续 `abort` 重试。
- **commit**：先 prune（经 `loader_get` 复核每个初始插件仍为 ACTIVE；外部已卸载/失效项剔除），要求至少一个 ACTIVE 初始插件且 A0 已通过；否则阶段 → FAILED 并返回 `LV_E_NOT_READY`（缺 A0 时 reason=MISSING_COVERAGE）。成功后阶段 CHECKED→COMMITTED→ACTIVE。
- **abort 清理**：对链表逐项 `loader_unload`；成功项移除；失败项保留并返回首个清理错误（阶段仍置 ABORTED、`last_error=清理错误`），再次 `abort` 重试剩余项；全部清理后返回 OK。清理失败不会把已失败插件谎报为成功。
- loader 将插件 Cell 留在 READY；boot commit 不把 Cell 转 RUNNING（由 M3 meta loader/激活负责）。boot 不写故障事实（`faults` 允许 NULL；M0 boot 失败记录在 `lv_boot_attempt`；fault 记录需有效 subject cell，属 M6a 联动，未冒充）。
- **并发/锁**：boot 操作由内部互斥锁串行化（Stage-0 为单线程监督者）。boot 锁内会调用 loader（loader 回调不在 loader 锁内）；插件 env 不暴露 boot 指针，无公开 boot 回调可从插件到达。loader 自身的无锁回调由 loader 测试单独验证。此取舍在报告登记。

### 4.4 错误映射（boot/image）

| 场景 | 返回 | diag/attempt reason | 阶段 |
|---|---|---|---|
| create 参数非法 | `LV_E_INTERNAL` | — | — |
| create 机制表 api 不符 / 结构过短 | `LV_E_TYPE_MISMATCH` / `LV_E_INTERNAL` | — | — |
| select 参数 NULL | `LV_E_INTERNAL` | `INTERNAL` | 不变（SELECTED） |
| select/verify 阶段不符 | `LV_E_NOT_READY` | `NOT_READY` | 不变 |
| commit 缺失/为空 | `LV_E_INTERNAL` | `INTERNAL` | REJECTED |
| commit ≠ trusted | `LV_E_OUT_OF_SCOPE` | `OUT_OF_SCOPE` | REJECTED |
| 标志/签名引用不一致、保留位 | `LV_E_OUT_OF_SCOPE` | `OUT_OF_SCOPE` | REJECTED |
| 格式/codec/schema 不符 | `LV_E_TYPE_MISMATCH` | `VERSION_MISMATCH` | REJECTED |
| ABI 不兼容 | `LV_E_TYPE_MISMATCH` | `ABI_INCOMPATIBLE` | REJECTED |
| 制品列表空/NULL、digest 全零 | `LV_E_NOT_READY` | `MISSING_COVERAGE` | REJECTED（verify） |
| 制品名缺失/空 | `LV_E_INTERNAL` | `INTERNAL` | REJECTED（verify） |
| 制品名绝对/含 `..` | `LV_E_OUT_OF_SCOPE` | `OUT_OF_SCOPE` | REJECTED（verify） |
| digest 算法非 SHA-256 / reserved≠0 | `LV_E_TYPE_MISMATCH` | `TYPE_MISMATCH` | REJECTED（verify） |
| load_initial 参数非法 | `LV_E_INTERNAL` | `INTERNAL` | 不变 |
| load_initial 阶段不符 | `LV_E_NOT_READY` | `NOT_READY` | 不变 |
| load_initial 非 KERNEL 角色 | `LV_E_OUT_OF_SCOPE` | `OUT_OF_SCOPE` | FAILED |
| load_initial loader 失败 | 传播 | loader diag | FAILED |
| load_initial 记录节点 arena 不足 | `LV_E_ARENA_FULL` | `CAPACITY` | FAILED |
| commit 零 ACTIVE 初始插件 | `LV_E_NOT_READY` | `NOT_READY` | FAILED |
| commit 缺 A0 | `LV_E_NOT_READY` | `MISSING_COVERAGE` | FAILED |
| abort 于 COMMITTED/ACTIVE | `LV_E_NOT_READY` | `NOT_READY` | 不变 |
| abort 清理失败 | 清理错误 | 对应 reason | ABORTED（可重试） |

## 5 git CLI 只读封装

- 调用方式：`posix_spawnp("git", ...)`，argv 直传（无 shell）；全局参数 `--no-optional-locks -C <repo>`，只读子命令 `rev-parse`/`cat-file`；stderr 丢弃；stdout 有界捕获。
- 命令：
  - `resolve`：`git ... rev-parse --verify --quiet --end-of-options <rev>^{commit}`；输出必须为 40/64 位小写十六进制；`--end-of-options` 使 `--help` 等以 `-` 开头的 revision 被当作 revision 而非选项（实测返回 `E_STALE_HANDLE`）。
  - `verify_commit`：同一 commit 解析；只验证对象存在且为 commit，不验签。
  - `read_file`：先解析 commit 为不可变 oid；校验相对路径；`cat-file -t <oid>:<path>` 必须为 `blob`；`cat-file -s` 取所需字节数；仅当 `cap >= required` 时 `cat-file blob` 写入调用方缓冲；二进制安全。读取只针对 commit 对象，**不读工作树**（脏工作树修改/未跟踪文件不可见）。
  - `is_repo`：`git ... rev-parse --git-dir`；非仓库是答案（`LV_OK` + false），git 不可执行是错误（`LV_E_NOT_READY` + false）。
- 输出契约（L0-01 后）：`lv_bytes_out *out` 必须非 NULL；`out->len` 成功时为实际长度；cap 不足时**零写入**、`out->len=required`、返回 `LV_E_ARENA_FULL/CAPACITY`；`out->buf==NULL && cap>0` 或 `out==NULL` → `LV_E_INTERNAL`（`out->len` 清零）。cap=0 且文件为空 → 成功。
- 错误映射：spawn/exec 失败 → `LV_E_NOT_READY/NOT_READY`；非仓库、未知 commit、路径不存在、非 blob、非 commit → `LV_E_STALE_HANDLE/HANDLE_STALE`；绝对路径或含 `..` 分量 → `LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE`（在任何 git 读取前拒绝）；git 输出畸形/尺寸不一致/溢出 → `LV_E_INTERNAL`；参数非法 → `LV_E_INTERNAL`。
- 已实测 SHA-1 与 SHA-256 仓库（git 2.34.1 支持 `init --object-format=sha256`）；注解 tag 经 `^{commit}` 解析到 commit；`HEAD^{tree}`/tree oid 不能作为 commit 通过。
- 只读边界：不写 commit/分支/tag/段，不改历史，不判签名/信任；写入与段归档属 M6b。

## 6 测试与夹具

### 6.1 测试清单与检查数

| 套件/文件 | 检查数 | 覆盖要点 |
|---|---:|---|
| unit/loader_basic | 203 | create 参数/机制表校验；正例记录/身份/hash/version/kind/state/cell READY；get/count/未知 id；unload 后 DESTROYED/UNLOADED/不可重复卸载；多插件；USER 角色拒绝；参数非法无副作用；缺路径 FAILED 记录；重复活动 id 拒绝且原记录不变、卸载后可重装；表满 `E_POOL_FULL`（含失败尝试占容量）；存活子 Cell 阻塞 unload、销毁后放行 |
| unit/loader_failure | 694 | ABI/API/hash/id/kind/flags/version/deps/init/缺入口符号/期望 id、hash、version；缺机制（无能力表）vs 有能力表（真实 `lvmps_clock_mono` 经机制表调用）；init 失败仍 fini（状态指针到达 fini）、Cell DESTROYED、无 ACTIVE/LOADING 残留；未知 init 错误归一 `E_INTERNAL` |
| unit/loader_cleanup | 82 | init 失败 + fini 失败：记录 FAILED|FINI_FAILED、Cell FAILED、`unload` 重试 fini 成功→UNLOADED/DESTROYED、保留原 init 错误；unload fini 失败：UNLOAD_FAILED/DRAINED→重试成功；失败 id 可复用 |
| unit/loader_nolock | 48 | 真实线程：init 阻塞时并发 count/get 立即返回（<1s；否则回调 4s 超时）；回调中记录/Cell 为 LOADING/UNLOADING；fini 阻塞时同样不持锁 |
| unit/image_rules | 561 | create 校验与初始状态；dev 正例（repo 不存在，证明不读工作树）；release 无效签名引用仍通过（不验签）；commit 不匹配/缺失；flags/签名引用全部非法组合；格式/ABI/codec/schema；空/缺制品、名缺失/空/绝对/含 `..`、digest 算法/reserved/全零；多制品坏项；合法 `a..b`/空格名；阶段守卫与 abort |
| unit/boot_stage0 | 186 | 完整正向流程（2 个初始插件）；A0-only；commit 后 abort 拒绝；各阶段守卫；零初始插件 commit→FAILED；缺路径/坏 ABI/用户角色/非法参数 load 失败；失败时已装载项被卸载；外部 unload 后 commit 拒绝；abort 清理失败可重试；REJECTED 后 abort |
| unit/git_readonly | 115 | 真实 SHA-1/SHA-256 临时仓库：is_repo（含子目录/非仓库/不存在/git 不可用子进程）；resolve/verify（tag/tree/未知/选项注入/非仓库）；read_file 多路径/空格/`a..b`/二进制/空文件/精确 cap/cap 不足零写入且 len=required/NULL out；绝对/逃逸路径；未知路径/目录/commit/非仓库；脏工作树与未跟踪文件不可见；选项注入；git 不可用映射 |
| negative 4 项 | 4 项精确拒绝 | `loader_user_role`（E_OUT_OF_SCOPE，无 init/Cell）；`boot_untrusted_commit`（E_OUT_OF_SCOPE，REJECTED，无 loader/Cell）；`git_path_escape`（E_OUT_OF_SCOPE，缓冲未写，对照 resolve 成功）；`image_release_unsigned`（E_OUT_OF_SCOPE，REJECTED，无 loader） |
| adversarial 2 项 | 162 | `loader_concurrency`：同 id 双线程恰一成功、一 TYPE_MISMATCH；容量 2 下 5 线程恰 2 成功/3 POOL_FULL、无多余 init；同 load_id 双线程卸载单次认领/fini 恰一次/合法交错后重试完成；成功卸载恰一 OK 且 fini 一次。`boot_tamper_image`：select 后改调用方 struct 不影响快照；select 后改 commit 字符串/制品 digest/制品名/签名引用均被 verify 拒绝；trusted_commit 快照；外部 unload 阻断 commit |
| **本 lane 合计** | **1889 + 162 + 4 负例** | 所有断言真实执行；无桩、无跳过、无假通过 |

### 6.2 合成插件夹具（21 个 `.so`，均由 Makefile 自动编译）

`loader_ok`（id kplug.test.ok v1）、`loader_ok_dup`（同 id v2）、`loader_ok_alt`、`loader_ok_reuse`（与 init-fail 同 id）、`loader_init_fail`、`loader_init_fail_fini_fail`、`loader_init_badcode`（init 返回闭集外 77）、`loader_unload_fini_fail`、`loader_bad_abi`、`loader_bad_api`、`loader_bad_hash`、`loader_bad_id`、`loader_bad_kind`、`loader_bad_flags`、`loader_bad_version`、`loader_bad_deps`、`loader_bad_init`、`loader_no_entry`、`loader_mech`（要求 `LV_MECH_CLOCK_MONO` 并真实调用）、`loader_block_init`、`loader_block_fini`。

夹具通过环境变量 `LVMPS_TEST_TRACE` 记录 init/fini 顺序与状态指针（`LF_MAGIC`）证据，通过 `LVMPS_TEST_STARTED/ACK` 实现阻塞同步；不依赖内部头或 lib 链接（仅公共头）。fixture 编译由构建 owner 的规则关闭 `-Wno-unused-function -Wno-missing-prototypes`；本 lane 源码/测试全部在完整 `-Werror` 口径下零警告。

## 7 验证记录（WSL 实跑）

环境（2026-12-18）：Linux 6.18.33.2-microsoft-standard-WSL2 x86_64；GCC 11.4.0（Ubuntu 11.4.0-1ubuntu1~22.04.3）；GNU Make 4.3；git 2.34.1；Python 3.10.12；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；HEAD `e1f1a39dc7b5057e27a200eda804ed88c39ea408`（工作树 dirty，未提交）。完整日志：`/var/tmp/lv-mps-m0-boot-final.log`（环境、全量构建/测试输出）、`/var/tmp/lv-mps-m0-boot-final/`（独立 BUILD，未在仓库内）。

| # | 命令（WSL，仓库根） | 退出码 | 关键结果 |
|---:|---|---:|---|
| 1 | `make BUILD=/var/tmp/lv-mps-m0-boot-final v111-test` | 0 | `suites=unit:17/17,negative:17/17,adversarial:9/9 total=43 passed=43 failed=0`；含本 lane 7 unit、4 negative、2 adversarial；完整 `-Werror` 零警告 |
| 2 | `make BUILD=/var/tmp/lv-mps-m0-boot-final v111-harness` | 0 | `PASS: 14 build-system checks passed`（显式/自动源码发现、锁、独立 BUILD、clean、裸目标拒绝、runner 自检） |
| 3 | `make check-ascii` | 0 | `OK ascii: 45 files` |
| 4 | 直接运行本 lane 测试二进制（fixtures 来自 final BUILD） | 0 | unit 检查数：loader_basic 203、loader_failure 694、loader_cleanup 82、loader_nolock 48、image_rules 561、boot_stage0 186、git_readonly 115；adversarial：loader_concurrency 91、boot_tamper_image 71 |
| 5 | 直接运行 4 个 negative 二进制 | 1（约定） | 均输出唯一 `LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0` |
| 6 | 开发期直接编译（`cc -std=c17 -Wall -Wextra -Werror -Iinclude -Isrc/v111 -pthread` + 链接 `liblvmps_v111.a -ldl -lm`） | 0 | 用于快速迭代；最终以 #1 的独立 BUILD 为准 |

> 证据边界：以上为**实现侧**测试/构建证据；不替代 m0-verifier 的独立验证，不构成 MPS 通过或 M0 出口结论。旧 309 项未参与、未计为证据。

## 8 契约问题、裁定与实现期决策（需 lead/verifier 知悉）

1. **`lvmps_git_read_file` 输出参数（已裁定 b，L0-01）**：原冻结签名按值传 `lv_bytes_out out`，与 common.h “cap 不足时 callee 设置 len=required” 无法同时成立（callee 不能回写调用方结构）。已报 lead；lead 裁定改为 `lv_bytes_out *out`，由 L0 落盘并登记于 `v111-m0-contract-review.md`。本实现/测试已对齐并验证：cap 不足零写入、`out->len=required`、NULL out → `LV_E_INTERNAL`、`out->buf==NULL && cap>0` → `LV_E_INTERNAL`。旧按值调用方需同步更新。
2. **错误码选择（未在公共头逐项钉死，建议 verifier 按本表对齐）**：
   - 映像 commit 不匹配、开发/发布标志/签名引用不一致、制品路径逃逸 → `E_OUT_OF_SCOPE`（reason `OUT_OF_SCOPE`）；
   - 格式/codec/schema 不符 → `E_TYPE_MISMATCH` + `VERSION_MISMATCH`；ABI 不兼容 → `E_TYPE_MISMATCH` + `ABI_INCOMPATIBLE`；
   - 空制品/全零 digest → `E_NOT_READY` + `MISSING_COVERAGE`；
   - loader 缺机制 → `E_NOT_READY` + `MISSING_COVERAGE`（与 O5 对齐注记“缺机制→E_NOT_READY”一致）；期望 id/hash/version 不符 → `E_TYPE_MISMATCH`（version 用 `VERSION_MISMATCH` reason），与 O5 对齐注记一致；
   - 卸载被在途/存活子 Cell 阻塞 → `E_DRAINING` + `NOT_READY`。
3. **失败记录语义**：按 plugin.h 与 O5 对齐注记，load 失败存 `FAILED` 记录、`count` 含失败尝试；`unload` 按 `load_id`；`FAILED` 且无 `FINI_FAILED` 的记录再次 unload 返回 `E_NOT_READY`；`FAILED|FINI_FAILED` 可重试。USER 角色也存 FAILED 记录（无 id、无 Cell、无 init）；若独立验证期望 USER 拒绝不占记录，请 lead 裁定后调整（当前按“所有失败尝试可审计”实现）。
4. **重复活动 id**：拒绝为 `E_TYPE_MISMATCH`，失败记录保留被尝试身份；原活动记录不受影响。M0 无替换入口。
5. **A0 digest 语义**：M0 校验“列表非空 + 名称相对合法 + algorithm=SHA-256 + reserved=0 + digest 值非全零”；**不**比对制品字节与 digest（无制品定位/存储；属 M6b）；不验证签名。若 verifier 以全零 digest 构造正例，将按“缺失 digest”被拒；建议正例使用非零 32 字节值。
6. **boot 锁与回调**：boot 操作串行化并在 boot 锁内调用 loader（init/fini 仍不在 loader 锁内）；插件 env 不含 boot 指针，无公开 boot 回调路径。若后续要求 boot 回调无锁，可再重构为锁外调用 + 状态预留。
7. **boot 失败清理**：load_initial 失败自动尝试卸载此前已装载项；失败项留给 abort 重试；abort 清理失败时阶段仍置 ABORTED、返回清理错误、`last_error` 记录最近错误，可再次 abort 重试。成功后 `last_error` 可能仍保留最近一次错误（阶段为准）。
8. **boot 不写故障事实**：M0 boot 失败记录于 `lv_boot_attempt`；`faults` 配置允许 NULL 且未使用（fault 记录要求有效 subject cell；完整故障/处置属 M6a）。
9. **插件 Cell 激活**：loader 留 READY；boot commit 不转 RUNNING；M3 meta loader 负责激活。
10. **测试/夹具位置**：`tests/v111/fixtures/loader_*` 与 `tests/v111/unit/boot_{test,env}_util.h` 为测试辅助；fixtures 21 个按构建 owner 约定自动编译。若构建规则变更，请同步。

## 9 未完成、未覆盖与残余（必须显式保留）

1. **A1–A3 与自举/更新**：未实现、未运行、未置位；候选自证/旧代保留/回滚/提交后新代属 M6c。boot 仅记录 A0。
2. **真实签名校验与信任**：不验签；发布签名引用只做存在性；真实发布清单/签名校验/GitHub Releases 属部署/发布脚本（外部未覆盖）。
3. **制品内容 digest 校验与制品定位**：M0 不读取制品文件、不比对 digest；A0 仅清单/字段级；制品定位/缓存/发布区属 M6b。
4. **git 写入与段归档**：commit/branch/tag/segment/回滚/归档未实现（M6b）；本实现只读。
5. **Stage-0 监督/重启/多进程**：lvmpsd、控制进程、旧代保留、元进程重建不在 M0；boot 为同进程骨架；无 boot destroy API（对象随 arena 生命周期）。
6. **依赖激活与替换**：loader 不激活 `dependencies`、不提供替换/升级/热替换；meta loader/内核授权/gate 绑定属 M3/M4/M6c。
7. **完整初始材料**：M0 只用合成夹具；`kplug.meta_loader/kernel_auth/type_system/decider_cic/base_*/constraint` 属 M1+。
8. **故障事实/处置联动**：boot/loader 不写 fault log；故障日志满、默认处置、outbox 联动属 M6a；loader 失败仅在记录/diag。
9. **性能/并发压力**：仅小规模并发（2–5 线程、barrier 同时启动）；未做 TSan/ASan、长时压力、优先级反转/公平性、锁等待分位；未测 `max_plugins` 大规模与 arena 精确耗尽边界（仅覆盖表满与常规 arena）。
10. **异常/边界未覆盖**：`dlclose` 失败、CellCore 在卸载中途异常转换、`lvmps_cell_core_children` 大数量（>16 子 Cell 走 malloc 分支）、SHA-256 仓库边界、git 超大文件/子模块/浅克隆/损坏仓库、并发 unload 与 load 同 id 的更多交错、boot 与 abort/load 并发竞态（boot 串行化未做并发压力）、`init` 部分失败后 fini 状态指针为空/非法、进程 fork 后 loader 状态。
11. **独立验证与 MPS**：未执行 MPS-01–54 全量证据；未做独立验证；不宣称 M0 出口通过。旧 309 项不计入。
12. **提交**：按规则未 commit/push；公共头 git.h 的 L0-01 变更由 L0 登记，最终提交需 lead 复核。

## 10 复跑命令

```sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 BUILD（ext4）
make BUILD=/var/tmp/lv-mps-m0-boot-final v111-test
make BUILD=/var/tmp/lv-mps-m0-boot-final v111-harness
make check-ascii

# 只跑本 lane 相关（可选；仍经锁）
make BUILD=/var/tmp/lv-mps-m0-boot-final v111-unit
make BUILD=/var/tmp/lv-mps-m0-boot-final v111-negative
make BUILD=/var/tmp/lv-mps-m0-boot-final v111-adversarial

# 单测直接运行（fixtures 在 BUILD/v111/tests/fixtures）
export LVMPS_V111_FIXTURE_DIR=/var/tmp/lv-mps-m0-boot-final/v111/tests/fixtures
/var/tmp/lv-mps-m0-boot-final/v111/tests/unit/loader_basic
/var/tmp/lv-mps-m0-boot-final/v111/tests/unit/boot_stage0
/var/tmp/lv-mps-m0-boot-final/v111/tests/unit/git_readonly
```

## 11 交付清单

- 实现：`src/v111/boot/{plugin_loader,boot,image,git_cli}.c`；`src/v111/internal/boot/boot_internal.h`。
- 单元测试：`tests/v111/unit/{loader_basic,loader_failure,loader_cleanup,loader_nolock,image_rules,boot_stage0,git_readonly}.c`；辅助头 `boot_test_util.h`、`boot_env_util.h`。
- 负例：`tests/v111/negative/{loader_user_role,boot_untrusted_commit,git_path_escape,image_release_unsigned}.c`。
- 对抗：`tests/v111/adversarial/{loader_concurrency,boot_tamper_image}.c`。
- 夹具：`tests/v111/fixtures/loader_*.c`（21 个）+ `loader_fixture_common.h`。
- 报告：本文件。
