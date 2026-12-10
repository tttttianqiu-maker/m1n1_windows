/* SPDX-License-Identifier: MIT */
#include "poweroff_proto.h"

static bool smc_u32(const struct poweroff_ops *ops, u32 key, u32 value)
{
    /* SMC values are little-endian in the shared buffer (apple_smc_write_u32) */
    u8 buf[4] = {(u8)value, (u8)(value >> 8), (u8)(value >> 16), (u8)(value >> 24)};

    return ops->smc_write(ops->ctx, key, buf, sizeof(buf)) == 0;
}

bool poweroff_sequence(const struct poweroff_ops *ops, struct poweroff_result *res)
{
    u8 flag = 0, zero = 0;

    res->failed = POWEROFF_STEP_NONE;
    res->soft_failures = 0;
    res->flag_before = res->flag_after = 0;

    if (!smc_u32(ops, POWEROFF_SMC_KEY_MBSE, POWEROFF_MBSE_OFFW))
        res->soft_failures |= 1u << POWEROFF_STEP_OFFW;
    if (ops->pmu_write(ops->ctx, POWEROFF_PMU_BOOT_STAGE, POWEROFF_BOOT_STAGE_SHUTDOWN))
        res->soft_failures |= 1u << POWEROFF_STEP_BOOT_STAGE;

    if (ops->pmu_read(ops->ctx, POWEROFF_PMU_SHUTDOWN_FLAG, &flag)) {
        res->failed = POWEROFF_STEP_FLAG_READ;
        return false;
    }
    res->flag_before = flag;
    flag |= 1u << POWEROFF_PMU_SHUTDOWN_FLAG_BIT;
    res->flag_after = flag;
    if (ops->pmu_write(ops->ctx, POWEROFF_PMU_SHUTDOWN_FLAG, flag)) {
        res->failed = POWEROFF_STEP_FLAG_WRITE;
        return false;
    }

    if (ops->smc_write(ops->ctx, POWEROFF_SMC_KEY_NTAP, &zero, 1))
        res->soft_failures |= 1u << POWEROFF_STEP_NTAP;

    if (!smc_u32(ops, POWEROFF_SMC_KEY_MBSE, POWEROFF_MBSE_OFF1)) {
        res->failed = POWEROFF_STEP_OFF1;
        return false;
    }
    ops->delay_ms(ops->ctx, POWEROFF_OFF1_WAIT_MS);
    res->failed = POWEROFF_STEP_STILL_RUNNING;
    return false;
}

const char *poweroff_step_name(enum poweroff_step step)
{
    switch (step) {
        case POWEROFF_STEP_NONE:
            return "none";
        case POWEROFF_STEP_OFFW:
            return "MBSE=offw";
        case POWEROFF_STEP_BOOT_STAGE:
            return "PMU boot_stage=0";
        case POWEROFF_STEP_FLAG_READ:
            return "PMU shutdown_flag read";
        case POWEROFF_STEP_FLAG_WRITE:
            return "PMU shutdown_flag write";
        case POWEROFF_STEP_NTAP:
            return "NTAP=0";
        case POWEROFF_STEP_OFF1:
            return "MBSE=off1";
        case POWEROFF_STEP_STILL_RUNNING:
            return "still running 100 ms after MBSE=off1";
    }
    return "?";
}
