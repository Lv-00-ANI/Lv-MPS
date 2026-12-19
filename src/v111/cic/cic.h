/* lv-MPS v1.11: lvcic-model + kplug.decider_cic module interface.
 *
 * Module: src/v111/cic (implementation side; NOT a public include/lvmps ABI).
 * Public contract used: include/lvmps/common.h, include/lvmps/kernel/judge.h.
 *
 * This module is the lv-MPS-owned CIC front end / adapter:
 *   - lvcic-model v1: a canonical, content-addressed model representation
 *     (declarations + proof obligations) independent of CIC handles/pointers;
 *   - a bounded per-decision CIC workspace (arena/pool/theta/kernel), sized by
 *     caller-provided memory;
 *   - a kernel-material decider implementing lv_decider (judge.h), with
 *     explicit three-state mapping, budgets and failure-closed diagnostics.
 *
 * CIC (external/level-cic-kernel) is read-only kernel material linked as a
 * separate archive; no CIC type or handle appears in this header or in any
 * lv-MPS public value produced by this module.
 */
#ifndef LVMPS_CIC_H
#define LVMPS_CIC_H

#include <lvmps/common.h>
#include <lvmps/kernel/cic.h>
#include <lvmps/kernel/judge.h>

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- versions */

#define LVCIC_MODEL_CODEC_VERSION LVMPS_CIC_MODEL_CODEC_VERSION
/* Operation-facts codec. M1/M2 cover model/proof judgement only: facts must be
 * absent (codec 0, empty bytes). Non-zero codecs are rejected as a version
 * mismatch; non-empty facts with codec 0 are rejected OUT_OF_SCOPE. */
#define LVCIC_FACTS_CODEC_VERSION 0u
#define LVCIC_DECIDER_API_VERSION LVMPS_DECIDER_API_VERSION
/* Decider/evidence version: shared with the M2 public contract
 * (LVMPS_CIC_EVIDENCE_VERSION). M1 reported 1; M2 reports 2 because the
 * judgement coverage (inductive/case) and runtime semantics changed. */
#define LVCIC_DECIDER_VERSION LVMPS_CIC_EVIDENCE_VERSION

#define LVCIC_DECIDER_MAGIC UINT32_C(0x43494344) /* "CICD" */

/* Decider provider identifiers (static; id_hash = FNV-1a 64 of id). */
#define LVCIC_DECIDER_ID_TYPE "lvmps.decider_cic.type"
#define LVCIC_DECIDER_ID_CONSTRAINT "lvmps.decider_cic.constraint"

/* ----------------------------------------------------------- model limits */

/* Fixed, explicit bounds (no unbounded model). A model exceeding a limit is
 * refused (LV_E_ARENA_FULL / LV_E_TYPE_MISMATCH), never silently truncated. */
#define LVCIC_MODEL_MAX_TERMS 256u
#define LVCIC_MODEL_MAX_LISTS 512u
#define LVCIC_MODEL_MAX_DECLS 32u
#define LVCIC_MODEL_MAX_OBLIGATIONS 32u
#define LVCIC_MODEL_MAX_STR 95u
#define LVCIC_MODEL_MAX_BYTES 16384u
#define LVCIC_MODEL_NONE 0xFFFFFFFFu

/* Constant ids translated from model declaration indices. 1..13 are reserved
 * by CIC's default kind registry; the adapter maps declaration i to
 * LVCIC_CID_BASE + i and never uses 1..13. */
#define LVCIC_CID_BASE 100u
#define LVCIC_CID_UNBOUND 0xFFFFFFFEu

/* --------------------------------------------------------------- model AST */

/* Term constructors of the canonical model; values are part of codec v1. */
typedef enum lv_cic_kind {
    LVCIC_KIND_SORT = 0,
    LVCIC_KIND_VAR = 1,
    LVCIC_KIND_CONST = 2,
    LVCIC_KIND_PI = 3,
    LVCIC_KIND_LAM = 4,
    LVCIC_KIND_APP = 5,
    LVCIC_KIND_IND = 6,
    LVCIC_KIND_CONSTRUCT = 7,
    LVCIC_KIND_CASE = 8,
    LVCIC_KIND_FIX = 9,
    LVCIC_KIND_LETIN = 10
} lv_cic_kind;

/* One model term. Field use is fixed per kind (all other fields must be 0):
 *   SORT      a = universe level
 *   VAR       a = de Bruijn index
 *   CONST     a = declaration index (must resolve to a declared constant)
 *   PI        child[0] = domain, child[1] = codomain
 *   LAM       child[0] = domain, child[1] = body
 *   APP       child[0] = function, child[1] = argument
 *   IND       a = self-variable id (for constructor tables), lists 0/1/2 =
 *             parameters, indices, constructors
 *   CONSTRUCT a = constructor index, child[0] = inductive term, list 0 = args
 *   CASE      child[0] = motive, child[1] = scrutinee, list 0 = branches
 *   FIX       list 0 = exactly five refs (A, R, wf, P, F)
 *   LETIN     child[0] = type, child[1] = value, child[2] = body
 * Binder names are intentionally absent: names are not part of structure and
 * do not enter canonical bytes or content hashes. */
typedef struct lv_cic_term {
    uint8_t kind;      /* lv_cic_kind */
    uint8_t flags;     /* must be 0 */
    uint16_t reserved; /* must be 0 */
    uint32_t a;
    uint32_t child[3];
    uint32_t list_off[3];
    uint32_t list_len[3];
} lv_cic_term;

enum {
    LVCIC_DECL_TRANSPARENT = 1u << 0, /* unfoldable; requires a body */
    LVCIC_DECL_HAS_BODY = 1u << 1,    /* body is present */
    LVCIC_DECL_FLAGS_MASK = LVCIC_DECL_TRANSPARENT | LVCIC_DECL_HAS_BODY
};

typedef struct lv_cic_decl {
    uint32_t flags; /* LVCIC_DECL_* */
    uint32_t type;  /* term index */
    uint32_t body;  /* term index, or LVCIC_MODEL_NONE when !HAS_BODY */
} lv_cic_decl;

typedef struct lv_cic_obligation {
    uint32_t prop;  /* term index of the proposition/type */
    uint32_t proof; /* term index of the proof term */
} lv_cic_obligation;

/* Model record. The metadata is part of the canonical encoding and content
 * hash; all three strings must be non-empty (model scope, abstractions, and
 * unmodelled residuals are registered explicitly). */
typedef struct lv_cic_model {
    char scope[LVCIC_MODEL_MAX_STR + 1u];
    char abstractions[LVCIC_MODEL_MAX_STR + 1u];
    char residuals[LVCIC_MODEL_MAX_STR + 1u];
    uint32_t term_count;
    lv_cic_term terms[LVCIC_MODEL_MAX_TERMS];
    uint32_t list_count;
    uint32_t lists[LVCIC_MODEL_MAX_LISTS];
    uint32_t decl_count;
    lv_cic_decl decls[LVCIC_MODEL_MAX_DECLS];
    uint32_t obligation_count;
    lv_cic_obligation obligations[LVCIC_MODEL_MAX_OBLIGATIONS];
} lv_cic_model;

/* Reset to an empty model with empty metadata. */
void lvcic_model_reset(lv_cic_model *model);

/* Set the three metadata strings. Each must be non-empty and at most
 * LVCIC_MODEL_MAX_STR bytes; NULL or over-long input is refused
 * (LV_E_INTERNAL for NULL, LV_E_ARENA_FULL for over-long) without changing
 * the previous value of that field. */
lv_err lvcic_model_set_meta(lv_cic_model *model, const char *scope,
                            const char *abstractions,
                            const char *residuals);

/* Term builders. On success *out receives the model term index. Capacity
 * exhaustion is LV_E_ARENA_FULL; invalid arguments (NULL required pointer,
 * child index out of range, bad Fix arity) are LV_E_INTERNAL or
 * LV_E_TYPE_MISMATCH as documented per function. */
lv_err lvcic_term_sort(lv_cic_model *model, uint32_t level, uint32_t *out);
lv_err lvcic_term_var(lv_cic_model *model, uint32_t index, uint32_t *out);
lv_err lvcic_term_const(lv_cic_model *model, uint32_t decl_index, uint32_t *out);
lv_err lvcic_term_pi(lv_cic_model *model, uint32_t dom, uint32_t cod,
                     uint32_t *out);
lv_err lvcic_term_lam(lv_cic_model *model, uint32_t dom, uint32_t body,
                      uint32_t *out);
lv_err lvcic_term_app(lv_cic_model *model, uint32_t fn, uint32_t arg,
                      uint32_t *out);
lv_err lvcic_term_letin(lv_cic_model *model, uint32_t ty, uint32_t val,
                        uint32_t body, uint32_t *out);
lv_err lvcic_term_ind(lv_cic_model *model, uint32_t self_var,
                      const uint32_t *params, uint32_t nparams,
                      const uint32_t *indices, uint32_t nindices,
                      const uint32_t *ctors, uint32_t nctors, uint32_t *out);
lv_err lvcic_term_construct(lv_cic_model *model, uint32_t ind,
                            uint32_t ctor_index, const uint32_t *args,
                            uint32_t nargs, uint32_t *out);
lv_err lvcic_term_case(lv_cic_model *model, uint32_t motive, uint32_t scrut,
                       const uint32_t *branches, uint32_t nbranches,
                       uint32_t *out);
lv_err lvcic_term_fix(lv_cic_model *model, const uint32_t refs[5],
                      uint32_t *out);

/* Add a declaration. flags must be a subset of LVCIC_DECL_FLAGS_MASK;
 * TRANSPARENT requires HAS_BODY; HAS_BODY requires body != NONE; otherwise
 * body must be LVCIC_MODEL_NONE. type/body must already be valid model term
 * indices (indices are sanitized when the model is encoded/decoded). */
lv_err lvcic_model_add_decl(lv_cic_model *model, uint32_t flags, uint32_t type,
                            uint32_t body, uint32_t *out_index);

/* Add a proof obligation (check proof : prop). */
lv_err lvcic_model_add_obligation(lv_cic_model *model, uint32_t prop,
                                  uint32_t proof, uint32_t *out_index);

/* Structural validation. Checks metadata non-empty, term field discipline,
 * reference/table bounds, declaration/obligation flags. Does NOT require the
 * terms to be ordered or reachable (the canonical encoder establishes that);
 * cycles are reported here as LV_E_TYPE_MISMATCH. */
lv_err lvcic_model_validate(const lv_cic_model *model);

/* Canonical encoding v1. On success writes the canonical bytes and length.
 * If cap is too small, writes nothing, sets *out_len to the required size and
 * returns LV_E_ARENA_FULL. Validation errors return LV_E_TYPE_MISMATCH. */
lv_err lvcic_model_encode(const lv_cic_model *model, uint8_t *out, size_t cap,
                          size_t *out_len);

/* Content hash = FNV-1a 64 over the canonical bytes. FNV is a traceability /
 * cache-key digest, not a collision-resistant security primitive; canonical
 * byte comparison remains the equality authority. */
lv_err lvcic_model_hash(const lv_cic_model *model, uint64_t *out_hash);

/* Decode canonical bytes. Input is accepted only if it is exactly canonical
 * for the same model (post-order, deduplicated, no unreachable nodes, no
 * trailing bytes, current codec/schema version); anything else returns
 * LV_E_TYPE_MISMATCH. Capacity overflow returns LV_E_ARENA_FULL. */
lv_err lvcic_model_decode(lv_cic_model *model, const uint8_t *bytes,
                          size_t len);

/* Convenience for base_types / initial-material models: build a minimal
 * canonical model (single opaque proposition constant declared as
 * "P : Sort 0", no obligations) with caller-supplied metadata. Under the type
 * judge it is LEGAL (declaration type Sort 0 infers Sort 1). The model scope
 * should name the type it approximates (e.g. "base.memory"); abstractions and
 * residuals are registered explicitly and may be "none". */
lv_err lvcic_model_build_minimal(lv_cic_model *model, const char *scope,
                                 const char *abstractions,
                                 const char *residuals);

/* Maximum term-tree height (leaf = 1); 0 for a model with no terms. Returns
 * LV_OK and sets *out_depth; cycles/invalid refs -> LV_E_TYPE_MISMATCH;
 * NULL out -> LV_E_INTERNAL. */
lv_err lvcic_model_max_depth(const lv_cic_model *model, uint32_t *out_depth);

/* ------------------------------------------------------------- workspace */

/* Alignment required of caller-provided workspace storage. */
#define LVCIC_WS_ALIGN 16u

/* Per-decision CIC work area bounds. All buffers come from caller memory;
 * the adapter never allocates on the CIC path. */
typedef struct lv_cic_limits {
    uint32_t term_cap;  /* CIC arena term capacity: 64..16384; default 1536 */
    uint32_t pool_cap;  /* CIC object pool capacity: 2..256; default 16 */
    uint32_t theta_cap; /* local-context capacity: 4..128; default 64 */
    uint32_t reserved;  /* must be 0 */
} lv_cic_limits;

void lvcic_limits_default(lv_cic_limits *out);
lv_err lvcic_limits_validate(const lv_cic_limits *limits);

/* Bytes required for a workspace with these limits. Returns 0 and sets
 * *out_err on invalid limits/NULL. */
size_t lvcic_workspace_bytes(const lv_cic_limits *limits, lv_err *out_err);

/* Public workspace handle. The actual CIC control blocks live inside the
 * caller-provided storage; they never escape the adapter. Storage must be
 * 16-byte aligned and at least lvcic_workspace_bytes(limits) bytes. */
typedef struct lv_cic_workspace {
    void *storage;
    size_t storage_bytes;
    lv_cic_limits limits;
    uint32_t initialized;
    uint32_t generation; /* incremented by every reset */
    uint64_t resets;
} lv_cic_workspace;

/* Initialize a workspace in caller memory. Precondition: storage 16-byte
 * aligned and large enough. Returns LV_E_INTERNAL for NULL/misaligned,
 * LV_E_ARENA_FULL for short storage, LV_E_TYPE_MISMATCH for bad limits. */
lv_err lvcic_workspace_init(lv_cic_workspace *ws, const lv_cic_limits *limits,
                            void *storage, size_t storage_bytes);

/* Discard workspace state (does not free caller memory). */
void lvcic_workspace_fini(lv_cic_workspace *ws);

/* Read-only workspace diagnostics (for evidence/tests). */
typedef struct lv_cic_workspace_info {
    uint32_t initialized;
    uint32_t generation;
    uint64_t resets;
    uint32_t arena_generation;
    uint32_t translated_terms;
    uint32_t declared_consts;
    uint32_t term_cap;
    uint32_t pool_cap;
    uint32_t theta_cap;
    uint32_t reserved;
} lv_cic_workspace_info;

lv_err lvcic_workspace_info_get(const lv_cic_workspace *ws,
                                lv_cic_workspace_info *out);

/* ---------------------------------------------------------------- decider */

/* Statistics (monotonic counters; for evidence and tests). */
typedef struct lv_cic_stats {
    uint64_t decisions;         /* decide callbacks entered */
    uint64_t legal;             /* verdict LEGAL */
    uint64_t problem;           /* verdict PROBLEM */
    uint64_t undecidable;       /* verdict UNDECIDABLE */
    uint64_t errors;            /* non-OK status returned */
    uint64_t steps_used;        /* CIC steps reported spent: sum */
    uint64_t obligations_checked;
    uint64_t declarations_checked;
    uint64_t workspace_resets;
    uint32_t last_cut;          /* last lz2_cut seen (diagnostic) */
    uint32_t last_cic_err;      /* last lz2_err seen (diagnostic) */
    uint32_t last_reason;       /* last lv_reason returned */
    uint32_t last_model_depth;  /* last model max depth */
    uint64_t last_model_hash;   /* FNV-1a 64 of last canonical view bytes */
} lv_cic_stats;

typedef struct lv_cic_decider_config {
    uint32_t api_version; /* LVCIC_DECIDER_API_VERSION */
    uint32_t flags;       /* must be 0 */
    uint32_t judge_kind;  /* LV_JUDGE_TYPE or LV_JUDGE_CONSTRAINT */
    uint32_t reserved;    /* must be 0 */
    lv_cic_limits limits;
    void *workspace;      /* 16-byte aligned; >= required bytes */
    size_t workspace_bytes;
} lv_cic_decider_config;

/* Decider instance; caller-owned (may be stack or static). The embedded
 * lv_decider view is bound to a judge with lvmps_judge_bind(). Decide calls on
 * one instance are serialized by an internal mutex (single CIC workspace),
 * matching the "CIC pools serialize their own instances" contract. */
typedef struct lv_cic_decider {
    uint32_t magic;
    uint32_t judge_kind;
    uint32_t version;
    uint32_t flags;
    const char *id;
    uint64_t id_hash;
    lv_cic_limits limits;
    lv_cic_workspace ws;
    pthread_mutex_t lock;
    uint32_t lock_ready;
    uint32_t reserved;
    lv_cic_stats stats;
    lv_decider view;
} lv_cic_decider;

/* Initialize a decider for one judge kind (LV_JUDGE_TYPE or
 * LV_JUDGE_CONSTRAINT) using caller-provided workspace memory. On success
 * *out_diag is cleared (if non-NULL) and the embedded view is ready for
 * lvmps_judge_bind(). Returns LV_E_INTERNAL/LV_E_TYPE_MISMATCH/
 * LV_E_ARENA_FULL on invalid config. */
lv_err lvmps_cic_decider_init(lv_cic_decider *decider,
                              const lv_cic_decider_config *config,
                              lv_diag *out_diag);

/* Release the decider (unbind from judge first; does not free workspace). */
void lvmps_cic_decider_fini(lv_cic_decider *decider);

/* Borrowed decider view suitable for lvmps_judge_bind(); NULL if not
 * initialized. The view is invalidated by fini(). */
const lv_decider *lvmps_cic_decider_view(lv_cic_decider *decider);

/* Snapshot statistics. */
lv_err lvmps_cic_decider_stats_get(lv_cic_decider *decider, lv_cic_stats *out);

/* Minimum request budget values the decider requires for a view of view_len
 * bytes: steps >= 1, depth >= 1, bytes >= workspace_bytes + view_len. The
 * decider accounts strictly: a request below these is rejected as
 * undecidable (BUDGET_EXHAUSTED/BYTES or DEPTH_EXCEEDED) before any CIC work.
 * Returns LV_OK and fills out_budget (flags 0); NULL args -> LV_E_INTERNAL. */
lv_err lvmps_cic_decider_min_budget(const lv_cic_decider *decider,
                                    size_t view_len,
                                    lv_judge_budget *out_budget);


/* ------------------------------------------------- M2 judgement runtime
 *
 * A bounded runtime owns a pool of independent CIC workspaces/deciders and an
 * in-memory verdict cache. It is the M2 replacement for the single M1 decider
 * inside kplug.decider_cic; the M1 lv_cic_decider API above stays unchanged
 * and is used as the per-instance worker. The runtime is control-plane state
 * (allocated at create/configure time); a decide call takes an exclusive
 * worker, performs no allocation, and dispatches cache lookups/stores only.
 *
 * Public observation/configuration types live in <lvmps/kernel/cic.h>. */
typedef struct lv_cic_runtime lv_cic_runtime;

/* Create a runtime for one judge kind (LV_JUDGE_TYPE / LV_JUDGE_CONSTRAINT).
 * config == NULL selects the contract defaults (instances=1, queue_max=8,
 * cache disabled, default workspace limits). On success *out is non-NULL and
 * the runtime's decider view is ready for lvmps_judge_bind(). */
lv_err lvmps_cic_runtime_create(lv_cic_runtime **out, uint32_t judge_kind,
                                const lv_cic_runtime_config *config,
                                lv_diag *out_diag);

/* Destroy a runtime (unbind from a judge first). NULL is a no-op. */
void lvmps_cic_runtime_destroy(lv_cic_runtime *runtime);

/* Configure the pool/cache once, before the first decision. A second call or
 * a call after any decision is refused with LV_E_NOT_READY /
 * LV_REASON_NOT_READY (detail "cic.configure_order") and leaves the runtime
 * unchanged. Validation failures leave the runtime unchanged. */
lv_err lvmps_cic_runtime_configure(lv_cic_runtime *runtime,
                                   const lv_cic_runtime_config *config,
                                   lv_diag *out_diag);

/* Borrowed decider view and ops view (NULL when runtime is inactive). */
const lv_decider *lvmps_cic_runtime_decider(lv_cic_runtime *runtime);
const lv_cic_decider_ops *lvmps_cic_runtime_ops(lv_cic_runtime *runtime);

/* Aggregate runtime statistics (worker deltas + cache hits). */
lv_err lvmps_cic_runtime_stats_get(lv_cic_runtime *runtime, lv_cic_stats *out);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_CIC_H */
