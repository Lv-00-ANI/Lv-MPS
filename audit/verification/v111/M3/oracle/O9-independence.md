# O9 独立性 / 范围诚实 / 静态公共面 / 运行器自检（M3-P09、M3-P10）

依据：T5 §1.3–1.5、§2、M3 contract review、AGENTS.md §8/§9。oracle 为验证基础设施自检，不替代实现验收。

## 1 静态公共面（M3-P09：S1–S12）

- S1 探针源只 include 公共头 include/lvmps/** 与探针本地头（m3_*.h）；禁止 include src/v111/internal/**、src/v111/kernel/** 实现私有头、旧 src/runtime/**、tests/v111/unit|negative|adversarial 源。
- S2 探针源不读取/引用旧证据：无 tests/negative/expected.json、旧 309 计数、audit/final-acceptance.md、旧 archive 规范作为 oracle；不读取实现内部状态表。
- S3 oracle 文件存在且覆盖 O1–O9；oracle 来源标注 D13/头/T5/裁定；不以“实现已如此”为 oracle 依据。
- S4 探针注册表（config/probes.conf）覆盖 P01–P10；每个 C 探针源文件存在；py 探针存在。
- S5 无“实现预期表/实现测试”引用；静态面不含旧树 include；不含 external 头。
- S6 写区边界：M3 独立验证文件均在 audit/verification/v111/M3/** 与 tests/v111/independent/m3/**；不修改实现/公共头/Makefile/旧树/external/D13（静态检查 + git status 报告）。
- S7 探针/运行器诚实：blocked 不通过、零判据失败、超时/信号/启动失败不通过；raw 日志与二进制 SHA 记录；run 目录独占。
- S8 MPS 映射仅声明 M3 切片，不关闭整项/G 门；uncovered 显式列出 M6b/M6c/M4/M5/M7/M8/外部项。
- S9 旧 309/旧 expected/旧 final-acceptance 不计入证据与计数（legacy_309_counted=false）。
- S10 探针独立模型：m3_model.c 自行实现 FNV-1a/canonical 编码/reachable/层号，不调用实现内部 helper 作为 oracle。
- S11 规则来源可追溯：对每个探针/断言能指向 O1–O8 或公共头条款（oracle 文档交叉引用）。
- S12 M3 服务以 C 插件装载（kplug_*.so，ops 经 loader resolve）；不硬链实现内部符号；探针不 dlsym 非公开符号（除 loader 公开 resolve）；支持 MPS-30 切片。

## 2 运行器/诊断诚实自检（M3-P10：R1–R8）

- R1 计数公式：checked==passes+failures；expected==checked+blocked；零 expected/checked → fail；不平 → fail。
- R2 blocked：探针输出 blocked（expected=1,checked=0）时 summary verdict=blocked，runner 退出码 2，不计 pass；blocked 与 pass 分离。
- R3 fail/error：任一 fail 或 error → verdict fail、退出码 1；不得被 blocked 覆盖。
- R4 超时/信号/启动失败：probe 进程被 SIGKILL/超时/不可执行 → runner 判 error/fail，绝不成功；不计为业务拒绝。
- R5 summary 缺失/非法：无 summary 行 → error；summary verdict=pass 但 expected<=0/checked<=0/计数不平/有失败或 blocked/超时/信号 → 后置强制 fail。
- R6 run-id 独占：已存在 run 目录 → 退出码 3，不覆盖；证据 append-only。
- R7 探针编译失败/源缺失：记 blocked（带 raw/compile 日志），不计 fail 为业务缺陷，也不计 pass。
- R8 legacy 排除与范围：result.json 含 legacy_309_counted=false、uncovered、EU/MPS 映射；planning run 永不产生“通过”验收结论（EU 状态为未执行/仅自检）。
- 自检方式：构造临时 JSON 行/子进程场景调用 runner 的判定函数或子运行，断言分类与退出码；不依赖实现。

## 3 证据与报告口径

- 每个 run：env.md（run_id/backend/git commit+dirty+tree_hash/lib SHA/kplug SHA/uname/gcc/make/git/命令/oracle 来源/独立性声明）、result.json（probes/cases/exit_criteria/mps_slice/uncovered/legacy_309_counted/target hashes）、summary.md、raw/*.log。
- 最终 report.md：范围、方法、run 表、每探针通过/失败/阻断计数、EU/MPS 切片表、缺陷闭环（L0-M3-xx）、未覆盖/风险、复跑命令、签收结论；不宣称任何 MPS 整项或 G 门通过。
