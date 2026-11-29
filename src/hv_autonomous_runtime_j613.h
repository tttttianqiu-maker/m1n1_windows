/* SPDX-License-Identifier: MIT */

#ifndef HV_AUTONOMOUS_RUNTIME_J613_H
#define HV_AUTONOMOUS_RUNTIME_J613_H

#include "hv_autonomous.h"

/* Standalone launch for the J613 (MacBook Air M3, T8122). Off by default:
 * it only enters the guest when the stub ESP's m1n1/j613-standalone.conf
 * says standalone=on; otherwise it fails before touching the hypervisor and
 * m1n1 falls back to "Running proxy..." exactly as today. */
enum hv_autonomous_result hv_autonomous_prepare_j613(const struct hv_autonomous_payload *payload,
                                                     struct hv_autonomous_status *status);

#endif
