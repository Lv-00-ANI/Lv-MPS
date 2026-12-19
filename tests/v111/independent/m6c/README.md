# M6c 独立验证工具（tests/v111/independent/m6c）

独立于实现 lane 的公共 ABI 黑盒探针；只 include `include/lvmps/**` 公共头与探针本地 `m6cv_*.h`；不 include `src/v111/internal/**`、实现测试、旧 expected.json 或旧 309。临时 store/git/制品/socket/进程 scratch 均在 `/var/tmp/m6cv-*`。

| 路径 | 说明 |
|---|---|
| `config/probes.conf` | M6c-P01–P08 注册表（P06 未实现 → 运行器记 blocked，不计通过；见 U-REBUILD-FULL） |
| `probes/m6cv_common.h` | JSONL case/summary 与计数公式（expected/checked/passes/failures/blocked） |
| `probes/m6cv_model.[ch]` | 独立模型：FNV-1a 64、SHA-256、A2 contract_hash、artifact_set_digest、takeover digest、/proc starttime |
| `probes/m6cv_fixture.[ch]` | 公共 ABI 夹具：真实 store/artifact/git/arena/CellCore/retire guard、update kplug dlopen/init、control fixture、构造 helper |
| `probes/m6cv_p01_trust.c` | O3 信任/隔离两轴、不验签、实际强制 |
| `probes/m6cv_p02_xproc.c` | O4 真实 Unix socket、帧、SCM_RIGHTS、sender 身份、fork 对端 |
| `probes/m6cv_p03_update.c` | O1/O2 A0–A3、A2 契约、自证、hash 复算、compat、commit CAS、旧代保留、rollback 新代、retire hold、abort-after-commit、重开持久 |
| `probes/m6cv_p04_host.c` | O6 真实 /bin/sleep 控制/worker 子进程：控制代唯一、fence 先于 restart、陈旧代拒绝、spawn 拒绝无 RUNNING |
| `probes/m6cv_p05_control.c` | O4/O5 控制代、交接 6 步、命令准入、远程四态、holder-bound proof、shm、rebuild fence/classify/abort 前置 |
| `probes/m6cv_p06_rebuild.c` | **不存在**（recovery 集成发布门未实现 → blocked；U-REBUILD-FULL） |
| `scripts/static_surface_probe.py` | M6c-P07 静态面/独立性/范围诚实/依赖登记 |
| `scripts/runner_selftest.py` | M6c-P08 运行器判定/计数公式/假通过自检 |
| `scripts/m6cv_common.py` / `run_all.py` | 运行器（planning / real-abi）与证据写入 |
| `scripts/build_probe.sh` / `syntax_check.sh` / `compile_check.sh` | 私有 BUILD 编译、语法与 include 检查 |

## 运行

```sh
# 语法/静态自检（不验收）
bash tests/v111/independent/m6c/scripts/syntax_check.sh
python3 tests/v111/independent/m6c/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m6cv
# 真实 ABI（仅两 lane 停写 + lead 冻结快照后；新 run-id，append-only）
make -j8 BUILD=/var/tmp/lv-mps-m6cv/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m6c/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6cv [--freeze-sha <file>]
```

说明：
- 探针通过公开 ops 符号获取服务：`lvmps_control_ops_v1()`、`lvmps_store_ops_v1()`；update 经 `dlopen(kplug_boot_update.so)+init` 取 `lvmps_boot_update_ops_v1()`（init 前 NULL 在 P03.A01 验证）。
- 夹具直接声明三个 implementation-versioned host-supply 入口:`lvmps_artifact_provider_open/close`、`lvmps_retire_guard_service_create`（M6b/M6a 的 documented 入口）；不 include 内部头。retire guard 的 `lvmps_retire_guard_ops_v1` 由 kplug.lifecycle 导出，其 wrapper init 还需 gate；探针直接调用同一真实 guard 服务的 create 入口并 `configure`，行为断言仍是对真实 guard 的公开查询。
- 计数只来自本目录探针在真实 ABI 上的实际执行；planning 与实现自测不计入。
