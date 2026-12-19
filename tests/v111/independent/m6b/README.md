# M6b 独立验证工具（tests/v111/independent/m6b）

独立于实现 lane 的黑盒/公共 ABI 验证工具；仅 include `include/lvmps/**` 公共头与探针本地头；不读实现内部、实现测试或旧 expected.json。临时仓库/store/制品/二进制均在 `/var/tmp`。

| 路径 | 说明 |
|---|---|
| `config/probes.conf` | M6b-P01–P10 注册表（id/kind/name/source/timeout） |
| `probes/m6b_probe_common.[ch]` | JSONL 用例/摘要/计数公式（expected/checked/passes/failures/blocked） |
| `probes/m6b_model.[ch]` | 独立 oracle 模型：FNV-1a 64、SHA-256、绑定规范字节、LVMPS-BR、LVMPS-TS 头/哈希、LVMPS-RM 编解码、首差异 |
| `probes/m6b_fixture.[ch]` | 真实 host 对象 + kplug 初材启动 + M6b ops 入口 + /var/tmp scratch/文件/内容定位/git repo 定位 |
| `probes/m6b_helpers.[ch]` | 错误三元组对照、store 对象/日志/缓存/绑定构造、独立绑定记录/类型绑定构造 |
| `probes/m6b_inputs.h` | D-3 实例登记 / D-4 retirement 记录的文档化构造 helper 声明（仅构造输入，不作 oracle） |
| `probes/m6b_p01..p08*.c` | 探针源（P01 三平面/耐久；P02 对象/日志/缓存/归档；P03 快照/绑定；P04 git；P05 映像/发布；P06 恢复核心；P07 待定/对账/移交；P08 故障/依赖） |
| `scripts/m6bv_common.py` | 运行器公共函数/判定/计数/证据 run 目录 |
| `scripts/run_all.py` | real-abi/planning 运行器与证据写入 |
| `scripts/static_surface_probe.py` | M6b-P09 静态面/独立性/范围诚实/依赖登记 |
| `scripts/runner_selftest.py` | M6b-P10 运行器与诊断诚信自检 |
| `scripts/syntax_check.sh` / `compile_check.sh` | 语法/独立编译自检（私有 /var/tmp BUILD） |

## 运行

```sh
# 语法/静态自检（不验收）
bash tests/v111/independent/m6b/scripts/syntax_check.sh
python3 tests/v111/independent/m6b/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m6bv-plan
# 真实 ABI（lane 停写 + lead 冻结快照后；新 run-id）
make -j8 BUILD=/var/tmp/lv-mps-m6bv/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m6b/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6bv
```

说明：探针通过冻结头宏 `LVMPS_STORE_OPS_SYMBOL`/`LVMPS_ARTIFACT_OPS_SYMBOL`/`LVMPS_RECOVERY_OPS_SYMBOL` 的零参入口函数取 ops；D-3 登记编码与 D-4 retirement 发布使用实现报告登记的构造 helper（与 `artifact provider open/close` 一样属 documented 入口；探针不 include 内部头、不读内部状态）。断言均来自 D13/T5/冻结头与独立模型。
