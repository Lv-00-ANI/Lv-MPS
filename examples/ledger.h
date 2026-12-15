#ifndef LV_LEDGER_H
#define LV_LEDGER_H
#include "runtime/runtime.h"
/* Eight-byte unsigned little-endian modular accumulator. */
static const lv_definition ledger = {
    .id = "ledger",
    .major = 1,
    .codec = 1,
    .semantics = 7,
    .count = 3,
    .methods = {{"read", "ledger", 0, 8, false},
                {"add", "ledger", 8, 8, true},
                {"borrow", "ledger", 0, 8, false}}};
#endif
