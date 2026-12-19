# M9 验收门状态（T5 G0–G8）— REV 1.0

> 依据 T5 §5.1–5.2 关闭规则：该门全部 MPS 为“通过”，或经所有者书面批准的“豁免”；partial/blocked/uncovered 均使门未关闭。**最终：没有任何门关闭；没有任何书面豁免。**

| 门 | 名称 | 主门 MPS | pass | partial | blocked | uncovered | 门状态 | 未关闭的阻断项 |
|---|---|---|---:|---:|---:|---:|---|---|
| G1 | 机制内核 | MPS-21、MPS-28、MPS-30 | 0 | 2 | 0 | 1 | **未关闭** | MPS-21(partial)、MPS-28(uncovered)、MPS-30(partial) |
| G2 | 初始材料/声明装配/依赖视图 | MPS-01、MPS-02、MPS-03、MPS-04、MPS-22、MPS-25、MPS-26、MPS-36、MPS-37 | 0 | 8 | 0 | 1 | **未关闭** | MPS-01(partial)、MPS-02(partial)、MPS-03(partial)、MPS-04(partial)、MPS-22(uncovered)、MPS-25(partial)、MPS-26(partial)、MPS-36(partial)、MPS-37(partial) |
| G3 | 类型/检查/约束执行 | MPS-29、MPS-35、MPS-41、MPS-42、MPS-43、MPS-44、MPS-50、MPS-51 | 0 | 8 | 0 | 0 | **未关闭** | MPS-29(partial)、MPS-35(partial)、MPS-41(partial)、MPS-42(partial)、MPS-43(partial)、MPS-44(partial)、MPS-50(partial)、MPS-51(partial) |
| G4 | 授权/所有权/内核边界 | MPS-05、MPS-06、MPS-07、MPS-20、MPS-23、MPS-27、MPS-33、MPS-34、MPS-39、MPS-40、MPS-45、MPS-46 | 0 | 11 | 0 | 1 | **未关闭** | MPS-05(partial)、MPS-06(partial)、MPS-07(partial)、MPS-20(uncovered)、MPS-23(partial)、MPS-27(partial)、MPS-33(partial)、MPS-34(partial)、MPS-39(partial)、MPS-40(partial)、MPS-45(partial)、MPS-46(partial) |
| G5 | 效果/撤销/outbox/故障/存储恢复 | MPS-08、MPS-09、MPS-14、MPS-15、MPS-16、MPS-18、MPS-38、MPS-52、MPS-53、MPS-54 | 0 | 10 | 0 | 0 | **未关闭** | MPS-08(partial)、MPS-09(partial)、MPS-14(partial)、MPS-15(partial)、MPS-16(partial)、MPS-18(partial)、MPS-38(partial)、MPS-52(partial)、MPS-53(partial)、MPS-54(partial) |
| G6 | 生命周期/交接/元进程/跨语言 | MPS-10、MPS-11、MPS-12、MPS-13、MPS-24、MPS-47、MPS-48 | 0 | 4 | 2 | 1 | **未关闭** | MPS-10(partial)、MPS-11(partial)、MPS-12(blocked)、MPS-13(partial)、MPS-24(uncovered)、MPS-47(partial)、MPS-48(blocked) |
| G7 | 启动/自举/版本/发布/性能 | MPS-17、MPS-19、MPS-31、MPS-32、MPS-49 | 0 | 5 | 0 | 0 | **未关闭** | MPS-17(partial)、MPS-19(partial)、MPS-31(partial)、MPS-32(partial)、MPS-49(partial) |

## 最终说明（REV 1.0）

- **G0**：无正式 G0 门报告；T5 顶层状态矩阵/oracle 索引未建立（本 M9 提供基线）。独立构建/探针/运行器自检已在 M0 起具备；M9 不代签 G0。
- **G1**：MPS-21/30 partial、**MPS-28 uncovered（无切片 owner，不在 M8 范围）** → 未关闭。
- **G2**：MPS-02 经 M8 切片 pass 升 partial（U-META-FULL 不宣称全量）；MPS-22 uncovered；其余 7 项 partial（final4 重跑 M3/M5 通过其切片）→ 未关闭。
- **G3**：8 项全部 partial；MPS-29/51 获 M8 隔离切片补充，但 U5/U6/U7 与整项范围未覆盖 → 未关闭。
- **G4**：MPS-20 uncovered；MPS-34 主体无切片；其余 partial（M5/M6a/M4 final4 重跑通过其切片）→ 未关闭。
- **G5**：MPS-16 仅 M0 预验；U3/U8 未提供；MPS-30 等不在此门；本门 10 项全部 partial → 未关闭。
- **G6**：**MPS-12/48 blocked（M6c-P06/U-REBUILD-FULL；M8 不关闭）**；MPS-24 uncovered；其余 partial → 未关闭。
- **G7**：**MPS-17 不通过（V-M8-01 strict-hot 不成立 + U9 无预算）**；MPS-19 U-A1/U-UNKNOWN 未覆盖；MPS-32 U2/U4 未提供；MPS-31/49 partial → 未关闭。
- **G8**：未进入；U1–U10 未提供；无最终签收。

## 阻塞/缺口清单（按优先级）

1. **无切片 owner / 未覆盖**：MPS-28（G1 必需）、MPS-22（G2 必需）、MPS-20（G4 必需）、MPS-24（G6 必需）— lead 2026-12-19 裁定不临时扩 M8/新实现范围，建议用户裁定为后续工作项或书面豁免（不得代理自行豁免）。
2. **主体无切片**：MPS-34（仅 M4 授权连续性切片）；**仅预验**：MPS-16（M0 P10/P11）。
3. **显式 blocked**：M6c-P06（U-REBUILD-FULL）→ MPS-12/48；M0-P05 模型适配器（不属实现失败）。
4. **M8 真实失败**：V-M8-01（逐 op pthread_mutex + clock_gettime；静态可达禁入符号）→ MPS-17 不通过、EU3/EU7 fail；gate ticket 墓碑不回收（设计评估项）。
5. **M8 未覆盖/不宣称**：U-META-FULL（MPS-02）、U-REVOKE（MPS-07 三类生效点）、U-OS-GENERAL（仅 WSL2 root）、U-TARGET-HW、U9 无预算、MPS-48 not_executed。
6. **final4 复跑旧探针漂移/超时（未重签，不算通过/不算实现失败）**：M0-P06 timeout 600s、P07 T1/T2（listed=105/disk=118 旧静态探针）、P10 C4（M6a 合法公共符号 lvmps_fault_action_from_disposition 命中旧 forbidden 表）；M1-P01 count_so_files==7 vs 13（2 fail）；M1 result mps_slice 与 EU1 fail 不一致（runner 元数据缺陷）。
7. **契约/实现缺口**：MPS-30 effects/outbox 直接库符号（kplug 包装器未加）；MPS-52 gate-origin 仅 MINIMAL_PROJECTION（D-3）；MPS-19 U-A1/U-UNKNOWN；MPS-14 第二合法 registry 不可构造；M3 装配 stage8/9 深层绑定核验受冻结 ABI 限制。
8. **外部证据**：U1–U10 全部未提供；无书面范围裁剪；无豁免；无最终签收。
9. **流程**：`gate-reports/G0..G8.md` 未落盘；顶层 README 状态矩阵由本 M9 提供基线；M4 README 陈旧（已记录）。
