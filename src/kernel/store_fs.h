#ifndef LV_STORE_FS_H
#define LV_STORE_FS_H
#include "kernel/store_internal.h"
/* Borrow the face until its arena is destroyed. The owner ensures the root
 * is a stable, private directory. Individual objects publish atomically; the
 * logical store still requires a serialized writer. Inject faults only idle. */
typedef struct lv_store_fs_io lv_store_fs_io;

lv_err lv_store_io_fs_open(lv_arena *a, const char *root, lv_store_fs_io **out);
const lv_store_io *lv_store_io_fs_face(lv_store_fs_io *f);
const char *lv_store_io_fs_root(const lv_store_fs_io *f);
uint32_t lv_store_io_fs_write_calls(const lv_store_fs_io *f);
uint32_t lv_store_io_fs_read_calls(const lv_store_fs_io *f);
uint32_t lv_store_io_fs_list_calls(const lv_store_fs_io *f);
void lv_store_io_fs_fail_write_at(lv_store_fs_io *f, uint32_t call,
                                  uint32_t stage);
void lv_store_io_fs_fail_read_at(lv_store_fs_io *f, uint32_t call);
void lv_store_io_fs_fail_list_at(lv_store_fs_io *f, uint32_t call);
void lv_store_io_fs_clear_faults(lv_store_fs_io *f);
uint32_t lv_store_io_fs_tmp_files(const lv_store_fs_io *f);
/* Single-winner, durable create under outbox/. Even byte-identical retries
 * cannot acquire the right to send twice. Any failure: do not send; inspect. */
lv_err lv_store_io_fs_claim(lv_store_fs_io *f,const char *name,const uint8_t *buf,size_t len);
#endif
