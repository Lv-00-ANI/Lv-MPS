# src/v111/boot/ — 骨架占位（M0.1 未实现）

- **状态**：仅目录与职责占位；M0.1 不包含本模块实现。禁止假桩/占位函数/假通过；实现落地时必须有真实行为与可复跑证据。
- **归属 lane**：C + F（以任务板写区为准；一文件一写者）。
- **职责**：Stage-0、ProgramImage/制品定位、插件装载、git CLI 封装、自举 A0–A3。
- **公共契约**：`kernel/boot.h`、`kernel/plugin.h`、`kernel/image.h`、`kernel/git.h`。实现只包含 `include/lvmps/` 中的公共头；内部头放 `src/v111/internal/<module>/`。
- **边界与验收要点**：M0：Stage-0 骨架/装载器（内核插件 .so 校验/init-fini 清理/记录）/只读 git 供给/映像记录；A1–A3、旧代保留、回滚、段归档与 git 写入在 M6b/M6c。不得加载未提交工作树；不得以签名存在当信任。
- **构建**：新增源文件须由 L0 加入 `Makefile` 的 `V111_SRC` 显式列表；使用独立 `BUILD` 并经构建锁运行 `make BUILD=<dir> v111-...`。
