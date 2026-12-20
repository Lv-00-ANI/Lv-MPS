# M10 WP-09 预检报告（task-91；precheck，非 signoff）

| 项 | 内容 |
|---|---|
| 任务 | task-91：M10.WP09V 类型 derived 注册/快照比较/首差异 独立验证 |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | **预检通过（165/165）**；随后已完成 **final6 正式 signoff 通过（165/165，run `20261220-signoff-final6-02`）**，见 `SIGNOFF-REPORT.md` |
| 工作树 | `C:/Users/xingg/Desktop/lv-MPS`（WSL `/mnt/c/Users/xingg/Desktop/lv-MPS`），HEAD `4963737ba9fff1c252fcb73857815bbb903683f6` + 其他 lane 未提交改动；本代理未提交 |
| 写区 | `tests/v111/independent/m10/wp09/**`、`audit/verification/v111/M10/wp09/**`；未改实现/公共头/Makefile/旧树/external/D13 |

## 1 结论

- 预检 run-08（全新私有 BUILD，`runs/20261220-precheck-real-abi-08/`）全部通过：6 个探针/静态检查，合计 **165/165** 个判据（静态 6、DERIVED 59、SNAPSHOT 43、COMPAT 27、LOOKUP 14、RECOVERY 16），零失败/阻塞/超时/启动失败；所有 expected=checked，`verdict=pass`。此前 run-06（`--skip-build`，复用 run-02 的库）同样 165/165 pass。
- **未发现 WP-09 范围内的实现缺陷**（派生注册治理、快照首差异、旧 M2 兼容、type service lookup、M6b 首差异对齐均与独立 oracle 一致）。
- 独立性：`M10-WP09-STATIC` 6/6 通过（公共探针仅含公共头和独立 M2/M6b 夹具；只有 `wp09_lookup.c` 显式 include 内部 seam 头；不读取实现测试或预期表）。
- 预检使用当前工作树（含并发未提交修改），**不构成签收**；MPS-14/42 整项不由此关闭。

## 2 环境与证据

- 环境：WSL2 Ubuntu 22.04，`Linux 6.18.33.2-microsoft-standard-WSL2 x86_64`，GCC 11.4.0；Python 3.10.12；命令见各 run 的 `env.md`/`summary.md`。
- 构建（run-08 对当前树的全新私有 BUILD）：`make -s -j8 BUILD=/var/tmp/lv-mps-m10-wp09-pre4/lib v111-build v111-cic v111-plugins` → rc=0，30.12 s（`runs/20261220-precheck-real-abi-08/raw/build.log`）。早期 run-02 曾在 `/var/tmp/lv-mps-m10-wp09-pre2/lib` 全新构建（rc=0，47.54 s），run-03..06 用 `--skip-build` 复用该库做探针迭代。
- 库/工具 SHA-256（run-08）：`liblvmps_v111.a = e3645281e9d7ecd368ec6ba5dbec63df57bf671e2576b2aa23e384bb7587ce8c`；`libcic.a = 360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`；冻结 `kernel/type.h = 919533f6381d38fd7b76356f8c41c4193667cef182939607f958da03989b78d9`；`type_system.c = 8560d033e4432f5fb1246e03d40265a834fdaa4c572de62843dac4e9696208b0`；`type_snapshot.c = 3e005970b405e3283fb6c40cc2fbc8ee29d29825d31a26d3cfb77b9c9bb180f7`。（run-06 记录的早期库 SHA 为 aeda0799…463d。）
- 预检主证据：`runs/20261220-precheck-real-abi-08/{result.json,summary.md,env.md,probes/<ID>/{compile.log,run.log},raw/static_surface.log}`；早期 `runs/20261220-precheck-real-abi-06/` 及中间 run 保留。

## 3 探针结果（run-08；run-06 相同）

| 探针 | 形式 | 判据 | 结果 | 关键独立证据 |
|---|---|---:|---|---|
| M10-WP09-STATIC | 静态扫描 | 6 | pass | 无实现内部头（除显式 seam）、无实现测试/预期表引用 |
| M10-WP09-DERIVED | 公共 ABI 真实探针 | 59 | pass | 显式/继承 checker 派生成功；父/base 记录不变；幂等/冲突/参数错误/容量满均零变更（导出字节等）；CIC 缺 decider/UNDECIDABLE/PROBLEM 失败关闭且计数器+1，恢复 decider 后成功；view 的 CIC evidence 与直接 judge 结果一致；新版本使旧版本 SUPERSEDED 但旧 pin/view 仍有效；容量满 `E_POOL_FULL/CAPACITY` 零变更且幂等重放仍 OK |
| M10-WP09-SNAPSHOT | 公共 ABI 真实探针 | 43 | pass | 真实 A（base+D1）→B（+D2）`compare(A)` 首差异 offset=24；第三真实 env 同 generation、同 checker section、同长度、不同 D1 类型名/scope：header 首差异 48，payload 首差异恰为 D1 记录 content_hash=17080，payload 差异字节≥3；import 回放后重导出逐字节等于 B 且 equal=1；malformed/version/hash/坏参数/截断/4MiB 边界均符合；纯 helper 200 对差分+8KiB 向量全部匹配独立 oracle |
| M10-WP09-COMPAT | 公共 ABI 真实探针 | 27 | pass | API=3、`_M2=2`；`lv_type_system_ops` 旧 14 指针偏移冻结、新 2 指针追加于 check_view_stats 之后（offset 152/160，sizeof 168）；旧 M1/M2 注册/导出/导入/pin/current/view/invalidate/revalidate/stats 操作在 M10 ops 使用前后均成立 |
| M10-WP09-LOOKUP | 内部 seam 探针（非公共 ABI） | 14 | pass | 精确活动 `(cells,gate)` 解析到本实例 ops；跨对/无实例/NULL/卸载 fini 后全部失败关闭且 `out_ops=NULL`；存活对等实例仍可解析；lookup 只读 |
| M10-WP09-RECOVERY | 公共 ABI + M6b 真实工具 | 16 | pass | 真实 store 存 anchor A、真实 recovery 对 registry B 运行 → `state=ISOLATED`、`first_diff_kind=SNAPSHOT`、`first_diff_offset=24`，等于 compare_snapshot/纯 helper/独立字节扫描；B/B 对照不报 snapshot 差异 |

## 4 缺陷与处理记录

1. **未发现实现缺陷**：预检 06 全部通过，没有需报 lead 的 WP-09 实现缺陷。
2. **探针/runner 自身缺陷（已修正，仅影响中间 run，不计入实现结论）**：
   - run-01：交接调用超时中止，只留下未完成目录（保留作历史，不覆盖）。
   - run-02：runner 未把 `wp09_util.c` 链入探针 → 5 个 C 探针链接失败（blocked）；已修 runner（不是实现缺陷）。
   - run-03：探针 oracle 若干错误：COMPAT 结构尺寸多算一个指针；DERIVED 旧 view 查询误用 D2 过滤器；SNAPSHOT 将容器 `snapshot_hash` 误当整串 FNV（应为 header[0..55]||payload）、将 compare 首差异误预期为 payload 深处（容器先校验 payload_hash，合法容器内容不同时最早差异必在 48/24 头部）、`struct_size=sizeof+77` 误当合法（契约只接受 0 或 sizeof）；均已按冻结公共契约修正。
   - run-04/05：SNAPSHOT 第三个真实状态定位 D1 记录时 `idpos` 未加 type_section 基址、anchor/current snapshot_hash 期望对调；已修正。
3. **环境事件（非代码缺陷）**：run-07 尝试全新 BUILD 时，共享仓库构建锁被其他 lane 的 `_v111_negative` 长时间持有，make 在 180 s 锁超时后退出（rc=2，`runs/20261220-precheck-real-abi-07/raw/build.log`）；该 run 记为 blocked，不影响 run-06 预检结论。正式 signoff 需在无并发构建时执行全新 BUILD。

## 5 未覆盖 / 限制（与 PLAN/ORACLE 一致）

- 正式 signoff 已于 final6 冻结后执行并通过：`SIGNOFF-REPORT.md`（run `20261220-signoff-final6-02`，165/165，manifest 25/25 校验 + 全新 BUILD 25/25 复现）。
- 不关闭 MPS-14/42 整项；U3 断电/耐久不执行；U5 CIC 外部批准版本不证明（使用当前 boot 安装的真实 decider）。
- compare_snapshot 只校验 LVMPS-TS 容器头/哈希，不解析 payload 语义；构造的 header-valid anchors 不是 import-合法快照，合法状态证据来自真实 register_derived_type + 导入回放。
- lookup 的“同一 (cells,gate) 多活动实例”歧义分支无法经公共 boot 构造，列为未覆盖；LOOKUP 是内部 seam 探针而非公共 ABI。
- 持久 git 快照仓/分段/锚点/完整崩溃恢复编排属 M6b/WP-17；本 WP 只对齐 compare_snapshot 与真实 recovery 的首差异。

## 6 signoff 门（已完成）

1. lead 已发布 final6 冻结清单 `audit/verification/v111/M10/freeze-sha-final6.txt`（25 项）。
2. 已执行 `--mode signoff --freeze-file .../freeze-sha-final6.txt --build-root /var/tmp/lv-mps-m10-wp09-signoff-run2 --run-id 20261220-signoff-final6-02`；manifest 25/25 校验，全新构建 25/25 复现冻结 SHA，165/165 通过。
3. 结论与证据见 `SIGNOFF-REPORT.md`；可 complete task-91。
