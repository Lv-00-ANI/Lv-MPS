# M10 WP-06 独立验证（WP-06V，task-95）：gate-origin 全字段 fault observer（C1）

本目录只放 WP-06 独立验证的 oracle、计划、runner 证据与报告；独立探针在
`tests/v111/independent/m10/wp06/**`。验证方未修改实现、公共头、Makefile、旧树、
`external/`、D13；未提交/推送。本验证不关闭 MPS-52 整项或任何 G 门。

## 范围

- C1 冻结契约（`include/lvmps/kernel/{fault,gate}.h`）：`lv_fault_observer`、
  `lv_gate_config.fault_observer`、四项 `lv_gate_stats` 计数、
  `LV_FAULT_FLAG_MINIMAL_PROJECTION=1<<3`、`LV_DIAG_FLAG_FALLBACK_USED`。
- admission 拒绝与 UNKNOWN 结算的失败路径全字段事实；成功热路径零额外成本；
  锁外 observer 回调；observer 不可删除/抑制/替换/改判决/改诊断。
- NULL/失败 observer 的显式最小回退（M0 bit3 + diag FALLBACK_USED + stats）；
  最小日志也满时的 `FAULT_UNRECORDED`；一事件一事实。
- 容量预留（gate-origin facts + 2 audits）；普通 `emit`/`append_audit` 不可占用；
  晚配置/超容量/非法参数/外来 ops 失败关闭；真实 bridge 与独立注入。
- L0-M10-02 类别折中：缺 checker→CHECK_REJECT、缺 auth→AUTH_DENY、
  disposal→DISPOSAL_PLUGIN_FAILED；精确 cause 保留在 reason/detail。

## 目录

| 路径 | 内容 |
|---|---|
| `ORACLE.md` | 独立 oracle（来自冻结头/D13/P-013/L0-M10-02；非实现预期表） |
| `PLAN.md` | 预检/冻结 signoff 流程、缺陷记录与残余 |
| `REPORT.md` | final6 正式 signoff 报告（结论、计数、SHA、边界） |
| `runs/<run-id>/` | append-only 证据：`env.md`、`result.json`、`summary.md`、`raw/*.log` |
| `../../../../tests/v111/independent/m10/wp06/` | 独立探针 P01–P04、夹具、runner |

## 独立探针（tests/v111/independent/m10/wp06）

- `probes/wp06_p01_gate_observer.c`：公共 ABI 的 gate/observer 主探针（143 checks）：
  创建校验与 observer 拷贝/不可替换；CHECK/AUTH/DISPOSAL 决定 hook 的拒绝全字段；
  缺必需 hook、模式违规、结构/版本拒绝；`affected_inflight`；恶意 observer；
  UNKNOWN 全字段/幂等/冲突/在途；NULL/失败回退、最小日志满、4 stats；observer 在
  门锁外并发回调。
- `probes/wp06_p02_bridge_capacity.c`：真实桥/容量/注入（77 checks）：公共
  `ops->emit` 观察者注入；真实 `lvmps_gate_fault_bridge_open/init/inject`；事实与
  2×审计预留、普通 emit/append_audit 占用拒绝、普通容量与审计容量双边界、晚配置
  `E_NOT_READY/fault.not_ready`、超预留/参数/外来 ops 失败关闭、真实 gate+桥的
  BLOCKED/UNKNOWN 持久全字段与 audit/report_status；`ingest_minimal` 不覆盖全字段。
- `probes/wp06_p03_hotpath.c`：`--wrap` 拦截 malloc/calloc/realloc/free、
  clock_gettime、pthread_mutex_lock/unlock；同 N=128 成功 admit+finish 在有/无
  observer 下差分（13 checks）。
- `scripts/static_surface_probe.py`：公共头/导出符号静态面（15 checks）：常量/结构/
  4 字段；无 set/remove/delete/clear/suppress/allow observer/fault API；observer 非
  hook kind；bridge 不在公共头；探针 ASCII。
- `probes/wp06_fixture.[ch]`、`wp06_probe_common.[ch]`：仅公共头夹具与 JSONL 计数。
  P02 为驱动真实内部 host 适配器（`gate_fault_bridge.h`）而包含该内部头，
  不读取实现测试/预期表；其余探针只用公共头。
- `scripts/run_all.py`：全新 BUILD + 新 run-id runner；signoff 模式校验 lead 冻结
  25 项 SHA（冻结文件与本次全新 BUILD 产物都逐项比对）。
- `scripts/build_probes.sh`：按给定 lib 目录编译探针；`config/probes.conf` 注册表。

## 运行（WSL Ubuntu，Linux-only）

```sh
# 正式 signoff：BUILD 目录必须不存在（全新），run-id 必须不存在（append-only）
python3 tests/v111/independent/m10/wp06/scripts/run_all.py \
  --mode signoff \
  --run-id 20261220-final6-wp06v-signoff-01 \
  --build-root /var/tmp/lv-mps-m10-wp06v-signoff-final6 \
  --freeze-file audit/verification/v111/M10/freeze-sha-final6.txt
```

runner 输出 `audit/verification/v111/M10/wp06/runs/<run-id>/{env.md,result.json,summary.md,raw/*.log}`；
`overall_pass` 为当次判定权威。退出码 0=通过，1=失败，3=参数/新鲜度/冻结清单拒绝。
任何用例失败、编译/启动/超时/计数公式不符、冻结 SHA 不符均不计通过。

## 当前状态（final6 正式 signoff）

- run `20261220-final6-wp06v-signoff-01`，全新 BUILD `/var/tmp/lv-mps-m10-wp06v-signoff-final6`，freeze `freeze-sha-final6.txt` 25/25 SHA 匹配；
  P01 143 + P02 77 + P03 13 + P04 15 = **248/248 pass，0 fail，0 blocked**，`overall_pass=true`。详见 `REPORT.md`。
- 不关闭 MPS-52 整项/G 门；残余见 REPORT §4（V-WP06-01 澄清、R-WP06-02 残余）。
