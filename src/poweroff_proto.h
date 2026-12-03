/* SPDX-License-Identifier: MIT */
#ifndef POWEROFF_PROTO_H
#define POWEROFF_PROTO_H

#ifdef POWEROFF_PROTO_HOST_TEST
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#else
#include "types.h"
#endif

/*
 * Real power-off for the guest's PSCI SYSTEM_OFF (`j613 poweroff on`, off by default:
 * then SYSTEM_OFF keeps rebooting the Air as before). The pure sequence, host-tested in
 * tests/poweroff_proto_test.c; hv_poweroff.c does the SMC and SPMI traffic.
 *
 * Facts (no code) from Asahi Linux, all "GPL-2.0-only OR MIT":
 *  - drivers/power/reset/macsmc-reboot.c (AsahiLinux/linux branch asahi, 2026-11-16):
 *      reboot notifier, SYS_POWER_OFF: SMC key MBSE = 'offw' (shutdown warning),
 *        PMU nvmem cell boot_stage = 0x00 (BOOT_STAGE_SHUTDOWN, "clean shutdown"),
 *        PMU nvmem cell shutdown_flag = 1 ("Set the PMU flag to actually reboot into the
 *        off state. Without this, the device will just reboot.");
 *      sys-off prepare: apple_smc_enter_atomic() = SMC flag key NTAP = 0 (no more
 *        notifications, drivers/mfd/macsmc.c);
 *      power_off: SMC key MBSE = 'off1' ("shutdown (needs PMU bit set to stay on)"),
 *        then mdelay(100) and "Unable to power off system" if still running.
 *    MBSE values are SMC keys written as u32 (apple_smc_write_u32_atomic(.., SMC_KEY(off1))).
 *  - arch/arm64/boot/dts/apple/t8122.dtsi ("GPL-2.0+ OR MIT"): nub_spmi pmic@e
 *    (apple,stowe-pmic, apple,spmi-nvmem) nvmem-layout boot-stage@f701 (1 byte) and
 *    shutdown-flag@f70f,3 (reg 0xf70f, bits = <3 1>: bit 3 of that byte); smc node child
 *    "apple,smc-reboot" with nvmem-cells shutdown_flag, boot_stage. The nvmem core writes a
 *    bit cell as read-modify-write of the byte; apple-spmi-nvmem.c is a regmap with 16-bit
 *    register addresses over SPMI extended register access.
 */
#define POWEROFF_SMC_KEY_MBSE 0x4d425345u /* 'MBSE' */
#define POWEROFF_SMC_KEY_NTAP 0x4e544150u /* 'NTAP' */
#define POWEROFF_MBSE_OFFW    0x6f666677u /* 'offw' shutdown warning */
#define POWEROFF_MBSE_OFF1    0x6f666631u /* 'off1' shutdown */

#define POWEROFF_PMU_BOOT_STAGE        0xf701u
#define POWEROFF_BOOT_STAGE_SHUTDOWN   0x00u
#define POWEROFF_PMU_SHUTDOWN_FLAG     0xf70fu
#define POWEROFF_PMU_SHUTDOWN_FLAG_BIT 3u

/* How long to wait after MBSE = off1 before giving up (Linux: mdelay(100)). */
#define POWEROFF_OFF1_WAIT_MS 100u

/* Hardware access, so that the sequence can run against a model on the host. 0 = ok. */
struct poweroff_ops {
    void *ctx;
    int (*smc_write)(void *ctx, u32 key, const void *buf, u32 size);
    int (*pmu_read)(void *ctx, u16 reg, u8 *val);
    int (*pmu_write)(void *ctx, u16 reg, u8 val);
    void (*delay_ms)(void *ctx, u32 ms);
};

enum poweroff_step {
    POWEROFF_STEP_NONE = 0,
    POWEROFF_STEP_OFFW,          /* MBSE = offw (failure is logged only, as Linux) */
    POWEROFF_STEP_BOOT_STAGE,    /* boot_stage = 0 (failure is logged only, as Linux) */
    POWEROFF_STEP_FLAG_READ,     /* shutdown_flag byte read (fatal: no off1) */
    POWEROFF_STEP_FLAG_WRITE,    /* shutdown_flag byte write (fatal: no off1) */
    POWEROFF_STEP_NTAP,          /* NTAP = 0 (failure is logged only, as Linux) */
    POWEROFF_STEP_OFF1,          /* MBSE = off1 write (fatal) */
    POWEROFF_STEP_STILL_RUNNING, /* off1 accepted but the machine is still on */
};

struct poweroff_result {
    enum poweroff_step failed;  /* first fatal step, NONE never returned */
    u32 soft_failures;          /* bit (1 << step) for each non-fatal step that failed */
    u8 flag_before, flag_after; /* the shutdown_flag byte */
};

/*
 * Run the Linux power-off sequence. Returns only if the machine did not turn off:
 * false with res->failed = the step that stopped it. The caller then falls back to its
 * old SYSTEM_OFF behaviour (a reboot). off1 is never sent unless the PMU shutdown flag
 * was written, so a failure can never become "the SMC restarts the Mac instead".
 */
bool poweroff_sequence(const struct poweroff_ops *ops, struct poweroff_result *res);

const char *poweroff_step_name(enum poweroff_step step);

#endif
