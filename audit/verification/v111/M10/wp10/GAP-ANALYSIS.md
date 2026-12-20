# WP-10 缺口分析（预检，2026-12-20）

## G-WP10-1 — OPEN 义务 HANDOVER 到原 responsible 被接受，并使 END RELEASE 绕过排空

| 项 | 内容 |
|---|---|
| 严重度 | 中（契约一致性 / 释放排空校验；非双主、非 unknown 丢失） |
| 责任区 | `src/v111/kernel/ownership/ownership_service.c`（WP-10 实现方 m10-ownership） |
| 影响 MPS | MPS-34（义务结清/移交）、MPS-46（终止结清）、MPS-35 关联的所有权本地强制 |
| 发现方式 | 独立 oracle O7/O8（由 O.h 文字推导）→ P02 两 case 失败 |
| 当前状态 | open（未修复；本验证方未改实现） |

### 契约依据（冻结 `include/lvmps/kernel/ownership.h`）
- 头部 `obligation_resolve` 段：
  > “HANDOVER requires a new responsible owner (a valid cell or logical owner; zero -> E_INTERNAL) and acceptance/ownership evidence; it moves the responsible owner but keeps the state HANDED_OVER …”
- 头部核心不变量：
  > “END action … RELEASE (no recipient; ownership ends; requires all obligations settled)”
  > “A transfer confirm succeeds only if EVERY obligation on the key is either SETTLED … or explicitly HANDED_OVER to the receiver.”
- D13 §8.2：END 须“排清所有在途或将责任明确移交”；未确认时保留原责任；无重复消费、无未移交责任后才发布终态。

### 观察（run `20261220-wp10-preflight-01`，M10-WP10-P02）
1. `ob.handover_to_same_responsible_rejected_new_owner_required` — **FAIL**：对 OPEN 的 PENDING_EFFECT 义务，调用 `obligation_resolve(HANDOVER, new_responsible = 当前 responsible == c1, evidence="accept-evid")`，返回 `rc=0 (LV_OK)`，无拒绝。期望非 OK（契约要求“new responsible owner”）。
2. `ob.self_handover_must_not_bypass_release_drain` — **FAIL**：上述调用后义务 state 变为 HANDED_OVER、`obligations_open` 由 1 变为 0（responsible 仍=c1）；随后 `END RELEASE` 返回 `rc=0`、记录 `state=ENDED (4)`。期望仍被 `E_DRAINING/NOT_READY/ownership.obligations` 拒绝，因为义务既未结清（无 SETTLE 证据）也未移交给新责任主。

### 根因定位（只读检查，行号以本 run 的 SHA 为准）
- `src/v111/kernel/ownership/ownership_service.c:2361-2368`（`own_do_obligation_resolve` HANDOVER 分支）：
  ```c
  if (old_state == LV_OWNERSHIP_OBLIGATION_HANDED_OVER) {
      if (res->expected_obligation_generation == 0u) return own_stale(...);
      if (own_owner_equal(&res->new_responsible, &old->responsible)) return own_args(...);
  }
  ```
  仅当原状态已是 HANDED_OVER 才检查“必须换成不同 responsible”；对 OPEN 状态未检查，导致 self-handover 被接受。
- 同函数 `2384-2392`：无条件 `state = HANDED_OVER; responsible = new_responsible;` 并在 `old_state==OPEN` 时 `open--; handed++;`。
- `own_do_end` RELEASE 分支 `1912-1916`：只检查 `rec.obligations_open > 0`，不检查 handed_over 是否真的移交给新的 responsible；因此上述错误自移交使 RELEASE 直接成功。

### 影响与边界
- 触发条件：当前记录 owner（或 responsible/内核集成身份）对 OPEN 义务调用 `obligation_resolve` 执行 HANDOVER，且给出与当前 responsible 相同的 `new_responsible`。
- 结果：义务责任并未移动，却从 OPEN 转为 HANDED_OVER，`obligations_open` 归零；随后 END RELEASE 成功。义务记录仍存在、unknown 计数（若为 UNKNOWN_EFFECT）仍保留，因此**不是**责任丢失或双主；但“未结清/未移交即不能 RELEASE”的排空保证被绕过，且 HANDOVER 的“新责任主”前提未强制。
- 经 `transfer_confirm` 的 HANDOVER 不受此根因影响：该路径硬性要求 `new_responsible == transfer.to`，而 pending 转移的 receiver 必须不同于当前 owner/responsible。
- 修复方向（供实现方评估，本验证方不改）：对 OPEN 与 HANDED_OVER 一样，要求 `new_responsible != old->responsible`（否则 `E_INTERNAL/ownership.args` 或契约选定映射）；或在 OPEN 自移交时不把 open 计数清零。修复后重跑 P02 应 84/84、总 232/232。

### 复现命令
```sh
cd /mnt/c/Users/xingg/Desktop/lv-MPS
bash tests/v111/independent/m10/wp10/scripts/build_probes.sh \
  /mnt/c/Users/xingg/Desktop/lv-MPS /var/tmp/lv-mps-m10-wp10-run1/v111 /var/tmp/wp10-probes wp10_p02_transfer_end
LVMPS_V111_KPLUG_DIR=/var/tmp/lv-mps-m10-wp10-run1/v111/kplug /var/tmp/wp10-probes/wp10_p02_transfer_end
```
（或重跑 `scripts/run_all.py --mode preflight` 新 run-id，查看 raw/M10-WP10-P02.log。）

---

## 预检期间观察到的瞬态（已被其他 lane 修复，不列为当前缺口）
- 08:50 左右在 `/var/tmp/lv-mps-m10-wp10pre` 构建上：P05 `kplug.loaded_snapshot_lists_load_id` FAIL，`rc=255 detail=loader records could not be enumerated`。
- 只读定位：`src/v111/kernel/initial/kernel_plugin_snapshot.c:157` 调 `lvmps_initial_loader_snapshot_records(loader,NULL,0,&total)`；当时 `src/v111/boot/plugin_loader.c:1204` 对 `out==NULL && total>cap` 返回 `LV_E_ARENA_FULL`，而调用方要求 LV_OK → `LV_E_INTERNAL`。
- `plugin_loader.c` 于 08:55 被其他 lane 改动（SHA 现为 `1b9f8254…`）；run 01 全新构建上 P05 31/31 通过（loaded snapshot 枚举 + manifest_matches=1）。因此按“当前源”不构成 WP-10 缺口；仅记录该瞬态以解释 08:50 旧 build 的日志与移动工作树。

## 范围外提示（不计数）
- `lvmps_plugin_loader_resolve` 对缺失符号返回 `LV_E_OUT_OF_SCOPE` 但 `diag.reason` 为 0（未置 `MISSING_COVERAGE`），与 `plugin.h` 注释口径有出入；属 M1 loader，不归 WP-10。P05 仅断言返回非 OK 且 out=NULL（已通过）。

## 覆盖对照（缺口之外）
- P01 73/73、P02 82/84（2 fail 同属 G-WP10-1）、P03 31/31、P04 13/13、P05 31/31。
- 不宣称 MPS-34/35/46/28 整项通过；G-WP10-1 修复 + 冻结 15 SHA 后需签收重跑。

---

## 修复复验（2026-12-20，run `20261220-wp10-preflight-02`）
- 状态：**已修复，独立复验通过**（当前工作树 `ownership_service.c` SHA `03366473…`）。
- 修复核对：OPEN/HANDED_OVER 均要求 `new_responsible != old->responsible`，映射 `E_INTERNAL/INTERNAL/ownership.args`，拒绝前零变更/持久化；HANDED_OVER expected CAS 保留。
- 探针更新：P02 第二断言改为无条件执行并回读记录 open=1/HELD/gen1；两 case 均 PASS（P02 84/84）。
- run 02 总结果：232/232 pass、0 fail、0 blocked；详见 `RECHECK-20261220-run02.md`。正式签收仍待 lead 冻结 15 项 SHA。

## 正式签收（M10 final6，run `20261220-wp10-signoff-final6`）
- 状态：**已修复并正式签收通过**（final6 冻结产物，232/232 pass；P02 84/84）。
- 证据：`runs/20261220-wp10-signoff-final6/`；报告 `SIGNOFF-REPORT-final6.md`。
