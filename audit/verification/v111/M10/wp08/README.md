# M10 WP-08 独立验证（task-92）

本目录是 M10.WP08V（装配 stage8 真实五维深层核验 / stage9 全量就绪发布）的独立验证证据。实现与独立验证分离：探针只用公共头与既有独立 M4 公共 ABI 夹具，不引用实现内部/实现测试/预期表/旧 309。

## 内容

- `ORACLE.md`：独立 oracle（五维、报告规范化/防谎报、stage8/9/旧版本、只读预检、旧 M3 兼容、未覆盖）。
- `PLAN.md`：探针/用例映射、环境命令、运行记录。
- `DEFECTS.md`：首轮 3 缺陷、r2 修复复验证据、非缺陷/未覆盖项。
- `PREFLIGHT-REPORT.md`：预检与 r2 复验报告；正式 signoff 待 final6 新冻结 15 项 SHA。
- `runs/<run-id>/{result.json,summary.md,env.md,raw/*.log}`：append-only 证据（旧 run 不改）。
- 探针与 runner：`tests/v111/independent/m10/wp08/probes/`、`.../scripts/run_all.py`（另有 `compile_probe.sh` 手动编译）。

## 当前状态

- **正式 signoff 已完成（final6 冻结）**：`runs/20261220-wp08-signoff-final6-04`，详见 `SIGNOFF.md`。
  - 全新私有 BUILD `/var/tmp/lv-mps-m10-wp08-final6-run4`（从 final6 冻结树 cwd 构建，rc=0）产物 SHA 与 `audit/verification/v111/M10/freeze-sha-final6.txt` **25/25 全部匹配**；lead 冻结 BUILD `/var/tmp/lv-mps-lead-final6/v111` 也 **25/25 匹配**。
  - 结果：**149 pass / 0 fail / 2 blocked**（P01 28/28、P02 45pass/2blocked、P03 27/27、P04 32/32、P05 9/9、P06 8/8）；2 blocked 为 C9 无法黑盒注入的 AUTH corrupt/provider-unavailable，未覆盖不计通过。
  - 范围：WP-08 独立验证范围；不关闭 MPS 整项/G 门；未提交。
- 过程证据（append-only）：
  - 首轮预检 `runs/20261220-wp08-preflight-02`：139 pass / 9 fail / 2 blocked，暴露 3 缺陷。
  - r2 复验 `runs/20261220-wp08-precheck-r2-02`：149 pass / 0 fail / 2 blocked，3 缺陷复验通过。
  - signoff 尝试 01（超时中断空目录）、02（快照 cwd 构建，DWARF comp_dir 不同致 SHA 不匹配，不用于 signoff）、03（并发构建锁超时，不用于 signoff）均保留不改；权威 signoff 为 04。

## 内容补充

- `SIGNOFF.md`：final6 正式 signoff 报告（冻结 25 项 SHA 校验、探针结果、缺陷关闭确认、未覆盖清单）。
- `ORACLE.md`、`PLAN.md`、`DEFECTS.md`、`PREFLIGHT-REPORT.md` 及 `runs/<run-id>/` 为 oracle/计划/缺陷/预检过程与 append-only 证据。

## 复跑

见 `SIGNOFF.md` §1 与 `PREFLIGHT-REPORT.md` §1；runner 退出码 0 全部通过、1 有失败、2 仅 blocked（本轮 WP-08 为 2 blocked-C9）、3 run-id 已存在。planning 只做静态面检查，非验收。
