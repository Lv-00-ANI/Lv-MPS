# M6a 证据模板（evidence-template）

每次 `run_all.py` 在 `audit/verification/v111/M6a/runs/<run-id>/` 独占创建目录（已存在则 NN 递增，不覆盖）：

```
runs/<run-id>/
  env.md          # 环境/树指纹/制品 SHA/build/compile rc
  result.json     # 判定权威（exit_criteria）
  summary.md      # 人读摘要表
  raw/
    build.log     # real-abi: make ... 输出
    compile.log   # real-abi: compile_check.sh 输出
    M6a-P01.log ... M6a-P07.log  # 每个探针 stdout(JSONL)/stderr/rc/timeout/signal
```

## run-id 约定

`<UTC date YYYYMMDD>-<commit12>-<dirty-tree8|clean>-<backend>-<NN>`；
dirty 时含 `-dirty-<tree8>`，tree_hash = sha256(git status --porcelain + git diff --binary) 前 16 位。

## result.json 关键字段

- `run_id`、`backend`（real-abi/planning）、`timestamp_utc`、`tree{commit,dirty,status_lines,tree_hash}`；
- `env{uname,gcc,make,git,python}`、`build_root`、`build_rc`、`compile_rc`；
- `artefact_sha256{liblvmps_v111.a, libcic.a, kplug/*.so}`；
- `probes[]`：每项 `id/name/kind/backend/raw/rc/signal/timed_out/start_error/elapsed/expected/checked/passes/failures/blocked/count_formula_ok/verdict/reasons/binary_sha256/cases[]`；
- `totals{expected,checked,passes,failures,blocked}`；
- `exit_criteria{pass,reasons[]}`：**唯一判定权威**；任何 build/compile 非零、任一 probe verdict≠pass、任一 blocked、total expected=0 或 failures>0 → pass=false；
- `eu_map`、`mps_slice`、`uncovered`（范围与未覆盖声明）。

## 判定规则（runner 后置）

- real-abi：build rc=0、compile rc=0、所有 probe verdict=pass、无 blocked、无 timeout/signal/start_error、计数公式成立；
- planning：仅静态/自检运行，真实 ABI 探针记 blocked → exit_criteria=false（永不算验收）；
- 探针自身退出码：pass→0、fail→1、blocked→2；runner 另查 JSONL summary 计数公式与 rc 一致；
- 任何“超时/信号/无法启动/编译失败”不计为成功拒绝。

## 正式 signoff 记录要求（回填 report.md）

- lead 冻结快照（commit/tree_hash、liblvmps_v111.a/libcic.a 与 kplug .so SHA-256）；
- 在该快照上新 run-id 的 real-abi `result.json.exit_criteria.pass=true`；
- `artefact_sha256` 与 lead 冻结值逐项一致；
- P01–P07 全 pass；未覆盖项仍显式列出；不关闭任何 MPS 整项/G 门。
