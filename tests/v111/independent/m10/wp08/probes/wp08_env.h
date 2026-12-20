/* M10 WP-08 independent environment (public headers only; V lane).
 * Boots the real kernel initial material group through the independent M4
 * public-ABI fixture (tests/v111/independent/m4/probes, reuse of an existing
 * verification-lane fixture), loads the real kplug.assembly / protocol_system /
 * slots_handover wrappers via the public loader and opens the public disposal
 * host with a probe-local in-memory binding store for real DisposalBinding
 * lookup/validation. No implementation-internal header, table or test is used.
 */
#ifndef WP08_ENV_H
#define WP08_ENV_H

#include "m4_fixture.h"
#include "m4_helpers.h"
#include "m4_user_providers.h"
#include "wp08_common.h"

#include <lvmps/kernel/assembly.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/disposal.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/handover.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/kernel/type.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WP08_REALM M4_FX_REALM
#define WP08_MAX_RECS 16u

typedef struct wp08_store {
    lv_binding_record recs[WP08_MAX_RECS];
    uint32_t n;
    uint64_t seq;
    int fail_get;
} wp08_store;

typedef struct wp08_env {
    m4_fixture fx;
    const lv_protocol_system_ops *proto;
    const lv_assembly_ops *as;
    const lv_slots_ops *slots;
    const lv_handover_ops *ho;
    const lv_faults_ops *faults_ops;
    lv_faults *faults;
    const lv_disposal_host_ops *dh_ops;
    lv_disposal_host *dh;
    wp08_store store;
    int provider_unavailable;
    uint64_t load_proto;
    uint64_t load_slots;
    lv_diag diag;
} wp08_env;

/* Boot initial group (7), load extra kplugs, configure protocol/slots,
 * open faults service and disposal host, configure assembly (verifier may be
 * NULL for the kernel default real-service verifier). */
lv_err wp08_env_start(wp08_env *e, const lv_assembly_verifier *verifier,
                      lv_diag *diag);

/* Disposal binding store controls (public store ops + public binding codec). */
void wp08_store_clear(wp08_env *e);
int wp08_store_add_disposal(wp08_env *e, lv_cell_id cell, uint64_t gen,
                            int plugin, int expired, int revoked, int corrupt,
                            uint64_t *out_hash);
int wp08_store_add_disposal_domain(wp08_env *e, uint64_t domain, uint64_t gen,
                                   int plugin, int expired, int revoked,
                                   int corrupt, uint64_t *out_hash);

/* Restricted RUNNING cell helper (public CellCore API). */
lv_err wp08_make_cell(wp08_env *e, lv_cell_id parent, uint32_t roles,
                      uint32_t max_inflight, uint64_t quota_units,
                      lv_cell_id *out);
/* Make an existing READY cell RUNNING. */
lv_err wp08_cell_run(wp08_env *e, lv_cell_id cell);
lv_err wp08_make_cell_state(wp08_env *e, lv_cell_id parent, uint32_t roles,
                            uint32_t max_inflight, uint64_t quota_units,
                            uint32_t stop_state, lv_cell_id *out);
/* M1 explicit kernel-default authorization snapshot; out real auth_version. */
lv_err wp08_bind_auth_m1(wp08_env *e, lv_cell_id cell, uint64_t *out_version);
/* Base type pin (base.memory) from the real sealed type system. */
lv_err wp08_base_memory_pin(wp08_env *e, lv_type_pin *pin, lv_type_record *rec);

/* Protocol definition builder with independent content_hash = the real
 * registered record returned by the public protocol system. */
typedef struct wp08_proto {
    lv_protocol_definition def;
    lv_protocol_method method[2];
    lv_protocol_capability cap[2];
    lv_protocol_record rec;
    char id[64];
    char plugin_id[64];
    uint64_t content_hash;
    lv_cell_id provider;
    uint64_t load_id;
    uint32_t plugin_version;
    uint32_t with_component;
} wp08_proto;

void wp08_proto_init(wp08_proto *p, const char *id, lv_cell_id provider);
lv_err wp08_register_domain(wp08_env *e, lv_cell_id root, lv_diag *diag);
lv_err wp08_proto_register(wp08_env *e, wp08_proto *p, lv_cell_id actor,
                           uint64_t auth_version, lv_diag *diag);
void wp08_make_gov(wp08_env *e, lv_cell_id actor, uint64_t auth_version,
                   lv_protocol_governance *gov);

/* Assembly request bundle (1..2 protocols, one impl declaration per protocol,
 * one group, one admission/entry per protocol; caller adjusts admission and
 * entry fields after build). */
typedef struct wp08_bundle {
    lv_config_entry cfg[4][1];
    lv_config_layer layers[4];
    lv_assembly_config config;
    lv_protocol_definition defs[2];
    wp08_proto *protos[2];
    uint32_t nproto;
    lv_group_protocol_req greq[2];
    lv_module_group grp;
    char group_id[160];
    lv_assembly_group_binding gb;
    lv_assembly_implementation impl[2];
    lv_protocol_impl_ref iref[2];
    lv_assembly_component comp[2];
    lv_assembly_admission adm[2];
    lv_allow_entry allow[2];
    lv_assembly_service_entry ent[2];
    lv_assembly_request req;
} wp08_bundle;

void wp08_bundle_build(wp08_env *e, wp08_bundle *b, lv_cell_id parent,
                       wp08_proto **protos, uint32_t nproto);
/* Run stages 1..upto. On failure returns the stage error and fills *fail_stage
 * (if non-NULL) and *last (if non-NULL). */
lv_err wp08_advance(wp08_env *e, uint64_t assembly_id, uint32_t upto,
                    lv_assembly_stage_record *last, uint32_t *fail_stage,
                    lv_diag *diag);

/* Helpers for report assertions. */
const lv_assembly_verify_item *wp08_item(const lv_assembly_verify_report *r,
                                         uint32_t dim);
int wp08_item_ok(const lv_assembly_verify_report *r, uint32_t dim);
int wp08_tok(const lv_diag *d, const char *tok);
const char *wp08_detail(const lv_diag *d);

#ifdef __cplusplus
}
#endif
#endif