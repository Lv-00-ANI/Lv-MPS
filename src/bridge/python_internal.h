/* lv-MPS 真实 CPython 桥 -- 内部接口（非 ABI 面）
 *
 * 依据：规格 S4.4（一个语言一个桥，桥必然在内核态）+ PROJECT.md 10.3
 *       （C 路径验证内核本身，Python 路径验证「桥」这个抽象）。
 * 论域版本：DOMAIN-1（绑定 LV-MPS-ENG-SPEC-001@v1.2）。
 *
 * 为什么要有这个头，而不是在测试里裸 extern（B1 先例：src/kernel/internal.h）：
 *   测试需要观察语言侧内部状态（解释器是否已初始化、语言侧引用计数、
 *   归零释放次数、故障注入），这些**不是**桥协议 ABI。写进冻结头
 *   src/bridge/bridge.h 会把「测试诊断面」变成「内核契约面」，违反 S15.9
 *   的定义权纪律；裸 extern 则让接口没有单一声明点。
 *   因此单独开一个内部头：只被 python_bridge.c 与 tests/ 消费，
 *   不参与内核公共 ABI，可随测试重命名/删除（与 B8-a 的
 *   lv_host__inject_state、B8-b 的 lv_bridge__inject 同法、同裁定）。
 *
 * 命名：lv_pybridge__* 双下划线 = 测试/诊断专用，生产代码不得调用。
 *       该前缀与 lv_bridge__inject / lv_bridge__inject_ref_sat 的「测试专用
 *       内部符号」惯例一致（非 static、不进公共头、不是 ABI 面）。
 */
#ifndef LV_MPS_PYTHON_INTERNAL_H
#define LV_MPS_PYTHON_INTERNAL_H

#include "bridge/bridge.h"

/* 真桥入口：返回 Python 语言侧的 lv_bridge_ops 函数表。
 *
 * 这是本翻译单元对内核侧暴露的**唯一**生产符号。函数表是 static const，
 * 生命周期 = 进程；attach 之后 ops 才可用（见 python_bridge.c 的实现口径）。
 * 不写进 bridge.h：bridge.h 已冻结（B8-b 交付），且该符号是「具体语言绑定」
 * 而不是「桥协议」，按 S4.4「一个语言一个桥」它属于语言侧。 */
const lv_bridge_ops *lv_bridge_python_ops(void);

/* ---------- 故障注入（测试专用；对应 python_bridge.c 的 LV_PY_INJ_*） ----------
 *
 * 为什么需要注入：retain/release 的「失败零效果」只在「校验通过、尚未修改」
 * 这一段有可失败动作（PyLong 分配 / dict 写入）。真实环境无法确定性制造
 * PyMem 失败，因此用注入把该分支变成可达且可观测（与 B8v 的 U-4 用例同法）。 */
#define LV_PY_INJ_NONE         0
#define LV_PY_INJ_RELEASE_FAIL 1  /* release 在「已校验、未改计数」处返回 E_INTERNAL */
#define LV_PY_INJ_RETAIN_FAIL  2  /* retain 在「已校验、未改计数」处返回 E_INTERNAL */

/* ---------- 诊断 / 测试观测入口（非 ABI） ---------- */

/* 执行一段 Python 语句（Py_file_input）。失败时把异常文本写入 errbuf（可 NULL）。 */
lv_err lv_pybridge__exec(const char *code, char *errbuf, size_t errlen);

/* 求值一个 Python 表达式并要求结果是 int（Py_eval_input）。
 * 例：lv_pybridge__eval_int("1+1", &out) -> LV_OK, out == 2。 */
lv_err lv_pybridge__eval_int(const char *expr, long long *out);

/* 把 C 侧的 lv_handle 交给 Python 侧对象承载，再求值 expr（表达式可引用 handle）；
 * 结果按 Python str() 写入 out。用于「四元组往返」判据：
 *   eval_handle(&h, "handle.fields()", buf, sizeof buf) -> "(e, r, g, t)"。 */
lv_err lv_pybridge__eval_handle(const lv_handle *h, const char *expr,
                                char *out, size_t outlen);

/* 观测：Py_IsInitialized / 当前线程是否持有 GIL（未初始化时恒 0）。 */
lv_err lv_pybridge__py_state(int *initialized, int *gil_held);

/* 观测：语言侧「归零释放」累计次数（release 到零 / Handle 析构的事件数）。 */
lv_err lv_pybridge__released_count(uint64_t *out);

/* 观测：当前语言侧登记的 (handle -> count) 项数。 */
lv_err lv_pybridge__live_refs(uint32_t *out);

/* 观测：Py_GetVersion 文本（如 "3.14.6 ..."）。 */
lv_err lv_pybridge__version(char *out, size_t outlen);

/* 注入：设置/清除故障注入（which 取 LV_PY_INJ_*；0 = 清除）。 */
lv_err lv_pybridge__inject(int which);

/* 违规探针（测试专用，负例 neg_pybridge_ungil_access 使用）：
 * 在**不持 GIL** 的前提下调用一次 PyObject 操作（PyDict_New），
 * 观察 CPython 是否让「无 GIL 的 PyObject 操作」静默通过。
 *   返回 1 = 操作被静默接受（GIL 纪律未被强制，违规）；
 *   返回 0 = 未返回/被拒绝（崩溃由进程退出码体现）。
 * 生产代码不得调用。 */
int lv_pybridge__probe_ungil_access(void);

#endif /* LV_MPS_PYTHON_INTERNAL_H */
