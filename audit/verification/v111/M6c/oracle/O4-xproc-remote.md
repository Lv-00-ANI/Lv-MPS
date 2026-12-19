# O4 跨进程通道 / 远程四态 / 最小授权证明 / 共享内存 oracle

依据：D13 §11.2–11.3、§12.3–12.4；P-013 D6；冻结 `process.h` L15–L79、L476–L521、L525–L706、L708–L758。

## 1 进程身份与通道

- 进程身份 = (issuance_domain, boot_generation, pid, start_time, role)。start_time 取 /proc/<pid>/stat 第 22 字段；探针独立读取，不把裸 pid 当身份。
- listen/connect/accept：真实 Unix 域套接字。accept 的 peer 身份从 OS 凭据（SO_PEERCRED：pid/uid）与本地注册事实（issuance_domain/role/start_time）推导，不是 payload 声明。
- send：帧校验（版本/codec/deadline/boot generation/payload 上限/目标身份）；成功返回 message_id 且仅表示 transport 已接受（≠ 执行）；失败表示未送达（NOT_DELIVERED）。sender_issuance_domain/sender_boot_generation 由本地身份填入；调用方提供不同值→ `LV_E_OUT_OF_SCOPE` + `xproc.sender_mismatch`。
- 负例：过期 deadline→`LV_E_LEASE_EXPIRED` + `xproc.deadline`；payload 超 max_payload→`LV_E_TYPE_MISMATCH` + `xproc.payload`；坏 magic/版本→TYPE_MISMATCH/VERSION_MISMATCH + `xproc.wire`/`xproc.version`；均零入队（pending 不增加）。
- receive：空→`LV_E_NOT_READY`；帧字段与负载往返一致；发送方身份与 transport 推导一致（payload 伪造 sender 不通过）。
- SCM_RIGHTS：fd 与帧原子传递；接收顺序与元数据（kind/expected_id/expected_generation/digest）一致；接收 fd 可读且 inode/dev 与发送端一致（独立 fstat 核对）；`fd_cap` 不足→`LV_E_ARENA_FULL`(按头 L167–168 的 xproc.fd_capacity) 且**所有**已接收 fd 被关闭（fstat 失败），不静默截断；调用方负责关闭成功接收的 fd。
- 真实 fork 子进程：accept 得到子进程 pid、其注册 issuance_domain、非零 start_time；帧 sender 为子进程；close 正常。

## 2 最小授权证明

- 证明是 holder-bound、单操作/有限期的引用，不是 grant/ACL/capability 结构。
- issue 产生非零 proof_id；校验对以下情况 valid=0（并给出对应 reason/detail）：sender 身份与 subject_process 不一致（`proof.process_mismatch`，reason OWNER_MISMATCH）、帧 target_generation≠证明 target_generation（`proof.generation_mismatch`）、frame.auth_ref≠proof_id、过期（`proof.expired`，LEASE_EXPIRED）、未知 proof、撤销、已结算/重复使用（`proof.replay`，replay=1）、policy/binding 版本不符、op 不符。
- 有效时 valid=1、must_revalidate_gate=1、flags 含 VALID 与 REVALIDATE_GATE；replay=0。**valid 从不等于 allow**。
- 在途 ACCEPTED 不算 replay（返回 valid=1）；仅在结算（EXECUTED）后再次使用→replay。

## 3 远程面与四态

- register_face：只允许慢路径（path_class=SLOW），否则拒绝；flags 必含 REQUIRE_PROOF；face_id 唯一；op_kinds 非空有界；target/target_generation/protocol_content_hash 固定；unregister 后 resolve→`face.unknown`（STALE_HANDLE）。
- face_call 本地验证失败（proof 无效/目标/op_kind 不在允许集/负载超 max_payload/deadline 过期/不在未来/超 proof 有效期）→ 非 LV_OK，out 为 NOT_DELIVERED（若有），**不产生远端效果/不增加 accepted 计数**。
- 合法调用：face_call 返回 LV_OK 且 state=ACCEPTED（不能是 EXECUTED），effect_state=2（未知，未结算），receipt_id≠0，message_id≠0。ACCEPTED 表示已受理，执行未结算。
- 接收端 face_receive：accepted=1、must_revalidate_gate=1、receipt_id 与调用侧一致、payload 与 op 一致、发送方 transport 身份；accepted=0 表示未过本地验证（无 gate 调用/无效果）。
- face_reply 结算：EXECUTED 需 receipt_id 与证据、effect_state=1 或 0（已知效果状态），不得 EXECUTED 且 effect_state=2；query_call 在结算后观察到 EXECUTED + RECEIPT_CONFIRMED；未结算前 query_call 为 ACCEPTED。
- 重复 op（同 op id 再次 face_call）：返回已有结果、REPLAY_REJECTED 标记，**不得二次执行**（远端计数/接收次数不增）。
- UNKNOWN：face_reply(state=UNKNOWN, effect_state=2, flags 含 RESPONSIBILITY_RETAINED, status 非 OK)：query_call 保持 UNKNOWN、effect_state=2、责任保留；不能投影为完成/零效果；后续重放用同 op 不得执行新动作。
- NOT_DELIVERED：未接受即无效果，effect_state=0。

## 4 共享内存

- grant 字段：shm_id/grant_id/generation 非零、size>0、offset 有效（offset+size≤size 或拒绝）、permissions ∈ {READ, WRITE} 且**永不 EXECUTE**（不得有执行位；非法位拒绝）、owner_cell/target_cell 有效、creator/descriptor_owner、target_process、op、auth_ref 非零、revoke_on 合法、expires_at 同 boot generation。
- shm_create（带 CREATE）：返回 out_fd≥0 与 grant；权限按 REQUEST 映射（READ 只读映射；WRITE 可写不可执行）；fd 传给目标后 shm_attach 验证描述符/世代/权限/目标身份并返回 grant。
- 负例：generation 不符、permissions 含 EXEC、owner/target 不匹配、过期、越界 offset/size → 拒绝；revoke 后新 attach 被拒（grant 失效/世代 bump），shm_close 幂等并释放本地映射/描述符；撤销不回收已读字节（oracle 为语义说明，探针只验 revoke 后拒绝新 attach/使用）。
- shm_revoke 幂等或重复撤销显式；stats.shm_revoked 递增。
