/* M5 independent verification model helpers (task-64). */
#ifndef M5_MODEL_H
#define M5_MODEL_H

#include <lvmps/common.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/protocol.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t m5v_fnv1a64(const void *data, size_t len);
lv_cell_id m5_cell(uint64_t realm, uint64_t instance, uint64_t generation);
bool m5_cell_zero(lv_cell_id c);
bool m5_cell_eq(lv_cell_id a, lv_cell_id b);
lv_op_id m5_op(uint64_t issuance, uint64_t seq);
bool m5_op_eq(lv_op_id a, lv_op_id b);
bool m5_detail_is(const lv_diag *d, const char *token);
lv_err m5_expect_err(lv_err got, lv_diag *d, lv_err want, lv_reason reason,
                     const char *detail, const char **why);
lv_evidence m5_evidence(uint32_t kind, const char *text);
lv_protocol_ref m5_proto(const char *id, uint64_t version, uint64_t content_hash,
                         uint64_t interface_hash);
lv_dep_edge m5_edge(lv_cell_id consumer, uint64_t realm, const char *key,
                    const char *role, const char *proto_id, uint64_t content_hash,
                    uint32_t flags);
void m5_ev_set(lv_independence_evidence *ev, uint64_t a, uint64_t b,
               uint64_t domain, uint64_t execgen);

#ifdef __cplusplus
}
#endif

#endif /* M5_MODEL_H */
