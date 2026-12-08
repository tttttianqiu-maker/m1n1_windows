/* SPDX-License-Identifier: MIT */
/*
 * J613 SMC sensors for the Windows guest, off by default (`j613 sensors on` ->
 * P_HV_SENSORS before the guest starts). Glass round 3: the read-only half of Glass
 * drivers/AppleSmcSensors (MIT, Glass 337c4c2), moved into m1n1 because m1n1 owns the SMC
 * here; the keys are the J613 ones (sensor_proto.h).
 *
 * SMC access is read-only: get-key-info once per key at the start (type and size must be
 * what sensor_proto.c decodes, else the key is left out), then read-key. Each refresh opens
 * the SMC, reads and quiesces it again (hv_battery.c's pattern: never leave the SMC RTKit
 * booted without a reader, EXP-20261108-045); with `j613 lid on` smc_init() hands out the
 * session the lid keeps open. A failed or implausible read keeps the last good value and
 * clears its VALID bit (sensor_take).
 */
#include "hv_sensors.h"
#include "sensor_proto.h"
#include "smc.h"
#include "string.h"
#include "utils.h"

/* A refresh that keeps the hypervisor tick this long is logged and the period doubled. */
#define SENS_SLOW_MS 250
#define SENS_PERIOD_MAX_S 240
/* A key that fails this many refreshes in a row is left out (no SMC error line every time). */
#define SENS_DROP_AFTER 5

static bool sens_on, sens_probed;
static struct sensor_block sens;
static u8 sens_bad[DCHID_SENS_NKEYS];
static u32 sens_period_s, sens_fail, sens_slow, sens_guest_reads;
static u64 sens_last, sens_boot;

static void sens_probe(smc_dev_t *smc)
{
    u32 present = 0;

    for (u32 n = 0; n < DCHID_SENS_NKEYS; n++) {
        const struct sensor_key *k = &sensor_keys[n];
        u32 size = 0, type = 0, flags = 0;

        if (smc_get_key_info(smc, k->key, &size, &type, &flags)) {
            printf("sensors: %s not on this SMC\n", k->name);
            continue;
        }
        bool ok = sensor_type_ok(k, type, size);
        printf("sensors: %s type '%c%c%c%c' size %u flags 0x%02x%s\n", k->name,
               (char)(type >> 24), (char)(type >> 16), (char)(type >> 8), (char)type, size,
               flags, ok ? "" : ": unexpected, left out");
        if (ok)
            present |= 1u << n;
    }
    sensor_init(&sens, present, sens_period_s);
    sens_probed = true;
    printf("sensors: %u of %u keys present (mask 0x%04x, caps 0x%x)\n",
           (u32)__builtin_popcount(present), (u32)DCHID_SENS_NKEYS, present,
           sens.regs[DCHID_SENS_CAPS]);
}

static void sens_log(void)
{
    const u32 *r = sens.regs;
    u32 hot = r[DCHID_SENS_HOT];
    int hot_dc = hot ? (int)hot - 2732 : 0;

    printf("sensors: #%u cpu max %d.%d C", r[DCHID_SENS_SEQ], hot_dc / 10,
           (hot_dc < 0 ? -hot_dc : hot_dc) % 10);
    for (u32 n = 0; n < DCHID_SENS_NKEYS; n++) {
        if (!(r[DCHID_SENS_PRESENT] & (1u << n)))
            continue;
        u32 v = r[DCHID_SENS_T0 + n];
        const char *held = r[DCHID_SENS_VALID] & (1u << n) ? "" : "(held)";
        if (sensor_keys[n].kind == SENSOR_TEMP) {
            int dc = (int)v - 2732;
            printf(" %s %d.%d%s", sensor_keys[n].name, dc / 10, (dc < 0 ? -dc : dc) % 10, held);
        } else if (sensor_keys[n].kind == SENSOR_POWER) {
            printf(" %s %u.%02u W%s", sensor_keys[n].name, v / 1000, (v % 1000) / 10, held);
        } else {
            printf(" %s %u%s", sensor_keys[n].name, v, held);
        }
    }
    printf(" (held %u, guest reads %u)\n", r[DCHID_SENS_HELD], sens_guest_reads);
}

static void sens_refresh(void)
{
    u64 t0 = get_ticks();
    smc_dev_t *smc = smc_init();

    if (!smc) {
        if (sens_fail++ < 4)
            printf("sensors: SMC unavailable, keeping the last values\n");
        return;
    }
    if (!sens_probed)
        sens_probe(smc);
    for (u32 n = 0; n < DCHID_SENS_NKEYS; n++) {
        if (!(sens.regs[DCHID_SENS_PRESENT] & (1u << n)))
            continue;
        u32 raw = 0;
        bool ok = !smc_read_exact(smc, sensor_keys[n].key, &raw, 4);
        if (sensor_take(&sens, n, ok, raw)) {
            sens_bad[n] = 0;
        } else if (++sens_bad[n] >= SENS_DROP_AFTER) {
            sens.regs[DCHID_SENS_PRESENT] &= ~(1u << n);
            printf("sensors: %s failed %u refreshes in a row (last %s 0x%08x), left out\n",
                   sensor_keys[n].name, (u32)SENS_DROP_AFTER, ok ? "value" : "read failed", raw);
        }
    }
    smc_shutdown(smc);
    sensor_finish(&sens);

    u32 ms = (u32)ticks_to_msecs(get_ticks() - t0);
    if (ms > SENS_SLOW_MS && sens_period_s < SENS_PERIOD_MAX_S) {
        sens_period_s *= 2;
        sens.regs[DCHID_SENS_PERIOD] = sens_period_s;
        if (sens_slow++ < 4)
            printf("sensors: refresh took %u ms, period now %u s\n", ms, sens_period_s);
    }
    u32 seq = sens.regs[DCHID_SENS_SEQ];
    if (seq <= 2 || !(seq % 20))
        sens_log();
}

int hv_sensors_set_mode(u32 mode)
{
    if (mode > HV_SENSORS_ON) {
        printf("sensors: unknown mode %u, left off\n", mode);
        return 0;
    }
    memset(&sens, 0, sizeof(sens));
    sens_on = mode == HV_SENSORS_ON;
    sens_probed = false;
    memset(sens_bad, 0, sizeof(sens_bad));
    sens_period_s = HV_SENSORS_PERIOD_S;
    sens_fail = sens_slow = sens_guest_reads = 0;
    if (!sens_on) {
        printf("sensors: off\n");
        return 1;
    }
    printf("sensors: ON (SMC read-only, %u s refresh, AVHD +0x%x)\n", sens_period_s,
           DCHID_SENS_BASE);
    sens_refresh();
    sens_last = sens_boot = get_ticks();
    if (!sens_probed) {
        sens_on = false;
        memset(&sens, 0, sizeof(sens));
        return 0;
    }
    return 1;
}

void hv_sensors_poll(void)
{
    if (!sens_on || ticks_to_msecs(get_ticks() - sens_last) < (u64)sens_period_s * 1000u)
        return;
    sens_last = get_ticks();
    sens_refresh();
}

u32 hv_sensors_reg(u64 offset)
{
    u64 i = offset / 4;

    if (!sens_on || (offset & 3) || i >= DCHID_SENS_NREGS)
        return 0;
    if (!sens_guest_reads++)
        printf("sensors: Windows read the sensor block the first time (+0x%lx) after %lu s\n",
               (unsigned long)offset,
               (unsigned long)(ticks_to_msecs(get_ticks() - sens_boot) / 1000));
    return sens.regs[i];
}
