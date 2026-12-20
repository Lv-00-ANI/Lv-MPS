# M10 WP-09 独立验证探针（task-91）

独立于 `m10-type` 实现的公共 ABI 探针，覆盖 MPS-14/42 的 C3 切片：派生类型注册治理、真实第二合法 registry 状态、快照重导出首差异、旧 M2 API 兼容、type service lookup 失败关闭、与 M6b recovery 的首差异对齐。

## 文件

| 文件 | 用途 |
|---|---|
| `config/probes.conf` | 探针注册表 `id|kind|name|source|timeout|fixtureset` |
| `probes/wp09_util.[ch]` | 独立 FNV-1a / 字节首差异 oracle / 容器头解析与哈希重算 / payload 走查 / 派生请求构造（仅公共头） |
| `probes/wp09_derived.c` | 派生注册治理、继承、幂等/冲突零变更、CIC 重判、根闭包、版本化、容量 |
| `probes/wp09_snapshot.c` | 真实第二合法状态 B、同 generation 用户类型差异、compare_snapshot、结构/多差异/截断/容量、纯 helper 差分、导入回放 |
| `probes/wp09_compat.c` | API 3/`_M2=2`、ops 前缀/追加布局、旧 M1/M2 操作回归 |
| `probes/wp09_lookup.c` | **内部 seam 探针**：`lvmps_type_service_lookup` 精确匹配/失败关闭/fini 注销 |
| `probes/wp09_recovery_align.c` | 真实 M6b recovery 锚定 A、registry B → 首差异偏移与 compare_snapshot/pure helper/独立扫描对齐 |
| `scripts/run_all.py` | 唯一 runner：私有 BUILD → 编译/运行 → 追加式证据到 `audit/verification/v111/M10/wp09/runs/<run-id>/` |
| `scripts/static_surface.py` | 静态独立性检查（公共探针不得含实现内部头/实现测试/预期表） |
| `scripts/syntax_check.sh` | 仅 gcc 语法检查（非验收） |

`precheck`（默认）不是签收；`signoff` 需要 lead 冻结 SHA manifest（final6 为 25 项产物：lib/liblcic/23 kplug）：

```sh
python3 tests/v111/independent/m10/wp09/scripts/run_all.py \
  --mode precheck --build-root /var/tmp/lv-mps-m10-wp09 --run-id <precheck-run-id>

python3 tests/v111/independent/m10/wp09/scripts/run_all.py \
  --mode signoff --freeze-file audit/verification/v111/M10/freeze-sha-final6.txt \
  --build-root /var/tmp/lv-mps-m10-wp09-signoff-run2 --run-id <signoff-run-id>
```

manifest 支持 `sha256sum` 行（`<hex>  <path>`）或 JSON（`{path: sha256}` / `["entries"]`）；相对路径相对仓库根，绝对路径按原路径校验。signoff 模式下 manifest 任一 SHA 不匹配即拒绝（exit 3，不生成 run）；并且全新私有 BUILD 产出的 lib/liblcic/23 kplug 必须与 manifest 逐项全等（不匹配即 exit 3），本次 final6 为 25/25。

正式 signoff 结果：`20261220-signoff-final6-02`，165/165 pass，见 `audit/verification/v111/M10/wp09/SIGNOFF-REPORT.md`。

## 约束

- 仅使用公共 `include/lvmps/**` 头与独立 M2/M6b 验证夹具；`wp09_lookup.c` 是唯一显式 include `internal/type/type_service_lookup.h` 的 seam 探针（在结果中标注，不作为公共 ABI 证据）。
- 不读取实现测试/预期表；不修改实现/公共头/Makefile/旧树/external/D13；不提交。
