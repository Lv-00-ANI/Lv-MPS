# M6c 独立 oracle 索引（O1–O7）

oracle 只从生效设计（D13 v1.11）、P-013、T5 MPS 条目、lead 冻结裁定与冻结公共头推导；不引用实现内部判定、实现单元测试断言、预期表或旧 309。凡实现输出与 oracle 不符，先复核 oracle/头依据，再登记缺陷（V-M6c-xx），不以实现现状改 oracle。

| 编号 | 文档 | 覆盖 |
|---|---|---|
| O1 | O1-canonical-hashes.md | A2 contract_hash、artifact_set_digest、takeover digest、文件/装载摘要的独立复算 |
| O2 | O2-update.md | 更新状态机、禁止自证、A0–A3、兼容自举、commit CAS、旧代保留、rollback 新代、release/retire hold |
| O3 | O3-trust-isolation.md | 信任/隔离两轴、锚点、签名责任、不验签、实际强制 |
| O4 | O4-xproc-remote.md | 通道、SCM_RIGHTS、远程四态、最小授权证明、共享内存 |
| O5 | O5-control-rebuild.md | 控制代唯一、交接 6 步、重建 6 步、takeover list、ALIVE/LOST/UNVERIFIABLE |
| O6 | O6-host-supervision.md | Stage-0 监督、启动/重启 fence、worker/隔离 spawn 拒绝 |
| O7 | O7-scope-and-ownership.md | 归属/切片边界、MPS 映射、未覆盖、外部依赖、证据口径 |

## 通用反例原则

1. **发送≠执行**：transport 接受（LV_OK / ACCEPTED）只证明已入队/已受理；任何把 ACCEPTED 当 EXECUTED 的字段或断言均按 oracle 判失败。
2. **UNKNOWN≠零效果**：UNKNOWN 时 effect_state 不得为 0；必须带责任保留标记，且不得被重放为新执行。
3. **存在签名/锚点≠已验**：所有决定字段 lower_layer_signature_verified 恒 0；trust_inferred_from_* 恒 0。
4. **非受限≠可信/已隔离**：mode_axis 不进入 trust/isolation 推导；受限也不等于隔离。
5. **候选不生效**：commit 前候选 new_rules 从不作为 validating 规则/内核授权，candidate_rules_active 恒 0；commit 后仅新代生效。
6. **旧代不消失**：回滚是新提交/新代，历史只增；发布旧代需独立服务+责任完整+无 live retire hold；释放不删历史。
7. **存活不重跑**：重建对 ALIVE 只核验不重启不重授；LOST 才可记录重新授权（且须经正常门，不复活旧任务授权）；UNVERIFIABLE 不发独占权。
8. **无静默降级**：隔离/权限/资源入口/验签/控制确认任一不足即拒绝或保持阻塞；不得以同进程、较弱隔离、观察替代强制或默认放行。
