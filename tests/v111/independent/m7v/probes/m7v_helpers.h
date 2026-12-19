/* M7V independent verification helpers (probe-local, no implementation internals).
 *
 * Independent bridge-value encoder and 48-byte handle identity encoder derived
 * from the M7 contract (kind table + abi.h field order), knob/trace helpers for
 * probe-owned fixtures, and raw bridge invoke helper. ASCII-only.
 */
#ifndef M7V_HELPERS_H
#define M7V_HELPERS_H

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------- independent encoder */

typedef struct m7v_buf {
    uint8_t *p;
    size_t len;
    size_t cap;
    bool overflow;
} m7v_buf;

void m7v_buf_init(m7v_buf *b, uint8_t *mem, size_t cap);
void m7v_put_u8(m7v_buf *b, uint32_t v);
void m7v_put_u32(m7v_buf *b, uint32_t v);
void m7v_put_u64(m7v_buf *b, uint64_t v);
void m7v_put_raw(m7v_buf *b, const uint8_t *d, size_t n);
void m7v_put_none(m7v_buf *b);
void m7v_put_bool(m7v_buf *b, bool v);
void m7v_put_int(m7v_buf *b, int64_t v);
void m7v_put_bytes(m7v_buf *b, const uint8_t *d, size_t n);
void m7v_put_string(m7v_buf *b, const char *s);
void m7v_put_handle(m7v_buf *b, const lv_handle *h);

/* Wire form of the complete 48-byte handle identity: fixed LE order, no
 * padding, independent of struct layout (abi.h fields). */
void m7v_encode_handle(const lv_handle *h, uint8_t out[48]);
void m7v_decode_handle(const uint8_t in[48], lv_handle *h);
bool m7v_handle_valid_oracle(const lv_handle *h);
lv_handle m7v_handle_make(uint64_t domain, uint64_t boot, uint64_t pool,
                          uint64_t resource, uint32_t generation,
                          uint32_t type, uint32_t mode, uint32_t flags);
lv_handle m7v_handle_base(void);

/* --------------------------------------------------- knobs / trace files */

void m7v_knob_set(const char *path, const char *key, const char *value);
void m7v_knob_clear(const char *path);
int m7v_trace_count(const char *path, const char *word);
int m7v_trace_len(const char *path);
bool m7v_trace_has_seq(const char *path, const char *first,
                       const char *second);
void m7v_trace_reset(const char *path);
bool m7v_trace_wait(const char *path, const char *word, int timeout_ms);

/* ------------------------------------------------------- raw bridge call */

lv_err m7v_invoke(const lv_bridge_ops *ops, lv_bridge_result *res,
                  uint8_t *out, size_t out_cap, const char *entry,
                  const uint8_t *args, size_t args_len, uint32_t timeout_ms,
                  uint32_t mode, const lv_handle *target);
lv_err m7v_echo_int(const lv_bridge_ops *ops, int64_t v, int64_t *got);
const char *m7v_errname(lv_err e);

/* Fixture directory + probe env setup (must run before interpreter start). */
const char *m7v_fixture_dir(void);
void m7v_probe_env(const char *trace_path, const char *knob_path);

#ifdef __cplusplus
}
#endif

#endif /* M7V_HELPERS_H */
