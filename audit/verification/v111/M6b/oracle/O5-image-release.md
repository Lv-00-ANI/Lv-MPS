# O5 ProgramImage、制品、LVMPS-RM、可复现构建、签名引用与发布（M6b-P05）

| 项 | 内容 |
|---|---|
| 条款 | D13 §12.1（构建产物与发布）、§18.3；P-013 D5；T5 MPS-32；kernel/image.h、kernel/artifact.h、kernel/store.h（制品区） |
| 观察面 | artifact_ops：put/verify/locate/verify_image_artifacts/encode_release_manifest/verify_release/check_reproducible/publish_release；真实文件系统产物区；独立 LVMPS-RM 编解码与 SHA-256/FNV 复算；外部篡改文件 |
| 独立生成 | 独立规范清单字节构造器/解析器；独立可复现预期（2 次干净构建）；篡改/缺失/签名形状反例 |

## 独立预期

### R1 规范发布清单 LVMPS-RM（独立编解码复算）
- 探针按 image.h 布局独立编码清单：header 64B（magic "LVMPS-RM"、format=1、schema=1、flags=REPRODUCIBLE、artifact_count、payload_len、payload_hash=FNV(payload)、reserved 0、manifest_hash=FNV(header[0..55]||payload)）；payload：repo(str)、commit(str, 40/64 hex)、image_format/abi_major/abi_minor/abi_patch/codec_version/type_schema_version（6×u32）、recipe_digest、environment_digest（各 40B：algorithm=1,reserved=0,32B）、artifact_count u32、按 name 字节升序的 {name str, digest 40B, size u64}；content_digest=SHA-256(全字节)。
- encode_release_manifest(m)：返回字节与探针独立编码逐字节相等；info.content_digest==探针 SHA-256；payload_len/payload_hash/manifest_hash 一致；repeat 确定性（两次输出相同）；输入 artifacts 乱序 → 仍按 name 升序规范输出（若头要求 canonicalise）；size query（buf=NULL/cap=0）→ E_ARENA_FULL 且 out.len=required，缓冲不足零写。
- 解码/校验（经 verify_release 或独立头声明）：坏 magic→release.magic；format/schema 非 1→release.version（VERSION_MISMATCH）；截断/尾随/重复/乱序/保留非零/坏长度→release.malformed；payload_hash/manifest_hash 不符→release.hash；均拒绝，不修复、不接受。
- 独立篡改：对合法清单字节翻转 payload 任意字节、或改 size/digest、或改 commit/版本、或尾随追加 → verify_release 拒绝并给出对应 token（release.hash / release.malformed / release.commit / release.version / release.artifacts / release.manifest_ref）。

### R2 制品区
- DEV_LOCAL：put（inline 或 source_path，AT0 可接受）→ LV_OK；record.zone=DEV_LOCAL、flags 含 DEV_UNSIGNED、digest=SHA-256(独立)、size、durability/persisted 按写结果不变量（AT0 可 persisted=0）；verify(zone=DEV_LOCAL,name,digest,size) matched=1；digest 不符 matched=0/拒绝（头表 artifact.digest）；locate 返回路径，读文件字节与 digest 一致；重复同内容幂等；同名异内容 → artifact.conflict（或头表 artifact.conflict，不覆盖）；缺名/绝对路径/..→ artifact.name/args；缺失→artifact.missing。
- RELEASE：required ≥ AT1；contents 不可变；同 digest 已存在幂等（reused 概念）；verify 同上。DEV 制品不得作为 RELEASE 制品通过校验/定位（artifact.zone / artifact.missing）；RELEASE 目录与 DEV 目录独立（外部观察路径不同）。
- verify_image_artifacts：dev 镜像（DEV_UNSIGNED、signature_ref NULL）逐项校验 DEV 区；release 镜像（RELEASE_SIGNED、signature_ref 非空）校验 RELEASE 区；缺制品/摘要不符 → 拒绝（stop at first failure），counts matched+missing+mismatched==artifact_count（失败时 head 注释允许停止；以头为准），first_failure_name 指向首个失败项，first_failure_expected/actual 正确；不得“继续用不符制品”。
- 篡改：把发布区/开发区已存制品文件字节翻转 → verify 返回 artifact.digest（matched=0）并拒绝；verify_image_artifacts 指向该制品。
- 源文件缺失/不可读 → artifact.io（E_NOT_READY）；输出路径容量不足 → E_ARENA_FULL + out.len=required。

### R3 可复现构建（两次独立干净构建）
- check_reproducible(runs, 2)：两次 run 均 mode=RELEASE、flags=CLEAN_TREE|PINNED_ENV|PINNED_TIME、run_id 非零互异、commit/recipe_digest/environment_digest 相同、产物集合（name/digest/size）完全相同、顺序可不同（顺序不敏感）→ LV_OK，reproducible=1、runs_compared=2、flags 不含 NOT_REPRODUCIBLE、reason=NONE。
- 不可复现：draw 差异：产物 digest 不同 / size 不同 / 缺产物（ARTIFACT_MISSING）/ 多产物（ARTIFACT_EXTRA）/ commit 不同 / recipe 不同 / environment 不同 / 非 RELEASE / 缺 CLEAN_TREE|PINNED_ENV|PINNED_TIME → 非 LV_OK、reproducible=0、flags 含 NOT_REPRODUCIBLE 与对应原因位；detail=build.not_reproducible（LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE），并给 first_diff_kind/first_diff_index/first_diff_artifact；输入不符→ first_diff_index=0xFFFFFFFF 或对应语义按头。
- 运行数不足/重复：run_count<2 → LV_E_NOT_READY/MISSING_COVERAGE/build.runs_not_independent；重复 run_id → 同；run_id=0 → 同/拒绝；>8 → 拒绝（args 或 runs）。
- 两次 run 均必须 CLEAN；一次不干净 → 不可复现/不足（不得忽略脏 run 而以其他两次通过，若只给这两次）。

### R4 签名引用与“底层不验签”
- lv_signature_ref 形状校验：scheme/key_ref/locator 非空、有界；format=1；flags 仅 DETACHED；signed_digest=SHA-256(规范清单字节)（algorithm=1,reserved=0,32B）；signed_digest 不符 → release.signature；缺失（release 镜像 signature_ref NULL / publish 无 signature）→ release.signature_missing 或用于 verify_release 的签名参数缺失 → release.signature。
- verify_release(manifest_bytes, release_image, signature_ref)：成功时返回 LV_OK（若清单自洽/镜像匹配/签名引用一致/发布区制品完整及均校验通过）；结果 flags 恒含 UNVERIFIED_SIGNATURE、signature_verified **恒为 0**、signature_ref_consistent=1、artifacts_verified==artifact_count、manifest.content_digest==独立 SHA-256。
- **不验签证明**：(a) 用明显伪造/随机 signer/key_ref/locator 字符串与真实内容摘要构造 signature_ref → 仍 LV_OK 且 signature_verified=0（不得因“签名存在”而声称已验证/受信）；(b) signed_digest 换成其他 32B → 拒绝（形状/摘要一致性，而非验签）；(c) 镜像 signature_ref 与 signature.locator 不一致 → release.signature_ref；镜像 manifest_root 与十六进制 content_digest 不符 → release.manifest_ref；镜像 commit/版本/制品集合与清单不符 → release.commit/release.version/release.artifacts；(d) 发布清单缺 REPRODUCIBLE 标志 → release.not_reproducible；dev 镜像进入 verify/publish → release.dev_image；release 镜像带 DEV_UNSIGNED 或缺 RELEASE_SIGNED → release.dev_image 或 release.signature_missing。
- “存在签名≠信任”：verify_release 不返回任何 trust/verified=1 字段；文档/记录写明由部署/用户策略验签（U2/U4）。静态面确认 M6b 不调用 gpg/openssl/签名验证（O9）。

### R5 发布（清单最后写为提交点）
- publish_release 正例：合法清单（REPRODUCIBLE）+ 匹配 release 镜像 + 2 次独立干净 RELEASE 构建（产物与清单一致）+ sources 每个清单产物一个本地文件 + 合法 signature_ref + required≥AT2：LV_OK；结果 flags 含 UNVERIFIED_SIGNATURE、REPRODUCIBLE；artifact_count==清单数；artifacts_written+artifacts_reused==artifact_count；manifest.content_digest 与独立一致；发布区中所有制品字节与 digest 一致、清单对象存在且 verify_release 通过；sources 文件在发布前可不存在于发布区；发布后重试同参数幂等（artifacts_reused 增加、清单不变）。
- 负例（每次验证无部分成功声明）：构建不可复现/产物与清单不符/缺 source/多 source/重复 name/制品摘要与清单不符/清单非 REPRODUCIBLE/镜像不符/签名引用缺或 signed_digest 不符/required<AT2/签名未知（**不验签**故不影响成功，但 signature_verified 永 0）→ 对应拒绝；**清单未写前失败不产生“已发布”**：发布区中不应残留可 verify_release 通过的完整清单（允许无害的不可变制品对象，重试复用）；清单写入同步未知 → 非 LV_OK，detail store.sync_unknown，flags 含 MANIFEST_UNKNOWN，不得报成功（故障注入 O8）。
- 断言发布清单写入发生在制品之后（提交点）：通过故障注入使清单写失败时，verify_release 失败（清单缺失/损坏），不出现“清单存在而制品缺失”的成功；正常成功时全部制品已存在且逐项校验通过。

## 判定
- 规范字节独立复算不符、坏清单被接受、可复现判定错误（脏/不足/重复/差异未拒）、签名被“验证”或存在被当信任、发布失败仍留可验证清单、篡改产物仍通过 → 失败。
- 真实验签/信任锚/GitHub Releases 属 U2/U4 外部，不在本 oracle 通过范围；任何“已签名/可信”声称不得由本切片给出。
