# O6 静态独立性、范围诚实与运行器自检（M5-P06/P07）

## P06 静态面
- 探针源码（tests/v111/independent/m5/probes/*.[ch]）仅 include 公共 `lvmps/**` 头、本地 `m5_*` 头和标准 C/POSIX 头；不得引用 `src/v111`、内部头路径、实现测试/旧 expected.json/旧 309。
- 不出现网络调用（socket/connect/curl/wget/http）；不直接写 `audit/verification`；scratch 仅 `/var/tmp/lv-mps-m5v-`。
- 注册表 `config/probes.conf` 恰有 M5-P01..P07 且源文件存在；kind 与路径一致。
- oracle 文档覆盖六个 MPS（03/09/10/36/37/38）；文档存在 README/acceptance-plan/report/dependency-registry/evidence-template；文档显式声明不关闭任何 MPS 整项/G 门、不宣称生产可用。
- ABI 无删除/放行作用面：`kernel/revocation.h` 无 delete/suppress/force-complete 操作，无“跨域界内逆/无证据跳过”策略选项；`plugin/dependencies.h` 补偿 ABI 无 allow/exempt 结果。
- runner 源码不包含 `rmtree/os.remove/os.unlink`；不调用实现测试或旧 expected；run 目录由 `os.mkdir` 独占创建。

## P07 运行器自检
在临时目录用伪造探针输出调用 runner 的解析/判定逻辑（不写 audit）：
- 正常 summary（expected=3, checked=3, passes=3, failures=0, blocked=0, verdict=pass, rc=0）→ verdict pass。
- 计数公式不成立（checked!=passes+failures 或 expected!=checked+blocked）→ fail。
- expected=0/checked=0 → fail；failures>0 → fail；blocked>0 → 非 pass；rc 非零而 summary=pass → fail；超时/信号/start_error → fail。
- 证据目录独占：同一 run-id 重复 `ensure_new_run_dir` 抛异常/拒绝覆盖；证据文件只增（不删除）。
- 注册表解析器：6 列/5 列正确；probe 源 stem 映射二进制名；静态探针 kind=static。

## 说明
O6 的断言不替代 real-ABI 探针；planning 后端只有静态/自检结果，real-ABI 探针记 blocked，永不判 pass。
