# Oracle O6 — 静态独立性、范围诚实与运行器自检

关联：MPS-07 / MPS-08 / MPS-15 / MPS-38 / MPS-52 / MPS-53 / MPS-54 的证据独立性/诚实性口径。
依据：AGENTS.md §8/§9/§10 独立验证 DoD；T5 §1 判定语汇（零判据/空检查/异常退出不得算拒绝通过）；M6b/M7 独立验证工具的组织口径。探针：M6a-P06（static_surface_probe.py）、M6a-P07（runner_selftest.py）。

## 规则（oracle）

1. **include 面**：探针源（probes/*.c,*.h）的 #include 仅允许标准 C/POSIX 头、`<lvmps/...>` 公共头、本地 `m6a_*.h`；不得出现实现内部头/实现测试/旧 expected.json/旧树路径/`/mnt/c/` 绝对路径/网络调用；探针不调用 evidence 写接口。
2. **scratch 隔离**：夹具只在 `/var/tmp/lv-mps-m6av-*` 下创建临时根（证据目录只由 runner 写）。
3. **注册表一致**：config/probes.conf 恰为 M6a-P01..P07 且每个 source 存在。
4. **ABI 面不可删/不可放行**：`kernel/fault.h` 的 `lv_faults_ops` 无 delete/clear/truncate/suppress/erase/remove/overwrite 成员且含“无删除 op”声明；`lv_fault_action` 无 ALLOW/EXEMPT/UNBLOCK/CONTINUE；`plugin/disposal.h` 插件允许动作 mask 恰为 TERMINATE|ISOLATE|REPORT|PENDING|HANDOVER（无 ALLOW/DELETE 符号）；`kernel/effect.h` 的效果 ops 无删除成员。
5. **文档/oracle 完整与范围诚实**：oracle 文档存在且覆盖 MPS-07/08/15/38/52/53/54；README/acceptance-plan/report/dependency-registry/evidence-template 存在；明确“不关闭任何 MPS 整项”“不宣称生产可用”；plan 覆盖效果域/影子/处置宿主/outbox/故障/MINIMAL_PROJECTION。
6. **runner 诚信**：run 目录由独占 `os.mkdir` 创建（已有 run 不覆盖）；runner 不删除证据（无 rmtree/remove/unlink）；不执行实现测试/不读旧 expected.json；只跑 M6a 探针与静态检查。
7. **runner 自检（P07）**：JSONL 解析（summary/cases、垃圾行忽略）；合法 pass 条目→pass；零判据→fail；超时→fail；信号→fail；blocked 不当 pass（verdict=blocked，exit 2）；failures>0→fail；pass 但 rc≠0→fail；计数公式不平→fail；synthetic_blocked 永远 blocked/checked=0；run 目录独占（第二次 FileExistsError）；next_run_id 唯一递增（-01→-02）；注册表 7 项。
8. **范围诚实**：报告/计划不把工作树预冻结实跑写成正式 signoff；正式 signoff 需要 lane 停写+lead 冻结快照+新 run-id+lib/kplug SHA 与冻结值一致；未覆盖项逐条列出。

## 探针与断言

- M6a-P06：static.*（include/禁用引用/scratch/无网络/无证据写/注册表/ABI 面/oracle 与文档/范围诚实/runner 诚信）。
- M6a-P07：selftest.*（解析/计数/超时/信号/blocked/公式/非零 rc/run-id/注册表）。

## 失败判据

任一项不满足 → 该静态断言 fail；静态 fail 使 runner exit_criteria=false（即使真实 ABI 探针通过，也不得签收）。静态/自检不计入真实 ABI 断言数，单独列在 result.json。
