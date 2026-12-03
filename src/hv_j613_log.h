/* SPDX-License-Identifier: MIT */

#ifndef HV_J613_LOG_H
#define HV_J613_LOG_H

#include "types.h"

/*
 * J613 standalone log (docs/J613-STANDALONE.md, "Reading the log").
 *
 * RAM: from hv_j613_log_start() on, every console write is copied into a
 * ring (hv_j613_logring.c). The ring sits in the RAM right below the guest
 * when that is free, and each write is cleaned to DRAM, so the next boot can
 * pick it up if the reset kept DRAM (not verified on Apple Silicon; the
 * file says "previous boot: none" when it did not). Otherwise the ring is on
 * the heap and lives for this boot only.
 *
 * ESP: hv_j613_log_save() writes the ring (and a recovered previous boot) to
 * m1n1/j613-standalone.log on one ESP, at most HV_J613_LOG_FILE_MAX bytes.
 * Only while m1n1 alone drives NVMe: hv_j613_log_seal() (called right before
 * hv_start) refuses every later save, because from then on the guest's
 * virtual NVMe uses the same controller and Windows may mount the ESP.
 */

/* Starts the RAM ring for a guest whose RAM begins at guest_base. */
void hv_j613_log_start(u64 guest_base);
/* The heap must stay below this (the ring's base while it sits below the
 * guest, else guest_base). */
u64 hv_j613_log_heap_limit(u64 guest_base);
/* Writes the log file to ESP number esp. 0 or a negative error (rust/src/esp.rs
 * codes, -100 sealed, -101 no ring). */
int hv_j613_log_save(int esp, const char *reason);
void hv_j613_log_seal(void);
/* Stops copying console output and forgets the RAM ring (the proxy may reuse
 * that RAM after a fallback). */
void hv_j613_log_stop(void);

#endif
