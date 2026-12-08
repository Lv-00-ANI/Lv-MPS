/* lv-MPS 自举层 -- 六步 A-F、统一流程、A0-A3 四判据
 *
 * 纪律：类型只在此声明一次（S15.9）。论域版本 DOMAIN-1。
 *
 * 自举不是另一套机制，是元层的交接（规格 S8.9）：
 *   1 新者加载 -> 2 旧者序列化 S -> 3 新者接管 S -> 4 新者开始服务 -> 5 旧者排空后销毁
 * 唯一扩展：自举可立即销毁旧者（元协议无在途业务请求）。
 *
 * 循环论证的解法（S8.10）：引导者可升级 —— 但升级它的不是它自己。
 * 循环被时间顺序打破，不是被更强的逻辑打破。
 *
 * 四判据（S1.4）：
 *   A0 新版可被加载（形态合法）
 *   A1 新版可运行（自检通过）
 *   A2 新版产出的产物符合旧版规格（不是符合它自己刚定的规格）
 *   A3 新版产出不是对旧版的逐字复制
 */
#ifndef LV_MPS_BOOT_H
#define LV_MPS_BOOT_H

#include "lv_mps.h"

typedef enum {
    BOOT_STEP_LOAD      = 0,  /* B：新者加载 */
    BOOT_STEP_SERIALIZE = 1,  /* C：旧者序列化状态 S */
    BOOT_STEP_TAKEOVER  = 2,  /* D：新者接管 S */
    BOOT_STEP_SERVE     = 3,  /* E：新者开始服务 */
    BOOT_STEP_COMMIT    = 4,  /* F：提交 */
    BOOT__COUNT         = 5
} lv_boot_step;

typedef struct lv_boot lv_boot;

/* old_ver / new_ver 是版本标识（用于 A2：产物必须符合旧版规格） */
lv_boot *lv_boot_begin(lv_arena *a, const char *old_ver, const char *new_ver);

/* 逐步推进。步与步之间不得跳跃（返回 E_NOT_READY）。 */
lv_err lv_boot_advance(lv_boot *b, lv_boot_step to);
lv_boot_step lv_boot_step_of(const lv_boot *b);

/* 状态 S 的序列化/接管：S 必须进受治理域（否则 I-E 是恒真空断言，S8.11 细节一） */
lv_err lv_boot_note_state(lv_boot *b, const char *state_key);
const char *lv_boot_state_key(const lv_boot *b);

/* 逆：回滚到起始状态；逆要回到旧值不是删除（S8.11 细节二）。
 *
 * **committed 之后不可 abort**：规格 S8.9 里 F 步的逆是「反向提交」，
 * 而反向提交**不在上下文内**（它是界外补偿，不是逆）。
 * 所以 committed 后调用 abort 返回 E_NOT_READY —— 不假装可逆。
 * 这是「界内叫逆、界外叫补偿，两者不得混用」的直接应用。 */
lv_err lv_boot_abort(lv_boot *b);

/* A0-A3 四判据。每条返回三态：
 *   TRI_LEGAL       满足
 *   TRI_PROBLEM     明确不满足
 *   TRI_UNDECIDABLE 证据不足（例如还没有产物可判）
 */
lv_tri lv_boot_check_a0(const lv_boot *b);  /* 新版可被加载 */
lv_tri lv_boot_check_a1(const lv_boot *b);  /* 新版可运行（自检通过） */
lv_tri lv_boot_check_a2(const lv_boot *b);  /* 产物符合旧版规格 */
lv_tri lv_boot_check_a3(const lv_boot *b);  /* 产出不是逐字复制 */

/* 登记判据证据（A1/A2/A3 需要外部输入，本层只记账不发明语义） */
lv_err lv_boot_note_selfcheck_ok(lv_boot *b, bool ok);
lv_err lv_boot_note_artifact(lv_boot *b, const char *digest, bool conforms_old_spec);
lv_err lv_boot_note_old_digest(lv_boot *b, const char *old_digest);

const char *lv_boot_step_name(lv_boot_step s);

#endif /* LV_MPS_BOOT_H */