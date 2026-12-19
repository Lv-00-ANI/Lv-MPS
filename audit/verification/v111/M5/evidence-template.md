# M5 独立验证证据模板（run 目录）

每个 run 目录由 runner 以 `os.mkdir` 独占创建、只增不删；路径：
`audit/verification/v111/M5/runs/<YYYYMMDD>-<commit12>[-dirty-<tree8>]-<backend>-NN/`。

| 文件 | 字段 |
|---|---|
| `env.md` | backend、timestamp_utc、commit、dirty、tree_hash、uname/gcc/make/git/python、artefact SHA-256（liblvmps_v111.a/libcic.a/kplug_deps.so 等）、build_rc、compile_rc |
| `result.json` | run_id、backend、tree、env、build_root、build_rc、compile_rc、artefact_sha256、probes[]、totals、exit_criteria{pass,reasons}、eu_map、mps_slice、uncovered |
| `summary.md` | 每探针 verdict/expected/checked/passes/failures/blocked、totals、失败原因 |
| `raw/*.log` | build.log、compile.log、每探针 stdout/stderr、rc/signal/timeout/elapsed、命令 |

`result.json.exit_criteria.pass` 是当次判定权威；`blocked` 永不等于 pass。

## exit_criteria 规则（runner 实现）
- real-abi：build_rc==0、compile_rc==0、所有 probe/static/selftest 条目 verdict==pass、totals.expected>0、totals.failures==0、totals.blocked==0、无超时/信号/启动错误；否则 pass=false 并列 reasons。
- planning：真实 ABI 探针记 blocked（不计 pass）；static/selftest 可通过，但整体 pass=false（blocked 存在）——planning 结果永不作为验收。
- 每条探针 summary：expected>0、checked>0、checked==passes+failures、expected==checked+blocked、failures==0、rc==0（pass 时）、无 timeout/signal/start_error；否则强制 fail。

## 正式 signoff 前置
- 仅当实现 lane 停写 + lead 发出冻结通知后执行 real-abi；以新 run-id 记录。
- 核对 run 内 `artefact_sha256` 与 lead 冻结值一致；不一致时只作预冻结记录并注明。
- 正式报告需列：各探针计数、命令、环境、发现/裁定、覆盖/未覆盖；不关闭 MPS 整项/G 门。
