# O4 真实 git 写入、CAS、tag、回滚、段归档、Continues-From 与段链（M6b-P04）

| 项 | 内容 |
|---|---|
| 条款 | D13 v1.11 §12.1（历史只增/段归档/Continues-From）、§12.2、§18.3；P-013 D5；T5 MPS-32/18；kernel/git.h |
| 观察面 | 真实 git CLI（`git -C <repo> ...`）外部核对对象/提交图/树/ref/tag/归档仓库；公共函数返回值与结果结构；源仓库/工作树文件系统状态 |
| 独立生成 | 独立提交图/树预期；外部 git 验证（rev-parse/cat-file/ls-tree/log/fsck/for-each-ref）；负例精确错误 token |

## 独立预期

### G1 create_repo 与直接对象提交
- create_repo(path, "main", flags=0)：LV_OK；外部 `git -C path rev-parse --is-inside-work-tree` 成功；初始 HEAD 指向 main 且无提交（或按实现约定）；重复创建/已存在目录 → `LV_E_NOT_READY/git.exists`（或 git.io），不覆盖已有仓库。
- commit（expected_old 空，parent 空，changes 显式文件内容）→ 根提交：commit 非零、parent 零、old_ref 零、flags 含 CREATED_REF、files_applied==change_count；外部 `git cat-file -t <commit>`=commit；`git ls-tree -r <commit>` 的路径/模式/内容与 changes 完全一致（含可执行位、删除、零字节文件）；工作树/索引**未被修改**（探针在非裸仓内放未提交/未跟踪文件，提交前后外部文件与 `git status --porcelain` 不变）。
- 快进更新：expected_old=当前 head，ref=refs/heads/main，changes 删除旧路径/新增/修改；父==expected_old、old_ref==expected_old、files_applied 正确；外部 `git rev-list --parents -n1 <commit>` 只 1 父且==old；旧提交/旧树仍可达（`git cat-file -e`）；树内容为“旧树+变更”精确结果（独立计算）。
- CAS 失败：expected_old 为陈旧/伪造 commit 或当前 head 已前进 → `LV_E_STALE_HANDLE/HANDLE_STALE/git.ref_stale`；ref 保持调用前值，不出现部分推进；无部分可见新 ref。
- 非快进/force：expected_old=旧提交但 parent/expected_old 非当前 head（当前已前进）→ 同上 CAS 拒绝；不存在的 ref 更新（expected_old 非空）→ git.ref_stale；创建已存在 ref（expected_old 空）→ git.ref_stale 或 git.exists（按头）；ref 不在 refs/heads|refs/tags → `E_OUT_OF_SCOPE/git.ref_namespace`；tags 只经 create_tag 创建（commit 到 refs/tags 仅创建且已存在 → git.tag_exists 或 git.ref_stale，不覆盖）。
- 工作树不加载：用 ref/commit 指向含恶意/不同内容的工作树文件时，提交内容只来自显式 changes；工作树未跟踪/修改文件不进入提交树；探针核对。
- 负例：越界路径（绝对、`..`）、重复路径、file-vs-dir 冲突、空变更集、空 message、坏身份（空 name/email、email 含 <>）、越界 index → 对应 `E_INTERNAL`（git.args/git.path/git.path_conflict/git.identity/git.message）或头表映射；零 ref/提交变化；删除不存在路径 → `LV_E_STALE_HANDLE/git.path_missing`；未知 commit → git.unknown_commit；非仓库 → git.not_repo。

### G2 update_ref / is_ancestor / tag
- update_ref：分支创建（expected_old 空）在 new_commit；快进 CAS 到后代；非快进（new_commit 非 expected_old 后代）→ E_OUT_OF_SCOPE/git.not_fast_forward（或 git.ref_stale）；tags 创建一次，已存在 → 拒绝；其它命名空间/删除语义 → 拒绝。
- is_ancestor：A 是 A 的祖先（true）；root→tip true；tip→root false；跨无关提交 false；未知 commit → E_STALE_HANDLE；独立用 `git merge-base --is-ancestor` 核对。
- create_tag：annotated tag（`git cat-file -t <tag_oid>`=tag，tag 对象指向 commit；`git for-each-ref refs/tags/<name>` 存在；tag 名已存在 → 拒绝且不覆盖；tagger 身份/时间写入；**不创建签名**：`git cat-file tag <oid>` 不含 `-----BEGIN PGP SIGNATURE-----`/SSH 签名；未知 commit → E_STALE_HANDLE；非法名字 → E_INTERNAL/git.args 或 header 映射）。

### G3 回滚（新提交，历史保留）
- 历史：c1→c2→c3（main）。rollback(ref=refs/heads/main, target=c1, expected_current=c3)：LV_OK；新提交 c4 非零；parent==c3；target==c1；old_ref==c3；`git rev-parse main`==c4；`git rev-parse c4^{tree}`==`git rev-parse c1^{tree}`；`git cat-file -e c1 c2 c3` 全在（历史未重写）；外部`git log --format=%H` 含 c1..c4；工作树未动。
- 目标树与当前树相同 → 拒绝：**L0-M6b-01 裁定** `LV_E_TYPE_MISMATCH` / `TYPE_MISMATCH` / detail `git.no_change`（2026-12-19 lead 裁定；函数注释已同步）；不产生新提交；ref 不变。
- CAS：expected_current≠当前 head → `LV_E_STALE_HANDLE/git.ref_stale`；target 未知 → git.unknown_commit；ref 非 refs/heads/* → `E_OUT_OF_SCOPE/git.ref_kind`；空 message → E_INTERNAL/git.message；零副作用。

### G4 段归档与 Continues-From
- 新段首提交：在 commit 请求给出 continues_from_segment="seg-001"、continues_from_commit=<旧 tail>，且该提交为 ref 上首提交（parent 可为旧 tail 时作为新段？契约：非根段首提交 parent=上一段 tail，trailer 唯一）；外部 `git log -1 --format=%B <c>` / `git interpret-trailers --parse` 可解析恰一行 `Continues-From: <seg>#<tail>`；结果 flags 含 CONTINUES_FROM；缺一/非法名/提交不符 → E_INTERNAL 或头表；只给一个 → 拒绝。
- 归档：repo 含 seg-001 的 root→tail；archive_segment(archive_root, segment_name="seg-001", tail_commit, first_commit 可选) → LV_OK；创建 `<archive_root>/seg-001.git` 标准裸仓库且 `git --git-dir=... fsck --full` 通过；归档仓含从 first（或 root）到 tail 的完整可达前缀与原始 commit id；flags CREATED、commit_count 与独立 rev-list 计数一致；源 repo refs/对象不变、未被删除；再次归档同参数 → ALREADY_PRESENT 幂等且归档不变；同名归档已存在但 tail/first 不符 → `E_TYPE_MISMATCH/git.archive_conflict`（不覆盖）；tail 不存在 → git.unknown_commit；非法段名（含 '/'、'..'、前导 '.'）→ E_INTERNAL/git.args；first 非 tail 祖先 → 拒绝（git.segment_anchor 或 git.args）。
- **两段链**：seg-001（root a1→a2→a3），seg-002 首提交 b1 parent=a3 且 trailer `Continues-From: seg-001#a3`，b2 parent=b1；归档 seg-001、seg-002；verify_segment_chain(repo, tip=b2, anchors=[{seg-001, first=a1, tail=a3, no continues}, {seg-002, first=b1, tail=b2, continues=seg-001#a3, archive_ref=<seg-002.git>}]，各 archive_ref 设置) → LV_OK；segments_verified=2、commits_verified=5、root_commit=a1、tip_commit=b2；独立核对每个 anchor 的 first/tail 在归档仓可达。
- 段链负例（每项单独构造，精确 error token）：
  - 锚点缺 first/tail/段名/形状/重复/段名非法 → E_TYPE_MISMATCH/TYPE_MISMATCH（或 VERSION_MISMATCH for anchor/tip）git.segment_anchor；
  - 非根 anchor.continues_from_* 不等于前段名/前段 tail → git.segment_anchor；
  - 非根段首提交缺 trailer / trailer 值与锚点不符 / 额外 trailer / 根段首提交带 trailer / 链上非首提交带 trailer → git.segment_trailer；
  - 首提交 parent 不等于前段 tail、跳段/父不符/缺提交 → git.segment_gap（或 git.segment_trailer，按头：parent/ancestor/linearity→segment_gap/linear）；合并提交/线性破坏 → git.segment_linear；
  - tip 不符（传给 tip_commit 不等于末 anchor tail）→ E_TYPE_MISMATCH/VERSION_MISMATCH/git.segment_tip；
  - 归档缺失（archive_ref 指向不存在）→ E_STALE_HANDLE/git.archive_missing；归档内容不符 → git.archive_mismatch；未知 commit → git.unknown_commit。
- 归档前缀方向：独立用 `git merge-base --is-ancestor <old> <new>` 验证操作前历史是操作后历史前缀；rollback 后旧提交仍为 c4 祖先（c4→c3→c2→c1）。

## 判定
- 真实 git 外部核对与公共返回/结果不符、CAS 失败却推进/部分可见、历史被改写/删除、归档不完整或破坏源、trailer 非唯一/放错、段链负例未按具名原因拒绝 → 失败。
- 时间/身份：提交 author/committer 使用显式身份与 when_seconds（固定值）核对 author/committer 行，不依赖环境 git config。