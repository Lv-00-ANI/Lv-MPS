#ifndef LV_OUTBOX_INTERNAL_H
#define LV_OUTBOX_INTERNAL_H
#include "runtime/outbox.h"
lv_err lv_delivery_claim(const lv_route *route, const lv_delivery *record);
lv_err lv_route_check(const lv_route *route);
#endif
