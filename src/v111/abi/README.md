# src/v111/abi/ — 公共契约 helper

- `contract.c`：实现 `include/lvmps/common.h`、`abi.h`、`control.h`、`kernel/mechanism.h` 声明的纯 helper：错误/三态/原因名称、`lvmps_tri_and`、Cell/Op ID 有效性、FNV-1a 64、单调时间比较与到期谓词、ABI 打包/兼容、版本与运行时信息、diag 清空、机制表能力位检查。
- **不做**：不实现 arena/句柄/门/故障/装载等机制，不承载策略/业务/类型目录；不提供假桩。
- 归属：L0（公共契约）；变更走契约变更流程。`tests/v111/harness/contract_check.c` 对这些 helper 做编译期与运行期检查。
