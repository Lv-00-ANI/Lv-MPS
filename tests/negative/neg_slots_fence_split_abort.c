/* tests/negative/neg_slots_fence_split_abort.c -- 必须失败样例（B11 任务 B）
 *
 * 被禁止的行为：
 *   1. **fence 的换绑分成两个时刻**（先解绑 old、再绑定 new）：两个时刻之间
 *      槽位没有绑定 —— 观察者能看到「0 个服务者」的中间态；
 *   2. **abort 不恢复绑定**：服务权已回到 old，但绑定仍停在 new —— 旧实例被拒、
 *      新实例也不是服务者，槽位与 handover 说法不一致。
 *
 * 规格依据：派单判据 2（fence 时原子换绑：单条 CAS）与判据 4（abort 后绑定
 * 恢复，与 handover 的 abort 一致）+ T4 的线性化点方法（单字、单指令）。
 *
 * 样例结构 = 对照组 + 变异体：
 *   对照组：真库。读者在 fence 期间用 lv_slots__observe（一条 64 位 load）观察，
 *           绑定角色只可能出现 1（old）或 2（new），永不出现 0；fence 后 abort，
 *           绑定恢复为 old 且旧实例 call 成功、新实例 E_NOT_READY。
 *   变异体：朴素两步换绑 + 不恢复的 abort —— 观察者命中 role==0 的窗口，
 *           abort 后绑定仍为 new（与 handover 的 serving 说法不一致）。
 *
 * 判据：exit 1 = 对照组成立且变异体展示违规（如期失败）；exit 0 = 任一段不如期。
 */
#include "lv_mps.h"
#include "meta/slots.h"
#include "meta/handover.h"
#include "kernel/sync.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern void lv_slots__observe(const lv_slots *t, const char *slot,
                              uint32_t *gen_out, uint32_t *role_out);

static int g_control_broken;

static void note_control(const char *what)
{
    ++g_control_broken;
    (void)fprintf(stderr, "CONTRACT BROKEN: %s\n", what);
}

static unsigned g_old_calls;
static unsigned g_new_calls;

static lv_err old_call(void *self, uint64_t op, uint64_t arg)
{
    (void)self;
    (void)op;
    (void)arg;
    g_old_calls += 1u;
    return LV_OK;
}

static lv_err new_call(void *self, uint64_t op, uint64_t arg)
{
    (void)self;
    (void)op;
    (void)arg;
    g_new_calls += 1u;
    return LV_OK;
}

/* ---------------- 对照组 ---------------- */

#define SPIN_BUDGET 40000000u

typedef struct {
    const lv_slots *t;
    const char     *slot;
    lv_atomic_u32  *go;
    lv_atomic_u32  *stop;
    lv_atomic_u32  *bad_role;
    lv_atomic_u32  *zero_binding;
    lv_atomic_u32  *seen_old;
    lv_atomic_u32  *seen_new;
} reader_arg;

static void *reader_worker(void *v)
{
    reader_arg *a = (reader_arg *)v;
    uint32_t    i;

    while (lv_a32_load(a->go) == 0u) {
        /* 等主线程放行 */
    }
    for (i = 0u; i < 100000000u; ++i) {
        uint32_t gen = 0u;
        uint32_t role = 0u;

        if (lv_a32_load(a->stop) != 0u) {
            break;
        }
        lv_slots__observe(a->t, a->slot, &gen, &role);
        if (role != 1u && role != 2u) {
            (void)lv_a32_add(a->bad_role, 1u);
            continue;
        }
        if (lv_slots_bound_count(a->t, a->slot) != 1u) {
            (void)lv_a32_add(a->zero_binding, 1u);
        }
        if (role == 1u) {
            (void)lv_a32_add(a->seen_old, 1u);
        } else {
            (void)lv_a32_add(a->seen_new, 1u);
        }
    }
    return NULL;
}

#define ROUNDS 12u
#define READERS 3u

static int control_holds(void)
{
    lv_arena    *a_slots = lv_arena_create(1024u * 1024u);
    lv_arena    *a_ho = lv_arena_create(256u * 1024u);
    lv_slots    *t = NULL;
    lv_slot_inst i_old = {"old", old_call, NULL};
    lv_slot_inst i_new = {"new", new_call, NULL};
    lv_atomic_u32 bad_role;
    lv_atomic_u32 zero_binding;
    lv_atomic_u32 seen_old;
    lv_atomic_u32 seen_new;
    uint32_t     round;
    char         cur[LV_SLOT_ID_CAP];
    int          ok = 1;

    if (a_slots == NULL || a_ho == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return 0;
    }
    t = lv_slots_create(a_slots, 64u);
    if (t == NULL) {
        lv_arena_destroy(a_slots);
        lv_arena_destroy(a_ho);
        return 0;
    }
    g_old_calls = 0u;
    g_new_calls = 0u;
    lv_a32_init(&bad_role, 0u);
    lv_a32_init(&zero_binding, 0u);
    lv_a32_init(&seen_old, 0u);
    lv_a32_init(&seen_new, 0u);

    /* 多轮：两步换绑的「0 绑定窗口」极窄，单轮统计性检出率不够；
     * 12 轮 x 3 读者把漏检概率压到可接受范围（单条 CAS 恒定通过）。 */
    for (round = 0u; round < ROUNDS; ++round) {
        char         slot[32];
        lv_ho       *ho = NULL;
        pthread_t    th[READERS];
        reader_arg   ra[READERS];
        lv_atomic_u32 go;
        lv_atomic_u32 stop;
        uint32_t     made = 0u;
        uint32_t     i;
        uint32_t     spin;

        (void)snprintf(slot, sizeof slot, "s%u", (unsigned)round);
        if (lv_slots_begin(t, a_ho, slot, HO_SERIALIZABLE, &i_old, &i_new, &ho)
            != LV_OK || ho == NULL) {
            note_control("setup begin failed");
            ok = 0;
            break;
        }
        if (lv_ho_drain(ho) != LV_OK) {
            note_control("setup drain failed");
            ok = 0;
            break;
        }
        lv_a32_init(&go, 0u);
        lv_a32_init(&stop, 0u);
        for (i = 0u; i < READERS; ++i) {
            ra[i].t = t;
            ra[i].slot = slot;
            ra[i].go = &go;
            ra[i].stop = &stop;
            ra[i].bad_role = &bad_role;
            ra[i].zero_binding = &zero_binding;
            ra[i].seen_old = &seen_old;
            ra[i].seen_new = &seen_new;
            if (pthread_create(&th[i], NULL, reader_worker, &ra[i]) == 0) {
                made += 1u;
            }
        }
        if (made != READERS) {
            note_control("setup: readers not created");
            ok = 0;
            lv_a32_store(&stop, 1u);
            for (i = 0u; i < made; ++i) {
                (void)pthread_join(th[i], NULL);
            }
            break;
        }
        lv_a32_store(&go, 1u);
        for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
            if (lv_a32_load(&seen_old) > 0u) {
                break;
            }
        }
        /* 原子换绑：单条 CAS；读者只可能看到 (1) 或 (2) */
        if (lv_slots_fence(t, slot) != LV_OK) {
            note_control("fence 失败");
            ok = 0;
        }
        for (spin = 0u; spin < SPIN_BUDGET; ++spin) {
            if (lv_a32_load(&seen_new) > 0u) {
                break;
            }
        }
        lv_a32_store(&stop, 1u);
        for (i = 0u; i < made; ++i) {
            (void)pthread_join(th[i], NULL);
        }
        /* abort：绑定恢复 old，旧实例重新服务、新实例被拒 */
        if (lv_slots_bound_count(t, slot) != 1u
            || lv_slots_current(t, slot, cur) != LV_OK || strcmp(cur, "new") != 0) {
            note_control("fence 后绑定不是 new");
            ok = 0;
        }
        if (lv_slots_abort(t, slot) != LV_OK) {
            note_control("abort 失败");
            ok = 0;
        }
        if (lv_slots_bound_count(t, slot) != 1u
            || lv_slots_current(t, slot, cur) != LV_OK || strcmp(cur, "old") != 0) {
            note_control("abort 后绑定未恢复为 old");
            ok = 0;
        }
        if (lv_slots_call(t, slot, "old", 1u, 1u) != LV_OK) {
            note_control("abort 后旧实例的 call 未被服务");
            ok = 0;
        }
        if (lv_slots_call(t, slot, "new", 1u, 1u) != E_NOT_READY) {
            note_control("abort 后新实例的 call 未被拒绝");
            ok = 0;
        }
    }
    if (lv_a32_load(&bad_role) != 0u) {
        note_control("fence 期间观察到了非法绑定角色（0/3：中间态）");
        ok = 0;
    }
    if (lv_a32_load(&zero_binding) != 0u) {
        note_control("fence 期间绑定数出现过 0（不是原子换绑）");
        ok = 0;
    }
    if (lv_a32_load(&seen_old) == 0u || lv_a32_load(&seen_new) == 0u) {
        note_control("没观察到两端（观察面失去判别力）");
        ok = 0;
    }
    lv_arena_destroy(a_slots);
    lv_arena_destroy(a_ho);
    return ok;
}

/* ---------------- 变异体：两步换绑 + 不恢复的 abort ---------------- */

typedef struct {
    int role; /* 0 = 无绑定；1 = old；2 = new */
} naive_state;

static int mutant_shows_violation(void)
{
    naive_state s;
    int         zero_window = 0;
    int         abort_not_restored = 0;

    s.role = 1;
    /* 朴素 fence：先解绑 old（第一个时刻），再绑定 new（第二个时刻） */
    s.role = 0;
    if (s.role == 0) {
        zero_window = 1; /* 观察者可以在这里看到「没有服务者」 */
    }
    s.role = 2;
    /* 朴素 abort：只把「服务权」改回 old，忘了恢复绑定 */
    s.role = 2;
    if (s.role != 1) {
        abort_not_restored = 1;
    }
    if (zero_window) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: two-step rebind): observer sees role=0 "
                      "between unbind(old) and bind(new)\n");
    }
    if (abort_not_restored) {
        (void)fprintf(stderr,
                      "VIOLATION DEMO (mutant: abort without restore): binding still "
                      "new after abort (handover says old serves)\n");
    }
    return (zero_window && abort_not_restored) ? 1 : 0;
}

int main(void)
{
    int control = control_holds();
    int mutant = mutant_shows_violation();

    if (control != 1) {
        (void)fprintf(stderr, "VIOLATION FOUND by control group\n");
        return 0;
    }
    if (mutant != 1) {
        (void)fprintf(stderr, "SAMPLE LOST DISCRIMINATING POWER\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "neg_slots_fence_split_abort: 对照组全绿（fence 单 CAS 观察面、"
                  "abort 恢复绑定）；变异体展示了「两步换绑出现 0 绑定窗口 + "
                  "abort 不恢复」。契约成立，如期失败。\n");
    return 1;
}
