/* SPDX-License-Identifier: MIT */

#ifndef RTKIT_BOOT_POLICY_H
#define RTKIT_BOOT_POLICY_H

/*
 * What a caller may free after rtkit_boot() failed (pure, host-tested).
 *
 * rtkit_boot() starts the coprocessor CPU first and then, in its power-on wait,
 * answers the firmware's buffer requests (syslog, crashlog, ioreport, oslog) with
 * memory mapped through the caller's DART or SART. Since round 3 that wait gives up
 * after 10 s instead of hanging. A coprocessor that gave up that way, or failed in the
 * wait without crashing, may still run and DMA into those buffers, so the caller must
 * keep them, the shared memory and the DART/IOVA/SART mappings (leak on purpose).
 * Failures before the power-on wait (no HELLO, no endpoint map) handed out no buffer,
 * and a crashed coprocessor has stopped: those keep the old free-everything path.
 */

#ifdef RTKIT_BOOT_POLICY_HOST_TEST
#include <stdbool.h>
#endif

static inline bool rtkit_boot_fail_keeps_dma(bool reached_power_wait, bool timed_out,
                                             bool crashed)
{
    if (!reached_power_wait)
        return false;
    if (timed_out)
        return true;
    return !crashed;
}

#endif
