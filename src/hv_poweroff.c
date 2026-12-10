/* SPDX-License-Identifier: MIT */
/*
 * Guest PSCI SYSTEM_OFF -> real power-off (`j613 poweroff on`, opt-in). The sequence and
 * its sources are in poweroff_proto.h (Linux macsmc-reboot.c power-off path + the
 * t8122.dtsi PMU nvmem cells). Off, or on any fatal failure, the caller keeps the old
 * behaviour: flush_and_reboot().
 */
#include "hv_poweroff.h"
#include "iodev.h"
#include "poweroff_proto.h"
#include "smc.h"
#include "soc.h"
#include "spmi.h"
#include "utils.h"

static bool poweroff_on;

struct poweroff_hw {
    smc_dev_t *smc;
    spmi_dev_t *spmi;
    u8 pmu;
};

static int hw_smc_write(void *ctx, u32 key, const void *buf, u32 size)
{
    struct poweroff_hw *hw = ctx;
    return smc_write(hw->smc, key, buf, size);
}

static int hw_pmu_read(void *ctx, u16 reg, u8 *val)
{
    struct poweroff_hw *hw = ctx;
    return spmi_ext_read_long(hw->spmi, hw->pmu, reg, val, 1);
}

static int hw_pmu_write(void *ctx, u16 reg, u8 val)
{
    struct poweroff_hw *hw = ctx;
    return spmi_ext_write_long(hw->spmi, hw->pmu, reg, &val, 1);
}

static void hw_delay_ms(void *ctx, u32 ms)
{
    (void)ctx;
    mdelay(ms);
}

int hv_poweroff_set_mode(u64 mode)
{
    poweroff_on = mode != 0 && chip_id == T8122;
    if (mode && !poweroff_on)
        printf("poweroff: only wired up for T8122 (J613), SYSTEM_OFF keeps rebooting\n");
    else
        printf("poweroff: guest SYSTEM_OFF %s\n",
               poweroff_on ? "turns the Mac off (SMC MBSE off1, experimental)"
                           : "reboots (default)");
    return poweroff_on;
}

void hv_poweroff_system(void)
{
    struct poweroff_hw hw = {0};
    struct poweroff_result res;

    if (!poweroff_on)
        return;
    printf("poweroff: guest SYSTEM_OFF, turning the Mac off\n");
    iodev_console_flush();

    hw.spmi = hv_j613_pmu_open(&hw.pmu, "poweroff");
    if (!hw.spmi)
        goto fail;
    hw.smc = smc_init();
    if (!hw.smc) {
        printf("poweroff: SMC unavailable\n");
        spmi_shutdown(hw.spmi);
        goto fail;
    }

    const struct poweroff_ops ops = {
        .ctx = &hw,
        .smc_write = hw_smc_write,
        .pmu_read = hw_pmu_read,
        .pmu_write = hw_pmu_write,
        .delay_ms = hw_delay_ms,
    };
    /*
     * Logged before off1 would be too late to reach the host; after a successful off1
     * nothing returns. Everything below is the failure path.
     */
    poweroff_sequence(&ops, &res);
    printf("poweroff: failed at %s (soft failures 0x%x, shutdown_flag 0x%02x -> 0x%02x)\n",
           poweroff_step_name(res.failed), res.soft_failures, res.flag_before, res.flag_after);
    smc_shutdown(hw.smc);
    spmi_shutdown(hw.spmi);
fail:
    printf("poweroff: falling back to a reboot\n");
    iodev_console_flush();
}
