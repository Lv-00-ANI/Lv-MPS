/* Minimal backend shim for the M0-P11 public contract-helper probe.
 * The probe only uses the result framework (backend label); no mechanism
 * operations are exercised here, so all operation pointers stay NULL and any
 * accidental call fails loudly rather than faking a mechanism pass. */
#include "lvmps_probe_port.h"

const probe_api *probe_api_get(void) {
  static const probe_api api = {
      .arena = {NULL, NULL, NULL, NULL, NULL, NULL},
      .handle = {NULL, NULL, NULL, NULL, NULL, NULL, NULL},
      .fault = {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL},
      .gate = {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
               NULL, NULL, NULL, NULL, NULL, NULL},
      .loader = {NULL, NULL, NULL, NULL, NULL, NULL, NULL},
      .backend = "real-abi-contract",
      .set_mutation = NULL,
  };
  return &api;
}
