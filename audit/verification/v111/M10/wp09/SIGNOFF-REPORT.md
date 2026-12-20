# M10 WP-09 正式 signoff 报告（task-91；final6 冻结）

| 项 | 内容 |
|---|---|
| 任务 | task-91：M10.WP09V 类型 derived 注册/快照比较/首差异 独立验证 |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | **正式 signoff 通过（165/165）**；最终证据 run `20261220-signoff-final6-02` |
| 冻结基准 | lead `final6`：`audit/verification/v111/M10/freeze-sha-final6.txt`（SHA-256 `35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e`，25 项产物） |
| 被测冻结产物 | `liblvmps_v111.a = 85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3`；`libcic.a = 360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83`；23 个 `kplug_*.so` 与 manifest 逐项一致 |
| 写区 | `tests/v111/independent/m10/wp09/**`、`audit/verification/v111/M10/wp09/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交 |

## 1 最终结论

- 在 lead 冻结的 final6 上，以**全新私有 BUILD** + **新 run-id** + **freeze 清单**执行正式 signoff：`20261220-signoff-final6-02` **全部通过，165/165**。
- 6 个检查项全部 pass、零 fail/blocked/timeout/start_error：STATIC 6、DERIVED 59、SNAPSHOT 43、COMPAT 27、LOOKUP 14、RECOVERY 16；全部 expected=checked、`count_formula_ok=true`。
- 冻结校验双重成立：
  1. manifest 25 项指向 `/var/tmp/lv-mps-lead-final6/v111/**`，`sha256sum -c` 25/25 OK（runner `freeze.matched=25, mismatches=[]`）。
  2. 本 run 的全新 BUILD `/var/tmp/lv-mps-m10-wp09-signoff-run2/lib` 产出的 25 项（lib、libcic、23 kplug）逐一复核 SHA-256，与 manifest **25/25 全等**（`signoff_reproducibility.matched=25, mismatches=[]`）；证明被测产物即冻结产物。
- **未发现 WP-09 范围内实现缺陷。** 中间预检中修正的均为探针/oracle/runner 自身问题（见 `PREFLIGHT-REPORT.md`）；不影响任何实现结论。
- 范围限制：本 signoff 只关闭 WP-09 的 C3 独立验证切片（MPS-14/42 的派生注册/真实第二合法状态/首差异/旧 M2 兼容/lookup 失败关闭/M6b 对齐），**不关闭 MPS-14/42 整项**，不宣称 U3/U5 或完整持久 git 快照仓/崩溃恢复编排。

## 2 冻结校验与构建证据

- 冻结清单：`audit/verification/v111/M10/freeze-sha-final6.txt`（25 项：liblvmps_v111.a、libcic.a、23 kplug）；直接校验命令 `wsl.exe -d Ubuntu -- sha256sum -c .../freeze-sha-final6.txt` → 25 行全部 OK。
- 捕获：`runs/20261220-signoff-final6-02/result.json` 的 `freeze`（`entries=25, matched=25, mismatches=[]`）与 `signoff_reproducibility`（`entries=25, matched=25, mismatches=[], fresh_artifacts=[liblvmps_v111.a, libcic.a, 23 kplug]`）。
- 全新 BUILD：`make -s -j8 BUILD=/var/tmp/lv-mps-m10-wp09-signoff-run2/lib v111-build v111-cic v111-plugins` → rc=0，elapsed 143.80 s（等共享 build lock 后完成，非 skipped；`runs/20261220-signoff-final6-02/raw/build.log`）。
- 产物 SHA-256（run-02 记录，与 final6 一致）：`liblvmps_v111.a = 85f461b0…d18a3`；`libcic.a = 360eb27c…aa83`；23 kplug 全部 25/25 匹配（逐项见 `result.json.artifacts` 与 freeze manifest）。
- 环境：WSL2 Ubuntu 22.04 x86_64（Linux 6.18.33.2-microsoft-standard-WSL2），GCC 11.4.0，Python 3.10.12；git HEAD `4963737ba9fff1c252fcb73857815bbb903683f6` + 冻结工作树（dirty=true，含所有已批准未提交改动）。

## 3 正式 signoff 探针结果（run `20261220-signoff-final6-02`）

| 探针 | 形式 | 判据 | 结果 | 关键证据 |
|---|---|---:|---|---|
| M10-WP09-STATIC | 静态独立性 | 6 | pass | 公共探针无实现内部头/实现测试/预期表；仅 LOOKUP 显式 seam；runner 不编译实现测试 |
| M10-WP09-DERIVED | 公共 ABI 真实探针 | 59 | pass | 显式/继承 checker 派生；父/根不可变；幂等/冲突/参数错误/容量满零变更；CIC 缺 decider/UNDECIDABLE/PROBLEM 失败关闭且计数+1，恢复 decider 后成功；view CIC evidence 与直接 judge 一致；新版本 SUPERSEDED 且旧 pin/view 仍有效；满容量 `E_POOL_FULL/CAPACITY` 零变更、幂等重放 OK |
| M10-WP09-SNAPSHOT | 公共 ABI 真实探针 | 43 | pass | 真实 A（base+D1）→B（+D2）首差异 offset=24；第三真实 env 同 generation/同 checker section/同长度但 D1 用户类型不同：header 首差异 48、payload 首差异= D1 记录 content_hash 17080、payload 差异≥3；import 回放逐字节等于 B 且 equal=1；malformed/version/hash/坏参数/截断/4 MiB 边界符合；纯 helper 200 对差分+8KiB 向量匹配独立 oracle |
| M10-WP09-COMPAT | 公共 ABI 真实探针 | 27 | pass | API=3、`_M2=2`；ops 旧 14 指针偏移冻结、新 2 指针追加（152/160，sizeof 168）；旧 M1/M2 注册/导出/导入/pin/current/view/invalidate/revalidate/stats 在 M10 ops 前后均成立 |
| M10-WP09-LOOKUP | 内部 seam 探针（非公共 ABI） | 14 | pass | 精确活动 `(cells,gate)` 解析；跨对/无实例/NULL/卸载 fini 后失败关闭且 `out_ops=NULL`；对等存活实例仍解析；只读 |
| M10-WP09-RECOVERY | 公共 ABI + M6b 真实工具 | 16 | pass | 真实 store 存 anchor A、真实 recovery 对 registry B 运行 → `state=ISOLATED`、`first_diff_kind=SNAPSHOT`、`first_diff_offset=24`，等于 compare_snapshot/纯 helper/独立字节扫描；B/B 对照无 snapshot 差异 |

合计 **165/165**；run-02 各探针二进制 SHA-256（`result.json`）：DERIVED `722147bdead6b53aff297f7b30bcd73b77897e041b199c5b15b75213c7050748`、SNAPSHOT `959314fcf794d9705050f6dfb0d752cb7daf915bb1a83302c6d1ae1158a85c40`、COMPAT `048dfaf0642400eaa2bb2e2da859667c83f6490a6f5c61c0cb2d9a198dcbcec5`、LOOKUP `f2469c36b3e3ffa5f0c7d033a4db016c218f257e9ec09dc2208f4e0fca5d4351`、RECOVERY `0d9a2c011a638e07ad2cae35d4515b37244aef901e6fccacfaa1e3dc2470bb6d`。

## 4 证据与复跑

- 最终证据：`audit/verification/v111/M10/wp09/runs/20261220-signoff-final6-02/{result.json,summary.md,env.md,raw/{build.log,static_surface.log},probes/<ID>/{compile.log,run.log}}`。
- 首个 signoff run `20261220-signoff-final6-01` 同样 165/165 pass（同一冻结/manifest，lib SHA 相同）；其 `uncovered[0]` 仍带预检模板句，因此修正 runner 的 signoff 模式模板文本（仅验证侧 runner，无实现改动）后以全新 BUILD/新 run-id 重跑 `-02`，`-02` 为最终签收 run；`-01` 保留为历史。
- 复跑命令（在仓库根、无并发构建时）：

```sh
wsl.exe -d Ubuntu -- bash /mnt/c/Users/xingg/Desktop/lv-MPS/tests/v111/independent/m10/wp09/scripts/run_wp09.sh \
  --mode signoff \
  --freeze-file /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt \
  --build-root /var/tmp/lv-mps-m10-wp09-signoff-run2 --run-id <新 run-id>
```

runner 在 signoff 模式下：校验 manifest 各文件 SHA → 全新 BUILD → 将新构建的 lib/libcic/23 kplug 与 manifest 逐项比较（on mismatch 即 exit 3，不产生可签收证据）→ 编译/运行 6 个检查项 → 追加式落盘。

## 5 独立性与证据边界

- 公共探针只用 `include/lvmps/**` 与独立 M2/M6b 验证夹具（`tests/v111/independent/m2/**`、`m6b/**`），不使用实现源码、实现测试、实现预期表或旧 309 结论。
- 唯一非公共头在 `M10-WP09-LOOKUP`（`src/v111/internal/type/type_service_lookup.h`），在 result/静态检查/README 中显式标注为内部 seam 证据，不作为公共 ABI 承诺。
- 静态面检查 `M10-WP09-STATIC` 6/6 通过；预检、签收 run 分层标记，中间失败 run 全部保留。

## 6 未覆盖 / 不宣称（与 run-02 `result.json.uncovered` 一致）

1. 本 run 只对 lead freeze manifest 的 25 个产物（lib/liblcic/23 kplug）复核；`MPS-14/42` 整项不由此关闭；U3 断电/耐久外部不执行。
2. CIC 外部批准版本 U5 不在此证明；使用 boot 安装的当前真实 decider，并独立直接调用 judge 作对照。
3. lookup “同一 (cells,gate) 多活动实例”歧义分支无法经公共 boot 构造，未覆盖；无实例/NULL/错配/fini 后/对等存活已覆盖；LOOKUP 为内部 seam 探针。
4. `compare_snapshot` 仅校验 LVMPS-TS 容器头/哈希，不解析 payload 语义；构造 anchor 为 header-valid；合法第二状态由真实 register_derived_type + 导入回放证明。
5. 持久 git 快照仓/分段/锚点/完整崩溃恢复编排属 M6b/WP-17；本 WP 仅证明 compare_snapshot 与真实 recovery 首差异语义对齐（含 B/B 对照）。
6. 不宣称生产可用；不关闭其他 WP 或 G 门。

## 7 task 状态

- 预检：`PREFLIGHT-REPORT.md`（run-08 全新 BUILD 预检 165/165）。
- 正式 signoff：本报告（run-02，165/165，25/25 SHA 冻结校验 + 全新构建复现）。
- 满足 task-91 完成后可标记 complete；本代理未提交/未 push。
