# WP-10 独立验证预检报告（M10 / 五维所有权 + kplug.resource）

| 项 | 内容 |
|---|---|
| 任务 | task-89（M10.WP10V）；owner m10-ownership-verifier（独立于实现方 m10-ownership/task-83） |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | **预检完成；未签收（signoff pending）** |
| 预检 run | `audit/verification/v111/M10/wp10/runs/20261220-wp10-preflight-01/` |
| 结果 | 232 cases：**230 pass / 2 fail / 0 blocked**；fail 全部归因同一真实缺口 G-WP10-1 |
| 写区 | 仅 `audit/verification/v111/M10/wp10/**`、`tests/v111/independent/m10/wp10/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交 |

## 1. 环境与执行

- WSL2 Ubuntu 22.04，内核 `6.18.33.2-microsoft-standard-WSL2` x86_64；`cc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`。
- git HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`；工作树 dirty（其他 lane WIP 持续修改，本预检非冻结树）。
- 命令（WSL）：
```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
python3 tests/v111/independent/m10/wp10/scripts/run_all.py \
  --mode preflight --run-id 20261220-wp10-preflight-01 \
  --build-root /var/tmp/lv-mps-m10-wp10-run1
```
- runner 在全新 build root 构建 `_v111_lib _v111_plugins _v111_cic`，用 `scripts/build_probes.sh` 以 `-Wall -Wextra -Werror -Wswitch-enum -Wshadow -Wstrict-prototypes ...` 编译 5 个探针，经真实 loader 装载 `kplug_resource.so` 运行；日志/结果见 run 目录 `raw/`、`result.json`、`summary.md`、`env.md`。

## 2. 结果汇总

| probe | 覆盖 | cases | pass | fail | blocked | exit |
|---|---|---:|---:|---:|---:|---:|
| M10-WP10-P01 | 五维单主、acquire/derive、真实 base type pin（COATTACHED/NON_TRANSFERABLE/缺维度/篡改/服务不可用）、check_write、错误映射/容量/查询/out NULL/故障事实 | 73 | 73 | 0 | 0 | 0 |
| M10-WP10-P02 | 双确认/代际/旧主失权、义务结清/移交、unknown 效果保留、END RELEASE/TRANSFER/POOL、活跃池、错误映射 | 84 | 82 | **2** | 0 | 1 |
| M10-WP10-P03 | 真实 M6b store journal、双确认间崩溃回放、END 持久化、write_fail/fsync_file_fail 失败关闭 | 31 | 31 | 0 | 0 | 0 |
| M10-WP10-P04 | pthread 竞态：acquire/begin/confirm/END×迟到 unknown/check_write×confirm | 13 | 13 | 0 | 0 | 0 |
| M10-WP10-P05 | 真实 loader 装载/解析/卸载/重载、manifest/loaded、多实例、缺 gate/cells/faults/arena | 31 | 31 | 0 | 0 | 0 |
| **合计** | | **232** | **230** | **2** | **0** | |

计数一致性：每个 probe summary 满足 `checked==passes+failures`、`expected==checked+blocked`、`total_cases==cases`（results.json `counts_consistent=true`）。

已通过的关键证据（具体 case 见 raw 日志）：
- **五维单主**：同一对象代 5 维 5 个不同 owner 各自成功；同键二次 acquire（同主/异主）均 dual_owner 且零变更；一维权利不隐含他维（P01 73/73）。
- **类型派生**：真实 `base.memory` pin → RESOURCE SEPARABLE 可派生给不同子主并继承 pin；LIFECYCLE COATTACHED 异主取得拒绝、同主成功带 flag、派生强制回父主；未声明 EFFECT 维度 MISSING_COVERAGE；`base.path` DEFINITION NON_TRANSFERABLE 拒绝 begin/END TRANSFER 但 RELEASE 仍可；verify_type_pin 不可用/未知 pin/旧 api_version 全部 fail closed `ownership.type`。
- **双确认与旧主立即失权**：begin 单方不生效、pending 期间旧主仍可写；decline 取消回 HELD；receiver confirm 成功后 gen 1→2、旧主 check_write/derive 立即 not_owner、新主旧代际 stale/新代际通过；并发 6 路 confirm 恰 1 成功。
- **义务/未知效果**：缺 resolution → E_DRAINING 原子无变更；unknown SETTLE 无证据 → `ownership.unknown_effect`；HANDOVER 给非 receiver 拒绝；HANDOVER 给 receiver 后 unknown_effects 仍=1、责任=receiver；只有带外部证据 SETTLE 后 unknown 归零、flags 清除；SETTLED 不可变。
- **END**：RELEASE 有 open 义务 DRAINING、无 open 成功后 ENDED/gen+1/保留最后 owner/写权永久拒绝；END 后迟到 unknown 可登记且保持 ENDED/责任保留；END TRANSFER 记 ENDING（非写权限），decline 恢复 HELD，accept 在义务移交后生效 gen2/unknown 保留；END POOL 未见池/非 POOL/新服务实例内未引用池均拒，经记录 owner 或义务 responsible 激活后成功接管/gen+1/open 义务 HANDED_OVER 给池/unknown 保留/pool 可写。
- **持久化崩溃**：real store AT2；begin 后关闭（双确认之间崩溃）重开：pending transfer/owner/gen1/open unknown obligation 完整恢复；重启后 confirm 成功 gen2；再次重启保持；settle+RELEASE 后重启保持 ENDED/gen3/unknown0；restart 后 id 单调递增；write_fail 不提交内存且重启不存在；fsync_file_fail 不报成功、内存不可见、重启全有或全无；无 store AT1/AT2、zero writer、AT3 均 `ownership.store` fail closed。
- **并发**：8 路 acquire 恰 1 胜（7 named dual_owner）；7 路 begin 恰 1 胜；END×迟到 unknown 16 轮两种交错各 8 次、obligation 从不丢失、写权与状态一致；40 轮 check_write×confirm 零违例。
- **kplug.resource**：manifest 声明 AVAILABLE 非 REQUIRED（hash/artifact/ops symbol 正确）；真实 loader load ACTIVE、loaded snapshot manifest_matches=1、resolve ops 16 函数齐全；同 wrapper 开 2 独立服务；unload→UNLOADED、resolve 拒绝、reload 新 load id 可用；直接 dlopen init 缺 gate/cells/faults/arena 均 `LV_E_NOT_READY` 且不导出 ops（缺 gate fail closed）；有效 env init 可用、fini 清空。

## 3. 缺口（真实缺陷，报 lead；本代理未改实现）

### G-WP10-1（WP-10 `ownership_service.c`；MPS-34/35/46 义务/END 结清语义）
- 现象：对 **OPEN** 义务直接 `obligation_resolve(HANDOVER, new_responsible == 当前 responsible)` 返回 LV_OK（应拒绝：O.h 要求 “HANDOVER requires a new responsible owner ... it moves the responsible owner”）。
- 后果：该调用把义务从 OPEN 改为 HANDED_OVER 并令 `obligations_open` 归零（responsible 未变）；随后 `END RELEASE` 仅检查 `obligations_open==0`，因此成功进入 ENDED——未结清、也未移交给新责任主即完成释放。
- 失败 case（P02）：
  - `ob.handover_to_same_responsible_rejected_new_owner_required`：rc=0（期望拒绝）。
  - `ob.self_handover_must_not_bypass_release_drain`：self-handover 后 END RELEASE rc=0 state=4 ENDED（期望 E_DRAINING）。
- 定位（只读；未改）：`src/v111/kernel/ownership/ownership_service.c` 行 2361–2368 只在 `old_state==HANDED_OVER` 时检查 `new_responsible != old->responsible`，OPEN 分支缺同检查；行 2389–2392 随即 `open--; handed++`；行 1912–1916 END RELEASE 只看 `obligations_open > 0`。
- 影响范围：直接调用 `obligation_resolve` 的 OPEN 义务自移交；transfer_confirm 路径要求 new_responsible==receiver（与当前 responsible 不同）不受此根因影响。属局部的契约一致性/排空校验缺口，不是双主或 unknown 丢失；修复方向（供实现方）：对 OPEN 状态的 HANDOVER 同样要求 `new_responsible != old->responsible`（或至少不把自移交计为已移出 open）；修后重跑 P02 应 84/84。
- 详见 `GAP-ANALYSIS.md`。

## 4. 预检过程观察（非当前失败 / 范围外）
1. **瞬态（已被其他 lane 修复）**：08:50 左右在自建 build `/var/tmp/lv-mps-m10-wp10pre` 上，P05 `kplug.loaded_snapshot_lists_load_id` 失败：`rc=255 detail=loader records could not be enumerated`。当时只读定位为 `lvmps_kernel_plugin_loaded_snapshot` 调 `lvmps_initial_loader_snapshot_records(loader,NULL,0,&total)` 得到 `LV_E_ARENA_FULL` 却当错误。随后 `src/v111/boot/plugin_loader.c` 于 08:55 被其他 lane 修改；09:00 后 run 01 全新构建中同一 probe 31/31 通过（loaded snapshot 可枚举、manifest_matches=1）。故 **不** 列为当前缺口，仅记录工作树移动事实与 SHA 差异。
2. **范围外提示**：`lvmps_plugin_loader_resolve` 对不存在符号返回 `LV_E_OUT_OF_SCOPE` 但未设置 `diag.reason=MISSING_COVERAGE`（`plugin.h` 注释口径）；属 M1 loader，不属 WP-10，本验证仅要求拒绝且 out=NULL（P05 已通过）。
3. 本预检期间其他 lane 仍在改文件；run 01 的 `inputs_sha256` 与 `git_status_porcelain` 已存档，签收必须以 lead 冻结清单重跑为准。

## 5. 本次观察到的 15 项输入 SHA-256（仅观察值，不是冻结清单）

| # | path | sha256 |
|---:|---|---|
| 1 | `include/lvmps/kernel/ownership.h` | `619d1aa34c27d2a34644896bd78a45c1be1daa7fc53aaef65157d2dca8e81908` |
| 2 | `include/lvmps/kernel/initial.h` | `6159a2e10d0aa126b688fd13a5fb4bf4b2dbfd13233c38e4c26d02755f5b9f11` |
| 3 | `include/lvmps/kernel/store.h` | `9c94dca094a36718944ced2b74d35144021588cc556bb67d51b12fb2c15848b3` |
| 4 | `include/lvmps/kernel/type.h` | `919533f6381d38fd7b76356f8c41c4193667cef182939607f958da03989b78d9` |
| 5 | `include/lvmps/kernel/plugin.h` | `68d02a595eeb2ff500b8ce7f3d2499066aba575b540484f2a198bfe3c2ff5e6c` |
| 6 | `src/v111/internal/ownership/ownership_internal.h` | `186419615225aaff7ff9dd54830567c9a7cbddaf4d312ccdee810e5d3e3c6c02` |
| 7 | `src/v111/kernel/ownership/ownership_codec.h` | `c9f93e45fe7f9e128e445fc1f4016927f18eefab1835281550493c4227a006ba` |
| 8 | `src/v111/kernel/ownership/ownership_codec.c` | `a5223f752c826f1dfb694f52ad70e59e790f90c2232d4992b612cdddf3af5fe0` |
| 9 | `src/v111/kernel/ownership/ownership_service.c` | `322887e2096846820dfff0eb45e73c0792c081ee0a27e72e985ef7d7621125ac` |
| 10 | `src/v111/plugins/initial/kplug_resource.c` | `07cd8b506e013a21b9e3b5434bd235f84308911288a321b1c3208804bfdd9fcf` |
| 11 | `src/v111/kernel/initial/kernel_plugin_manifest.c` | `93476fcb56949387b03b5a133265c20d5e676d446d221254cdb7af14ec1e33fa` |
| 12 | `src/v111/kernel/initial/kernel_plugin_snapshot.c` | `c4ec3f29f51796e9431f1902bc5a8aeb78825ecf9d036d7666424d776565a439` |
| 13 | `src/v111/boot/plugin_loader.c` | `1b9f825412e825a5ef7dab85ea4e3b74ad7b205cf7a7f887caf28b69343dc43f` |
| 14 | `src/v111/kernel/store/store_log.c` | `5d28cdbc5b3b6ab5c9caa9846430c17f4c946da8dbabf07fae9aa3d7a7e2535f` |
| 15 | `src/v111/kernel/type/base_types.c` | `1a5a9f7e35ed3eeba9f769e322d74724f04476058d6d93c5a3cd79ac1124574d` |

正式 signoff 需 lead 给出新冻结 15 项 SHA；本代理将创建/核对 `FREEZE-SHA256.txt` 并在冻结提交/冻结树用 `--mode signoff` 重跑全部探针（当前 runner 无冻结清单且 tracked 树 dirty 时会拒绝 signoff）。

## 6. 未覆盖 / 不宣称
- 未做断电/介质耐久（U3）与真实多进程/隔离进程（WP-18）；store 故障仅用公开 `LVMPS_STORE_FAULT` 进程内注入 + 关闭重开模拟崩溃。
- 未验证与 lifecycle/effect/outbox/revocation 的自动联调（WP-16/17）；本验证只验证所有权服务 API 及真实依赖设施接线。
- 不关闭 MPS-34/35/46/28 整项，不宣称 WP-10 全部通过；G-WP10-1 修复并冻结后重跑为签收前提。
- 未运行实现方测试作为证据；未复用实现预期表。
