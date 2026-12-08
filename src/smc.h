/* SPDX-License-Identifier: MIT */

#ifndef SMC_H
#define SMC_H

#include "asc.h"
#include "rtkit.h"
#include "types.h"

typedef struct smc_dev smc_dev_t;

int smc_write_u32(smc_dev_t *smc, u32 key, u32 value);
/* Write a key of 1-4 bytes (Linux apple_smc_write_u8 etc.). 0 on success. */
int smc_write(smc_dev_t *smc, u32 key, const void *buf, u32 size);
/* Read a key of 1-4 bytes (little-endian, as returned inline by the SMC). 0 on success. */
int smc_read(smc_dev_t *smc, u32 key, void *buf, u32 size);
/* Read a key of exactly size bytes (1-255; over 4 from the shared buffer). 0 on success. */
int smc_read_exact(smc_dev_t *smc, u32 key, void *buf, u32 size);
/*
 * Key information (read-only): *size bytes, *type (e.g. 'flt ' = 0x666c7420, first
 * character in the top byte), *flags (attribute bits as the SMC reports them). Any output
 * may be NULL. 0 on success; fails for a key the SMC does not have.
 */
int smc_get_key_info(smc_dev_t *smc, u32 key, u32 *size, u32 *type, u32 *flags);

smc_dev_t *smc_init(void);
void smc_shutdown(smc_dev_t *smc);

/*
 * Keep one session booted (J613 lid/power button, hv_lid.c; CPU governor auto mode,
 * hv_cpufreq.c): while it is open, smc_init() returns it and smc_shutdown() of it does
 * nothing, so the battery, GPIO and Wi-Fi users share it instead of re-booting the
 * endpoint. Reference counted: every smc_keep_open() that returns a session needs one
 * smc_close_kept(); the last one quiesces it. A session lock (smc.c smc_lock, recursive
 * per CPU) is held from smc_init() to smc_shutdown() and around every command/poll, so
 * two CPUs never drive the SMC mailbox at once.
 */
smc_dev_t *smc_keep_open(void);
void smc_close_kept(void);
/*
 * Service the mailbox without waiting and hand out queued SMC notifications (events, the
 * data word of SMC_MSG_NOTIFICATION, Linux macsmc.c). Returns how many, -1 on an RTKit
 * error. *drops: notifications lost to a full queue since the last call.
 */
int smc_poll(smc_dev_t *smc, u32 *events, int max, u32 *drops);

#endif
