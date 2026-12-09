/* lv-MPS 真实 CPython 桥 -- 语言侧 lv_bridge_ops 五个函数的实现
 *
 * 依据：规格 S4.4（一个语言一个桥，桥必然在内核态；哑桥三约束）
 *       PROJECT.md 10.3（C 路径验证内核本身，Python 路径验证「桥」这个抽象）
 * 论域版本：DOMAIN-1（audit/domain-registry.md，绑定 LV-MPS-ENG-SPEC-001@v1.2）
 *
 * 本文件是 B8-b 桩运行时之外的**真桥**：CPython 3.14 进程内嵌入，
 * 验证的是「CPython 集成」本身（解释器生命周期、GIL、PyObject 操作、
 * Python 对象承载 lv_handle、语言侧引用计数），而不是桥协议的抽象。
 * 协议层（src/bridge/bridge.c）与桩桥（tests/unit/test_bridge.c）一行未改。
 *
 * ---------------------------- 实现口径（报告 §2 逐条展开） ----------------------------
 * [L-1] attach/detach 选择「明确报错」，不幂等：
 *       - attach 时本桥已 attached，或进程里已有非本桥初始化的解释器 -> E_NOT_READY；
 *       - detach 时未 attached / rt 不匹配 / 语言侧仍有引用 / 非 attach 线程 -> 拒绝。
 *       理由：Py_Initialize/Py_Finalize 是进程级单例，静默幂等会让「谁负责收尾」
 *       不可判定；显式报错把归属留在调用方可见的一侧（与 bridge.c 的
 *       「重复 attach 显式拒绝，不静默放弃」同一裁定）。
 * [L-2] 语言侧运行时是进程单例（static，受 g_py_mu 保护）：
 *       冻结的 ops 签名没有 rt 参数（retain/release/refcount 只收 lv_handle），
 *       所以语言侧只能有一个全局运行时 —— 这是冻结接口的真实推论，不是实现偷懒。
 *       跨 lv_bridge 实例的「一个语言一个桥」（G71）因此在语言侧被**收紧**：
 *       第二个实例的 attach 会因解释器已初始化而被拒（单测覆盖）。
 * [L-3] GIL 纪律（本文件最重要的一条）：
 *       - attach 在解释器初始化后、交出 rt 之前，用 PyEval_SaveThread 交还 GIL；
 *         attach 返回后，任何线程都不得假定自己持 GIL。
 *       - 每一个 PyObject 操作都发生在 PyGILState_Ensure / Release 之间
 *         （见 lv_py_enter / lv_py_leave）。eval 诊断入口也走同一条路。
 *       - detach 必须是 attach 的同一线程（PyThreadState 归属）：owner 检查失败
 *         返回 E_OWNER_MISMATCH；detach 用 PyEval_RestoreThread 拿回主线程状态，
 *         再 Py_FinalizeEx，使 Py_IsInitialized 变为 0。
 *       - 语言侧引用计数表（rt->refs）只在持 GIL 时被修改；并发 retain/release
 *         由 GIL 串行化，因此不需要第二把锁。C 侧只有生命周期锁 g_py_mu。
 * [L-4] 句柄承载：lv_handle 的四个字段按**固定小端 24 字节**序列化成一个 PyLong
 *       （CPython 任意精度整数）。不用 memcpy 结构体：绕开填充字节与宿主端序，
 *       使「跨语言只传 lv_handle 值」有可复核的线格式（编码/解码见 §2）。
 * [L-5] 语言侧引用计数：dict[PyLong(handle) -> PyLong(count)]；count 到 0 时
 *       删除表项 = 语言侧释放该句柄，并记一次 release 事件（观测面）。
 *       retain/release 失败必须零效果（B8v U-4）：先校验（存在性、饱和、
 *       反序列化、分配），后修改；注入点只放在「校验已过、写尚未发生」处。
 * [L-6] C3 边界：本层不写内核内存 —— rt 与 Python 对象都由 CPython 自己的
 *       分配器（PyMem_Raw / PyObject 堆）管理；内核 arena 一个字节都不碰
 *       （单测 test_zero_alloc_kernel_arena 钉住）。C3 的「真实写入面」在本接口
 *       仍无实例（G73），不得声称已验证。
 *
 * 已知边界（写进 audit/report-B8py.md「未完成 / 降级说明」）：
 *   - Py_Finalize 之后仍可 Py_Initialize（本机 3.14 实测 30 轮往返成立），但
 *     规格不保证所有扩展模块可重入；本桥不承载第三方扩展，故声明为可用。
 *   - 语言侧在 ops.retain/release 之外自持的引用对桥协议不可见（G72）；
 *     真桥让 ops.detach 自己拒绝（语言侧计数未归零 -> E_NOT_READY），
 *     这是对协议层「引用归零」门的一个补强，不是替代。
 *   - 「一个语言一个桥」跨进程/跨解释器仍无载体（G71 的残余）。
 */
#include <Python.h>

#include "bridge/python_internal.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ============================ 0. 论域形态的编译期见证 ============================ */

/* 线格式前提：lv_handle 是 24 字节值（规格 §7.3 / 项目 lv_mps.h）。若有人改句柄
 * 形状，下面的序列化必须同步改，否则真桥会把错误的字节喂给 Python —— 编译期挡住。 */
_Static_assert(sizeof(lv_handle) == 24u, "lv_handle wire form is fixed at 24 bytes (S7.3)");

/* 句柄线格式的四个字段宽度（序列化/反序列化按这四个宽度逐字节写，不依赖结构体布局）。 */
#define LV_PY_EPOCH_BYTES 8u
#define LV_PY_RID_BYTES   8u
#define LV_PY_GEN_BYTES   4u
#define LV_PY_TYPE_BYTES  4u
#define LV_PY_HANDLE_BYTES (LV_PY_EPOCH_BYTES + LV_PY_RID_BYTES + LV_PY_GEN_BYTES + LV_PY_TYPE_BYTES)

/* 语言侧引用计数的饱和上限（与 bridge.c 的 per-handle 计数同口径：不回绕，显式拒绝）。
 * 回绕会把「有引用」变成「无引用」，正是要防的假绿方向（D-021 同族）。 */
#define LV_PY_REF_MAX UINT32_MAX

/* release 归零事件采样上限：观测/测试面，不允许它变成第二个无界内存增长点。 */
#define LV_PY_RELEASED_SAMPLE_MAX 256u

/* ============================ 1. 语言侧运行时 ============================ */

/* Python 侧 Handle 对象：承载一个 lv_handle（PyLong 定长编码）。
 *   owns=1：本对象持有一份语言侧引用，析构时 release（Python 侧 del 的语义）；
 *   owns=0：视图对象，只用于观测/回传四元组，不改变计数。 */
typedef struct {
    PyObject_HEAD
    PyObject *value; /* PyLong：24 字节小端编码的 lv_handle */
    int       owns;  /* 1 = 持有一份语言侧引用 */
} lv_py_handle;

/* 语言侧运行时（进程单例，attach 建立，detach 销毁）。
 * 这里只有 Python 对象、线程状态与 pthread_id —— 没有任何内核指针（哑桥约束二）。 */
typedef struct {
    PyThreadState *main_tstate; /* attach 线程在 PyEval_SaveThread 后交出的状态 */
    PyObject      *globals;     /* eval/exec 的持久命名空间 */
    PyObject      *refs;        /* dict: handle PyLong -> count PyLong（语言侧引用计数表） */
    PyObject      *released;    /* list: 归零释放事件样本（观测面，上限 256） */
    PyObject      *module;      /* 模块对象 lv_mps（注入 eval 命名空间） */
    PyObject      *handle_type; /* Handle 类型对象（本运行时持有一份引用） */
    uint64_t       release_total; /* 归零释放累计次数（不被采样上限截断） */
    pthread_t      owner;       /* attach 的线程：PyEval_RestoreThread 必须同线程 */
} lv_py_runtime;

/* 生命周期锁：保护 g_py / g_py_active / attach-detach 的互斥。
 * 与 GIL 的获取顺序固定为「先 g_py_mu，后 GIL」（唯一允许反序的是 Python
 * 侧对象的析构路径，它直接读原子指针、不碰这把锁，见 lv_py_release_from_dealloc）。 */
static pthread_mutex_t g_py_mu = PTHREAD_MUTEX_INITIALIZER;

/* 已 attached 的运行时；detached 时为 NULL。原子读：Python 对象析构路径
 * 可能在任何持有 GIL 的线程上执行，不能为了读它而抢 g_py_mu（会与
 * 「detach 持锁等 GIL」形成锁序反转）。 */
static _Atomic(lv_py_runtime *) g_py = NULL;

/* 正在执行 ops / 诊断入口的调用数：detach 要求为 0，否则并发 finalize
 * 会踩在别人正在使用的解释器上。 */
static unsigned g_py_active = 0u;

/* 故障注入（测试专用，见 python_internal.h）。生产路径默认为 NONE。 */
static _Atomic int g_py_inject = LV_PY_INJ_NONE;

/* ============================ 2. 句柄线格式 ============================ */

/* 小端逐字节编码：buf[0..7]=pool_epoch, [8..15]=resource_id, [16..19]=gen,
 * [20..23]=type。故意逐字段移位而不是 memcpy 结构体：不依赖填充字节/端序。 */
static void lv_py_handle_to_bytes(const lv_handle *h, unsigned char buf[LV_PY_HANDLE_BYTES])
{
    unsigned i;
    for (i = 0u; i < LV_PY_EPOCH_BYTES; ++i) {
        buf[i] = (unsigned char)((h->pool_epoch >> (8u * i)) & 0xFFu);
    }
    for (i = 0u; i < LV_PY_RID_BYTES; ++i) {
        buf[LV_PY_EPOCH_BYTES + i] = (unsigned char)((h->resource_id >> (8u * i)) & 0xFFu);
    }
    for (i = 0u; i < LV_PY_GEN_BYTES; ++i) {
        buf[LV_PY_EPOCH_BYTES + LV_PY_RID_BYTES + i] = (unsigned char)((h->gen >> (8u * i)) & 0xFFu);
    }
    for (i = 0u; i < LV_PY_TYPE_BYTES; ++i) {
        buf[LV_PY_EPOCH_BYTES + LV_PY_RID_BYTES + LV_PY_GEN_BYTES + i] =
            (unsigned char)((h->type >> (8u * i)) & 0xFFu);
    }
}

/* 反序列化。buf 必须已由 PyLong_AsNativeBytes 校验「值可装进 24 字节且非负」。 */
static void lv_py_bytes_to_handle(const unsigned char buf[LV_PY_HANDLE_BYTES], lv_handle *h)
{
    unsigned i;
    h->pool_epoch = 0u;
    h->resource_id = 0u;
    h->gen = 0u;
    h->type = 0u;
    for (i = 0u; i < LV_PY_EPOCH_BYTES; ++i) {
        h->pool_epoch |= ((uint64_t)buf[i] << (8u * i));
    }
    for (i = 0u; i < LV_PY_RID_BYTES; ++i) {
        h->resource_id |= ((uint64_t)buf[LV_PY_EPOCH_BYTES + i] << (8u * i));
    }
    for (i = 0u; i < LV_PY_GEN_BYTES; ++i) {
        h->gen |= ((uint32_t)buf[LV_PY_EPOCH_BYTES + LV_PY_RID_BYTES + i] << (8u * i));
    }
    for (i = 0u; i < LV_PY_TYPE_BYTES; ++i) {
        h->type |= ((uint32_t)buf[LV_PY_EPOCH_BYTES + LV_PY_RID_BYTES + LV_PY_GEN_BYTES + i]
                    << (8u * i));
    }
}

/* 句柄 -> PyLong（持 GIL）。失败返回 NULL（异常已设，调用方负责清）。 */
static PyObject *lv_py_long_from_handle(const lv_handle *h)
{
    unsigned char buf[LV_PY_HANDLE_BYTES];
    lv_py_handle_to_bytes(h, buf);
    return PyLong_FromUnsignedNativeBytes(buf, LV_PY_HANDLE_BYTES, Py_ASNATIVEBYTES_LITTLE_ENDIAN);
}

/* PyLong -> 句柄（持 GIL）。只接受「规范编码」：非负且需要 <= 24 字节。
 * 超过 24 字节的整数不是任何 lv_handle 的编码（保守拒绝，不做截断）。 */
static lv_err lv_py_long_to_handle(PyObject *value, lv_handle *h)
{
    unsigned char buf[LV_PY_HANDLE_BYTES];
    Py_ssize_t need;

    if (value == NULL || !PyLong_Check(value)) {
        return E_TYPE_MISMATCH;
    }
    memset(buf, 0, sizeof buf);
    need = PyLong_AsNativeBytes(value, buf, (Py_ssize_t)LV_PY_HANDLE_BYTES,
                                Py_ASNATIVEBYTES_LITTLE_ENDIAN | Py_ASNATIVEBYTES_UNSIGNED_BUFFER |
                                    Py_ASNATIVEBYTES_REJECT_NEGATIVE);
    if (need < 0) {
        PyErr_Clear();
        return E_TYPE_MISMATCH;
    }
    if (need > (Py_ssize_t)LV_PY_HANDLE_BYTES) {
        PyErr_Clear();
        return E_TYPE_MISMATCH; /* 非规范：装不进 24 字节 */
    }
    lv_py_bytes_to_handle(buf, h);
    return LV_OK;
}

/* 句柄语法检查：与 bridge.c 的第一级检查同口径（NULL / rid==0 / gen==0）。
 * 语义有效性（存在 + epoch + gen 匹配）需要句柄表，本层没有 —— 不做假校验。 */
static bool lv_py_handle_syntactically_ok(const lv_handle *h)
{
    if (h == NULL) {
        return false;
    }
    if (h->resource_id == 0u || h->gen == 0u) {
        return false;
    }
    return true;
}

/* ============================ 3. 异常文本（诊断面） ============================ */

/* 把当前 Python 异常转成 C 文本（持 GIL）。只用于诊断/测试，不改变协议语义。 */
static void lv_py_store_exception(char *buf, size_t len)
{
    PyObject *type = NULL;
    PyObject *value = NULL;
    PyObject *tb = NULL;
    PyObject *str = NULL;
    const char *utf8 = NULL;

    if (buf == NULL || len == 0u) {
        PyErr_Clear();
        return;
    }
    buf[0] = '\0';
    PyErr_Fetch(&type, &value, &tb);
    if (type == NULL && value == NULL) {
        Py_XDECREF(tb);
        return;
    }
    PyErr_NormalizeException(&type, &value, &tb);
    str = PyObject_Str((value != NULL) ? value : type);
    if (str != NULL) {
        utf8 = PyUnicode_AsUTF8(str);
        if (utf8 != NULL) {
            (void)snprintf(buf, len, "%s", utf8);
        }
        Py_DECREF(str);
    }
    Py_XDECREF(type);
    Py_XDECREF(value);
    Py_XDECREF(tb);
    if (PyErr_Occurred()) {
        PyErr_Clear();
    }
}

/* ============================ 4. 语言侧引用计数（调用方必须持 GIL） ============================
 *
 * 这张表是「语言侧看到的引用」：ops.retain -> +1；ops.release -> -1，到零删表项
 * = 语言侧释放。桥协议层的按 (lang,handle) 记账在 bridge.c，两者独立：
 * 桥层记「搬运了几次」，本表记「语言侧还持有几份」——真桥因此能拒绝
 * 「桥层账已平但语言侧还有引用」的 detach（G72 的补强）。
 */

/* 归零释放事件：累计计数 + 有界采样（观测面）。分配失败只影响诊断，不影响协议。 */
static void lv_py_record_release(lv_py_runtime *rt, PyObject *key)
{
    rt->release_total += 1u;
    if (rt->released != NULL && PyList_GET_SIZE(rt->released) < (Py_ssize_t)LV_PY_RELEASED_SAMPLE_MAX) {
        if (PyList_Append(rt->released, key) != 0) {
            PyErr_Clear(); /* 观测面失败不得改变协议结果 */
        }
    }
}

/* +1。返回失败时表必须逐项不变（B8v U-4：先校验后修改）。 */
static lv_err lv_py_refs_retain(lv_py_runtime *rt, PyObject *key)
{
    PyObject *cur;
    PyObject *next;
    unsigned long count;

    cur = PyDict_GetItemWithError(rt->refs, key); /* borrowed */
    if (cur == NULL) {
        if (PyErr_Occurred()) {
            PyErr_Clear();
            return E_INTERNAL;
        }
        next = PyLong_FromUnsignedLong(1u);
        if (next == NULL) {
            PyErr_Clear();
            return E_ARENA_FULL;
        }
        if (atomic_load_explicit(&g_py_inject, memory_order_relaxed) == LV_PY_INJ_RETAIN_FAIL) {
            Py_DECREF(next);
            return E_INTERNAL; /* 注入：校验已过、写尚未发生 -> 零效果 */
        }
        if (PyDict_SetItem(rt->refs, key, next) != 0) {
            Py_DECREF(next);
            PyErr_Clear();
            return E_ARENA_FULL; /* SetItem 失败不改字典（CPython 保证原子性） */
        }
        Py_DECREF(next);
        return LV_OK;
    }

    count = PyLong_AsUnsignedLong(cur);
    if (PyErr_Occurred()) {
        PyErr_Clear();
        return E_INTERNAL;
    }
    if (count >= (unsigned long)LV_PY_REF_MAX) {
        return E_ARENA_FULL; /* 饱和显式拒绝，不回绕（D-021 同族） */
    }
    next = PyLong_FromUnsignedLong(count + 1u);
    if (next == NULL) {
        PyErr_Clear();
        return E_ARENA_FULL;
    }
    if (atomic_load_explicit(&g_py_inject, memory_order_relaxed) == LV_PY_INJ_RETAIN_FAIL) {
        Py_DECREF(next);
        return E_INTERNAL;
    }
    if (PyDict_SetItem(rt->refs, key, next) != 0) {
        Py_DECREF(next);
        PyErr_Clear();
        return E_ARENA_FULL; /* 替换失败：旧值仍在，计数不变 */
    }
    Py_DECREF(next);
    return LV_OK;
}

/* -1；到零删表项并记一次释放事件。失败零效果。 */
static lv_err lv_py_refs_release(lv_py_runtime *rt, PyObject *key)
{
    PyObject *cur;
    PyObject *next;
    unsigned long count;

    cur = PyDict_GetItemWithError(rt->refs, key); /* borrowed */
    if (cur == NULL) {
        if (PyErr_Occurred()) {
            PyErr_Clear();
            return E_INTERNAL;
        }
        return E_STALE_HANDLE; /* 语言侧没有这个句柄的任何引用：无可归还 */
    }
    count = PyLong_AsUnsignedLong(cur);
    if (PyErr_Occurred()) {
        PyErr_Clear();
        return E_INTERNAL;
    }
    if (count == 0u) {
        return E_STALE_HANDLE;
    }
    if (count == 1u) {
        if (atomic_load_explicit(&g_py_inject, memory_order_relaxed) == LV_PY_INJ_RELEASE_FAIL) {
            return E_INTERNAL; /* 注入：校验已过、删除尚未发生 -> 零效果 */
        }
        if (PyDict_DelItem(rt->refs, key) != 0) {
            PyErr_Clear();
            return E_INTERNAL; /* 持 GIL 下不存在「键消失」的合法竞争，失败即内部错 */
        }
        lv_py_record_release(rt, key);
        return LV_OK;
    }
    next = PyLong_FromUnsignedLong(count - 1u);
    if (next == NULL) {
        PyErr_Clear();
        return E_ARENA_FULL;
    }
    if (atomic_load_explicit(&g_py_inject, memory_order_relaxed) == LV_PY_INJ_RELEASE_FAIL) {
        Py_DECREF(next);
        return E_INTERNAL;
    }
    if (PyDict_SetItem(rt->refs, key, next) != 0) {
        Py_DECREF(next);
        PyErr_Clear();
        return E_ARENA_FULL;
    }
    Py_DECREF(next);
    return LV_OK;
}

/* ============================ 5. Python 侧 Handle 对象 ============================ */

static PyObject *lv_py_handle_fields(PyObject *self_obj, PyObject *unused);
static PyObject *lv_py_handle_count(PyObject *self_obj, PyObject *unused);
static PyObject *lv_py_handle_new(PyTypeObject *type, PyObject *args, PyObject *kwds);
static void lv_py_handle_dealloc(PyObject *self_obj);

static PyMethodDef lv_py_handle_methods[] = {
    { "fields", lv_py_handle_fields, METH_NOARGS,
      "Return the canonical (pool_epoch, resource_id, gen, type) tuple." },
    { "count", lv_py_handle_count, METH_NOARGS,
      "Return the current language-side reference count (0 when released)." },
    { NULL, NULL, 0, NULL }
};

static PyType_Slot lv_py_handle_slots[] = {
    { Py_tp_new, (void *)lv_py_handle_new },
    { Py_tp_dealloc, (void *)lv_py_handle_dealloc },
    { Py_tp_methods, (void *)lv_py_handle_methods },
    { Py_tp_doc, (void *)"Python-side carrier of one lv-MPS lv_handle (opaque 24-byte value)." },
    { 0, NULL }
};

static PyType_Spec lv_py_handle_spec = {
    "lv_mps.Handle",
    (int)sizeof(lv_py_handle),
    0,
    Py_TPFLAGS_DEFAULT,
    lv_py_handle_slots
};

/* 从原子全局读运行时（不抢生命周期锁；调用方必须持 GIL）。 */
static lv_py_runtime *lv_py_get_runtime(void)
{
    return atomic_load_explicit(&g_py, memory_order_acquire);
}

/* 析构路径的 release：detach 已把 g_py 置 NULL 后此处自动变成 no-op，
 * 因此解释器 finalize 期间的 Python 析构不会碰已释放的运行时。 */
static void lv_py_release_from_dealloc(PyObject *key)
{
    lv_py_runtime *rt = lv_py_get_runtime();

    if (rt == NULL) {
        return;
    }
    (void)lv_py_refs_release(rt, key);
    if (PyErr_Occurred()) {
        PyErr_Clear();
    }
}

/* 用类型分配器创建 Handle 包装；成功时接管 key 的引用（steal）。 */
static PyObject *lv_py_handle_wrap(lv_py_runtime *rt, PyObject *key, int owns)
{
    PyTypeObject *tp = (PyTypeObject *)rt->handle_type;
    lv_py_handle *self;

    if (tp == NULL) {
        return NULL;
    }
    self = (lv_py_handle *)tp->tp_alloc(tp, 0);
    if (self == NULL) {
        return NULL;
    }
    self->value = key; /* steal */
    self->owns = owns;
    return (PyObject *)self;
}

/* Python 侧不得直接实例化 Handle：非 lv_handle 结构从类型层就进不来
 * （只有 C 侧 lv_py_handle_wrap 能用 tp_alloc 造出实例）。 */
static PyObject *lv_py_handle_new(PyTypeObject *type, PyObject *args, PyObject *kwds)
{
    (void)type;
    (void)args;
    (void)kwds;
    PyErr_SetString(PyExc_TypeError, "cannot create 'lv_mps.Handle' instances directly");
    return NULL;
}

static void lv_py_handle_dealloc(PyObject *self_obj)
{
    lv_py_handle *self = (lv_py_handle *)self_obj;
    PyTypeObject *tp = Py_TYPE(self_obj);

    if (self->owns && self->value != NULL) {
        self->owns = 0;
        lv_py_release_from_dealloc(self->value); /* Python 侧 del 的协议效果 */
    }
    Py_CLEAR(self->value);
    tp->tp_free(self_obj);
    Py_DECREF(tp); /* heap type：实例持有类型引用，析构时归还（PEP 384 惯例） */
}

static PyObject *lv_py_handle_fields(PyObject *self_obj, PyObject *unused)
{
    lv_py_handle *self = (lv_py_handle *)self_obj;
    lv_handle h;

    (void)unused;
    if (self->value == NULL) {
        PyErr_SetString(PyExc_ValueError, "Handle carries no value");
        return NULL;
    }
    if (lv_py_long_to_handle(self->value, &h) != LV_OK) {
        PyErr_SetString(PyExc_ValueError, "Handle value is not a canonical 24-byte lv_handle");
        return NULL;
    }
    return Py_BuildValue("(KKII)", (unsigned long long)h.pool_epoch,
                         (unsigned long long)h.resource_id, (unsigned int)h.gen,
                         (unsigned int)h.type);
}

static PyObject *lv_py_handle_count(PyObject *self_obj, PyObject *unused)
{
    lv_py_handle *self = (lv_py_handle *)self_obj;
    lv_py_runtime *rt = lv_py_get_runtime();
    PyObject *cur;
    unsigned long count = 0u;

    (void)unused;
    if (rt != NULL && self->value != NULL) {
        cur = PyDict_GetItemWithError(rt->refs, self->value);
        if (cur != NULL) {
            count = PyLong_AsUnsignedLong(cur);
            if (PyErr_Occurred()) {
                PyErr_Clear();
                count = 0u;
            }
        } else if (PyErr_Occurred()) {
            PyErr_Clear();
        }
    }
    return PyLong_FromUnsignedLong(count);
}

/* ============================ 6. Python 侧模块 lv_mps（eval 命名空间里可见） ============================ */

/* 把 4 个整数解析成 lv_handle。所有 Python 入口共用，保证「只有 lv_handle 值能进入语言侧逻辑」。 */
static int lv_py_parse_handle_tuple(PyObject *args, lv_handle *out)
{
    unsigned long long epoch = 0u;
    unsigned long long rid = 0u;
    unsigned int gen = 0u;
    unsigned int type = 0u;

    if (!PyArg_ParseTuple(args, "KKII", &epoch, &rid, &gen, &type)) {
        return 0;
    }
    out->pool_epoch = (uint64_t)epoch;
    out->resource_id = (uint64_t)rid;
    out->gen = (uint32_t)gen;
    out->type = (uint32_t)type;
    return 1;
}

/* lv_mps.bind(pool_epoch, resource_id, gen, type) -> Handle
 * Python 侧取得一份引用的正规入口；del 该对象即归还（触发 release）。 */
static PyObject *lv_py_module_bind(PyObject *module, PyObject *args)
{
    lv_py_runtime *rt;
    lv_handle h;
    PyObject *key;
    PyObject *obj;
    lv_err rc;

    (void)module;
    if (!lv_py_parse_handle_tuple(args, &h)) {
        return NULL;
    }
    if (!lv_py_handle_syntactically_ok(&h)) {
        PyErr_SetString(PyExc_ValueError, "invalid lv_handle: resource_id and gen must be non-zero");
        return NULL;
    }
    rt = lv_py_get_runtime();
    if (rt == NULL) {
        PyErr_SetString(PyExc_RuntimeError, "lv-MPS Python bridge is not attached");
        return NULL;
    }
    key = lv_py_long_from_handle(&h);
    if (key == NULL) {
        return NULL;
    }
    rc = lv_py_refs_retain(rt, key);
    if (rc != LV_OK) {
        Py_DECREF(key);
        PyErr_SetString((rc == E_ARENA_FULL) ? PyExc_MemoryError : PyExc_RuntimeError,
                        "language-side retain failed");
        return NULL;
    }
    obj = lv_py_handle_wrap(rt, key, 1); /* steals key on success */
    if (obj == NULL) {
        (void)lv_py_refs_release(rt, key); /* 回滚：包装失败不得留下一份账 */
        Py_DECREF(key);
        return NULL;
    }
    return obj;
}

/* lv_mps.refcount(epoch, rid, gen, type) -> int（语言侧当前计数，0 = 无引用）。 */
static PyObject *lv_py_module_refcount(PyObject *module, PyObject *args)
{
    lv_py_runtime *rt;
    lv_handle h;
    PyObject *key;
    PyObject *cur;
    unsigned long count = 0u;

    (void)module;
    if (!lv_py_parse_handle_tuple(args, &h)) {
        return NULL;
    }
    rt = lv_py_get_runtime();
    if (rt == NULL) {
        PyErr_SetString(PyExc_RuntimeError, "lv-MPS Python bridge is not attached");
        return NULL;
    }
    key = lv_py_long_from_handle(&h);
    if (key == NULL) {
        return NULL;
    }
    cur = PyDict_GetItemWithError(rt->refs, key);
    if (cur != NULL) {
        count = PyLong_AsUnsignedLong(cur);
        if (PyErr_Occurred()) {
            PyErr_Clear();
            count = 0u;
        }
    } else if (PyErr_Occurred()) {
        PyErr_Clear();
    }
    Py_DECREF(key);
    return PyLong_FromUnsignedLong(count);
}

/* lv_mps.released() -> int：累计「归零释放」次数（真桥独有观测面）。 */
static PyObject *lv_py_module_released(PyObject *module, PyObject *unused)
{
    lv_py_runtime *rt = lv_py_get_runtime();

    (void)module;
    (void)unused;
    if (rt == NULL) {
        return PyLong_FromUnsignedLongLong(0u);
    }
    return PyLong_FromUnsignedLongLong((unsigned long long)rt->release_total);
}

/* lv_mps.gil_held() -> int：调用点上当前线程是否持有 GIL（GIL 纪律的自检探针）。 */
static PyObject *lv_py_module_gil_held(PyObject *module, PyObject *unused)
{
    (void)module;
    (void)unused;
    return PyLong_FromLong((long)PyGILState_Check());
}

/* lv_mps.version() -> str：真实解释器版本（真桥的事实来源，防「假装已初始化」）。 */
static PyObject *lv_py_module_version(PyObject *module, PyObject *unused)
{
    (void)module;
    (void)unused;
    return PyUnicode_FromString(Py_GetVersion());
}

static PyMethodDef lv_py_module_methods[] = {
    { "bind", lv_py_module_bind, METH_VARARGS,
      "bind(pool_epoch, resource_id, gen, type) -> Handle; the Handle owns one reference." },
    { "refcount", lv_py_module_refcount, METH_VARARGS,
      "refcount(pool_epoch, resource_id, gen, type) -> language-side reference count." },
    { "released", lv_py_module_released, METH_NOARGS,
      "released() -> total number of release-to-zero events." },
    { "gil_held", lv_py_module_gil_held, METH_NOARGS,
      "gil_held() -> 1 iff the calling thread holds the GIL." },
    { "version", lv_py_module_version, METH_NOARGS,
      "version() -> embedded CPython version string." },
    { NULL, NULL, 0, NULL }
};

/* 在 GIL 下创建模块对象；失败返回 NULL（异常已设）。 */
static PyObject *lv_py_module_new(lv_py_runtime *rt)
{
    PyObject *module;
    PyObject *type;

    module = PyModule_New("lv_mps");
    if (module == NULL) {
        return NULL;
    }
    if (PyModule_AddFunctions(module, lv_py_module_methods) != 0) {
        Py_DECREF(module);
        return NULL;
    }
    type = PyType_FromSpec(&lv_py_handle_spec);
    if (type == NULL) {
        Py_DECREF(module);
        return NULL;
    }
    rt->handle_type = type; /* 运行时持有一份引用 */
    if (PyModule_AddObjectRef(module, "Handle", type) != 0) {
        Py_DECREF(module);
        return NULL;
    }
    return module;
}

/* ============================ 7. 运行时建立 / 清理（GIL 由调用方持有） ============================ */

static void lv_py_runtime_free_objects(lv_py_runtime *rt)
{
    Py_CLEAR(rt->globals);
    Py_CLEAR(rt->module);
    Py_CLEAR(rt->handle_type);
    Py_CLEAR(rt->refs);
    Py_CLEAR(rt->released);
}

/* 建内部状态 + 自检。进入时主线程持有 GIL 且 main tstate 处于当前（Py_Initialize 之后）。
 * 返回 LV_OK 时所有对象就绪；失败时调用方负责 Py_FinalizeEx（本函数只清对象）。 */
static lv_err lv_py_runtime_init(lv_py_runtime *rt)
{
    PyObject *module;
    PyObject *smoke;
    PyObject *name;
    lv_err rc = E_ARENA_FULL;

    rt->globals = PyDict_New();
    rt->refs = PyDict_New();
    rt->released = PyList_New(0);
    if (rt->globals == NULL || rt->refs == NULL || rt->released == NULL) {
        goto fail;
    }
    if (PyDict_SetItemString(rt->globals, "__builtins__", PyEval_GetBuiltins()) != 0) {
        goto fail;
    }
    name = PyUnicode_FromString("lv_mps_bridge");
    if (name == NULL) {
        goto fail;
    }
    if (PyDict_SetItemString(rt->globals, "__name__", name) != 0) {
        Py_DECREF(name);
        goto fail;
    }
    Py_DECREF(name);

    module = lv_py_module_new(rt);
    if (module == NULL) {
        goto fail;
    }
    rt->module = module;
    if (PyDict_SetItemString(rt->globals, "lv_mps", module) != 0) {
        goto fail;
    }

    /* 自检：真解释器必须能执行一条最小算术表达式。失败 = attach 失败，
     * 不让「已初始化」这个布尔值替解释器可用性背书。 */
    smoke = PyRun_String("1+1", Py_eval_input, rt->globals, rt->globals);
    if (smoke == NULL) {
        rc = E_INTERNAL;
        goto fail;
    }
    if (!PyLong_Check(smoke) || PyLong_AsLong(smoke) != 2) {
        Py_DECREF(smoke);
        rc = E_INTERNAL;
        goto fail;
    }
    Py_DECREF(smoke);
    return LV_OK;

fail:
    lv_py_runtime_free_objects(rt);
    if (PyErr_Occurred()) {
        PyErr_Clear();
    }
    return rc;
}

/* attach 失败 / detach 前段：解释器已初始化且主线程持有 GIL，直接 finalize。 */
static void lv_py_runtime_teardown(lv_py_runtime *rt)
{
    lv_py_runtime_free_objects(rt);
    if (PyErr_Occurred()) {
        PyErr_Clear();
    }
    (void)Py_FinalizeEx();
}

/* ============================ 8. GIL / 生命周期门 ============================ */

/* 每个 ops / 诊断入口的统一入口：先过生命周期门（g_py_mu，短持），
 * 再取 GIL。失败返回 E_NOT_READY 且不碰任何 Python 对象。 */
static lv_err lv_py_enter(lv_py_runtime **out_rt, PyGILState_STATE *out_state)
{
    lv_py_runtime *rt;

    pthread_mutex_lock(&g_py_mu);
    rt = atomic_load_explicit(&g_py, memory_order_acquire);
    if (rt != NULL) {
        g_py_active += 1u;
    }
    pthread_mutex_unlock(&g_py_mu);
    if (rt == NULL) {
        return E_NOT_READY;
    }
    *out_state = PyGILState_Ensure();
    *out_rt = rt;
    return LV_OK;
}

static void lv_py_leave(PyGILState_STATE state)
{
    PyGILState_Release(state);
    pthread_mutex_lock(&g_py_mu);
    if (g_py_active > 0u) {
        g_py_active -= 1u;
    }
    pthread_mutex_unlock(&g_py_mu);
}

/* ============================ 9. lv_bridge_ops：attach / detach ============================ */

/* attach：Py_Initialize -> 建语言侧状态（持 GIL）-> PyEval_SaveThread 交还 GIL -> 产 rt。
 * 显式报错而非幂等：已 attached 或进程里已有非本桥解释器 -> E_NOT_READY。[L-1] */
static lv_err lv_py_ops_attach(void **out_rt)
{
    lv_py_runtime *rt;
    lv_err rc;

    if (out_rt == NULL) {
        return E_INTERNAL;
    }
    *out_rt = NULL;

    pthread_mutex_lock(&g_py_mu);
    if (atomic_load_explicit(&g_py, memory_order_acquire) != NULL) {
        pthread_mutex_unlock(&g_py_mu);
        return E_NOT_READY; /* 本桥已 attached（不静默建第二个解释器） */
    }
    if (Py_IsInitialized()) {
        pthread_mutex_unlock(&g_py_mu);
        return E_NOT_READY; /* 进程里已有解释器但不是本桥建的：不接管别人的运行时 */
    }

    Py_Initialize();
    if (!Py_IsInitialized()) {
        pthread_mutex_unlock(&g_py_mu);
        return E_INTERNAL;
    }

    /* Py_Initialize 之后主线程持有 GIL 且 main tstate 当前：可直接构造对象。 */
    rt = (lv_py_runtime *)PyMem_RawCalloc(1u, sizeof *rt);
    if (rt == NULL) {
        (void)Py_FinalizeEx();
        pthread_mutex_unlock(&g_py_mu);
        return E_ARENA_FULL;
    }
    rc = lv_py_runtime_init(rt);
    if (rc != LV_OK) {
        PyMem_RawFree(rt);
        (void)Py_FinalizeEx();
        pthread_mutex_unlock(&g_py_mu);
        return rc;
    }
    rt->owner = pthread_self();
    rt->main_tstate = PyEval_SaveThread(); /* 交还 GIL：attach 返回后语言侧不再持 GIL [L-3] */
    if (rt->main_tstate == NULL) {
        lv_py_runtime_teardown(rt);
        PyMem_RawFree(rt);
        pthread_mutex_unlock(&g_py_mu);
        return E_INTERNAL;
    }
    atomic_store_explicit(&g_py, rt, memory_order_release);
    pthread_mutex_unlock(&g_py_mu);
    *out_rt = (void *)rt;
    return LV_OK;
}

/* detach：必须是 attach 的逆。
 * 门序（顺序即契约）：
 *   1) NULL/不匹配 -> E_STALE_HANDLE；未 attached -> E_NOT_READY；
 *   2) 有并发调用在途（g_py_active != 0）-> E_NOT_READY（不 finalize 正在被用的解释器）；
 *   3) 非 attach 线程 -> E_OWNER_MISMATCH（PyThreadState 归属，不能替别人收尾）；
 *   4) 语言侧引用计数表非空 -> E_NOT_READY（不静默丢弃；保持 attached 可修复后重试）；
 *   5) 清 Python 对象 -> PyMem_RawFree(rt) -> Py_FinalizeEx -> g_py 保持 NULL。
 * 失败路径都不改状态（除 2/3/4 的短暂探查），因此可重试。 */
static lv_err lv_py_ops_detach(void *rt_arg)
{
    lv_py_runtime *rt;
    int finalize_rc;

    if (rt_arg == NULL) {
        return E_STALE_HANDLE;
    }
    pthread_mutex_lock(&g_py_mu);
    rt = atomic_load_explicit(&g_py, memory_order_acquire);
    if (rt == NULL) {
        pthread_mutex_unlock(&g_py_mu);
        return E_NOT_READY; /* 没有 attach 就没有逆可做 */
    }
    if (rt != (lv_py_runtime *)rt_arg) {
        pthread_mutex_unlock(&g_py_mu);
        return E_STALE_HANDLE; /* 不是本桥交出的 rt */
    }
    if (g_py_active != 0u) {
        pthread_mutex_unlock(&g_py_mu);
        return E_NOT_READY; /* 有调用在途：现在 finalize 是踩在别人身上 */
    }
    if (!pthread_equal(rt->owner, pthread_self())) {
        pthread_mutex_unlock(&g_py_mu);
        return E_OWNER_MISMATCH; /* PyEval_RestoreThread 必须回 attach 线程 */
    }
    if (rt->main_tstate == NULL) {
        pthread_mutex_unlock(&g_py_mu);
        return E_NOT_READY; /* 半状态：不应到达（防御） */
    }

    /* 先摘掉全局指针：Python 析构路径（lv_py_release_from_dealloc）立即变成 no-op，
     * 不会在 finalize 期间再摸这个运行时。 */
    atomic_store_explicit(&g_py, NULL, memory_order_release);
    PyEval_RestoreThread(rt->main_tstate);
    rt->main_tstate = NULL;

    if (PyDict_Size(rt->refs) != 0) {
        /* 语言侧仍有引用：恢复可重试状态，不静默丢弃（G72 的补强）。 */
        rt->main_tstate = PyEval_SaveThread();
        atomic_store_explicit(&g_py, rt, memory_order_release);
        pthread_mutex_unlock(&g_py_mu);
        return E_NOT_READY;
    }

    lv_py_runtime_free_objects(rt);
    if (PyErr_Occurred()) {
        PyErr_Clear();
    }
    /* 先归还语言侧状态再 finalize：finalize 的析构路径已通过 g_py==NULL 与本运行时解耦。 */
    PyMem_RawFree(rt);
    finalize_rc = Py_FinalizeEx(); /* 完成后 Py_IsInitialized() == 0 */
    pthread_mutex_unlock(&g_py_mu);

    /* Py_FinalizeEx 返回 -1 表示「收尾时有错误，但解释器已终结」。此时状态确实已 detached，
     * 但按诚实口径返回 E_INTERNAL（不把收尾错误报成成功）；桥层将保留 attached 记账，
     * 下一次 detach 会得到 E_NOT_READY —— 该残余登记在报告「降级说明」里。 */
    return (finalize_rc < 0) ? E_INTERNAL : LV_OK;
}

/* ============================ 10. lv_bridge_ops：retain / release / refcount ============================ */

/* +1（语言侧引用）。零效果：语法无效/未 attach/分配失败时表不变。 */
static lv_err lv_py_ops_retain(const lv_handle *h)
{
    lv_py_runtime *rt;
    PyGILState_STATE state;
    PyObject *key;
    lv_err rc;

    if (!lv_py_handle_syntactically_ok(h)) {
        return E_STALE_HANDLE;
    }
    rc = lv_py_enter(&rt, &state);
    if (rc != LV_OK) {
        return rc;
    }
    key = lv_py_long_from_handle(h);
    if (key == NULL) {
        PyErr_Clear();
        lv_py_leave(state);
        return E_ARENA_FULL;
    }
    rc = lv_py_refs_retain(rt, key);
    Py_DECREF(key);
    lv_py_leave(state);
    return rc;
}

/* -1（语言侧引用），到零删表项 = 语言侧释放。零效果：表外句柄/分配失败时表不变。 */
static lv_err lv_py_ops_release(const lv_handle *h)
{
    lv_py_runtime *rt;
    PyGILState_STATE state;
    PyObject *key;
    lv_err rc;

    if (!lv_py_handle_syntactically_ok(h)) {
        return E_STALE_HANDLE;
    }
    rc = lv_py_enter(&rt, &state);
    if (rc != LV_OK) {
        return rc;
    }
    key = lv_py_long_from_handle(h);
    if (key == NULL) {
        PyErr_Clear();
        lv_py_leave(state);
        return E_ARENA_FULL;
    }
    rc = lv_py_refs_release(rt, key);
    Py_DECREF(key);
    lv_py_leave(state);
    return rc;
}

/* 观测当前语言侧计数。无错误通道（bridge.h 签名）：任何失败按 0 报告，语义 =「观测不到」。 */
static uint32_t lv_py_ops_refcount(const lv_handle *h)
{
    lv_py_runtime *rt;
    PyGILState_STATE state;
    PyObject *key;
    PyObject *cur;
    unsigned long count = 0u;
    lv_err rc;

    if (!lv_py_handle_syntactically_ok(h)) {
        return 0u;
    }
    rc = lv_py_enter(&rt, &state);
    if (rc != LV_OK) {
        return 0u;
    }
    key = lv_py_long_from_handle(h);
    if (key == NULL) {
        PyErr_Clear();
        lv_py_leave(state);
        return 0u;
    }
    cur = PyDict_GetItemWithError(rt->refs, key);
    if (cur != NULL) {
        count = PyLong_AsUnsignedLong(cur);
        if (PyErr_Occurred()) {
            PyErr_Clear();
            count = 0u;
        }
    } else if (PyErr_Occurred()) {
        PyErr_Clear();
    }
    Py_DECREF(key);
    lv_py_leave(state);
    if (count > (unsigned long)LV_PY_REF_MAX) {
        return LV_PY_REF_MAX; /* 饱和口径：观测值不回绕 */
    }
    return (uint32_t)count;
}

/* ============================ 11. ops 表（唯一生产符号） ============================ */

static const lv_bridge_ops lv_py_ops = {
    "python",
    lv_py_ops_attach,
    lv_py_ops_detach,
    lv_py_ops_retain,
    lv_py_ops_release,
    lv_py_ops_refcount
};

const lv_bridge_ops *lv_bridge_python_ops(void)
{
    return &lv_py_ops;
}

/* ============================ 12. 诊断 / 测试入口（非 ABI，见 python_internal.h） ============================ */

lv_err lv_pybridge__exec(const char *code, char *errbuf, size_t errlen)
{
    lv_py_runtime *rt;
    PyGILState_STATE state;
    PyObject *result;
    lv_err rc;

    if (errbuf != NULL && errlen != 0u) {
        errbuf[0] = '\0';
    }
    if (code == NULL) {
        return E_INTERNAL;
    }
    rc = lv_py_enter(&rt, &state);
    if (rc != LV_OK) {
        return rc;
    }
    result = PyRun_String(code, Py_file_input, rt->globals, rt->globals);
    if (result == NULL) {
        lv_py_store_exception(errbuf, errlen);
        rc = E_INTERNAL;
    } else {
        Py_DECREF(result);
    }
    lv_py_leave(state);
    return rc;
}

lv_err lv_pybridge__eval_int(const char *expr, long long *out)
{
    lv_py_runtime *rt;
    PyGILState_STATE state;
    PyObject *result;
    long long value;
    lv_err rc;

    if (expr == NULL || out == NULL) {
        return E_INTERNAL;
    }
    rc = lv_py_enter(&rt, &state);
    if (rc != LV_OK) {
        return rc;
    }
    result = PyRun_String(expr, Py_eval_input, rt->globals, rt->globals);
    if (result == NULL) {
        PyErr_Clear();
        lv_py_leave(state);
        return E_INTERNAL;
    }
    if (!PyLong_Check(result)) {
        Py_DECREF(result);
        lv_py_leave(state);
        return E_TYPE_MISMATCH; /* 表达式结果不是整数：调用方期望错误 */
    }
    value = PyLong_AsLongLong(result);
    Py_DECREF(result);
    if (PyErr_Occurred()) {
        PyErr_Clear();
        lv_py_leave(state);
        return E_TYPE_MISMATCH; /* 超出 long long */
    }
    lv_py_leave(state);
    *out = value;
    return LV_OK;
}

lv_err lv_pybridge__eval_handle(const lv_handle *h, const char *expr, char *out, size_t outlen)
{
    lv_py_runtime *rt;
    PyGILState_STATE state;
    PyObject *key;
    PyObject *view;
    PyObject *result;
    PyObject *str;
    const char *utf8;
    lv_err rc;

    if (out != NULL && outlen != 0u) {
        out[0] = '\0';
    }
    if (!lv_py_handle_syntactically_ok(h) || expr == NULL || out == NULL || outlen == 0u) {
        return E_INTERNAL;
    }
    rc = lv_py_enter(&rt, &state);
    if (rc != LV_OK) {
        return rc;
    }
    key = lv_py_long_from_handle(h);
    if (key == NULL) {
        PyErr_Clear();
        lv_py_leave(state);
        return E_ARENA_FULL;
    }
    view = lv_py_handle_wrap(rt, key, 0); /* 视图：不改变语言侧计数 */
    if (view == NULL) {
        Py_DECREF(key);
        PyErr_Clear();
        lv_py_leave(state);
        return E_ARENA_FULL;
    }
    if (PyDict_SetItemString(rt->globals, "handle", view) != 0) {
        Py_DECREF(view);
        PyErr_Clear();
        lv_py_leave(state);
        return E_INTERNAL;
    }
    Py_DECREF(view); /* 命名空间持有引用 */

    result = PyRun_String(expr, Py_eval_input, rt->globals, rt->globals);
    if (result == NULL) {
        PyErr_Clear();
        lv_py_leave(state);
        return E_INTERNAL;
    }
    str = PyObject_Str(result);
    Py_DECREF(result);
    if (str == NULL) {
        PyErr_Clear();
        lv_py_leave(state);
        return E_INTERNAL;
    }
    utf8 = PyUnicode_AsUTF8(str);
    if (utf8 == NULL) {
        PyErr_Clear();
        Py_DECREF(str);
        lv_py_leave(state);
        return E_INTERNAL;
    }
    (void)snprintf(out, outlen, "%s", utf8);
    Py_DECREF(str);
    lv_py_leave(state);
    return LV_OK;
}

lv_err lv_pybridge__py_state(int *initialized, int *gil_held)
{
    int init;
    int gil = 0;

    if (initialized == NULL || gil_held == NULL) {
        return E_INTERNAL;
    }
    init = Py_IsInitialized();
    if (init) {
        gil = PyGILState_Check();
    }
    *initialized = init;
    *gil_held = gil;
    return LV_OK;
}

lv_err lv_pybridge__released_count(uint64_t *out)
{
    lv_py_runtime *rt;
    PyGILState_STATE state;
    lv_err rc;

    if (out == NULL) {
        return E_INTERNAL;
    }
    rc = lv_py_enter(&rt, &state);
    if (rc != LV_OK) {
        return rc;
    }
    *out = rt->release_total;
    lv_py_leave(state);
    return LV_OK;
}

lv_err lv_pybridge__live_refs(uint32_t *out)
{
    lv_py_runtime *rt;
    PyGILState_STATE state;
    lv_err rc;

    if (out == NULL) {
        return E_INTERNAL;
    }
    rc = lv_py_enter(&rt, &state);
    if (rc != LV_OK) {
        return rc;
    }
    *out = (uint32_t)PyDict_Size(rt->refs);
    lv_py_leave(state);
    return LV_OK;
}

lv_err lv_pybridge__version(char *out, size_t outlen)
{
    if (out == NULL || outlen == 0u) {
        return E_INTERNAL;
    }
    (void)snprintf(out, outlen, "%s", Py_GetVersion());
    return LV_OK;
}

lv_err lv_pybridge__inject(int which)
{
    if (which < LV_PY_INJ_NONE || which > LV_PY_INJ_RETAIN_FAIL) {
        return E_INTERNAL;
    }
    atomic_store_explicit(&g_py_inject, which, memory_order_relaxed);
    return LV_OK;
}

/* 违规探针：不持 GIL 调 PyObject 操作。它在 CPython 3.14（GIL 构建）里会直接
 * 崩溃（访问空线程状态），这正是「GIL 纪律不是约定而是硬约束」的证据；
 * 若某构建里它静默返回对象，则本函数返回 1，负例把它判为违规。 */
int lv_pybridge__probe_ungil_access(void)
{
    PyObject *dict;

    if (!Py_IsInitialized()) {
        return 0;
    }
    if (PyGILState_Check() != 0) {
        return 0; /* 前置不满足：当前线程持 GIL，没构造出「无 GIL」场景 */
    }
    dict = PyDict_New(); /* 违规调用：无 GIL 的 PyObject 操作 */
    if (dict == NULL) {
        return 0;
    }
    return 1; /* 静默成功 = GIL 纪律未被强制 */
}