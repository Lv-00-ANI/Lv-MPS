# M10 WP-07 独立验证审计目录（kplug 包装器/清单/装载快照）

- 任务：task-94（M10.WP07V），验证对象为 task-90 `m10-wp07-manifest` 实现（MPS-30 主、MPS-53；C6/D-9）。
- `PLAN.md`：验证计划、写区、独立边界、复跑命令与 signoff 前提。
- `ORACLE.md`：由 P-013 D1、冻结 `include/lvmps/kernel/initial.h` 契约与公共 ops 头推导的独立 oracle（O1–O6）。
- `PREFLIGHT-REPORT.md`：预检环境、结果、观察到的 25 项产物 SHA、依赖自依赖告警复核结论、未覆盖项。
- `SIGNOFF-REPORT.md`：final6 正式 signoff 报告（fresh BUILD、freeze 25/25 SHA 校验、321/321 通过）。
- `runs/20261220-wp07-precheck-01/`：预检 run 证据（`result.json`、`env.md`、`summary.md`、`observed-artifacts-sha256.txt`、`raw/` 构建/编译/探针/静态日志）。
- `runs/20261220-wp07-signoff-02/`：**正式 signoff run**（`--mode signoff`，final6 freeze 25/25；与 precheck 同 321/321）。`runs/20261220-wp07-signoff-01/` 为措辞修订前的同内容 signoff（321/321，freeze 25/25），保留不改。
- 独立探针与敌对夹具位于 `tests/v111/independent/m10/wp07/`。

## 当前结论（2026-12-20 final6 正式 signoff）

- **正式 signoff：321/321 通过，0 失败，0 阻断**（静态面 26 + P01 114 + P02 89 + P03 61 + P04 31）；run `20261220-wp07-signoff-02`，`--mode signoff`。
- **freeze 全项校验**：`audit/verification/v111/M10/freeze-sha-final6.txt` 25 项（liblvmps_v111.a、libcic.a、23 kplug）全部匹配；runner 以 fresh BUILD `/var/tmp/lv-mps-m10-wp07-final6-02/lib` 重新构建产物逐项核对，同时核对 freeze 源 `/var/tmp/lv-mps-lead-final6/v111` 对应文件 SHA；25/25 matched、mismatches=0。
- 预检 run `20261220-wp07-precheck-01` 同样 321/321（保留为预检证据）；`20261220-wp07-signoff-01` 为同一 signoff 结论（仅 evidence_class/goal 措辞修正前生成，保留不改）。
- 未发现 WP-07 实现缺陷。此前静态告警（manifest 依赖自依赖）经实现方核查为变量命名误归属；复核确认无自依赖、无未来 id、无未知/重复依赖，且实现已增加返回前依赖校验并重命名数组；独立 P01 oracle 断言 25 条依赖全部 `dep<id`、M1 前 7 项依赖集合与 catalogue 一致，全部通过。
- 只写 `audit/verification/v111/M10/wp07/**` 与 `tests/v111/independent/m10/wp07/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交/推送。