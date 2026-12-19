/* Adversarial: the definition registry copies caller-owned data (later
 * caller mutation never changes the registered canonical content) and stays
 * consistent under concurrent competing registrations of one key. */
#include "unit/m3_protocol_test_util.h"

#include <pthread.h>

typedef struct race_arg {
    m3p_env *e;
    uint32_t index;
    lv_err err;
    uint64_t hash;
} race_arg;

static lv_protocol_definition make_race_def(char *id, char *sig, char *sem) {
    lv_protocol_method *m = (lv_protocol_method *)calloc(
        1u, sizeof(lv_protocol_method));
    lv_protocol_capability *c = (lv_protocol_capability *)calloc(
        1u, sizeof(lv_protocol_capability));
    lv_protocol_definition d;
    memset(&d, 0, sizeof(d));
    m[0].name = "op";
    m[0].signature = sig;
    c[0].name = "cap";
    c[0].name_hash = lvmps_fnv1a64("cap", 3u);
    d.struct_size = (uint32_t)sizeof(d);
    d.definition_format = LVMPS_PROTOCOL_DEFINITION_FORMAT_V1;
    d.encoding_version = LVMPS_PROTOCOL_DEFINITION_ENCODING_V1;
    d.protocol_id = id;
    d.protocol_version = 1u;
    d.major = 1u;
    d.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
    d.method_count = 1u;
    d.methods = m;
    d.capability_count = 1u;
    d.capabilities = c;
    d.semantics.applicable_scope = "race";
    d.semantics.io = "bytes";
    d.semantics.pre_post = "authorized";
    d.semantics.timing = sem;
    d.semantics.effects = "none";
    d.semantics.ownership = "borrow";
    d.semantics.observation = "content equality";
    return d;
}

static void free_race_parts(lv_protocol_definition *d) {
    free((void *)d->methods);
    free((void *)d->capabilities);
}

static void *race_worker(void *arg) {
    race_arg *a = (race_arg *)arg;
    char id[64];
    char sig[64];
    char sem[64];
    lv_protocol_definition d;
    lv_protocol_governance g;
    lv_protocol_record r;
    lv_diag diag;

    (void)snprintf(id, sizeof(id), "race.key");
    (void)snprintf(sig, sizeof(sig), "op(bytes)->bytes");
    (void)snprintf(sem, sizeof(sem), "timing-%u", a->index);
    d = make_race_def(id, sig, sem);
    g = m3p_gov(a->e, a->e->root);
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    lvmps_diag_clear(&diag);
    a->err = a->e->ps->register_definition(a->e->ps->ctx, &d, &g, &r, &diag);
    a->hash = r.content_hash;
    free_race_parts(&d);
    return NULL;
}

/* Check that registered data was copied: caller buffers mutated after the
 * call must not change the canonical record or its hash. */
static int test_copy_on_register(m3p_env *e) {
    char id[32] = "copy.def";
    char sig[64] = "op(bytes)->bytes";
    char sem[64] = "original-semantics";
    lv_protocol_definition d;
    lv_protocol_governance g;
    lv_protocol_record r;
    lv_protocol_record got;
    lv_diag diag;
    uint64_t hash;

    d = make_race_def(id, sig, sem);
    g = m3p_gov(e, e->root);
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    if (e->ps->register_definition(e->ps->ctx, &d, &g, &r, NULL) != LV_OK) {
        free_race_parts(&d);
        return 0;
    }
    hash = r.content_hash;
    /* caller mutates its own buffers after the call */
    (void)snprintf(id, sizeof(id), "mutated!!");
    (void)snprintf(sig, sizeof(sig), "mutated-signature");
    (void)snprintf(sem, sizeof(sem), "mutated-semantics");
    free_race_parts(&d);
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&diag);
    if (e->ps->get_definition(e->ps->ctx, "copy.def", 1u, &got, &diag) !=
            LV_OK ||
        got.content_hash != hash ||
        strcmp(got.protocol_id, "copy.def") != 0 ||
        strcmp(got.methods[0].signature, "op(bytes)->bytes") != 0 ||
        strcmp(got.semantics.timing, "original-semantics") != 0) {
        return 0;
    }
    /* definition by hash still resolves the original */
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    if (e->ps->get_definition_by_hash(e->ps->ctx, hash, &got, NULL) != LV_OK ||
        strcmp(got.protocol_id, "copy.def") != 0) {
        return 0;
    }
    return 1;
}

int main(void) {
    m3p_env e;
    pthread_t th[6];
    race_arg args[6];
    uint32_t i;
    uint32_t wins = 0u;
    uint64_t winner_hash = 0u;
    lv_protocol_record got;
    lv_protocol_system_stats st;
    lv_diag diag;
    int fail = 0;

    if (!m3p_setup(&e, 1)) {
        return 1;
    }
    if (!test_copy_on_register(&e)) {
        (void)fprintf(stderr, "caller mutation changed registered data\n");
        fail = 1;
    }
    for (i = 0u; i < 6u; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].e = &e;
        args[i].index = i;
        if (pthread_create(&th[i], NULL, race_worker, &args[i]) != 0) {
            return 1;
        }
    }
    for (i = 0u; i < 6u; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    for (i = 0u; i < 6u; ++i) {
        if (args[i].err == LV_OK) {
            wins += 1u;
            winner_hash = args[i].hash;
        } else if (args[i].err != LV_E_TYPE_MISMATCH) {
            (void)fprintf(stderr, "unexpected race error: %s\n",
                          lvmps_err_name(args[i].err));
            fail = 1;
        }
    }
    if (wins != 1u) {
        (void)fprintf(stderr, "race winners=%u (expected 1)\n", wins);
        fail = 1;
    }
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&diag);
    if (e.ps->get_definition(e.ps->ctx, "race.key", 1u, &got, &diag) != LV_OK ||
        got.content_hash != winner_hash || got.content_hash == 0u) {
        (void)fprintf(stderr, "winner record inconsistent\n");
        fail = 1;
    }
    /* winning semantics must match the winner's index */
    for (i = 0u; i < 6u; ++i) {
        char expect[64];
        if (args[i].err != LV_OK) {
            continue;
        }
        (void)snprintf(expect, sizeof(expect), "timing-%u", args[i].index);
        if (strcmp(got.semantics.timing, expect) != 0) {
            (void)fprintf(stderr, "torn record: %s vs %s\n",
                          got.semantics.timing, expect);
            fail = 1;
        }
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ps->stats(e.ps->ctx, &st, &diag) != LV_OK || st.definitions != 2u) {
        (void)fprintf(stderr, "definitions=%llu (expected 2)\n",
                      (unsigned long long)st.definitions);
        fail = 1;
    }
    m3p_teardown(&e);
    if (fail) {
        return 1;
    }
    (void)printf("adv_m3_protocol_registry_race: PASS\n");
    return 0;
}
