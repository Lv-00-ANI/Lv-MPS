# lv-MPS · D13 v1.11 代码与测试基线审计

| 项 | 值 |
|---|---|
| 任务 | task-4 / T1 代码与测试基线审计 |
| 审计人 | code-auditor（只读审计子代理） |
| 日期 | 2026-12-18 |
| 审计对象 | 仓库 C:/Users/xingg/Desktop/lv-MPS；HEAD = e1f1a39dc7b5057e27a200eda804ed88c39ea408（2026-12-18 12:28 +08:00）；审计开始时工作树干净 |
| 设计权威 | docs/design/D13-engineering-design.md v1.11（第 1–20 章 + 附录 A–C + MPS-01–54）；AGENTS.md；PROJECT.md |
| 环境 | WSL2 Ubuntu，Linux 6.18.33.2-microsoft-standard-WSL2 x86_64；GCC 11.4.0；CPython 3.10.12；12 vCPU |
| 写区 | 仅 audit/implementation/v111-code-audit.md；未改源码/测试/构建脚本/生效文档/external；未 commit/push |
| 结论口径 | 本报告是“现状审计 + 重构输入”，不是 D13 v1.11 的验收通过报告 |

> 审计期间其他并行代理在 audit/implementation/ 下新增了 v111-env-baseline-*.log；这些文件不涉及 src/tests/Makefile/examples，不影响本报告的代码结论。

## 0. 结论摘要

1. **旧基线可构建、可复跑、全绿，但只证明旧规范 v1.2 的模块级行为。** 在独立副本 /var/tmp/lv-mps-audit-code-20261218 执行 make -j8 BUILD=... test：27 unit / 234 negative / 48 adversarial，failures: 0；make demo 输出 7、14、21；独立探针 value_contract 与 outbox_crash 通过。环境为 GCC 11.4.0 + CPython 3.10.12。
2. **当前代码是两座互不连通的实现岛，不是 D13 v1.11 的统一系统。** 旧岛（kernel/manifest/meta/plugin/bridge，约 17.7k 行）以 LV-MPS-ENG-SPEC-001@v1.2 为规范；新岛（src/runtime，约 1.8k 行）是 runtime.h 明示的“D13 v1.2 受信确定性值转换器配置”。旧 meta/blocks 不调用 plugin/host、bridge 或 dlopen；新 runtime 不调用旧 meta/handover/slots/plugin；两者只共用少量 kernel 原语（constraint、sync、store、report）和 CPython 嵌入代码。
3. **相对 D13 v1.11 / MPS-01–54，机制内核、内核插件化、授权插件、类型注册与检查插件、故障事实、受限/非受限模式、依赖视图与 epoch、贡献记录与选择性撤销、git 结构版本库、标准 C 插件装载、进程隔离均无实现或仅有原型。** 54 项中没有任何一项可按 v1.11 口径判定为“已验收”；最多可列出可复用原语与局部原型。
4. **测试数量具有误导性：309 项中 24 个单元、234 个负例、48 个对抗属于旧岛；新岛只有 3 个单元（test_runtime / test_protocols / test_cold_start），0 个负例、0 个对抗、0 个 outbox 测试。** tests/ 中没有任何 D13 的 MPS-01–54 标识（仅出现旧规格号 LV-MPS-ENG-SPEC-001@v1.2）。
5. **本次审计复现了两个代码级缺口：**（F1）handover 槽位在终态 unbind 后无法再次 bind/begin（slots.c 未清 e->ho；探针返回 E_NOT_READY=30）；（F2）runtime 的 prepare/fence/decide 路径在 fence/commit 时不重验授权与租约，租约已过期的 grant 仍可提交为新代（探针 fence=LV_OK、decide=LV_OK，之后 invoke 才返回 E_LEASE_EXPIRED=23）。两者均直接触及 D13 §10.2 / MPS-47。
6. **建议不要按旧架构“补齐”，而是先立机制内核与插件边界，再按内核插件/用户插件重建。** 旧代码中真正值得保留的是解析器、Schema 引擎与 49 份语料、三态报告与错误码语义、若干并发/身份/恢复/持久化原语、CPython 嵌入经验和负例/对抗测试方法；旧 ABI、旧七块单体、旧静态插件宿主、旧位掩码约束表示、旧提交日志与旧验收结论不应作为兼容目标。详见 §6–§9。

## 1. 审计范围、方法与证据等级

### 1.1 已读材料

- 规范：AGENTS.md、README.md、PROJECT.md；D13 v1.11 的 §3、§5、§6、§8、§9、§10、§11、§12、§13、§17–§20、附录 A/B/C（含 MPS-01–54 表）。
- 代码：src/ 全部 51 个 .c/.h 的头文件与函数清单；重点通读 runtime/cell.c、runtime/protocol.c、runtime/outbox.c、runtime/recover.c、runtime/loader.c、bridge/python_value.c、kernel/sync.c、kernel/store_fs.c 写入与 claim 路径、meta/slots.c 分发与换绑路径、meta/handover.c 并发模型、meta/blocks.h、kernel/store_internal.h、manifest/schema.h。
- 测试与脚本：tests/unit 27 个、tests/negative 234 个与 expected.json、tests/adversarial 48 个、tests/fixtures 49 份清单、scripts/run-tests.py、scripts/build-lock.sh、scripts/check-ascii.sh、Makefile、examples/ 全部。
- 既有审计材料：audit/implementation/progress-20261213.md、audit/final-acceptance.md、audit/verification/wsl-baseline.md、audit/verification/value_contract.c、audit/verification/outbox_crash.c、audit/debt.md、audit/spec-gaps.md 及相关报告（仅作事实与已知边界参考，不替代本次检查）。

### 1.2 方法

- 静态检查：模块清单、函数清单、include 依赖图、关键字检索（授权/检查插件/故障/模式/git/outbox/贡献/类型注册/CIC/执行域）、规范绑定注释统计、测试与 MPS 的对应关系。
- 动态检查：独立 WSL 副本构建与全量 test/demo；链接当前 liblvmps.a 复跑既有独立探针；另写两个只读探针验证 F1/F2（探针放在 /var/tmp 与临时目录，未写入仓库）。
- 证据等级：**【实跑】** 本次在独立副本执行并记录输出；**【探针】** 本次编译运行的一次性程序；**【静态】** 源码/测试/文档可定位证据；**【既有】** 历史日志或审计报告（仅作参考，不作为本次通过依据）。

### 1.3 不改动与隔离

- 所有构建在独立副本 /var/tmp/lv-mps-audit-code-20261218 完成，未在仓库内生成 build/ 或 .buildlock。
- 仅写入本报告；未修改 external/；未修改任何源码、测试、Makefile、脚本或生效文档；未 commit/push。

## 2. 现有模块清单与职责

### 2.1 目录级清单（行数为 .c/.h 或测试源码行数）

| 目录 | 文件数 | 行数 | 主要内容 | 规范绑定/定位 |
|---|---:|---:|---|---|
| src/kernel | 20 | 6,789 | arena、handle、registry、pool、constraint、sync、report、errors、effect、journal、recovery、store、store_fs | 33 个源码文件显式引用 LV-MPS-ENG-SPEC-001@v1.2 或 DOMAIN-1 |
| src/manifest | 3 | 3,448 | 受限 YAML/JSON 解析器、清单 Schema 校验器、语境 | 旧规格 §11.3/§11.4；D13 附录 A 字段大体沿用 |
| src/meta | 8 | 4,616 | 七块装载/卸载/激活/快照/自举；交接三阶段；槽位表 | 旧规格 §4、§8；与 runtime 不连通 |
| src/plugin | 2 | 752 | C 插件静态 vtable 宿主、三态生命周期、ABI 门 | 旧规格 §4.8；不是标准 .so 内核插件装载器 |
| src/bridge | 5 | 2,013 | 通用桥/引用计数；真实 CPython 桥；Python 值插件装载 | 旧规格 §4.4；Python 值插件为 runtime 服务 |
| src/runtime | 11 | 1,805 | 受信值转换器 Cell、任务、局部授权、协议子系统、outbox、冷重建、值插件装载 | runtime.h 明示“D13 v1.2”配置；不是 D13 v1.11 Cell |
| src（根头） | 2 | 142 | lv_mps.h（错误码/三态/句柄/生命周期/报告）、manifest.h | 论域类型；错误码闭集与 D13 附录 B 基本一致 |
| examples | 6 | 约 170 | C/Python 双向交接 ledger 示例 | 只覆盖值协议；无类型/授权插件/内核插件 |
| tests | 27+234+48 | 约 5.7 万 | 24 个旧岛单元 + 3 个 runtime 单元；234 负例；48 对抗；49 份清单语料 | 全部绑定旧规范；0 个 D13 MPS 标识 |
| scripts + Makefile | 8 | 约 8 KB | 构建锁、ASCII 检查、负例精确校验运行器 | 可用于新测试基线，但需改造 |

### 2.2 关键模块与职责

| 模块/文件 | 行数 | 职责与关键接口 | 现有测试 | 备注 |
|---|---:|---|---|---|
| kernel/arena.c | 100 | per-call arena，bump 分配，容量/对齐闭集 | test_arena 4708 | 可作为固定点 arena 候选；需重新定义线程/生命周期契约 |
| kernel/handle.c | 422 | 句柄表 (pool_epoch, rid, gen, type)；单 owner 线程；epoch 自动分配；跨表隔离 | test_handle 15563 | 有并发/ABA 测试；缺模式标记、父子派生、能力/类型绑定 |
| kernel/sync.c | 250 | 原子/互斥/读写锁/owner 断言；GCC __atomic；pthread | test_sync 140 | 全 SEQ_CST；无超时/条件变量/公平性；注释仍含 Windows 背景 |
| kernel/registry.c | 599 | 8 态生命周期表、END 三选一、模块组协议集分类；8 分片锁 | test_registry 1658 | 分类器不持有成员；无成员谓词；无类型/检查插件/授权绑定 |
| kernel/pool.c | 547 | Poolable 三谓词、句柄颁发/校验、四类 E_POOL_*；8 分片 | test_pool 26615 | 无父句柄级联、所有权转移、类型系统联动 |
| kernel/constraint.c | 491 | 不可变约束集（字符串键 + 64 位掩码）、逐键合并、来源、子集、judge、租约 | test_constraint 1034；27 负例 | 位语义无版本（旧 G24）；无路径/区间/类型派生；无模式 |
| kernel/effect.c + recovery.h + journal.c | 约 960 | 效果六元组/边界、2x2 恢复策略、探针、待定清单、四栏报告、内存日志 | test_effect 967、test_journal 6490、16+14 负例 | 语义可借鉴；无持久写者日志、贡献标识、故障事实、outbox 统一 |
| kernel/report.c + errors.c | 143 | 三态报告、I-R1/R2/R3、错误码/三态名 | test_report 2915、3 负例 | 可复用；需统一结果信封与故障/证据来源 |
| kernel/store.c + store_internal.h | 约 2,546 | 三段平面逻辑层：segments 提交对象/锚点、types-snapshot、instances、cache、重建/校验 | test_store 901、7 负例 | 自定义提交日志而非 git；单写者；类型快照是旧约束快照；无关键绑定/模式 |
| kernel/store_fs.c + store_fs.h | 531 | POSIX 文件系统绑定：独占暂存、fsync、原子发布、不可变对象、outbox claim、故障注入 | test_store_fs 359、3 负例 | 强候选复用；需按 D13 §12.2 逐项声明持久性/故障切面并扩展 |
| manifest/parse.c | 1,957 | 受限 YAML/JSON 解析；三态错误定位 | test_parse 2491、8 负例 | 可复用；需 D13 附录 A 新字段/内容地址/计划装配 |
| manifest/schema.c | 1,445 | 模块组 7 键、插件 20 键、语境引用、三态规则计数 | test_schema 956、test_schema_fixtures 49 份、15 负例 | 插件 20 键与 D13 A.2 基本对齐；缺成员谓词、类型快照、外部依赖、文件集合等 |
| meta/blocks.c + blocks.h | 约 2,457 | 七块：入口自检、模块组/插件装载、逆日志卸载、激活栅栏、自举序列化/接管、域表、快照 | test_blocks 515、10 负例 | 纯登记/状态机，不实际装载 C/Python 插件；无 Cell/类型/授权/检查插件 |
| meta/boot.c + boot.h | 约 336 | 五步自举状态机、A0–A3 记账、abort | test_boot 302、8 负例 | A2 仅外部布尔输入；无旧规则/旧内核授权/候选禁止自证/内核材料/映像 |
| meta/handover.c + handover.h | 约 1,156 | 三阶段交接、安全点、fence 单字 CAS、abort 快照、commit/destroy_old；每对象锁 | test_handover 6036、test_handover_corrupt 348、4 对抗 | 并发与不变量测试强；无类型/检查/授权兼容；未与 runtime 统一 |
| meta/slots.c + slots.h | 约 667 | 槽位唯一绑定、交接换绑、分发门、in-flight 记账；槽位锁 + 原子绑定字 | test_slots 1452、3 负例 | 发现 F1：终态 unbind 后不可复用；回调/解绑生命周期无 pin |
| plugin/host.c + plugin.h | 752 | 静态 vtable C 插件注册/ABI 门/init-call-fini-unregister、三态、重入保护 | test_plugin 416、22 负例、10 对抗 | 不是 D13 §18 的标准 .so 内核插件装载；无元数据/内核插件目录；与 meta 不连通 |
| bridge/bridge.c | 665 | 通用桥三约束、按句柄引用记账、attach/detach | test_bridge 533、29 负例、8 对抗 | 语言无关引用计数原型；缺真实语言对象/插件生命周期整合 |
| bridge/python_bridge.c | 1,086 | 真实 CPython 嵌入、GIL、handle 对象、refcount、C/Python 双向转移 | test_python_bridge 264、4 负例 | 与 python_value 是两套独立解释器初始化/收尾逻辑（风险） |
| bridge/python_value.c | 174 | 值插件 Python 装载：定义比对、accept/apply/fini 适配、GIL pin | 经 test_runtime/test_protocols/test_cold_start | 仅受信进程内解释器；无隔离/签名 |
| runtime/cell.c | 741 | 值协议 Cell：create/bind/spawn/stop/invoke/prepare/fence/decide/retire/close；局部约束、租约、配额、父子/服务、outbox 路由、单回调串行 | test_runtime、test_protocols、test_cold_start | 新岛核心；与 D13 Cell 角色/类型/授权插件/视图/贡献/故障均不同 |
| runtime/protocol.c | 438 | 协议定义登记、元策略/协议策略插件、publish/withdraw/succeed/attach/switch/detach、按依赖投影 active | test_protocols | 单一控制者串行；无内部锁；无槽位表集成；协议定义/实例/业务提供者未分离 |
| runtime/outbox.c | 216 | 外发意图/回执/补偿文件编码、独占 claim、读取、待定扫描、resolve/compensate | **0 个 make test 用例**；仅 audit/verification/outbox_crash.c 独立探针 | 状态机仅 intent/receipt/compensation；非内核 C 插件；无 armed/sent/unknown/pending 完整模型、无重试、无并发测试 |
| runtime/recover.c | 65 | 冷重建：从 types-snapshot/instances/cache 重建 Cp，校验缓存，attach 新 Cell | test_cold_start | 仅单进程冷启动；不恢复任务/授权/模式/绑定/故障；无映像/控制代 |
| runtime/loader.c | 72 | 值插件装载：dlopen 绝对路径 .so 的 lv_mps_value_v2 或 Python 值插件，定义/ABI 校验 | 经 runtime 测试 | 只识别值插件；无标准插件元数据/内核插件/信任隔离 |
| examples/ | 约 170 | ledger C/Python 双向交接示例、元策略/协议策略 | demo、test_runtime/test_protocols | 可作新验证样例的输入，但不能作为全量证据 |

## 3. 构建与测试基线实测

### 3.1 环境与命令【实跑】

~~~sh
# 独立副本（不触碰仓库工作区）
A=/var/tmp/lv-mps-audit-code-20261218
cp -a src tests examples scripts Makefile "$A"/
cd "$A"
make -j8 BUILD="$A/build" test
make -s BUILD="$A/build" demo
~~~

环境：Linux 6.18.33.2-microsoft-standard-WSL2 x86_64；gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0；Python 3.10.12；python3-config --embed --ldflags 可用；12 核；/var/tmp 空间充足。

### 3.2 结果【实跑】

| 项 | 结果 |
|---|---|
| 构建 | 成功；-Wall -Wextra -Werror -Wswitch-enum 下无编译告警/错误（日志中无 warning 行） |
| make test | exit 0；unit 27、negative 234、adversarial 48；failures: 0；耗时约 65 秒（12:37:37→12:38:42 +08:00） |
| make demo | exit 0；C generation=1 result=7；Python generation=2 result=14；C generation=3 result=21 |
| 独立探针 value_contract | 编译通过并输出 PASS: independent consumer: authority, isolation, rejection, rollback |
| 独立探针 outbox_crash | 编译通过并输出 PASS: crash after external send; one byte observed, no replay, receipt conflict refused |
| 独立副本 | /var/tmp/lv-mps-audit-code-20261218；日志 /var/tmp/lv-mps-audit-code-20261218/make-test.log、make-demo.log |

说明：value_contract.c 与 outbox_crash.c 位于 audit/verification/，**不在 make test 的 309 项内**；本次单独编译链接当前 liblvmps.a 复跑通过。

### 3.3 测试结构与覆盖

- 27 个单元测试：24 个属于旧岛（arena/handle/sync/registry/pool/constraint/effect/journal/report/parse/schema/blocks/boot/handover/handover_corrupt/integration_handover/slots/store/store_fs/plugin/bridge/python_bridge/headers 等），3 个属于新岛（test_runtime、test_protocols、test_cold_start）。逐项检查数与输出见附录 A。
- 234 个负例的模块分布（前缀）：bridge 29、constraint 27、plugin 22、registry 20、handover 16、effect 16、schema 15、pool 14、journal 14、blocks 10、parse 8、boot 8、store 7、handle 6、sync 6、pybridge 4、slots 3、storefs 3、report 3、arena 1、err 1、integration 1。**runtime/protocol/cell/outbox 为 0。**
- 48 个对抗测试：plugin 10、bridge 8、journal 7、effect 5、handover 4、handle 4、report 4、arena 3、boot 3。**runtime/protocol/cell/outbox 为 0。**
- 负例运行器 scripts/run-tests.py 精确校验退出码 1 且合并输出逐字等于 expected.json，超时/信号/无法启动不算通过；这是可保留的好纪律。但它只对负例做文本精确校验；单元/对抗只要求退出码 0，且不校验输出结构。
- 测试文件全部使用旧规格标识；grep 确认 tests/ 中 D13 MPS-01–54 编号出现 0 次。audit/verification/wsl-baseline.md 也只列到 MPS-01–27，全部“待复核”，并明示目标是 v1.2、不是发布报告。

### 3.4 对“全绿”的正确解读

**通过的部分：** 旧岛各模块在其自身契约下稳定；旧岛与 runtime 新岛的既有测试均通过；真实 CPython 3.10.12 嵌入可运行；示例可完成 C→Python→C 三代替换；FS 绑定与 outbox 崩溃切面探针可运行。

**不能据此推出的：** 不能推出 D13 v1.11 的任何 MPS 通过；不能推出旧岛与新岛组合后可运行（两者未集成）；不能推出内核插件化、授权插件、类型注册/检查、故障事实、模式、依赖视图、git、进程隔离、元进程重建等已实现；不能推出热路径性能上界、并发安全（无 TSan/竞态注入）、断电耐久（仅进程崩溃/IO 失败注入子集）。

### 3.5 构建/测试系统观察

- Makefile 用两级 wildcard 编译 src/*.c 与 src/*/*.c 为单一 liblvmps.a，测试逐个链接；便于快速起步，但**不能按机制内核/插件分层构建**，也无法阻止旧岛与新岛互相污染；测试全部链接 Python（PY_LIB），使非 Python 测试也依赖解释器开发包。
- 构建锁在仓库根 .buildlock，锁文件记录 PID；release 无条件 rm -rf 锁目录，未校验持有者，理论上存在“旧持有者恢复后删除新持有者锁”的窗口；当前单构建者场景可用，重构并行构建时应替换。
- test_headers.c 只包含 13 个头，遗漏 kernel/recovery.h、kernel/store_fs.h、kernel/store_internal.h、meta/slots.h、runtime/runtime.h、runtime/protocol.h、runtime/outbox.h、runtime/recover.h、runtime/loader.h；且它把 kernel/internal.h、manifest/schema.h 当作“公共头”。头文件冒烟覆盖不完整。
- 无 sanitizer（ASan/UBSan/TSan）、无 Valgrind/泄漏检查、无基准/性能预算目标、无 fuzz 目标、无 MPS 证据映射；负例诊断文本与 expected.json 强耦合，重构诊断文本会大面积失败（迁移成本需预留）。

## 4. 机制内核边界与内核插件清单（按所有者最新方向）

> 所有者方向：除 external/level-cic-kernel 外均可重写；先完成机制内核，其余按内核插件/插件实现；本仓库内 CIC 前端/适配层可重写，CIC 内核接口需求以文档提案交所有者。以下为代码审计角度的边界建议，最终以 architect/lead 的 P-013+ 架构决定为准。

### 4.1 分层判据

- **固定点（不可撤销、不是插件）**：撤销它后无人能执行撤销本身。D13 §1.5/§3.2/§18.1 给出：arena、句柄表、判定器（类型/约束判定）、通道（受治理入口与通信）；git 作为程序自身版本控制的底层固定依赖。
- **供给原语（不承载策略）**：标准 C 插件装载（.so、ABI/符号/元数据校验、实例入口）；标准 git 访问（系统 git CLI 封装，可替换为 libgit2）；初始引导入口（从指定受信提交/标签启动并装载首个核心插件）。
- **最小核心机制（固定不变量，可由极小 C 核心实现并暴露给插件）**：必经调用门与准入/ticket/在途记录；失败关闭；身份/代际与所有权记录；三态结果/诊断信封与故障事实生成；效果意图的持久边界；生命周期/停止/排空最小骨架；关键绑定与模式记录的结构/版本接口。它们本身不决定业务策略，但任何插件不得绕过。
- **内核 C 插件**：由内核授权插件管理，用户不能直接替换；随内核更新/自举路径更新，更新自身过调用门与内核授权。包括但不限于：内核授权插件、基础类型/基础检查插件、元协议/装载、类型注册/装配、协议系统、依赖视图/服务解析、生命周期/交接/重建、效果/日志/恢复、故障/处置、outbox、存储/版本库管理、调度/工作线程、桥/语言适配、诊断/验证。
- **用户插件**：用户授权插件（按域/组件绑定）、用户类型与检查插件、用户处置插件、业务插件、元内容/协议系统用户部分、用户外发/查询/补偿适配等；其权限来自机制、授权与流程，不来自“元/内置/用户”身份。

### 4.2 机制内核边界（建议）

| 层 | 组成 | 必须满足的最小契约 | 当前代码对应 | 现状 |
|---|---|---|---|---|
| 固定点 | arena | 有界、可审计、失败显式；控制面/热路径分配策略明确 | kernel/arena.c | 可复用候选；需重定线程/生命周期/大对象/共享页契约 |
| 固定点 | 句柄/能力表 | 身份=(签发域,池代,资源号,代际,类型标签,模式)；失效不可复活；父派生可追溯；跨线程只传值或受治理请求 | kernel/handle.c + lv_handle | 有代际/epoch 基础；缺模式标记、父链、类型/能力绑定、跨进程域标识 |
| 固定点 | 判定器 | 三态证据（满足/不满足/无法判定）；类型层判断与行为/约束执行分离；CIC 模型/检查插件绑定与预算；判定可追溯版本 | kernel/constraint.c 的 judge + schema 三态 | 只有位掩码规则；无类型/CIC/检查插件；无判定证据记录 |
| 固定点 | 通道/调用门 | 所有授权与修改必经；选择绑定、确认可接、取得存活引用、登记在途在同一有效代内；拒绝先于效果；失败关闭 | runtime/cell.c 的 invoke 局部 + meta/slots 分发门 | 两套互不连通的原型；无统一 ticket/代/在途协议；直接调用可绕过 |
| 供给原语 | C 插件装载 | 标准 .so；ABI/符号/元数据/实例入口校验；内核插件与用户插件同一规则；不可信隔离判定 | plugin/host.c（静态 vtable）、runtime/loader.c（仅值插件） | 未实现标准内核插件装载；只识别 lv_mps_value_v2 |
| 供给原语 | git 访问 | 标准 git 仓库；commit/树/对象/校验/分支/标签/段；系统 git CLI 封装；不进入业务热路径 | 无（store.c 用自定义提交对象与锚点） | 缺失；结构版本库必须改用 git 或明确分层替代（D13 要求 git） |
| 供给原语 | 初始引导 | Stage-0 从受信提交/标签启动；装载首个元协议/装载 C 插件；信任锚由部署/操作者声明；不自动加载工作树 | 无 | 缺失 |
| 最小核心机制 | 调用门/准入/在途 | 允许集合、占用/预留、生效在同一受保护边界；检查与占用不分离；回调不持锁；取消/异常有结束路径 | runtime/cell.c 部分；slots/handover 部分 | 局部原型；无统一 ticket、模式、故障记录、跨域 |
| 最小核心机制 | 结果/诊断/故障事实 | 统一结果信封（对象/版本/检查域/expected/checked/passes/failures/unknowns/原因/位置/处置/操作号）；FaultRecord 由内核生成、只追加、不可删/抑制；报告不谎报 | report.c + 三态；无 FaultRecord | 三态基础可复用；故障事实/结果信封/处置记录缺失 |
| 最小核心机制 | 效果/持久意图 | 效果发生前登记处置；被阻断尝试不入 outbox；持久意图/武装/发送/回执分离；未知不报完成；不盲重试 | effect/journal 原型；outbox 原型 | 旧效果层无逐操作登记载体；outbox 仅原型且未入 make test |
| 最小核心机制 | 生命周期/停止/排空 | 实例状态与交接阶段分离；停止、排空、取消、撤销四个事实分开；安全点覆盖在途/待写/后台；旧代写权永久终止 | registry 8 态、handover/slots、runtime task 状态 | 三套状态机并存；无统一 Cell 生命周期；无 kernel/semi 角色 |
| 最小核心机制 | 关键绑定/模式记录 | 授权/处置/模式绑定为版本化结构记录；显式默认 vs 缺失区分；恢复同绑定；模式变更显式 | 无 | 缺失 |
| 最小核心机制 | 所有权/资源 | 资源/效果/生命周期/定义/域治理五维；转移双方确认；无双主；未知效果保留责任 | pool/registry 局部 | 无所有权模型；无效果所有权/转移/结清 |

### 4.3 内核插件清单（建议初始集）

| # | 内核插件 | 职责 | D13 依据 | 当前代码 | 替换/更新路径 |
|---:|---|---|---|---|---|
| K1 | 内核授权插件 | 默认授权模型 P/T/B/L、多来源独立授权、绑定与撤权、内核组件管理、失败关闭 | §19、§6、§7、MPS-33/39/40 | 无（runtime 仅单签发者 grant） | 只能随内核更新/自举；用户不可直接替换 |
| K2 | 基础类型与基础检查插件 | 资源/所有权类型（内存/CPU/GPU/可访问范围等）；CIC 模型范围；满足/不满足/无法判定；最小预算 | §5.4、§17.2、MPS-41/43 | 无（CIC 内核在 external，未接入） | 内核材料；用户不可替换 |
| K3 | 元协议/装载内核插件 | Stage-0 后装载其余内核插件/程序插件；七块责任；候选按旧/当前规则与旧/当前内核授权 A0–A3 检验；候选不得自证 | §5.3、§10.6、§18.2、MPS-19/27/31 | meta/blocks + boot 旧原型 | 内核插件；初始引导材料 |
| K4 | 类型注册/装配插件 | 类型注册（CIC 模型+检查插件+模型范围+构成/依赖）、清单/模块组/成员谓词、装配计划、上下文/外部依赖/文件集合 | §5.1–5.2、§5.4、附录 A、MPS-04/22/26/41/42 | parser/schema/blocks 部分 | 内核插件；随内核路径 |
| K5 | 协议系统/协议实例治理插件 | 协议定义/实例/系统分离；publish/withdraw/attach/reclassify；控制代；用户元内容治理 | §5.1.5–5.1.6、§5.3.3、MPS-25/26/27 | runtime/protocol.c 原型 | 内核插件 |
| K6 | 依赖视图/服务解析插件 | desired/committed/retiring/epoch；候选/实际索引；提供者代/稳定代理；身份敏感；增量传播；服务槽位唯一绑定 | §5.5、§9.1、§10.3、§20、MPS-03/10/36/37 | runtime task 视图原型；meta/slots 原型 | 内核插件 |
| K7 | 生命周期/交接/元进程重建插件 | 统一 Cell 生命周期；交接/槽位/准入；控制代与元进程重建；存活实例接管；旧控制代拒绝 | §9、§10、§17、MPS-11/12/45–48 | registry/handover/slots/cell 三套原型 | 内核插件；与 K5/K6 共用 Cell |
| K8 | 效果/日志/恢复插件 | 贡献记录、效果意图/登记、写者日志、探测、待定清单、四栏撤销报告、归档 | §8、§12.1–12.4、§20.4、MPS-08/09/14/38 | effect/journal/store 原型 | 内核插件 |
| K9 | 故障/处置插件 | FaultRecord 生成/保留；默认处置（失败关闭/终止/阻断/报告/重建）；用户处置绑定；失效退回默认；不删事实 | §9.5、§10.6、§12.5、MPS-49/50/52 | 无 | 内核插件；用户可替换具体类别处置 |
| K10 | outbox 内核 C 插件 | 意图/武装/已发送/已确认/未知/待定/已解决；独占登记；回执/补偿；待定扫描；责任移交；外发适配插件接口 | §8.3、§12.4–12.5、MPS-15/53 | runtime/outbox.c 原型（库，非插件，0 测试） | 内核 C 插件；用户不可直接替换；用户可写外发/查询/补偿插件 |
| K11 | 资源/所有权/池插件 | 资源池、Poolable、所有权维度与转移、END 三选一、配额守恒、父派生失效 | §6.4、§8.1–8.2、§19.2、MPS-06/20/34 | pool/registry/constraint 原型 | 内核插件 |
| K12 | 存储/版本库/绑定插件 | git 结构库（类型快照/清单/绑定/提交）；运行日志；缓存；关键绑定持久化；存储能力/降级声明；段归档 | §12、§18.3、MPS-14/18/32/54 | store/store_fs 原型；无 git/绑定/模式 | 内核插件 + git 供给原语；存储能力可声明降级 |
| K13 | 调度/工作线程插件 | 任务/工作分派、并行度声明、取消/排空安全、不跨回调持锁 | §9、§14、§18.1、MPS-17 | 无（runtime 单回调/锁） | 内核插件；可按负载预算扩展 |
| K14 | 桥/语言适配插件 | C ABI 适配、Python 桥、后续 Lean/CUDA；句柄/缓冲/所有权/失效/隔离；可信与不可信路径 | §11、§18.1、MPS-13/29 | bridge/python_bridge + python_value 原型 | 内核基础语言适配；不可信运行时隔离 |
| K15 | 诊断/验证插件 | 三态结果汇总、MPS 证据生成/检查、诊断信封、非自证验证 | §13、附录 C、MPS-16/18 | report.c + 旧测试 | 内核插件/独立验证；不得自证 |
| K16 | 仓库/段归档管理插件 | 段归档、Continues-From、保留/检索、归档与删除留痕；日志管理插件 | §12.1、§12.4、§18.3 | store 原型 | 插件；不替代 git 底层访问 |

### 4.4 边界结论

- **当前内核插件化程度为 0：** 所有 kernel/manifest/meta/plugin/bridge 代码都静态链接进 liblvmps.a 并直接调用；只有“值插件”（C .so 的 lv_mps_value_v2、Python 值插件）通过 loader.c 动态装载。没有内核插件清单、ABI/元数据校验、内核插件加载顺序、内核授权插件管理、内核更新/自举路径。
- **先做机制内核，不等于先把所有机制都做成固定点：** 固定点应保持极小（arena/句柄表/判定器/通道 + 供给原语）；调用门/结果信封/故障事实/效果意图/生命周期骨架作为“不可绕过的核心机制”先落地；内核授权、类型/检查、元协议/装载、协议系统、视图、生命周期/交接、效果/日志、outbox、存储等以内核 C 插件实现。这样既满足“先机制内核”，又不把策略/业务塞进固定点。
- **CIC 边界：** external/level-cic-kernel 保持只读；lv-MPS 内做 CIC 前端/适配层（K2/K4 的一部分），判定器固定点暴露三态/模型/预算/版本接口；需要 CIC 内核改动时由 cic-auditor 形成文档提案交所有者，不在本仓库改 external。

## 5. 缺口地图

### 5.1 按章（D13 v1.11）

| 章 | 核心要求 | 现有对应 | 判定与主要缺口 |
|---:|---|---|---|
| 3–4、17 | 统一执行域 Cell；任务为动态子执行域；角色可叠加；元系统不承载逐任务业务判定；领域隔离 | runtime/cell.c 的窄值协议 Cell；旧 registry/instance 模型 | 无通用 Cell、无角色/嵌套/子域独立授权、无领域/视图；旧岛与新岛两套模型 |
| 5 | 声明/类型/装配；成员谓词；协议定义/实例/系统分离；类型注册绑定 CIC+检查插件；协议演化 | parse/schema（字段较全）、blocks 装载顺序、runtime protocol 原型 | 无类型注册/检查插件/CIC；无成员谓词；无内容寻址清单/类型快照；无协议实例/系统/业务提供者分离；无装配计划 |
| 6 | P/T/B/L；Cp∩Ct；缺键/显式空集；默认禁止；额度守恒；受限/非受限模式 | constraint 子集/lease；runtime grant/ceiling/quota | 无授权插件/多来源/独立授权；无模式与句柄模式标记；无跨域额度转移；约束表示仅位掩码 |
| 7 | 撤权三生效点；失联模式；单调时钟；旧操作收敛 | lease/expiry；runtime revision 检查 | 无强撤权/资源入口栅栏/失联模式/响应期限/旧操作收敛记录 |
| 8 | 效果登记先于效果；逆/补偿；贡献记录；选择性撤销；四栏报告；所有权五维 | effect/journal/rollback report；outbox 原型 | 无贡献标识/效果域/选择性撤销；无所有权模型；无逐操作处置登记；无持久写者日志 |
| 9 | 统一生命周期；视图/epoch；惯性状态机；取消/排空；内核/半内核角色 | registry 8 态、handover/slots、runtime task 状态 | 三套状态机；无 Cell 统一生命周期；无视图/epoch/子域视图；无 kernel/semi 角色与独立授权；无故障隔离 |
| 10 | 槽位唯一逻辑绑定；交接状态机/线性化；类型/检查/授权兼容；元进程重建；故障默认处理 | handover/slots；runtime protocol switch；recover 冷启动 | 无类型/检查/授权兼容；F1/F2；无控制代/元进程/存活实例接管；无故障默认处理 |
| 11 | 跨语言真实插件替换；信任/隔离；不可信代码独立进程/最小权限；桥/句柄/缓冲归属 | python_bridge + python_value（受信进程内） | 仅受信值插件；无不可信隔离/信任锚/签名策略；两套 CPython 初始化逻辑 |
| 12 | 三平面；git 结构库；写者日志；恢复判定；故障切面；outbox；关键绑定；存储降级 | store/store_fs、runtime outbox/recover 原型 | 无 git；无写者日志/多写者；无故障事实/关键绑定/模式；outbox 状态机不完整；存储能力/降级声明缺失 |
| 13 | 三态证据；结果信封；诊断不掩盖缺失；故障/旁路事件 | report/三态、schema/effect 三态 | 无统一结果信封/故障事实/处置记录；错误路径大量 E_INTERNAL；无 MPS 证据 |
| 14 | 热路径预算；可达调用图上界；内存归属 | 无 | 无基准/性能预算/静态可达分析；runtime 每调用 O(n) 任务扫描、每 Cell 单回调；旧 store/解析器分配策略未按 v1.11 复核 |
| 15 | 流程契约；外部依赖登记；关键操作逻辑接口 | 无 | 缺失 |
| 16 | 不变量与反例矩阵；系统级验证 | 旧 I0–I3/I-R/I-S/I-D… 测试 | 旧不变量不等同 v1.11；无 MPS-01–54 证据矩阵；无独立于实现预期表的验收 |
| 18 | 底层固定点；C 内核插件化；git 版本控制；程序映像/发布 | 无 | 全部缺失（见 §4.4） |
| 19 | 授权插件化；内核默认授权；多来源独立授权；内核边界；所有权；跨对象修改 | 无（仅单签发者 grant） | 全部缺失 |
| 20 | 依赖边/解析绑定/视图；服务解析；增量刷新；贡献记录；选择性撤销 | runtime task 视图原型、protocol publish 原型 | 无视图/epoch、候选/实际索引、稳定代理、身份敏感、贡献/撤销；runtime 拓扑变更全表扫描 |
| 附录 A | 清单字段与成员谓词；装配推演 | parser/schema/blocks 部分 | 插件 20 键基本对齐；模块组成员谓词、类型快照、外部依赖、文件集合、计划/来源追踪缺失 |
| 附录 B | 错误码与恢复语义 | lv_mps.h 闭集与 Appendix B 基本一致 | 22/50 预留与版本化诊断未实现（当前删除，符合“未发射不加”，但需版本化诊断承载）；无操作结果记录/重放语义 |
| 附录 C | MPS-01–54 最小证据 | 无 | 无 MPS 映射；旧验证基线只到 MPS-27 且为“待复核” |

### 5.2 MPS-01–54 逐项对照

判定图例：**部分** = 有局部原型/旧规范实现，需重写或扩展；**缺失** = 无对应实现；**基础可复用** = 有与 v1.11 方向一致、可抽取的代码/测试基础（仍需适配）；**冲突/风险** = 现有行为或证据与 v1.11 相抵或存在已复现缺口。

| MPS | 要求（简） | 现有代码/证据 | 判定 | 主要差距/动作 |
|---|---|---|---|---|
| 01 | 任务与固化插件共享契约 | runtime Cell 与任务共用 lv_value_plugin；test_runtime 演示同一 ledger 插件在实例/任务 | 部分 | 仅受信值协议；无“同计划动态 vs 固化”对拍；无旧授权不随模板复制证据 |
| 02 | 元系统不承载逐任务业务判定 | runtime 业务 invoke 不访问协议系统/元协议；协议查询在控制路径 | 部分 | 无 N/10N 元域事件测量；旧岛 meta 不参与业务但未证明；需可观测事件与预算 |
| 03 | 服务解析保持域隔离 | runtime realm 校验；协议系统按 realm/controller；test_protocols 两 realm 独立 | 部分 | 无逻辑域/服务键/提供者代/视图；runtime 任务键仅 uint64 group；无“更新甲域同名实现乙域不变”测试 |
| 04 | 协议先于实现、配置可追溯 | schema 语境 + blocks 协议先于实现；fixtures 49 份 | 部分 | 无内容地址清单/定义快照/装配计划来源；artifact 为调用方整数；interface_hash 仅格式校验；无类型快照/外部依赖/文件集合 |
| 05 | 生效前校验授权包含 | runtime bind 的 Cp/Ct 子集 + spawn parent mask + allowed judge；test_runtime/test_protocols | 部分 | 单签发者/单 Cell；无授权插件/多来源/独立授权；无“明确越界 vs 未覆盖”统一证据记录（仅错误码） |
| 06 | 额度不得重复消费 | runtime quota/used 在 Cell 锁内；test_runtime used 断言 | 部分 | 无并发最后一份争用、转交重复、跨域份额/父级回收测试；单回调串行掩盖竞争；无守恒式(3)证据 |
| 07 | 撤权语义与失联模式一致 | bind revision 原子替换；in-flight 回调后复核 revision；lease 到期 | 部分 | 无强撤权/资源入口栅栏/失联模式/响应期限/旧操作收敛；跨进程无 |
| 08 | 先登记处置，后发生效果 | outbox intent claim 先于 send；effect/journal 旧原型 | 部分 | 普通受治理效果无逐操作处置登记载体；旧 effect 无登记表参数（G45）；outbox 未入 make test |
| 09 | 只撤销指定贡献 | 旧 effect/rollback 四栏报告；journal 整栈 | 缺失 | 无贡献标识/独立效果域/共享写拒绝或隔离/残余核对；旧 rollback 仅内存栈 |
| 10 | 依赖视图在退出期间可追溯 | runtime task desired/committed/retiring/cycle；provider/retiring 引用；test_runtime topology | 部分 | 无 epoch/子域视图/迟到返回/原代清理；committed 是 task id 而非提供者代；旧 handover 未接入 |
| 11 | 交接只有一个有效准入代 | meta/handover + slots 强并发测试；runtime protocol switch 自身 fence | 部分 | 两套准入机制未统一；runtime 无 ticket/槽位表；slots 有 F1；无“切换/撤回交错”与在途票据证据（旧测试不覆盖 runtime） |
| 12 | 控制进程与实例可分离 | 无 | 缺失 | 无元进程/控制代/存活实例接管/旧控制指令拒绝；test_cold_start 只是单进程退出后重建 |
| 13 | 真实跨语言实例可替换 | C/Python 值插件真实加载；test_runtime 提交/撤回、test_cold_start、demo 7/14/21 | 部分 | 仅受信值协议/单解释器嵌入；无任意 C/Python 插件与进程隔离；GIL/refcount 只覆盖受信回调 |
| 14 | 恢复依据独立于缓存 | store 的 types-snapshot/instances/cache 重建；test_cold_start 缺缓存重建、损坏缓存隔离 | 部分 | 类型快照是旧约束快照而非 CIC 类型注册；无模式/授权/处置绑定；无映像/git/控制代；仅单进程 |
| 15 | 未确认外发不得盲目重放 | outbox claim + receipt；outbox_crash 探针（不在 make test） | 部分 | 无完整状态机/重试/查询/补偿并发；无待定责任移交；无多进程/多写者；无故障事实 |
| 16 | 诊断不得掩盖证据缺失 | report I-R1/R2/R3；schema/effect 三态；test_report + 对抗 | 部分 | 无统一结果信封/expected 独立来源/故障记录；runtime 只返回 lv_err；错误路径多处 E_INTERNAL；无 MPS 映射 |
| 17 | 高频机制路径有可核查上界 | 无基准/可达分析 | 缺失 | 需静态可达符号清单 + 分位统计；当前 runtime invoke 有任务线性扫描、Cell 单回调、锁；不能声称热路径上界 |
| 18 | 外部依赖必须有出处 | 无 | 缺失 | 需外部依赖登记、假设与失效记录（CIC、git、CPython、FS、OS 隔离等） |
| 19 | 自举经旧规则检验；候选不得自证自批 | boot A0–A3 状态机；A2 由外部布尔输入；test_boot | 部分 | 无旧规则/旧内核授权引擎、候选内核材料、禁止自证、信任锚、git 映像、内核更新路径 |
| 20 | 子系统权利受父级限制 | runtime spawn 检查 parent mask；circular 检测引用环 | 部分 | 无子执行域/独立授权/孙域越权构造；父子关系仅 task parent；无结构检查与授权检查双处阻断证据 |
| 21 | 原子性与引用深度分别计算 | 无 | 缺失 | 无结构层号/根编排/引用图/层号变化对拍 |
| 22 | 模块组不持有成员生命周期 | 旧 meta 模块组为分类器，不持有成员；blocks 测试 | 部分 | 无成员谓词；无“同实现满足两组、退出其中一组不销毁另一组在用实例”的端到端验证；模块组与插件未整合 |
| 23 | 服务匹配不能代替运行授权 | runtime protocol policy mask + grant；test_protocols 对只读/写差异有部分 | 部分 | 无四条件分离的完整记录；无只读任务/写请求的不同后端结果证据；授权插件缺失 |
| 24 | 同签名不推出行为可替换 | lv_definition_equal 只比较签名/codec/semantics 字段 | 缺失 | semantics 为调用方自报整数，无后置条件/取消/占用证据；无“入队 vs 已发布”反例 |
| 25 | 协议实例可独立组合和替换 | runtime protocol publish/attach/switch；test_protocols 两 realm 独立 | 部分 | 协议定义/实例/业务提供者未分离；无同定义两域实例与“换甲域乙域引用/处置不变”完整证据 |
| 26 | 协议系统与模块组职责分离 | 旧 meta 模块组与 runtime protocol 分离存在 | 部分 | 两者未集成；无“有定义无实例/有实例无提供者/已选无授权”三输入验证；无协议系统多模块组视图 |
| 27 | 元协议作用于协议本身 | runtime meta.policy 管理器 + succeed；test_protocols 旧管理者拒绝 | 部分 | 仅单策略插件/单管理器；无控制代/治理权限/旧代拒绝的完整模型；无候选自证禁止/内核授权 |
| 28 | 统一执行域与角色可组合 | runtime Cell 窄值协议；旧实例/协议/元协议分离 | 部分 | 无通用 Cell、角色叠加/嵌套、任务作为服务、协议定义非执行域等；旧岛与新岛状态机不统一 |
| 29 | 类型为唯一普遍约束；能力完整且安全 | runtime 局部 ceiling/rights/policy/lease；无类型/隔离 | 缺失 | 无类型注册/CIC/检查插件；无受限/非受限；无不可信代码隔离；lv_load 仅受信绝对路径 |
| 30 | 除固定点外内核由 C 插件组成 | 全部内核静态链接；仅值插件 dlopen | 缺失 | 无内核插件清单/标准 .so 装载/ABI/元数据/实例入口/内核授权管理 |
| 31 | 任意兼容版本自举 | boot 旧五步状态机 | 部分 | 无底层机制/ABI/映像格式/兼容判据；无 git；仅版本字符串记录 |
| 32 | git 程序版本与发布/开发规则 | 无 git 调用；store 自定义提交对象/锚点 | 缺失 | 无标准 git 仓库/程序映像/artifact digest/签名/可复现；store 的 commit 不等于 git commit |
| 33 | 每项授权不越签发者权限；子域独立授权；内核边界 | runtime bind 仅同 issuer + ceiling；无独立授权 | 部分 | 单签发者；无多来源/独立授权可超父级/父兄不得借用；无内核授权插件/内核组件边界 |
| 34 | 所有权有主、转移无双主 | 无所有权维度模型；pool/registry 局部 | 缺失 | 无资源/效果/生命周期/定义/域治理所有权、确认转移、结清/移交、未知效果保留责任 |
| 35 | 类型及派生所有权完整且本地强制 | runtime 局部授权/租约/父 mask/默认拒绝 | 部分 | 无类型/所有权；无显式空集 vs 缺键的完整证据；约束服务异常/不可用未建模 |
| 36 | 执行域视图/epoch 与子域视图隔离 | runtime task desired/committed/retiring/cycle；cell generation | 部分 | 无视图 epoch/committed 冻结/子域独立视图；旧协议 info generation 不等于视图；状态集合不完整 |
| 37 | 增量依赖刷新与身份敏感解析 | runtime refresh 全表扫描；protocol publish 遍历 services | 部分 | 无候选/实际索引、变化键、合并去重、提供者代/稳定代理、身份敏感声明；业务调用不扫图仅窄场景成立 |
| 38 | 贡献记录与选择性撤销 | 旧 effect/rollback；outbox 有 operation/贡献关联缺失 | 缺失 | 无贡献标识/效果域/独立性证据/跨域补偿/残余核对；outbox 无 fault/责任移交 |
| 39 | 授权插件绑定与内核授权边界 | 无 | 缺失 | 无绑定关系/内核授权插件/用户不可替换/内核更新路径 |
| 40 | 多来源独立授权与跨对象修改 | 无（单 issuer grant） | 缺失 | 无多授权记录、独立授权、跨对象受治理修改、无名称/来源隐式权限 |
| 41 | 类型注册绑定 CIC 模型 + 检查插件 | 无（external CIC 未接入） | 缺失 | 无类型注册/模型范围/检查插件链/基础类型/根/缺失阻断 |
| 42 | 类型模型/检查插件/构成/依赖版本化与恢复 | 旧 store 有约束快照/版本字段 | 部分 | 非类型注册快照；无类型版本/依赖解析/恢复同绑定/模型范围追踪 |
| 43 | 检查插件半内核拦截、最小资源与依赖对应 | 无 | 缺失 | 无检查插件/预算/构成依赖/装载顺序/装配发布前核验 |
| 44 | 约束执行独立于类型；默认终止+报告异常；可替换行为 | runtime 拒绝先于回调；无 FaultRecord/处置 | 部分 | 无“默认终止违规执行+报告异常”；无处置插件/故障事实；检查插件与约束执行未分离 |
| 45 | 统一生命周期与内核/半内核角色 | registry 8 态、host 3 态、cell status 三套 | 部分 | 无统一 Cell 生命周期；无检查插件/内核材料/引用时不可卸载；无 kernel/semi 角色 |
| 46 | 生命周期所有权与独立授权 | runtime parent/task/close；旧 registry | 部分 | 无生命周期所有权/移交确认/结清；无独立授权/父级停止不转移；无双主/终止不误报 |
| 47 | 交接中的类型/检查/授权兼容 | runtime switch 重分类 policy；F2：fence 不重验授权；旧 handover 无兼容检查 | 冲突/风险 | 需在 fence/commit 重验授权/配额/类型/检查/版本；F1 槽位复用；无类型/检查/授权绑定 |
| 48 | 元进程重建与恢复绑定 | test_cold_start 单进程冷启动；recover.c 只重建 Cp | 部分 | 无控制代/实例代/映像核验/类型/检查/授权绑定恢复/未决对账；不改变内核绑定未建模 |
| 49 | 启动顺序、故障默认处理与插件替换 | 无（boot 非启动顺序） | 缺失 | 无固定点→初始材料→内核插件→协议/用户组件顺序；无故障默认/处置插件/失效退回默认/不谎报 |
| 50 | 默认禁止与“无法做出”基线 | runtime policy=0 默认拒绝；缺 rights 返回 E_UNJUDGED；test_runtime 部分 | 部分 | 无受限/非受限、允许集合编译视图、故障事实、越界/旁路终止报告、处置不得放行/删事实 |
| 51 | 受限/非受限两模式与显式授予 | 无 | 缺失 | 无模式/授予结构记录、句柄模式标记、跨模式入口、恢复同模式、不得静默升级 |
| 52 | 故障事实与处置 | 无 FaultRecord（仅注释/测试名含 fault） | 缺失 | 无内核生成/不可删/不可抑制事实、模式/阶段/证据/是否生效/处置插件、旁路事件 |
| 53 | outbox 外部动作语义 | runtime/outbox.c 原型 + outbox_crash 探针；0 make test | 部分 | 非内核 C 插件；状态机/重试/查询/并发/责任移交/故障事实/外发插件接口不完整 |
| 54 | 关键绑定持久化与存储降级 | store_fs 原子发布/不可变/claim；mem vs fs IO | 部分 | 无授权/处置/模式绑定记录与恢复同绑定；无显式默认 vs 缺失；无存储能力声明/降级记录；outbox 非持久路径未统一 |

## 6. 可复用部分（候选抽取，不是兼容目标）

> 所有者方向明确：复用仅在“确实更好”时成立，不为兼容旧代码降低质量。以下资产默认按 D13 v1.11 重写接口、语义与测试，不继承旧 ABI 或旧验收结论。

| 资产 | 可抽取内容 | 复用前提/改造点 |
|---|---|---|
| manifest/parse.c + schema.c + 49 份 fixtures | 受限 YAML/JSON 解析、三态定位、清单字段表、语境检查、负例语料 | 扩展 D13 A.1 成员谓词/类型快照/外部依赖/文件集合；增加内容地址与装配计划；不要把 49 份旧 fixture 当 v1.11 验收 |
| kernel/report.c + errors.c + 三态规则 | lv_report/I-R1/R2/R3、投影语义、错误码闭集与名称 | 纳入统一结果信封与 FaultRecord；补版本化诊断（22/50 的接口版本处理）；补饱和/溢出可见标志 |
| kernel/arena.c + handle.c + sync.c | per-call arena、代际/epoch 句柄、单 owner 契约、原子/锁/owner 断言 | 重定固定点契约：句柄加模式/父链/类型；sync 补超时/条件变量/内存序审查；TSan/ASan 基线 |
| kernel/registry.c + pool.c + constraint.c | 8 态表驱动、END 三选一、Poolable、分片并发、不可变约束集/合并/来源/子集/租约 | 生命周期并入 Cell；模块组改成员谓词；约束表示按类型/路径/区间/版本重构；引入模式与授权插件接口 |
| kernel/effect.c + journal.c + recovery.h | 六元组/边界校验、2x2 恢复策略、probe 强制、四栏报告、待定清单 | 升级为贡献记录/效果域/写者日志；加持久化与故障事实；避免“日志当事实”；补 outbox 关联 |
| kernel/store.c + store_fs.c | 三平面模型、段/锚点/快照/缓存重建、FS 原子发布/独占 claim/故障注入 | 结构版本库改用 git（store 的提交对象可转为运行日志/缓存层）；加多写者/绑定/模式/故障；按 D13 §12.2 逐项声明持久性 |
| meta/handover.c + slots.c | 每对象锁 + 单字 CAS 的线性化、安全点三账、abort 快照、槽位唯一绑定/换绑/分发 | 修 F1/F2；与 Cell 生命周期/授权/类型/检查整合；补 in-flight 引用保活与解除绑定语义；统一到单一服务槽位协议 |
| bridge/python_bridge.c + python_value.c | 真实 CPython 嵌入、GIL 协调、按句柄引用计数、定义校验、值插件适配 | 统一为一套解释器生命周期管理；区分受信/不可信隔离；补进程级/运行时级隔离与失败清理；不要保留两套 Py_Initialize/Py_Finalize |
| runtime/cell.c + protocol.c + outbox.c + recover.c + loader.c | 值协议执行、授权快照、任务/父子/提供者、prepare/fence/decide、冷重建、outbox intent claim | 仅作为原型/测试配置；目标 Cell 需重写角色/类型/授权/视图/贡献/故障；outbox 升级为内核插件；F2 需修 |
| tests 的负例/对抗方法与构建纪律 | 精确退出码/诊断校验、变异测试思路、并发/ABA/篡改测试、独立探针 | 建立新 MPS 证据矩阵；旧测试按 v1.11 重写或归档；新增 runtime/outbox/并发/进程/断电切面测试 |
| scripts/build-lock.sh + run-tests.py | 独立构建目录、构建锁、负例运行器 | 修锁释放所有权；按新测试布局改造；加 sanitizer/benchmark/证据输出；不要依赖 expected.json 的旧诊断文本 |

## 7. 需重写/废弃部分

| 对象 | 处置建议 | 理由 |
|---|---|---|
| src/meta/blocks.c（七块单体）+ boot.c | 重写为 K3 元协议/装载 + K4 装配/注册 + K7 生命周期/自举；可保留逆日志/快照比对/状态机测试思想 | 纯登记状态机，不实际装载插件；无 Cell/类型/授权/检查插件；A0–A3 缺旧规则/旧授权/禁止自证/内核材料；与 plugin/host 不连通 |
| src/plugin/host.c + plugin.h | 重写为标准 C 插件装载 + 内核插件/用户插件 ABI/元数据/实例入口；旧静态 vtable 只可作为最小测试桩参考 | 不是 D13 §18 的 .so 内核插件化；无元数据/内核插件目录/信任隔离；与 loader 双轨 |
| src/meta/handover.c + slots.c | 保留并发/线性化设计并重写接口，纳入统一 Cell/槽位/授权/视图；修 F1/F2 | 无类型/检查/授权兼容；槽位终态不可复用；解绑/回调生命周期无 pin；与 runtime 两套准入 |
| src/runtime/cell.c + protocol.c | 作为原型/实验配置保留或重构为新 Cell/协议系统；目标实现重写 | 窄受信值协议；无角色/类型/授权插件/模式/视图/贡献/故障；fence 不重验授权；协议定义/实例/提供者未分离；单回调串行 |
| src/runtime/outbox.c | 重写为 K10 内核 C 插件；保留 intent/claim/receipt 编码与独占登记思想 | 非插件；状态机不完整；0 make test；无重试/查询/补偿并发/责任移交/故障事实；非持久路径未统一 |
| src/runtime/recover.c | 扩展为 K12 恢复的一部分；不要当完整元进程重建 | 只重建 Cp；无绑定/模式/类型/检查/映像/控制代/未决对账；仅单进程 |
| src/kernel/constraint.c 的位掩码/字符串键表示 | 重写为类型派生的约束/允许视图（路径/区间/位集合/版本化）；保留合并/来源/租约测试思想 | 位语义无版本（G24）；无类型/模式；judge 按方法顺序循环；无法表达 D13 的路径/区间/可访问范围 |
| src/kernel/store.c 的结构版本库平面 | 结构库改用标准 git（K12 + git 原语）；自定义提交/锚点仅可作为运行日志/缓存层参考 | D13 §12/§18 要求 git；自定义 commit 不等于 git commit；无程序映像/签名/发布 |
| src/bridge/bridge.c 的通用桥抽象 | 作为语言适配参考；按 D13 §11 的插件/句柄/缓冲/失效/隔离重写 | 旧桥只验证抽象；C 插件无桥、Python 需真桥；无插件生命周期/隔离/信任 |
| tests 旧岛作为 v1.11 验收证据 | 不作为当前验收；迁移/重写为 MPS 映射测试或归档为历史参考 | 旧规范/旧诊断/旧预期表；无 D13 要求；会掩盖新架构缺口 |
| audit/final-acceptance.md 的 8/8 结论 | 明确标注为旧规范历史材料，禁止引用为当前状态 | 绑定 v1.2、21/221/48 旧数字；AGENTS 已警告；与当前 v1.11 无关 |
| lv_kind 六值闭集 / lv_state 八态 / 旧错误码 22、50 处理 | 需架构决定：八态与附录 B 码值可沿用；lv_kind 作为资源种类需按类型系统重审；22/50 按 D13 B.1 版本化处理 | 避免把旧分类当 D13 类型/角色；错误码闭集需与版本化诊断一致 |

## 8. 风险清单

### 8.1 架构风险（高）

1. **双岛并存导致“修旧岛/建新岛”方向漂移。** 旧岛 24 个单元 + 234 负例 + 48 对抗持续“全绿”，会制造系统已完成的错觉；新岛只有 3 个单元，且旧岛与新岛没有调用关系。必须先决定旧岛去留与目录边界，否则并行实现会同时维护两套状态机/生命周期/准入。
2. **机制内核边界未定，插件化会被“库函数 + 直接调用”替代。** 当前所有内核功能都是库函数；若不在 M0 明确固定点/供给原语/最小核心/内核插件/用户插件，后续很容易把授权、类型、日志继续写成静态库，最终无法满足 MPS-30/39/45。
3. **授权、类型、检查、故障、模式、outbox、视图六个横切面没有落点。** 它们各自会改动句柄、调用门、Cell、生命周期、存储、诊断；若不先定公共契约，按模块并行会互相冲突。
4. **约束/类型表示不兼容。** 旧 lv_cs 是字符串键+位掩码，D13 需要类型派生、路径/区间/资源范围/模式/版本；runtime 的 grant 也是位掩码。先重构表示，避免上层围绕旧表示长代码。
5. **协议定义/实例/系统/业务提供者被 runtime 合并。** 需要按 D13 §5.1.5 拆开，否则 MPS-25/26/27 无法满足，协议换版/重分类也会耦合业务实例。

### 8.2 正确性风险（高/中）

1. **F2 授权重验缺失（已复现）。** prepare/fence/decide 不重验绑定 lease/版本/配额/类型/检查；可在授权已过期后提交新代。D13 §10.2 明确要求接管与校验时重验最新授权与配额。修复应在 fence 与 commit 两个点重验，失败撤回并保留旧代/故障事实。
2. **F1 槽位复用缺失（已复现）。** handover 槽位终态 unbind 后 e->ho 未清，bind/begin 永远 E_NOT_READY；D13 的 abort 后重新发布/commit 后新交接需要可复用。需要明确“终态解绑后清空交接对象/生成新槽位代”的语义并补测试。
3. **outbox 状态机与并发语义不完整。** 仅有 intent/receipt/compensation；无 armed/sent/confirmed/unknown/pending/resolved 完整记录；无自动重试/查询/补偿并发；intent 已落盘但未发送时只能保守待定；lv_delivery_resolve 并发写回未测；无故障事实与责任移交。MPS-15/53 不能以单个 crash 探针代替。
4. **旧 meta/blocks 不实际装载插件。** “装载”只是登记声明/状态；不能证明 C/Python 插件端到端可装、可跑、可卸、可交接；旧 final-acceptance 的判据 6 由分散模块测试拼接。
5. **约束/策略表达错误风险。** 位掩码按方法顺序分配位（runtime 1<<op/1<<i），新增/重排方法会改变位语义；旧 lv_cs 键/位无版本（G24）；缓存/授权快照可能被按新语义解释。
6. **恢复语义只覆盖窄配置。** 冷启动只重建约束 Cp；不恢复/核验授权、处置、模式、类型、检查插件、故障、控制代、映像；lv_protocols_restore 仅比对 pin 的 type_id/version/snapshot_hash，未覆盖 ABI/codec/minor/构建/信任。
7. **错误码/诊断过粗。** runtime 多数路径返回 lv_err（E_INTERNAL/E_UNJUDGED 等），没有 checked/expected/原因/位置/处置/操作号；无法满足 MPS-16/50/52 的证据要求。

### 8.3 并发风险（高/中）

1. **两套线性化/准入机制：** meta/slots 用槽位锁 + 原子绑定字 + handover 对象锁；runtime 用 Cell 互斥 + 单回调 + protocol 控制者串行。两者未统一，未来接入时容易产生两条服务路径/两个“唯一服务者”判断。
2. **runtime 控制面未内部同步：** lv_protocols_* 明确依赖“owner serializes control”，但结构体无锁、无 owner 校验（除控制代）；服务线程可并发 invoke。若控制面/业务面并发，s->entries/services/retired 与 Cell 状态可能产生未定义数据竞争；需要明确锁/所有权契约并测试。
3. **runtime Cell 单回调串行：** 每 Cell 一个 status.inflight，不同任务不能并行；D13 服务可能需要只读并行/分块；这不是 bug，但需作为性能/并发契约明确，且不能以“有互斥”代替并发正确性。
4. **slots 回调/解绑生命周期：** lv_slots_call 在锁内取 fn/self 后解锁执行；unbind 不等待/不 pin in-flight，调用方若释放 self 或解绑后继续回调，可能悬空；handover 槽位在 commit/abort 后允许 unbind，仍可能有新代 in-flight。D13 §10.1 要求解绑不提前回收回调上下文/不切断未完成交接。
5. **CPython 双嵌入：** python_bridge 与 python_value 各自 Py_Initialize/Py_Finalize/全局状态；同进程混用时一个的 detach/shutdown 可能终结另一个仍在使用的解释器；当前测试分进程，未覆盖组合。
6. **无并发验证工具：** 无 TSan/ASan/UBSan，无确定性调度/故障注入框架；旧并发测试多为自建线程+断言，未报告实际交错到达次数（D13 附录 C 要求报告实际到达关键交错的次数）。新实现需补交错计数与可复跑证据。
7. **构建锁 release 不校验 owner：** 理论上可删除他人锁；多代理并行构建时可能互踩。

### 8.4 安全/信任风险（高）

- **不可信代码隔离缺失：** lv_load 只检查绝对路径并 dlopen/PyRun_File；README 明示“只装载受信代码，同进程不是沙箱”。D13 §11/P-010 要求不可信原生代码独立进程/最小 OS 权限/实际强制资源入口，达不到拒绝装载；当前任何“插件安全”结论都不成立。
- **签名/信任锚缺失：** 底层不校验签名由用户策略负责，但当前无信任声明/校验入口；开发版强制无签名也未建模。
- **Python 值插件在宿主进程内可访问宿主 API/文件/内存：** 即使定义比对通过，也不是隔离边界；只能用于受信插件。
- **内核组件无隐式特权尚未建模：** 当前没有内核授权插件/用户授权插件区分；一旦实现，需确保内核组件也过调用门、无“元/内置”特权（MPS-33/39）。

### 8.5 验收/流程风险（高）

- **无 v1.11 证据链：** 测试无 MPS 编号；旧 wsl-baseline 仅列 MPS-01–27 且“待复核”；final-acceptance 为 v1.2 8/8；README 自称阶段实现。若直接以 309 项全绿汇报，将违反 AGENTS §3/§8/§11。
- **测试观测面不足：** 单元/对抗只看退出码；无统一输出结构/断言计数；无覆盖报告；无 benchmark；无进程级/断电级/多写者/多进程测试；负例文本耦合高。
- **独立验证未建立：** 需要独立验证代理按 D13 附录 C 写反例与对照，不复用实现预期表；当前 outbox_crash/value_contract 是好的开始，但未纳入 make test、未映射 MPS、未覆盖多切面。

## 9. 本次审计的代码级发现

### F1（已复现，高）：handover 槽位终态 unbind 后无法再次 bind/begin

- 位置：src/meta/slots.c 的 lv_slots_unbind（约 353–393 行）未清 e->ho；lv_slots_bind（约 337 行）与 lv_slots_begin（约 425 行）都以 e->ho != NULL 拒绝；只有 lv_slots_begin 失败清理路径（约 441 行）会置 NULL。
- 证据：本次探针（/var/tmp/lv-mps-audit-code-20261218/slot_rebind_probe.c，链接当前 liblvmps.a）：begin=0 drain=0 abort=0 unbind=0 bind_after=30 begin_after=30（30 = E_NOT_READY）。
- 影响：D13 §10.2 要求 abort 后“以新绑定代重新发布旧者”、commit 退役后槽位可再交接；当前槽位在首次交接后永久不可复用，且现有测试只验证到 unbind 后 bound_count=0，未覆盖重绑。
- 建议：明确槽位代际语义；终态 unbind 清空 ho/实例槽并前进槽位代；或提供显式槽位回收/重建入口；补“abort 后重绑、commit 后新交接、旧票据失效”测试。

### F2（已复现，高）：runtime fence/commit 不重验授权与租约

- 位置：src/runtime/cell.c 的 lv_cell_prepare/fence/decide（约 576–677 行）；fence 只校验 gen/prepared/inflight 并对任务状态调用 candidate.accept；decide 只校验 gen/prepared/fenced/inflight；未调用 live(b)、未复核 binding revision/quota/类型/检查/策略版本。
- 证据：本次探针（fence_auth_probe.c）：创建并绑定 rev1（长租约）、spawn、invoke；prepare 后绑定 rev2（50ms 租约）；等待 120ms 租约过期；fence_after_lease_expiry=0 (LV_OK)、decide_commit=0 (LV_OK)、retire=0；随后以 rev2 调用才返回 23 (E_LEASE_EXPIRED)。
- 影响：违反 D13 §10.2“接管与校验：新代恢复状态并重验最新授权与配额”；过期/撤回的授权可被提交为新代，直到下一次业务调用才失败；也缺少类型/检查插件/模式绑定核验。
- 建议：fence/commit 在 Cell 锁内重验当前绑定有效、租约、配额、授权版本、类型/检查/模式绑定；失败进入撤回/故障事实，保留旧代；补过期/撤权/绑定变更/候选不兼容的负例与并发切面。

### F3（测试缺口，高）：outbox 未纳入 make test，且状态机/并发语义不完整

- 证据：tests/ 中无任何 lv_cell_route、lv_cell_deliver、lv_delivery_* 调用；make test 的 27/234/48 不覆盖 outbox；仅 audit/verification/outbox_crash.c 独立探针（本次复跑通过）。outbox.c 只有 intent/receipt/compensation 三类文件；无 armed/sent/unknown/pending 的独立状态；无重试/查询/补偿并发；lv_delivery_resolve 的并发与写失败未测；lv_delivery_claim 在最终 live/rev 复核前落盘，授权变化时只能保守待定（progress-20261213.md 已登记）。
- 影响：MPS-08/15/53 不能以单个崩溃探针作为通过证据；outbox 若作为内核插件，需要完整状态机、外发适配插件接口、故障事实与责任移交。
- 建议：先定义 outbox 记录/状态/迁移/幂等范围/查询/补偿/责任移交与存储能力；把 outbox_crash 及多切面（意图前/后、发送前/后、回执前/后、补偿中、并发同号、重启扫描、写失败）纳入新测试；加并发互斥与单赢家证据。

### F4（静态，中高）：两套 CPython 嵌入与两套控制栈未协调

- 证据：src/bridge/python_bridge.c 有独立 Py_Initialize/Py_Finalize/GIL/全局状态；src/bridge/python_value.c 另有 pin/owned/sessions 与 Py_Initialize/Py_FinalizeEx；tests 分进程运行（test_python_bridge vs test_runtime/test_protocols/test_cold_start），无同进程混用测试。runtime/protocol 与 meta/handover/slots 也各自实现准入/换代，互不调用。
- 影响：同进程同时使用旧桥与新值插件可能互相终结解释器/状态；两套生命周期/准入在未来整合时会产生双路径与线性化冲突。
- 建议：架构上只保留一套解释器生命周期管理（语言适配插件统一），明确谁拥有解释器/何时 finalize；将旧桥与新值插件迁移到同一语言适配层；在 M0/M1 明确“唯一服务准入协议”。

### F5（静态，中）：slots 回调/解绑生命周期与 protocol 控制面并发契约未强制

- 证据：src/meta/slots.c 的 lv_slots_call 锁内取 fn/self/ho 后解锁执行（约 560–593 行）；lv_slots_unbind 不检查/不等待 in-flight，也不 pin self；handover 槽位 commit/abort 后允许 unbind（约 376–385 行）。runtime lv_protocols_* 无内部锁，依赖调用方串行（protocol.h 第 1–3 行注释）。
- 影响：解绑后仍可能执行旧回调/访问已释放 self；控制面与业务面并发时 s->entries/services 无保护；不满足 D13 §10.1/§10.5 的“不提前回收上下文/同一有效代准入”要求。
- 建议：槽位实例/回调引入受治理引用计数或 in-flight pin，unbind 等待/隔离；服务槽位协议统一到 Cell 准入记录；protocol 控制面加锁或明确单写者并做并发测试；补 unbind vs call、commit vs call、control vs invoke 的交错测试。

### F6（静态，中）：runtime 热路径与并发预算未建立

- 证据：lv_cell_invoke 每次调用经 find/identity/allowed/lv_cs_judge 等循环；lv_cs_judge 按定义方法数循环；refresh/provider/circular 在拓扑变化时全表扫描；每 Cell 单回调；Cell 使用 pthread_mutex 与 calloc；无 benchmark/静态可达分析。
- 影响：MPS-17 无证据；若 D13 要求高频协作，当前实现不足以证明热路径上界；需要按 §14 做可达调用图、分位统计、内存归属和负载模型。
- 建议：机制内核先定热路径/慢路径边界与内存归属；用可复跑 benchmark + 静态符号清单证明；避免在调用门内做 O(n) 扫描（改为编译视图/索引）。

### F7（静态，中）：manifest/schema 与 D13 附录 A/§5.2 有实质缺口

- 证据：schema.c 仅模块组 7 键（module/namespace/title/description/protocols/upgrade/requires_modules）与插件 20 键；无成员谓词映射、无类型快照/检查插件绑定、无外部依赖表、无文件集合/入口实现绑定、无清单/定义内容地址；lv_mg_classify 仅协议 id 交集；blocks 不装载实际插件。
- 影响：MPS-04/22/26/41/42 等无法满足；模块组“成员资格谓词”是 D13 A.1 明示要求，当前实现不支持。
- 建议：扩展 schema/装配计划；将清单解析与“装配判定/类型/授权/依赖”分层；为成员谓词、类型快照、外部依赖、文件集合建立可检查数据与负例。

### F8（静态，中）：加载/信任边界与内核插件化缺失

- 证据：lv_load 仅接受绝对路径 dlopen/PyRun_File；无签名/信任声明；无内核插件元数据/ABI/清单；lv_host_register 静态 vtable；lv_mps.h 错误码闭集与 D13 B.1 基本一致但无版本化诊断；无 git 调用。
- 影响：MPS-29/30/31/32/39/49 等无法满足；不可信插件接入即突破安全边界。
- 建议：M0 明确“受信/不可信”判定与隔离形态；标准插件装载器加元数据/ABI/信任声明；未隔离的不可信原生/Python 直接拒绝装载；git 结构库与程序映像按 §18 设计。

### F9（静态，低/中）：构建/测试可观测性

- 证据：test_headers 遗漏多个头；单元输出格式不统一（部分仅 PASS 文案）；run-tests.py 对 unit/adversarial 仅看退出码；无 sanitizer/benchmark/MPS 映射；负例诊断文本与 expected.json 强耦合。
- 建议：新测试统一结果信封/计数/证据输出；引入 MPS 标签与覆盖清单；旧负例迁移时保留精确拒绝精神但不要复制旧诊断文本；加 ASan/UBSan/TSan（或等价）与独立验证脚本。

## 10. 对后续实现的建议

### 10.1 总体策略

1. **先冻结目标架构与契约，再写实现。** 由 lead/architect 先产出 P-013+ 提案/架构决定：机制内核边界、Cell/调用门/ticket、插件 ABI/清单、类型/检查/授权插件接口、存储/outbox/故障事实、信任/隔离、旧岛去留。未定契约前不把旧代码“补成”新系统。
2. **机制内核先行（M0），内核插件随后（M1+），用户/业务插件最后。** 不按旧模块顺序（arena→…→bridge）线性重写；按“固定点+最小核心→装载/引导→Cell/准入→授权/类型→协议/装配/视图→存储/恢复/outbox/故障→桥/隔离→全量验收”推进。
3. **以 MPS-01–54 为验收骨架，不继承旧 309 项结论。** 每条 MPS 建立证据条目（编号、版本、环境、前置、输入、观察、偏差、复现）；旧测试只作为历史参考或迁移素材。
4. **复用“更好的资产”而非旧结构。** 优先抽取 parser/schema、三态/错误码、并发/身份/FS/CPython/恢复原语与测试方法；重写状态机、插件宿主、协议/Cell、约束表示、outbox、结构库、旧 meta/boot。
5. **安全/信任前置到 M0/M1。** 不可信代码隔离不是后期补丁；若早期只支持受信插件，必须在文档与接口上明确“仅受信”，并拒绝未隔离的不可信装载。

### 10.2 建议里程碑（可调整）

| 里程碑 | 内容 | 出口条件（建议） | 主要 MPS |
|---|---|---|---|
| M0 机制内核 | 固定点（arena/句柄能力表/判定器/通道）+ 供给原语（.so 装载/git 访问/引导入口）+ 最小核心（调用门/结果信封/故障事实/效果意图/生命周期骨架/绑定模式结构） | 固定点接口与不变量有负例/对抗；无策略依赖；构建可独立出“机制内核”目标；调用门拒绝先于效果；故障事实不可删 | 17/29/30/33/35/44/49/50/52 基础 |
| M1 装载/引导/Cell 骨架 | 标准 C 插件 ABI/元数据/实例入口；Stage-0 + 内核插件清单；最小 Cell（身份/代/生命周期/调用门/停止排空）；内核授权插件与基础类型/检查插件最小实现 | 内核插件作为插件装载；候选不得自证；Cell 准入/在途/排空可测；内核组件由内核授权插件管理 | 19/27/28/30/31/39/45 |
| M2 授权/类型/检查/模式 | 默认授权模型 P/T/B/L、多来源独立授权、绑定与撤权；类型注册（CIC 模型+检查插件+构成/依赖/范围）；基础类型/检查插件；受限/非受限与授予；故障处置 | 授权不扩张/额度守恒/独立授权/失败关闭/模式与句柄标记；检查插件预算与依赖；处置插件不得放行/删事实 | 05/06/07/20/29/33–35/39–44/46/50–52/54 |
| M3 生命周期/槽位/交接/视图 | 统一 Cell 生命周期；服务槽位唯一绑定/线性化；交接状态机与类型/检查/授权兼容；desired/committed/retiring/epoch；候选/实际索引；F1/F2 修复 | 单槽位单准入代；旧代清理/迟到返回/子域视图；abort 后重绑/commit 后新交接；fence 重验授权 | 10/11/12/36/37/45–48 |
| M4 协议/元协议/装配 | 协议定义/实例/系统/业务提供者分离；模块组成员谓词；装配计划；协议演化/重分类；元协议控制代/继任；git 结构库与程序映像 | 有定义无实例/有实例无提供者/已选无授权不产生未授权调用；协议换版/提供者换代；元协议不得自证 | 03/04/22–27/31/32/41/42 |
| M5 存储/恢复/outbox/故障 | 三平面+git；写者日志；贡献记录/选择性撤销；恢复判定/待定/对账；outbox 完整状态机与适配插件；故障事实/处置/关键绑定；存储降级 | 故障切面（意图前/后、发送前/后、回执前/后、退役前/后）；未知不报完成；不盲重放；恢复同绑定；存储不可用拒绝耐久操作 | 08/09/14/15/18/38/53/54 |
| M6 桥/信任/端到端/验收 | 统一语言适配（C/Python/后续 Lean/CUDA）；不可信隔离；真实跨语言替换；全量 MPS-01–54 证据与独立验证/性能/负载 | 每条 MPS 有可复跑证据或豁免；不可信代码拒绝/隔离；性能/可达上界；独立验证不复用实现预期表 | 01/02/13/16/17/18/29/32/49 等全部 |

### 10.3 并行写区建议（避免踩踏）

> 原则：新目录承载新实现，旧 src 目录冻结为只读参考；公共契约/构建/生效文档由 lead/architect 单写；实现与独立验证分离。以下为建议，最终由 lead 定。

| 工作流 | 建议写区（新目录） | 内容 | 依赖/协调 |
|---|---|---|---|
| W0 契约/架构 | docs/proposals/P-013+、audit/implementation/v111-architecture-plan.md、公共头（include/ 或 src/mech/*.h 由 lead 定） | 机制内核边界、Cell/调用门/插件 ABI/类型/授权/存储/故障契约；ADR | 所有工作流先读；公共头单写 |
| W1 固定点与最小核心 | src/mech/（arena、handle/capability、judge、channel、sync、result、fault fact、intent） | 固定点 + 最小核心机制 | 只依赖 W0 头；不碰旧 src/kernel |
| W2 装载/引导/git | src/boot/（plugin loader、manifest、ABI/metadata、stage0、git access、kernel catalog） | 标准 .so 装载、内核插件清单、git 供给原语 | 与 W1 头对接；内核插件清单由 W0 定 |
| W3 Cell/生命周期/槽位/交接/视图 | src/cell/（lifecycle、admission、slots、handover、views、epoch、rebuild） | 统一 Cell、槽位/交接、视图/索引、元进程重建 | 依赖 W1/W2；与 W4/W5 接口评审 |
| W4 授权/类型/检查/CIC 适配 | src/auth/、src/types/、src/cic/ | 默认授权插件、多来源授权、类型注册/基础类型/检查插件、CIC 前端/适配 | CIC 内核接口由 cic-auditor 提案；不改 external |
| W5 协议/元协议/装配 | src/assembly/、src/protocol/、src/meta/ | 清单/成员谓词/装配计划；协议定义/实例/系统；元协议/控制代 | 依赖 W4/W3；与 W6 共享 git/存储接口 |
| W6 存储/恢复/outbox/故障/绑定 | src/storage/、src/outbox/、src/fault/、src/recovery/ | git 结构库、写者日志、缓存、outbox 插件、故障事实/处置、绑定/模式、存储降级 | 依赖 W1/W2；与 W3/W5 接口评审 |
| W7 桥/信任/隔离 | src/bridge/、src/lang/ | C/Python 适配、统一解释器生命周期、不可信隔离/信任声明 | 依赖 W1/W2/W3；安全前置 |
| W8 验证/证据/性能 | tests/（新子目录）、audit/verification/ | MPS 映射、负例/对抗/进程/并发/断电切面/基准；独立验证 | 不写实现代码；实现方不写验收预期表；可独立于 W1–W7 并行准备 |

- 构建/脚本/Makefile、AGENTS/生效文档、README、fixtures 全局表由 lead 或指定单写者维护；各工作流只提交自己写区的文件；公共头变更需评审并统一重编。
- 旧 src/kernel、src/meta、src/plugin、src/bridge、src/runtime 在迁移期保持只读；新实现不 include 旧内部头；确需复用时以“抽取到新模块 + 新测试”的方式，而不是让新代码依赖旧结构。
- 独立验证工作流应从 D13 v1.11/附录 C 生成反例与对照，不复用实现方预期表；每个里程碑至少包含一组合法对照、定向违规、单点变异。

### 10.4 对“先机制内核”的具体建议

- **先写边界测试再写实现：** 固定点/调用门/故障事实/outbox/模式绑定的负例与对抗优先；例如“无授权/缺键/显式空集/模式不匹配/过期租约/旧代票据/候选自证/故障事实删除/被阻断尝试入 outbox/未知回执重放”等。
- **把策略与机制分离做成结构事实：** 内核插件通过插件清单与 ABI 装载，机制内核不 include 授权/类型/协议/业务头；用编译期/链接期检查（可参考旧 check-ownership）保证依赖方向。
- **内核插件的最小可运行集：** K1 内核授权 + K2 基础类型/检查 + K3 元协议/装载 + K7 生命周期/槽位 + K10 outbox 是验证“插件化内核”闭环的最小集合；先证明它们能装、能过门、能被交接/更新、能失败关闭，再扩展业务协议。
- **CIC 适配：** 判定器固定点定义三态/模型范围/预算/版本接口；CIC 前端/适配层在 lv-MPS 内实现，external CIC 只通过稳定接口调用；需要 CIC 新接口时按所有者要求形成文档提案，不修改 external。
- **旧代码的去留：** 建议先保留旧岛文件与测试于原处，但明确“只读参考/历史基线”，新构建目标不再默认链接旧岛（或独立构建目标）；避免旧岛“全绿”干扰新验收。最终归档/移除由 lead 按审批流程决定。

## 11. 阻塞与需用户/lead 决定的问题

以下问题会影响方向或验收口径，建议在 P-013+ / 架构决定中明确；本次审计不擅自决定：

1. **信任/隔离基线（高优先，阻塞 MPS-29/13/49）：** 第一阶段支持哪些语言/插件形态？哪些属于不可信代码？不可信原生/Python 是否必须独立进程/最小 OS 权限？同进程是否只允许受信插件？没有这个决定，M0/M1 的插件装载与安全边界无法定。
2. **机制内核的精确边界（高优先，阻塞 M0 拆分）：** 调用门/结果信封/故障事实/效果意图/生命周期骨架中，哪些作为固定 C 核心，哪些作为内核插件？内核授权插件/基础类型/检查插件的“内核材料”范围？建议按本报告 §4 讨论并定稿。
3. **CIC 接口与责任划分（高优先，依赖 cic-auditor）：** external CIC 内核需要哪些新接口/由谁维护？lv-MPS 内 CIC 前端/适配层范围、类型模型表示、检查插件预算与判定接口；是否需要 P-013 提案。
4. **旧代码/旧测试处置（中高）：** 旧岛是否保留为历史参考/独立测试配置？是否从默认 make test 移除？旧 49 份清单语料迁移还是重写？旧 final-acceptance/README 状态如何更新？这会影响并行工作流和“完成”口径。
5. **git 与程序映像/发布（中高，阻塞 MPS-32/31）：** 系统 git CLI 版本/调用约束；仓库布局与段归档；程序映像字段；artifact digest/可复现/签名流程；开发版强制无签名如何体现。是否需要新提案。
6. **内核插件 ABI/元数据与引导映像（高，阻塞 M1）：** 标准 .so 插件 ABI、元数据/清单格式、实例入口、内核插件目录、候选/旧规则 A0–A3、信任锚/初始材料；与 Stage-0/git 的关系。
7. **outbox 与存储能力/耐久等级（中高，阻塞 M5）：** outbox 状态机/重试/查询/补偿/适配插件接口；存储能力声明与降级；非持久存储不得冒充完成/恢复；断电/进程崩溃/并发切面的验收口径。
8. **类型/约束表示与模式（中高）：** 是否沿用旧位掩码/字符串键？路径/区间/资源范围如何表示与版本化？受限/非受限模式、句柄模式标记、检查插件预算的具体口径；与 CIC 模型映射。
9. **F1/F2 语义裁定（中）：** 槽位终态解绑后的复用/代际语义；fence/commit 重验失败后的回滚/故障事实/旧代保留语义；是否接受“过期授权提交新代”作为临时边界（不应接受）。
10. **旧错误码 22/50 与版本化诊断（中）：** D13 附录 B 说未定义编号的接口不发射、版本化诊断区分；当前删除 22/50。新实现是保持删除并用诊断字段，还是按接口版本恢复；需与错误码闭集/诊断信封一起定。

## 12. 未覆盖与局限

- 本次为只读审计，未逐行审阅全部 19,565 行源码；重点通读了头文件、函数清单、runtime/meta/slots/outbox/store_fs/loader 等关键路径，其余模块按接口/测试/审计材料与静态检索判断。未做形式化验证、未运行 TSan/ASan/Valgrind、未做性能基准、未做断电/多进程/不可信隔离实验；这些应在后续独立验证中补齐。
- 未修改 external/level-cic-kernel，也未评估其内部实现；CIC 集成由 cic-auditor 负责。
- 未运行旧规格之外的隐藏测试；负例仅按仓库 expected.json 校验；不能证明旧预期本身正确。
- 既有 audit 报告与日志（progress-20261213、final-acceptance、wsl-baseline、report-*）仅作为背景/已知边界参考；本报告以本次实跑、探针与当前源码为准。最终实施范围/顺序以 lead 汇总与用户批准为准。

## 附录 A：单元测试逐项结果【实跑】

命令：make -j8 BUILD=/var/tmp/lv-mps-audit-code-20261218/build test；日志 /var/tmp/lv-mps-audit-code-20261218/make-test.log。

| 单元测试 | 输出摘要 |
|---|---|
| test_arena | 4708 checks, 0 failures |
| test_blocks | 515 checks, 0 failed |
| test_boot | 302 checks, 0 failed |
| test_bridge | 533 checks, 0 failed |
| test_cold_start | fail-stop: cold start rebuilt Cp, no old grants, corrupt cache quarantined |
| test_constraint | 1034 checks, 0 failed |
| test_effect | 967 checks, 0 failed |
| test_handle | 15563 checks passed |
| test_handover | 6036 checks, 0 failures |
| test_handover_corrupt | 348 checks, 0 failures |
| test_headers | ok: all headers includable and types visible（仅 13 个头，见 §3.5） |
| test_integration_handover | 406 checks, 0 failed |
| test_journal | 6490 checks, 0 failed |
| test_parse | 2491 checks, 0 failed |
| test_plugin | 416 checks, 0 failed |
| test_pool | 26615 checks passed |
| test_protocols | protocol plugin composition, scoped withdraw, reclassification, manager succession OK |
| test_python_bridge | embedded CPython 3.10.12 ...（264 checks） |
| test_registry | 1658 checks, 0 failed |
| test_report | 2915 checks, 0 failed |
| test_runtime | C/Python commit+abort, isolation, dependency replacement, revoked in-flight=1, borrowed interpreter OK |
| test_schema | 956 checks, 0 failed |
| test_schema_fixtures | 49 份，语境 CTX-1（modules=2, protocols=3） |
| test_slots | 1452 checks, 0 failed |
| test_store | 901 checks, 0 failed |
| test_store_fs | 359 checks, 0 failed；race 行 reads=1250628 transient_open_fail=0 |
| test_sync | 140 checks, 0 failed |

负例：234 个全部 PASS（exit 1 且诊断逐字匹配 expected.json）；对抗：48 个全部 PASS（exit 0）。完整日志见上述路径；本次未将日志复制进仓库（写区限制）。

## 附录 B：本次探针与命令证据

~~~sh
# 1) 独立副本构建/测试/示例（摘要）
A=/var/tmp/lv-mps-audit-code-20261218
make -j8 BUILD="$A/build" test        # exit 0; unit 27 / negative 234 / adversarial 48 / failures 0
make -s BUILD="$A/build" demo         # exit 0; 7 / 14 / 21
# 2) 既有独立探针（链接当前库）
gcc -std=c17 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -Isrc audit/verification/value_contract.c "$A/build/liblvmps.a" -pthread $(python3-config --embed --ldflags) -o "$A/value_contract" && "$A/value_contract"
gcc -std=c17 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -Isrc audit/verification/outbox_crash.c "$A/build/liblvmps.a" -pthread $(python3-config --embed --ldflags) -o "$A/outbox_crash" && "$A/outbox_crash" "$(mktemp -d /var/tmp/lv-outbox-XXXXXX)"
# 3) F1 探针（本次）
# slot_rebind_probe.c：begin/drain/abort/unbind 后 bind_after=30、begin_after=30（E_NOT_READY）
# 4) F2 探针（本次）
# fence_auth_probe.c：bind_rev2_short_lease 后等待租约过期；fence_after_lease_expiry=0；decide_commit=0；invoke_gen2_after_commit=23
~~~

- 探针源码位于 /var/tmp/lv-mps-audit-code-20261218/（slot_rebind_probe.c、fence_auth_probe.c），未写入仓库；如需复现，按上述命令重新生成/编译即可。
- 源码位置引用：src/meta/slots.c:337/353–393/425/441；src/runtime/cell.c:576–677；src/runtime/outbox.c 全文件；src/bridge/python_value.c:13–57；src/bridge/python_bridge.c:806–930；src/runtime/protocol.c:1–2/48–56；tests/unit/test_headers.c；Makefile:15–101。

## 附录 C：当前文件到建议工作流的映射（供派单参考）

| 现有资产 | 建议去向 |
|---|---|
| kernel/arena.c、handle.c、sync.c、report.c、errors.c | W1 固定点/最小核心（重定契约后抽取） |
| kernel/constraint.c、pool.c、registry.c | W1/W4（约束/资源/生命周期原语；按类型/授权重构） |
| kernel/effect.c、journal.c、recovery.h | W6 效果/恢复插件（升级贡献记录/写者日志） |
| kernel/store.c、store_fs.c、store_internal.h | W6 存储插件 + git 供给原语（结构库改 git） |
| manifest/parse.c、schema.c、tests/fixtures | W5 装配/清单插件（扩展成员谓词/类型/外部依赖） |
| meta/blocks.c、boot.c | W5 元协议/装配 + W2 引导（重写） |
| meta/handover.c、slots.c | W3 Cell/槽位/交接（保留并发设计，修 F1/F5） |
| plugin/host.c、plugin.h | W2 标准插件装载（重写） |
| bridge/python_bridge.c、python_value.c | W7 语言适配（统一解释器生命周期/隔离） |
| runtime/cell.c、protocol.c、outbox.c、recover.c、loader.c | W3/W5/W6 原型参考（不直接沿用目标架构） |
| tests/unit、negative、adversarial、scripts | W8 验证（迁移/重写为 MPS 证据；旧测试作参考） |
| audit/verification/value_contract.c、outbox_crash.c | W8 独立探针基线（纳入新测试与 MPS 映射） |

---

**报告结束。** 本报告不构成任何 MPS 通过结论；所有“已通过”均仅指本次在 WSL 独立副本上执行的旧基线/探针结果，其范围与局限见正文。
